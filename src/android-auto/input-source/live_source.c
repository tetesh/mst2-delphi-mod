#include "live_source.h"
#include "wake.h"
#include "../common/ring_posix.h"

#ifdef AA_LIVE_HOST_TEST
#include "tests/host_abi.h"
#endif

struct live_timespec { int32_t tv_sec, tv_nsec; };
extern int open(const char *, int, ...);
extern long write(int, const void *, unsigned long);
extern int close(int);
extern int fsync(int);
extern int clock_gettime(int, struct live_timespec *);
extern int nanosleep(const struct live_timespec *, struct live_timespec *);
extern int pthread_create(unsigned *, const void *, void *(*)(void *), void *);
extern int pthread_detach(unsigned);
extern int getpid(void);
extern int spawnve(int, const char *, char *const [], char *const []);
extern char **environ;
extern int *__get_errno_ptr(void);
extern int access(const char *, int);
extern int waitpid(int, int *, int);
extern int kill(int, int);
extern long lseek(int, long, int);
extern int ftruncate(int, long);

#define QNX_WRONLY 0x001
#define QNX_APPEND 0x008
#define QNX_CREAT 0x100
#define QNX_EXCL 0x400
#define QNX_CLOEXEC 0x2000
#define QNX_MONOTONIC 2
#define QNX_NOWAIT 1
#define QNX_EINTR 4
#define QNX_ENOENT 2
#define QNX_WNOHANG 0x0040
#define QNX_SIGKILL 9

#define INPUT_PATH "/dev/shmem/aa-live-input.bin"
#ifndef AA_LIVE_RING_PATH
#define AA_LIVE_RING_PATH AA_RING_INPUT_PATH
#endif
#define PATH_CAPACITY 512
#define ENV_CAPACITY 256u
#define QUEUE_DEPTH 16u
#define PAYLOAD_LIMIT (256u * 1024)
#define PRE_CONFIG_LIMIT 4096u
#define CONFIG_LIMIT 16384u
#define HEADER_SIZE 40u
#define FILE_LIMIT (16u * 1024 * 1024)
#define NS_PER_SECOND UINT64_C(1000000000)
#define CAPTURE_LIMIT (120 * NS_PER_SECOND)
#define PRODUCER_BUSY 1u
#define STATUS_BYTES 1024u
#define CONTROL_INTERVAL_MS 100u
/* Six heartbeat intervals, below the media heartbeat TTL of 1800 ms. */
#define RECONNECT_TIMEOUT_MS (6u * CONTROL_INTERVAL_MS)
#define RECONNECT_POLL_MS 5u

_Static_assert(__atomic_always_lock_free(sizeof(unsigned), 0),
               "the callback requires lock-free 32-bit atomics");
_Static_assert(sizeof(unsigned) == sizeof(uint32_t), "diagnostics use aligned 32-bit words");
_Static_assert(AA_RING_INPUT_SLOTS >= QUEUE_DEPTH + 3u,
               "the ring must hold START, RUN, pending CONFIG and a full callback backlog");

enum record_type { WIRE_START = 1, WIRE_RUN, WIRE_DATA, WIRE_STOP };

enum end_cause {
    END_NONE, END_STOP, END_DESTROY, END_QUEUE_FULL, END_CONCURRENT,
    END_PAYLOAD, END_SESSION, END_CONFIG_LIMIT, END_CLOCK, END_INPUT_OPEN,
    END_SPAWN, END_SPACE_LIMIT, END_TIME_LIMIT, END_WRITE, END_WRITE_PARTIAL,
    END_ENV_LIMIT, END_DISABLED, END_CHILD
};

/* Values recorded in the bounded status snapshot. */
enum callback_fault { CB_NONE, CB_FULL, CB_BUSY, CB_PAYLOAD, CB_CLOCK, CB_COUNT };
enum work_phase {
    WORK_NONE, WORK_LOOP, WORK_WAITPID, WORK_DISABLE, WORK_PUBLISH,
    WORK_STATUS, WORK_POLL, WORK_SPAWN, WORK_MAP, WORK_COUNT
};

struct work_checkpoint {
    unsigned phase, ms, clock;
};

struct callback_diagnostics {
    unsigned count[CB_COUNT], bytes, max_bytes, peak;
    unsigned first_mark; /* 0 empty, 1 claimed, 2 committed for this process. */
    unsigned first_reason, first_owner, first_session, first_event;
    unsigned first_bytes, first_depth, first_ms, first_clock;
    struct work_checkpoint first_work;
    unsigned work_sequence;
    struct work_checkpoint work;
};

struct queued_event {
    enum secondary_event type;
    unsigned size, owner;
    uint64_t stamp, mono;
    uint8_t wire[HEADER_SIZE + PAYLOAD_LIMIT];
};

enum control_flag { CONTROL_DISABLED = 1u, CONTROL_TERMINAL = 2u };

struct control_state {
    int child;                           /* Set before observer creation. */
    int reaped, status, error;           /* Published by CONTROL_TERMINAL. */
    unsigned flags, wait_ms, disable_ms; /* Atomic, observer-owned. */
};

static struct {
    char codec[PATH_CAPACITY], tables[PATH_CAPACITY], status[PATH_CAPACITY];
    unsigned initialized, accepting, producer_gate, head, tail, rejected;
    int active, session, closing; /* Accessed only under producer_gate. */
    unsigned permanent, permanent_owner, cancelled, overloaded, wake_pending;
    uint64_t boot;
    const char *disable_path;
    struct aa_ring *permanent_ring;
    struct callback_diagnostics diag;
    struct control_state control;
    struct queued_event queue[QUEUE_DEPTH];
} source;

struct output {
    int input, status, child, error;
    int child_reaped, child_status;
    uint32_t boot, generation;
    unsigned records, config_records, frames, partial, abandoned;
    unsigned sync_error;
    uint64_t start_ns, bytes;
    enum end_cause cause;
    struct aa_ring *ring;
    struct work_checkpoint work;
    unsigned work_max[WORK_COUNT], loop_ms, loop_clock, work_gap_ms;
    unsigned first_reported, first_attempt_ms, first_attempt_clock;
    unsigned publish_failures, publish_rc;
};

static int errno_value(void)
{
    return *__get_errno_ptr();
}

static uint64_t monotonic_ns(void)
{
    struct live_timespec now;
    if (clock_gettime(QNX_MONOTONIC, &now) || now.tv_sec < 0 ||
        now.tv_nsec < 0 || now.tv_nsec >= (int32_t)NS_PER_SECOND)
        return 0;
    return (uint64_t)now.tv_sec * NS_PER_SECOND + (uint32_t)now.tv_nsec;
}

static uint32_t millis(uint64_t now)
{
    return (uint32_t)(now / UINT64_C(1000000));
}

static uint64_t diagnostic_now(void)
{
    int *error = __get_errno_ptr();
    int saved = *error;
    uint64_t now = monotonic_ns();
    *error = saved;
    return now;
}

static unsigned elapsed_ms(unsigned start, unsigned end)
{
    unsigned delta = end - start;
    return delta < (UINT32_C(1) << 31) ? delta : 0;
}

static void worker_checkpoint(struct output *out, enum work_phase phase)
{
    uint64_t now = diagnostic_now();
    unsigned ms = millis(now);
    unsigned elapsed = now && out->work.clock ? elapsed_ms(out->work.ms, ms) : 0;
    if (elapsed > out->work_max[out->work.phase])
        out->work_max[out->work.phase] = elapsed;
    out->work = (struct work_checkpoint){phase, ms, !!now};

    /* Single writer. The callback attempts one coherent read and never spins. */
    struct callback_diagnostics *diag = &source.diag;
    unsigned sequence = __atomic_load_n(&diag->work_sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&diag->work_sequence, sequence + 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&diag->work.phase, phase, __ATOMIC_SEQ_CST);
    __atomic_store_n(&diag->work.ms, ms, __ATOMIC_SEQ_CST);
    __atomic_store_n(&diag->work.clock, !!now, __ATOMIC_SEQ_CST);
    __atomic_store_n(&diag->work_sequence, sequence + 2u, __ATOMIC_SEQ_CST);
}

static struct work_checkpoint read_worker_checkpoint(void)
{
    const struct callback_diagnostics *diag = &source.diag;
    unsigned sequence = __atomic_load_n(&diag->work_sequence, __ATOMIC_SEQ_CST);
    struct work_checkpoint checkpoint = {
        __atomic_load_n(&diag->work.phase, __ATOMIC_SEQ_CST),
        __atomic_load_n(&diag->work.ms, __ATOMIC_SEQ_CST),
        __atomic_load_n(&diag->work.clock, __ATOMIC_SEQ_CST)
    };
    if ((sequence & 1u) || sequence != __atomic_load_n(&diag->work_sequence, __ATOMIC_SEQ_CST))
        return (struct work_checkpoint){.phase = checkpoint.phase};
    return checkpoint;
}

static void store_max(unsigned *field, unsigned value)
{
    unsigned previous = __atomic_load_n(field, __ATOMIC_RELAXED);
    while (previous < value &&
           !__atomic_compare_exchange_n(field, &previous, value, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        ;
}

static unsigned callback_depth(void)
{
    unsigned head = __atomic_load_n(&source.head, __ATOMIC_ACQUIRE);
    unsigned tail = __atomic_load_n(&source.tail, __ATOMIC_ACQUIRE);
    unsigned depth = head - tail;
    return depth <= QUEUE_DEPTH ? depth : UINT32_MAX;
}

static void observe_callback_size(enum secondary_event event, unsigned size)
{
    if (event == SECONDARY_FRAME || event == SECONDARY_CONFIG) {
        __atomic_store_n(&source.diag.bytes, size, __ATOMIC_RELAXED);
        store_max(&source.diag.max_bytes, size);
    }
}

static void copy_bytes(uint8_t *dst, const uint8_t *src, unsigned size)
{
    for (unsigned i = 0; i < size; ++i)
        dst[i] = src[i];
}

static void reject_event(void)
{
    __atomic_fetch_add(&source.rejected, 1u, __ATOMIC_RELAXED);
}

/* The terminal cause and producer lock share a word. Once a terminal cause is
 * visible, no new producer can acquire a slot, even across a callback race. */
static void latch_end(enum end_cause cause)
{
    unsigned current = __atomic_load_n(&source.producer_gate, __ATOMIC_ACQUIRE);
    while (!(current >> 1)) {
        if (__atomic_compare_exchange_n(&source.producer_gate, &current,
                                        current | ((unsigned)cause << 1), 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return;
    }
}

static void offer_event(enum secondary_event event, int session, uint64_t stamp,
                        const uint8_t *bytes, unsigned size)
{
    if (source.closing)
        return;
    if (event == SECONDARY_BEGIN && source.active) {
        if (session != source.session)
            latch_end(END_SESSION);
        return;
    }
    if ((event == SECONDARY_FRAME || event == SECONDARY_STOP) &&
        (!source.active || session != source.session)) {
        reject_event();
        return;
    }
    if (event == SECONDARY_CONFIG || event == SECONDARY_FRAME) {
        if (!bytes || !size || size > (event == SECONDARY_CONFIG ? CONFIG_LIMIT : PAYLOAD_LIMIT)) {
            reject_event();
            latch_end(END_PAYLOAD);
            return;
        }
    } else {
        size = 0;
    }

    unsigned head = __atomic_load_n(&source.head, __ATOMIC_RELAXED);
    unsigned tail = __atomic_load_n(&source.tail, __ATOMIC_ACQUIRE);
    if (head - tail >= QUEUE_DEPTH) {
        reject_event();
        latch_end(END_QUEUE_FULL);
        return;
    }

    struct queued_event *slot = &source.queue[head % QUEUE_DEPTH];
    slot->type = event;
    slot->size = size;
    slot->stamp = 0;
    slot->mono = 0;
    if (event == SECONDARY_FRAME) {
        int *error = __get_errno_ptr();
        int saved_error = *error;
        slot->mono = monotonic_ns();
        *error = saved_error;
        slot->stamp = stamp;
        if (!slot->mono) {
            reject_event();
            latch_end(END_CLOCK);
            return;
        }
    }
    if (__atomic_load_n(&source.producer_gate, __ATOMIC_ACQUIRE) >> 1) {
        reject_event();
        return;
    }
    if (size)
        copy_bytes(slot->wire + HEADER_SIZE, bytes, size);
    if (event == SECONDARY_BEGIN) {
        source.active = 1;
        source.session = session;
    } else if (event == SECONDARY_STOP || event == SECONDARY_VIDEO_DESTROY) {
        source.closing = 1;
    }
    __atomic_store_n(&source.head, head + 1, __ATOMIC_RELEASE);
}

static void cancel_owner(unsigned owner)
{
    unsigned previous = __atomic_load_n(&source.cancelled, __ATOMIC_RELAXED);
    while (previous < owner &&
           !__atomic_compare_exchange_n(&source.cancelled, &previous, owner, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        ;
    struct aa_ring *ring = __atomic_load_n(&source.permanent_ring, __ATOMIC_ACQUIRE);
    if (ring)
        (void)aa_ring_revoke_async(ring, owner);
}

static void notify_worker(void)
{
    /* Keep one notification for any number of committed callback changes. */
    if (!__atomic_exchange_n(&source.wake_pending, 1u, __ATOMIC_ACQ_REL) &&
        aa_live_wake_post())
        __atomic_store_n(&source.wake_pending, 0u, __ATOMIC_RELEASE);
}

static void overload_owner(unsigned owner, enum callback_fault reason, enum secondary_event event,
                           int session, unsigned size, unsigned depth)
{
    struct callback_diagnostics *diag = &source.diag;
    __atomic_fetch_add(&diag->count[reason], 1u, __ATOMIC_RELAXED);
    unsigned unclaimed = 0;
    if (__atomic_compare_exchange_n(&diag->first_mark, &unclaimed, 1u, 0,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        diag->first_work = read_worker_checkpoint();
        uint64_t now = reason == CB_CLOCK ? 0 : diagnostic_now();
        diag->first_reason = reason;
        diag->first_owner = owner;
        diag->first_session = (unsigned)session;
        diag->first_event = (unsigned)event;
        diag->first_bytes = size;
        diag->first_depth = depth;
        diag->first_ms = millis(now);
        diag->first_clock = !!now;
        __atomic_store_n(&diag->first_mark, 2u, __ATOMIC_RELEASE);
    }
    unsigned previous = __atomic_load_n(&source.overloaded, __ATOMIC_RELAXED);
    while (previous < owner &&
           !__atomic_compare_exchange_n(&source.overloaded, &previous, owner, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
        ;
    reject_event();
    cancel_owner(owner);
    notify_worker();
}

static void permanent_notify(unsigned owner, enum secondary_event event, int session,
                             uint64_t stamp, const uint8_t *bytes, unsigned size)
{
    if (!owner)
        return;
    unsigned active = __atomic_load_n(&source.permanent_owner, __ATOMIC_ACQUIRE);
    int terminal = event == SECONDARY_STOP || event == SECONDARY_VIDEO_DESTROY;
    if (terminal && owner == active &&
        (event == SECONDARY_VIDEO_DESTROY ||
         session == __atomic_load_n(&source.session, __ATOMIC_RELAXED))) {
        cancel_owner(owner);
        notify_worker();
        return;
    }
    if (terminal)
        return;

    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&source.producer_gate, &expected, PRODUCER_BUSY, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        if (owner == active && event != SECONDARY_BEGIN &&
            (event != SECONDARY_FRAME || session == __atomic_load_n(&source.session, __ATOMIC_RELAXED))) {
            observe_callback_size(event, size);
            overload_owner(owner, CB_BUSY, event, session, size, callback_depth());
        }
        return;
    }
    active = __atomic_load_n(&source.permanent_owner, __ATOMIC_ACQUIRE);
    unsigned cancelled = __atomic_load_n(&source.cancelled, __ATOMIC_ACQUIRE);
    int committed = 0;
    if (owner < active || owner <= cancelled)
        goto release;
    if (event == SECONDARY_BEGIN) {
        if (owner == active || active > cancelled)
            goto release;
        size = 0;
        __atomic_store_n(&source.session, session, __ATOMIC_RELAXED);
        __atomic_store_n(&source.permanent_owner, owner, __ATOMIC_RELEASE);
    } else if (event == SECONDARY_FRAME &&
               (owner != active || session != __atomic_load_n(&source.session, __ATOMIC_RELAXED))) {
        goto release;
    } else if (event == SECONDARY_CONFIG && owner != active && active > cancelled) {
        goto release;
    } else if (!bytes || !size || size > (event == SECONDARY_CONFIG ? CONFIG_LIMIT : PAYLOAD_LIMIT)) {
        observe_callback_size(event, size);
        overload_owner(owner, CB_PAYLOAD, event, session, size, callback_depth());
        goto release;
    }

    observe_callback_size(event, size);
    unsigned head = __atomic_load_n(&source.head, __ATOMIC_RELAXED);
    unsigned tail = __atomic_load_n(&source.tail, __ATOMIC_ACQUIRE);
    unsigned depth = head - tail;
    if (depth >= QUEUE_DEPTH) {
        overload_owner(owner, CB_FULL, event, session, size, depth);
        goto release;
    }
    struct queued_event *slot = &source.queue[head % QUEUE_DEPTH];
    slot->type = event;
    slot->owner = owner;
    slot->size = size;
    slot->stamp = 0;
    slot->mono = 0;
    if (event == SECONDARY_FRAME) {
        int *error = __get_errno_ptr();
        int saved = *error;
        slot->mono = monotonic_ns();
        *error = saved;
        if (!slot->mono) {
            overload_owner(owner, CB_CLOCK, event, session, size, depth);
            goto release;
        }
        slot->stamp = stamp;
    }
    if (size)
        copy_bytes(slot->wire + HEADER_SIZE, bytes, size);
    store_max(&source.diag.peak, depth + 1u);
    __atomic_store_n(&source.head, head + 1, __ATOMIC_RELEASE);
    committed = 1;
release:
    __atomic_store_n(&source.producer_gate, 0u, __ATOMIC_RELEASE);
    if (committed)
        notify_worker();
}

void aa_live_notify(void *owner, enum secondary_event event, int session, uint64_t source_stamp,
                    const uint8_t *bytes, unsigned size)
{
    if (event != SECONDARY_BEGIN && event != SECONDARY_CONFIG && event != SECONDARY_FRAME &&
        event != SECONDARY_STOP && event != SECONDARY_VIDEO_DESTROY)
        return;
    if (!__atomic_load_n(&source.accepting, __ATOMIC_ACQUIRE))
        return;
    if (source.permanent) {
        permanent_notify((unsigned)(uintptr_t)owner, event, session, source_stamp, bytes, size);
        return;
    }

    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&source.producer_gate, &expected, PRODUCER_BUSY, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        if (expected == PRODUCER_BUSY) {
            reject_event();
            latch_end(END_CONCURRENT);
        }
        return;
    }
    offer_event(event, session, source_stamp, bytes, size);
    __atomic_fetch_and(&source.producer_gate, ~PRODUCER_BUSY, __ATOMIC_RELEASE);
}

static void put32(uint8_t *dst, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) {
        dst[i] = (uint8_t)value;
        value >>= 8;
    }
}

static void put64(uint8_t *dst, uint64_t value)
{
    put32(dst, (uint32_t)value);
    put32(dst + 4, (uint32_t)(value >> 32));
}

static unsigned write_prefix(int fd, const void *data, unsigned size, int *error)
{
    const uint8_t *bytes = data;
    unsigned done = 0;
    while (done < size) {
        long result = write(fd, bytes + done, size - done);
        if (result > 0) {
            done += (unsigned)result;
        } else {
            *error = result < 0 ? errno_value() : 0;
            if (result >= 0 || *error != QNX_EINTR)
                return done;
        }
    }
    *error = 0;
    return done;
}

static int emit(struct output *out, uint8_t *wire, enum record_type type, unsigned value,
                unsigned size, uint64_t stamp, uint64_t mono)
{
    unsigned length = HEADER_SIZE + size;
    if (!out->ring && out->bytes + length + (type == WIRE_STOP ? 0u : HEADER_SIZE) > FILE_LIMIT) {
        out->cause = END_SPACE_LIMIT;
        return 0;
    }
    wire[0] = 'A'; wire[1] = 'A'; wire[2] = 'S'; wire[3] = '2';
    put32(wire + 4, out->boot);
    put32(wire + 8, out->generation);
    put32(wire + 12, type);
    put32(wire + 16, value);
    put32(wire + 20, size);
    put64(wire + 24, stamp);
    put64(wire + 32, mono);
    if (out->ring) {
        unsigned kind = type != WIRE_STOP ? AA_RING_DATA :
                        (out->cause == END_STOP ? AA_RING_STOP : AA_RING_ERROR);
        worker_checkpoint(out, WORK_PUBLISH);
        int rc = aa_ring_publish(out->ring, kind, out->generation, wire, length);
        worker_checkpoint(out, WORK_LOOP);
        if (rc != AA_RING_OK) {
            if (type != WIRE_STOP) {
                ++out->publish_failures;
                out->publish_rc = (unsigned)rc;
                out->cause = rc == AA_RING_FULL ? END_QUEUE_FULL :
                             rc == AA_RING_STALE ? END_STOP : END_WRITE;
            }
            return 0;
        }
    } else {
        unsigned done = write_prefix(out->input, wire, length, &out->error);
        if (done != length) {
            out->partial = done;
            out->cause = done ? END_WRITE_PARTIAL : END_WRITE;
            return 0;
        }
    }
    out->bytes += length;
    ++out->records;
    if (type == WIRE_DATA) {
        if (mono)
            ++out->frames;
        else
            ++out->config_records;
    }
    return 1;
}

static char *append_text(char *dst, const char *text)
{
    while (*text)
        *dst++ = *text++;
    return dst;
}

static char *append_number(char *dst, uint32_t value)
{
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (count)
        *dst++ = digits[--count];
    return dst;
}

static char *append_wide_number(char *dst, uint64_t value)
{
    char digits[20];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (count)
        *dst++ = digits[--count];
    return dst;
}

static char *status_field(char *dst, const char *name, unsigned value)
{
    return append_number(append_text(dst, name), value);
}

static const char *cause_name(enum end_cause cause)
{
    static const char *const names[] = {
        "none", "stop", "destroy", "queue_full", "concurrent", "payload",
        "session_change", "config_limit", "clock", "input_open", "spawn",
        "space_limit", "time_limit", "write", "write_partial", "env_limit", "disabled", "codec_exit"
    };
    return names[cause];
}

static unsigned control_duration(unsigned startup, const unsigned *observed)
{
    unsigned steady = __atomic_load_n(observed, __ATOMIC_RELAXED);
    return steady > startup ? steady : startup;
}

#define DIAGNOSTIC_FIELDS(F) \
    F("cb_full", __atomic_load_n(&diag->count[CB_FULL], __ATOMIC_RELAXED)) \
    F("cb_busy", __atomic_load_n(&diag->count[CB_BUSY], __ATOMIC_RELAXED)) \
    F("cb_payload", __atomic_load_n(&diag->count[CB_PAYLOAD], __ATOMIC_RELAXED)) \
    F("cb_clock", __atomic_load_n(&diag->count[CB_CLOCK], __ATOMIC_RELAXED)) \
    F("cb_bytes", __atomic_load_n(&diag->bytes, __ATOMIC_RELAXED)) \
    F("cb_max_bytes", __atomic_load_n(&diag->max_bytes, __ATOMIC_RELAXED)) \
    F("cb_depth", callback_depth()) \
    F("cb_peak", __atomic_load_n(&diag->peak, __ATOMIC_RELAXED)) \
    F("first_reason", first ? diag->first_reason : 0u) \
    F("first_owner", first ? diag->first_owner : 0u) \
    F("first_session", first ? diag->first_session : 0u) \
    F("first_event", first ? diag->first_event : 0u) \
    F("first_bytes", first ? diag->first_bytes : 0u) \
    F("first_depth", first ? diag->first_depth : 0u) \
    F("first_ms", first ? diag->first_ms : 0u) \
    F("first_clock", first ? diag->first_clock : 0u) \
    F("first_work", first ? diag->first_work.phase : 0u) \
    F("first_work_ms", first ? diag->first_work.ms : 0u) \
    F("first_work_clock", first ? diag->first_work.clock : 0u) \
    F("work_phase", out->work.phase) \
    F("work_ms", out->work.ms) \
    F("work_gap_ms", out->work_gap_ms) \
    F("waitpid_ms", control_duration(out->work_max[WORK_WAITPID], &source.control.wait_ms)) \
    F("disable_ms", control_duration(out->work_max[WORK_DISABLE], &source.control.disable_ms)) \
    F("publish_ms", out->work_max[WORK_PUBLISH]) \
    F("status_ms", out->work_max[WORK_STATUS]) \
    F("poll_ms", out->work_max[WORK_POLL]) \
    F("spawn_ms", out->work_max[WORK_SPAWN]) \
    F("pub_fail", out->publish_failures) \
    F("pub_rc", out->publish_rc)

#define FIELD_BUDGET(name, value) + sizeof(" " name "=") - 1u + 10u
enum {
    STATUS_BASE_MAX =
        sizeof("aa_live_source state=" " cause=" " errno=" " sync_errno=" " codec_pid="
               " codec_reaped=" " codec_wait_status=" " boot=" " generation=" " records="
               " configs=" " frames=" " bytes=" " partial=" " rejected=" " abandoned="
               " complete=1\n") - 1u +
        8u /* longest state */ + 14u /* longest cause */ + 13u * 10u + 20u,
    STATUS_DIAGNOSTIC_MAX = STATUS_BASE_MAX DIAGNOSTIC_FIELDS(FIELD_BUDGET)
};
#undef FIELD_BUDGET
_Static_assert(STATUS_DIAGNOSTIC_MAX <= STATUS_BYTES, "source status must fit collector cap");

static unsigned format_status(const struct output *out, const char *state, char *line, int first)
{
    char *end = append_text(line, "aa_live_source state=");
    end = append_text(end, state);
    end = append_text(append_text(end, " cause="), cause_name(out->cause));
    end = status_field(end, " errno=", (unsigned)out->error);
    end = status_field(end, " sync_errno=", out->sync_error);
    end = status_field(end, " codec_pid=", out->child > 0 ? (unsigned)out->child : 0);
    if (source.permanent) {
        end = status_field(end, " codec_reaped=", (unsigned)out->child_reaped);
        end = status_field(end, " codec_wait_status=", (unsigned)out->child_status);
    }
    end = status_field(end, " boot=", out->boot);
    end = status_field(end, " generation=", out->generation);
    end = status_field(end, " records=", out->records);
    end = status_field(end, " configs=", out->config_records);
    end = status_field(end, " frames=", out->frames);
    end = append_wide_number(append_text(end, " bytes="), out->bytes);
    end = status_field(end, " partial=", out->partial);
    end = status_field(end, " rejected=", __atomic_load_n(&source.rejected, __ATOMIC_RELAXED));
    end = status_field(end, " abandoned=", out->abandoned);
    if (source.permanent) {
        const struct callback_diagnostics *diag = &source.diag;
#define ADD_FIELD(name, value) end = status_field(end, " " name "=", value);
        DIAGNOSTIC_FIELDS(ADD_FIELD)
#undef ADD_FIELD
        end = append_text(end, " complete=1");
    }
    *end++ = '\n';
    return (unsigned)(end - line);
}
#undef DIAGNOSTIC_FIELDS

static void write_status(struct output *out, const char *state)
{
    if (out->status < 0)
        return;
    if (source.permanent)
        worker_checkpoint(out, WORK_STATUS);
    char line[STATUS_BYTES];
    int first = __atomic_load_n(&source.diag.first_mark, __ATOMIC_ACQUIRE) == 2u;
    unsigned length = format_status(out, state, line, first);
    int written = 0;
    if (!source.permanent || lseek(out->status, 0, 0) >= 0) {
        int error;
        written = write_prefix(out->status, line, length, &error) == length;
        if (source.permanent && ftruncate(out->status, (long)length) < 0)
            written = 0;
    }
    if (source.permanent) {
        worker_checkpoint(out, WORK_LOOP);
        if (first) {
            out->first_reported |= (unsigned)written;
            out->first_attempt_clock = out->work.clock || out->loop_clock;
            out->first_attempt_ms = out->work.clock ? out->work.ms : out->loop_ms;
        }
    }
}

static const struct live_timespec poll_delay = {0, 5000000};

static void run_stream(struct output *out)
{
    uint8_t pending[HEADER_SIZE + PRE_CONFIG_LIMIT];
    uint8_t control[HEADER_SIZE];
    unsigned pending_size = 0;
    unsigned tail = 0;
    while (!out->cause) {
        out->cause = (enum end_cause)(__atomic_load_n(&source.producer_gate, __ATOMIC_ACQUIRE) >> 1);
        if (out->cause)
            break;
        if (out->start_ns) {
            uint64_t now = monotonic_ns();
            if (now < out->start_ns) {
                out->cause = END_CLOCK;
                break;
            }
            if (now - out->start_ns >= CAPTURE_LIMIT) {
                out->cause = END_TIME_LIMIT;
                break;
            }
        }
        if (tail == __atomic_load_n(&source.head, __ATOMIC_ACQUIRE)) {
            nanosleep(&poll_delay, 0);
            continue;
        }

        struct queued_event *slot = &source.queue[tail % QUEUE_DEPTH];
        switch (slot->type) {
        case SECONDARY_BEGIN:
            out->start_ns = monotonic_ns();
            if (!out->start_ns) {
                out->cause = END_CLOCK;
                break;
            }
            if (emit(out, control, WIRE_START, 0, 0, 0, 0) &&
                emit(out, control, WIRE_RUN, 1, 0, 0, 0) && pending_size)
                (void)emit(out, pending, WIRE_DATA, 0, pending_size, 0, 0);
            break;
        case SECONDARY_CONFIG:
            if (out->start_ns) {
                (void)emit(out, slot->wire, WIRE_DATA, 0, slot->size, 0, 0);
            } else if (slot->size <= PRE_CONFIG_LIMIT - pending_size) {
                copy_bytes(pending + HEADER_SIZE + pending_size, slot->wire + HEADER_SIZE, slot->size);
                pending_size += slot->size;
            } else {
                out->cause = END_CONFIG_LIMIT;
            }
            break;
        case SECONDARY_FRAME:
            (void)emit(out, slot->wire, WIRE_DATA, 0, slot->size, slot->stamp, slot->mono);
            break;
        case SECONDARY_STOP:
            out->cause = END_STOP;
            break;
        case SECONDARY_VIDEO_DESTROY:
            out->cause = END_DESTROY;
            break;
        default:
            out->cause = END_PAYLOAD;
            break;
        }
        if (out->cause != END_STOP && out->cause != END_DESTROY && out->cause != END_NONE)
            reject_event();
        __atomic_store_n(&source.tail, ++tail, __ATOMIC_RELEASE);
    }

    if (!out->partial) {
        enum end_cause previous_cause = out->cause;
        int previous_error = out->error;
        if (emit(out, control, WIRE_STOP, 0, 0, 0, 0)) {
            out->cause = previous_cause;
            out->error = previous_error;
        }
    }
}

static int starts_with(const char *value, const char *prefix)
{
    while (*prefix && *value == *prefix) {
        ++value;
        ++prefix;
    }
    return !*prefix;
}

static const char *environment_value(const char *key)
{
    for (unsigned i = 0; environ && i < ENV_CAPACITY && environ[i]; ++i) {
        if (starts_with(environ[i], key)) {
            const char *value = environ[i];
            while (*key++)
                ++value;
            return value;
        }
    }
    return 0;
}

int aa_live_permanent_enabled(void)
{
    const char *value = environment_value("AA_PERMANENT=");
    return value && value[0] == '1' && !value[1];
}

int aa_live_accepting(void)
{
    return __atomic_load_n(&source.accepting, __ATOMIC_ACQUIRE) != 0;
}

static int spawn_codec(struct output *out)
{
    /* The Android Auto launcher preloads a C++ observer into its own process.
     * A codec child must start with its ordinary runtime and library path. */
    char *env[ENV_CAPACITY + 1];
    unsigned kept = 0;
    if (environ) {
        for (unsigned i = 0; environ[i]; ++i) {
            if (i == ENV_CAPACITY) {
                out->cause = END_ENV_LIMIT;
                return 0;
            }
            char *entry = environ[i];
            if (!starts_with(entry, "LD_PRELOAD=") &&
                !starts_with(entry, "AA0879_NATIVE_") &&
                !starts_with(entry, "AA0879_SERVICE_BRIDGE="))
                env[kept++] = entry;
        }
    }
    env[kept] = 0;
    char mode_legacy[] = "--spool", mode_permanent[] = "--permanent";
    char input_legacy[] = INPUT_PATH, input_permanent[] = AA_LIVE_RING_PATH;
    char boot_arg[17];
    if (out->ring) {
        static const char hexdigits[] = "0123456789abcdef";
        for (unsigned i = 0; i < 16; ++i)
            boot_arg[i] = hexdigits[(source.boot >> ((15u - i) * 4)) & 15u];
        boot_arg[16] = 0;
    } else {
        *append_number(boot_arg, out->boot) = 0;
    }
    char *const args[] = {source.codec, out->ring ? mode_permanent : mode_legacy,
                          out->ring ? input_permanent : input_legacy, source.tables, boot_arg, 0};
    out->child = spawnve(QNX_NOWAIT, source.codec, args, env);
    if (out->child > 0)
        return 1;
    out->error = errno_value();
    out->cause = END_SPAWN;
    return 0;
}

static void end_generation(struct output *out, enum end_cause cause, uint32_t now)
{
    if (!out->start_ns)
        return;
    uint8_t wire[HEADER_SIZE];
    out->cause = cause;
    cancel_owner(out->generation);
    (void)emit(out, wire, WIRE_STOP, 0, 0, 0, 0);
    (void)aa_ring_revoke(out->ring, out->generation,
        cause == END_STOP ? AA_RING_REASON_STOP :
        cause == END_QUEUE_FULL ? AA_RING_REASON_OVERLOAD :
        cause == END_DISABLED ? AA_RING_REASON_SHUTDOWN :
        cause == END_CHILD ? AA_RING_REASON_WRITER_LOST : AA_RING_REASON_CORRUPT, now);
    out->start_ns = 0;
    write_status(out, "waiting");
}

static int disable_requested(void)
{
    return !access(source.disable_path, 0) || errno_value() != QNX_ENOENT;
}

static int startup_disabled(struct output *out)
{
    worker_checkpoint(out, WORK_DISABLE);
    int result = disable_requested();
    worker_checkpoint(out, WORK_LOOP);
    return result;
}

static void observe_duration(unsigned *maximum, uint64_t start)
{
    uint64_t finish = monotonic_ns();
    if (start && finish >= start)
        store_max(maximum, elapsed_ms(millis(start), millis(finish)));
}

static int observe_disable(struct control_state *control)
{
    uint64_t start = monotonic_ns();
    int disabled = disable_requested();
    observe_duration(&control->disable_ms, start);
    return disabled;
}

static void publish_control(struct control_state *control, unsigned flags)
{
    __atomic_store_n(&control->flags, flags, __ATOMIC_RELEASE);
    notify_worker();
}

static void *control_observer(void *unused)
{
    (void)unused;
    struct control_state *control = &source.control;
    const struct live_timespec delay = {0, CONTROL_INTERVAL_MS * 1000000u};
    unsigned flags = 0;
    for (;;) {
        int status = 0;
        uint64_t start = monotonic_ns();
        int child = waitpid(control->child, &status, QNX_WNOHANG);
        int error = child < 0 ? errno_value() : 0;
        observe_duration(&control->wait_ms, start);
        if (child == control->child || (child < 0 && error != QNX_EINTR)) {
            control->reaped = child == control->child;
            control->status = status;
            control->error = error;
            if (control->reaped && !status && !(flags & CONTROL_DISABLED) && observe_disable(control))
                flags |= CONTROL_DISABLED;
            publish_control(control, flags | CONTROL_TERMINAL);
            return 0;
        }
        if (!(flags & CONTROL_DISABLED) && observe_disable(control)) {
            flags |= CONTROL_DISABLED;
            publish_control(control, flags);
        }
        nanosleep(&delay, 0);
    }
}

static void permanent_wait(struct output *out, uint64_t deadline_ns)
{
    worker_checkpoint(out, WORK_POLL);
    int result = deadline_ns ? aa_live_wake_wait(deadline_ns) : -1;
    if (result > 0) {
        /* Acquire coalesced producer updates and then resample head and cancel
         * in the next loop. A later producer leaves its own notification. */
        (void)__atomic_exchange_n(&source.wake_pending, 0u, __ATOMIC_ACQ_REL);
    } else if (result < 0) {
        nanosleep(&poll_delay, 0);
    }
    worker_checkpoint(out, WORK_LOOP);
}

static int begin_generation(struct output *out, unsigned owner, uint64_t now, uint32_t ms)
{
    if (aa_ring_begin(out->ring, owner, ms) != AA_RING_OK)
        return 0;
    out->generation = owner;
    out->start_ns = now;
    out->cause = END_NONE;
    out->records = out->config_records = out->frames = out->bytes = 0;
    return 1;
}

static enum end_cause cancellation_cause(unsigned owner)
{
    return owner == __atomic_load_n(&source.overloaded, __ATOMIC_RELAXED) ?
           END_QUEUE_FULL : END_STOP;
}

static void retire_unstarted(struct output *out, unsigned owner, uint64_t now, uint32_t ms,
                             enum end_cause cause)
{
    /* Mark the reserved generation in the ring first so begin cannot expose
     * it as running, even if cancellation predated the mapping. */
    cancel_owner(owner);
    if (begin_generation(out, owner, now, ms))
        end_generation(out, cause, ms);
}

static enum end_cause reconnect_timeout_cause(unsigned owner)
{
    /* A callback that has already cancelled this owner owns the cause. */
    unsigned cancelled = __atomic_load_n(&source.cancelled, __ATOMIC_ACQUIRE);
    while (cancelled < owner) {
        if (__atomic_compare_exchange_n(&source.cancelled, &cancelled, owner, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            return END_QUEUE_FULL;
    }
    return cancellation_cause(owner);
}

static int input_ring_has_room(const struct aa_ring *ring, unsigned needed)
{
    struct aa_ring_snapshot snapshot;
    return aa_ring_snapshot(ring, &snapshot) == AA_RING_OK &&
           snapshot.state != AA_RING_ACTIVE &&
           snapshot.available <= AA_RING_INPUT_SLOTS - needed;
}

static void run_permanent(struct output *out)
{
    uint8_t pending[HEADER_SIZE + PRE_CONFIG_LIMIT], control[HEADER_SIZE];
    unsigned pending_size = 0, pending_owner = 0, tail = 0, shutdown = 0;
    uint64_t next_sample = 0;
    uint64_t reconnect_deadline = 0;
    for (;;) {
        uint64_t now = monotonic_ns();
        uint32_t ms = millis(now);
        unsigned gap = now && out->loop_clock ? elapsed_ms(out->loop_ms, ms) : 0u;
        if (gap > out->work_gap_ms)
            out->work_gap_ms = gap;
        out->loop_ms = ms;
        out->loop_clock = !!now;
        unsigned flags = __atomic_load_n(&source.control.flags, __ATOMIC_ACQUIRE);
        if (flags & CONTROL_TERMINAL) {
            out->child_reaped = source.control.reaped;
            out->child_status = source.control.status;
            out->error = source.control.error;
            out->cause = out->child_reaped && !out->child_status && (shutdown || (flags & CONTROL_DISABLED)) ?
                         END_DISABLED : END_CHILD;
            break;
        }
        if (!shutdown && (!now || (flags & CONTROL_DISABLED))) {
            shutdown = 1;
            __atomic_store_n(&source.accepting, 0u, __ATOMIC_RELEASE);
            end_generation(out, END_DISABLED, ms);
            out->cause = END_DISABLED;
            write_status(out, "disabled");
        }
        if (!now || now >= next_sample) {
            next_sample = now ? now + CONTROL_INTERVAL_MS * (NS_PER_SECOND / 1000u) : 0;
            (void)aa_ring_heartbeat(out->ring, ms);
        }
        /* A later owner's published slot follows cancellation of the
         * predecessor. Acquire the committed queue before sampling cancellation
         * so the corresponding START/CONFIG cannot be dropped against it. */
        unsigned head = __atomic_load_n(&source.head, __ATOMIC_ACQUIRE);
        unsigned cancelled = __atomic_load_n(&source.cancelled, __ATOMIC_ACQUIRE);
        if (out->start_ns && out->generation <= cancelled)
            end_generation(out, cancellation_cause(out->generation), ms);
        if (pending_owner && pending_owner <= cancelled)
            pending_owner = pending_size = 0;
        /* The first callback may commit after a new owner is already active. */
        if (now && out->generation && !out->first_reported && out->status >= 0 &&
            __atomic_load_n(&source.diag.first_mark, __ATOMIC_ACQUIRE) == 2u &&
            (!out->first_attempt_clock || elapsed_ms(out->first_attempt_ms, ms) >= 100u))
            write_status(out, shutdown ? "disabled" : out->start_ns ? "running" : "waiting");
        if (shutdown || tail == head) {
            unsigned owner = __atomic_load_n(&source.permanent_owner, __ATOMIC_ACQUIRE);
            /* A full callback queue can prevent even the START record from
             * being enqueued. Expose that revocation after processing the queue. */
            if (!shutdown && !out->start_ns && owner > out->generation && owner <= cancelled)
                retire_unstarted(out, owner, now, ms, cancellation_cause(owner));
            permanent_wait(out, next_sample);
            continue;
        }
        struct queued_event *slot = &source.queue[tail % QUEUE_DEPTH];
        if (slot->type == SECONDARY_BEGIN && slot->owner > out->generation) {
            if (out->start_ns) {
                /* Preserve the next START if the predecessor's cancellation
                 * is still crossing the callback/worker handoff. */
                permanent_wait(out, next_sample);
                continue;
            }
            const int have_pending_config = pending_owner == slot->owner && pending_size;
            if (slot->owner <= cancelled) {
                retire_unstarted(out, slot->owner, now, ms, cancellation_cause(slot->owner));
            } else if (!input_ring_has_room(out->ring, 2u + have_pending_config + QUEUE_DEPTH)) {
                /* Reserve START, RUN, optional CONFIG and the entire callback
                 * backlog. Retired records can remain in the remaining slots. */
                if (!reconnect_deadline)
                    reconnect_deadline = now + RECONNECT_TIMEOUT_MS * (NS_PER_SECOND / 1000u);
                if (now < reconnect_deadline) {
                    uint64_t wake = now + RECONNECT_POLL_MS * (NS_PER_SECOND / 1000u);
                    if (wake > next_sample)
                        wake = next_sample;
                    if (wake > reconnect_deadline)
                        wake = reconnect_deadline;
                    permanent_wait(out, wake);
                    continue;
                }
                retire_unstarted(out, slot->owner, now, ms, reconnect_timeout_cause(slot->owner));
            } else if (begin_generation(out, slot->owner, now, ms)) {
                if (emit(out, control, WIRE_START, 0, 0, 0, 0) &&
                    emit(out, control, WIRE_RUN, 1, 0, 0, 0) &&
                    (!have_pending_config || emit(out, pending, WIRE_DATA, 0, pending_size, 0, 0)))
                    write_status(out, "running");
                pending_owner = pending_size = 0;
            } else {
                cancel_owner(slot->owner);
            }
            reconnect_deadline = 0;
        } else if (slot->type != SECONDARY_BEGIN && slot->owner > cancelled) {
            if (out->start_ns && slot->owner == out->generation) {
                (void)emit(out, slot->wire, WIRE_DATA, 0, slot->size, slot->stamp, slot->mono);
            } else if (!out->start_ns && slot->type == SECONDARY_CONFIG) {
                if (pending_owner != slot->owner)
                    pending_size = 0;
                pending_owner = slot->owner;
                if (slot->size <= PRE_CONFIG_LIMIT - pending_size) {
                    copy_bytes(pending + HEADER_SIZE + pending_size,
                               slot->wire + HEADER_SIZE, slot->size);
                    pending_size += slot->size;
                } else {
                    cancel_owner(slot->owner);
                }
            }
        }
        if (out->start_ns && out->cause)
            end_generation(out, out->cause, ms);
        __atomic_store_n(&source.tail, ++tail, __ATOMIC_RELEASE);
    }
    end_generation(out, out->cause, millis(monotonic_ns()));
}

static void permanent_worker(struct output *out)
{
    struct aa_ring_mapping mapping = AA_RING_MAPPING_INIT;
    if (startup_disabled(out)) {
        out->cause = END_DISABLED;
        return;
    }
    worker_checkpoint(out, WORK_MAP);
    int mapped = aa_ring_create(&mapping, AA_LIVE_RING_PATH, source.boot,
                                AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD);
    worker_checkpoint(out, WORK_LOOP);
    if (mapped) {
        out->error = errno_value();
        out->cause = END_INPUT_OPEN;
        return;
    }
    out->ring = mapping.ring;
    out->boot = aa_ring_boot_tag(source.boot);
    /* Lifetime mapping: callbacks can asynchronously publish a revoke bit.
     * Keep the same mapping until the owning AndroidAuto process exits. */
    __atomic_store_n(&source.permanent_ring, out->ring, __ATOMIC_RELEASE);
    worker_checkpoint(out, WORK_SPAWN);
    int spawned = spawn_codec(out);
    worker_checkpoint(out, WORK_LOOP);
    if (!spawned)
        return;
    source.control.child = out->child;
    unsigned observer;
    int error = pthread_create(&observer, 0, control_observer, 0);
    if (error) {
        /* The observer never started, so this thread still owns the child. */
        __atomic_store_n(&source.accepting, 0u, __ATOMIC_RELEASE);
        (void)kill(out->child, QNX_SIGKILL);
        int child;
        do {
            child = waitpid(out->child, &out->child_status, 0);
        } while (child < 0 && errno_value() == QNX_EINTR);
        out->child_reaped = child == out->child;
        out->error = error;
        out->cause = END_SPAWN;
        return;
    }
    (void)pthread_detach(observer);
    write_status(out, "waiting");
    run_permanent(out);
}

static void *source_worker(void *unused)
{
    (void)unused;
    struct output out = {0};
    out.input = -1;
    if (source.permanent)
        worker_checkpoint(&out, WORK_STATUS);
    out.status = open(source.status, QNX_WRONLY | QNX_CREAT | QNX_EXCL | QNX_CLOEXEC, 0600);
    if (source.permanent) {
        worker_checkpoint(&out, WORK_LOOP);
        permanent_worker(&out);
        __atomic_store_n(&source.accepting, 0u, __ATOMIC_RELEASE);
        write_status(&out, "finished");
        if (out.status >= 0)
            close(out.status);
        return 0;
    }
    int pid = getpid();
    out.generation = pid > 0 ? (uint32_t)pid : 1;
    uint64_t now = monotonic_ns();
    if (!now) {
        out.cause = END_CLOCK;
        goto finish;
    }
    out.boot = (uint32_t)now ^ (uint32_t)(now >> 32) ^ out.generation;
    if (!out.boot)
        out.boot = 1;
    out.input = open(INPUT_PATH, QNX_WRONLY | QNX_CREAT | QNX_EXCL | QNX_APPEND | QNX_CLOEXEC, 0600);
    if (out.input < 0) {
        out.error = errno_value();
        out.cause = END_INPUT_OPEN;
        goto finish;
    }

    if (!spawn_codec(&out))
        goto finish;
    write_status(&out, "spawned");
    run_stream(&out);

finish:
    latch_end(out.cause);
    while (__atomic_load_n(&source.producer_gate, __ATOMIC_ACQUIRE) & PRODUCER_BUSY)
        nanosleep(&poll_delay, 0);
    out.abandoned = __atomic_load_n(&source.head, __ATOMIC_ACQUIRE) -
                    __atomic_load_n(&source.tail, __ATOMIC_RELAXED);
    if (out.input >= 0) {
        if (fsync(out.input) < 0)
            out.sync_error = (unsigned)errno_value();
        close(out.input);
    }
    write_status(&out, "finished");
    if (out.status >= 0) {
        (void)fsync(out.status);
        close(out.status);
    }
    return 0;
}

static int valid_path(const char *path)
{
    if (!path || !*path)
        return 0;
    for (unsigned i = 0; i < PATH_CAPACITY; ++i)
        if (!path[i])
            return 1;
    return 0;
}

int aa_live_init(const char *codec_path, const char *tables_path, const char *status_path)
{
    if (!valid_path(codec_path) || !valid_path(tables_path) || !valid_path(status_path))
        return -1;
    unsigned expected = 0;
    if (!__atomic_compare_exchange_n(&source.initialized, &expected, 1u, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        return -1;
    (void)append_text(source.codec, codec_path);
    (void)append_text(source.tables, tables_path);
    (void)append_text(source.status, status_path);

    source.permanent = aa_live_permanent_enabled();
    if (source.permanent) {
        const char *boot_hex = environment_value(AA_RING_BOOT_ENV "=");
        if (boot_hex ? aa_ring_parse_boot_hex(boot_hex, &source.boot) != AA_RING_OK :
                       aa_ring_read_boot(AA_RING_BOOT_PATH, &source.boot) != 0)
            return -1;
        source.disable_path = environment_value("AA_PERMANENT_DISABLE=");
        if (!valid_path(source.disable_path) || aa_live_wake_init())
            return -1;
        __atomic_store_n(&source.accepting, 1u, __ATOMIC_RELEASE);
    }
    unsigned worker;
    if (pthread_create(&worker, 0, source_worker, 0)) {
        __atomic_store_n(&source.accepting, 0u, __ATOMIC_RELEASE);
        return -1;
    }
    (void)pthread_detach(worker);
    if (!source.permanent)
        __atomic_store_n(&source.accepting, 1u, __ATOMIC_RELEASE);
    return 0;
}
