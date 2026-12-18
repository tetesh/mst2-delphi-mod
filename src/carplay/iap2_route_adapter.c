/* Delphi iAP2 route metadata. Identification and dispatch bindings target
 * the verified driver image. The extension leaves executable driver text
 * unchanged and publishes bounded session-scoped records. */
#define _QNX_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "iap2_route_wire.h"
#include "route_component.h"
#include "route_registration.h"
#include "../common/carplay_route_wire.h"
#include "../most/common/process_identity.h"
#include "sha256.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __QNXNTO__
/* QNX 6 limits.h supplies this value; GCC's freestanding limits wrapper can
 * mask it when the SDK headers are used without the SDK compiler driver. */
#ifndef __NGROUPS_MAX
#define __NGROUPS_MAX 8
#endif
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#endif
#ifndef CP_ROUTE_DRIVER
#define CP_ROUTE_DRIVER "/extbin/apps/lib/ipod-drvr-iap2.so"
#endif
#define DRIVER_SHA "2cc1439bd71d3a394291915a8c324d87ce34e985b9be69237ed6905e64394425"
/* A route burst can prefetch every advertised maneuver before the worker
 * wakes. Keep room for the 32 steps plus status and lifecycle events. */
enum { SLOTS = 40, BUILD = 1, AUTH, START, DATA, CLOSE, START_BEGIN, START_END, START_REPLY };
struct msg_group { const char *name; struct cp_route_message_descriptor *info; unsigned count; };
struct event {
    unsigned kind, generation, flags, pid, scoid, size, peer_serial, auth_serial, witness;
    unsigned char intent[CP_ROUTE_INTENT_SIZE];
    uint64_t at, peer_start, auth_at, begin;
    int rc, error, info_error;
    uintptr_t context;
};
struct slot { struct event event; unsigned char bytes[CP_ROUTE_MAX_PACKET]; };
static struct slot queue[SLOTS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned head, queued;
struct control { struct event build, auth, start, terminal; unsigned closed, peer_serial, auth_serial; };
static struct control anchor;
static volatile unsigned generation, disabled = 1, gap, drops, stale, malformed, installed;
static unsigned full_drops, lock_drops;
static volatile unsigned observed_flags = UINT32_MAX;
static volatile uintptr_t device;
static uintptr_t base;
static void *(*stock_copy)(void *, const void *, size_t);
static void (*stock_free)(void *);
static int (*stock_reply)(int, int, const void *, size_t);
static int (*stock_error)(int, int);
static int *(*stock_errno_ptr)(void);
static int (*stock_location)(void *, void *);
static int (*add_blob)(void *, void *, unsigned, const void *, unsigned);
static const char *phase = "initial";

static uint64_t milliseconds(void)
{
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) ? 0 :
        (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static uint16_t be16(const unsigned char *p) { return (uint16_t)p[0] << 8 | p[1]; }
static uint32_t flags_at(const void *p)
{
    uint32_t v; memcpy(&v, (const unsigned char *)p + 0x5c, 4); return v;
}
static void lost(void) { __sync_fetch_and_add(&drops, 1); __sync_lock_test_and_set(&gap, 1); }
static void lost_queue(unsigned *reason)
{
    __atomic_fetch_add(reason, 1, __ATOMIC_RELAXED);
    lost();
}
static int push_locked(const struct event *e, const void *bytes)
{
    if (e->generation != anchor.build.generation ||
        (e->kind != CLOSE && e->context != device)) {
        __sync_fetch_and_add(&stale, 1);
        return 0;
    }
    struct event value = *e;
    if (e->kind == AUTH) {
        if (e->flags != 3 || anchor.auth.flags != 3) {
            memset(&anchor.start, 0, sizeof anchor.start);
            if (anchor.auth_serial != UINT32_MAX) ++anchor.auth_serial;
            value.auth_serial = anchor.auth_serial;
            anchor.auth = value;
        }
        value.at = anchor.auth.at;
        value.auth_serial = anchor.auth.auth_serial;
    } else if (e->kind == START) {
        anchor.start = value;
    } else if (e->kind == CLOSE) {
        anchor.closed = 1;
        memset(&anchor.start, 0, sizeof anchor.start);
    }
    if (queued == SLOTS) { lost_queue(&full_drops); return 0; }
    struct slot *s = &queue[(head + queued) % SLOTS];
    s->event = value;
    if (e->size) memcpy(s->bytes, bytes, e->size);
    ++queued;
    return 1;
}
static int push(const struct event *e, const void *bytes)
{
    if (e->size > CP_ROUTE_MAX_PACKET) { lost(); return 0; }
    if (pthread_mutex_trylock(&lock)) { lost_queue(&lock_drops); return 0; }
    int added = push_locked(e, bytes);
    pthread_mutex_unlock(&lock);
    return added;
}
static int write_ram(const char *path, const void *bytes, size_t size)
{
    int fd = open(path, O_WRONLY | O_NONBLOCK | O_CREAT, 0600);
    if (fd < 0) return 0;
    struct stat s;
    int ok = !fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_uid == geteuid() &&
        (s.st_mode & 0777) == 0600 && s.st_size <= (off_t)size;
    size_t at = 0;
    while (ok && at < size) {
        ssize_t n = write(fd, (const unsigned char *)bytes + at, size - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = 0; break; }
        at += (size_t)n;
    }
    if (close(fd)) ok = 0;
    return ok && at == size;
}
static uint64_t boot_token(void)
{
    unsigned char b[18]; uint64_t v = 0;
    int fd = open("/dev/shmem/aa-permanent-boot.identity", O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    ssize_t n = read(fd, b, sizeof b); close(fd);
    if (n != 17 || b[16] != '\n') return 0;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned d = b[i] >= '0' && b[i] <= '9' ? (unsigned)(b[i] - '0') :
            b[i] >= 'a' && b[i] <= 'f' ? (unsigned)(b[i] - 'a') + 10u : 16u;
        if (d > 15) return 0;
        v = v << 4 | d;
    }
    return v;
}

/* One transaction after the original builders. The two stock message lists
 * remain byte-exact unless group30 and BOTH ID extensions fit. No strings in
 * the stock configuration are changed or consumed by our extension. */
static int append_identification(void *dev, void *packet, const unsigned char *blob, unsigned blob_size)
{
    struct insertion { unsigned start, size, extra; uint16_t ids[2]; } insert[2] = {{0}};
    unsigned char *control; uint16_t used; uint32_t capacity, total;
    memcpy(&control, (unsigned char *)packet + 0x2c, sizeof control);
    memcpy(&used, (unsigned char *)packet + 0x30, 2);
    memcpy(&capacity, (unsigned char *)packet + 0x28, 4);
    memcpy(&total, (unsigned char *)packet + 0x24, 4);
    if (!control || used > CP_ROUTE_MAX_PACKET || capacity < used + 20u) return -1;
    unsigned found = 0;
    for (unsigned at = 0; at < used;) {
        if (used - at < 4u) return -1;
        unsigned char *p = control + 6u + at;
        unsigned size = be16(p), id = be16(p + 2);
        if (size < 4u || size > used - at || id == 30) return -1;
        if (id == 6 || id == 7) {
            unsigned index = id - 6, bit = 1u << index;
            if ((found & bit) || (size & 1u) || size > 132) return -1;
            found |= bit;
            struct insertion *v = &insert[index]; v->start = at; v->size = size;
            uint16_t first = id == 6 ? 0x5200 : 0x5201, second = id == 6 ? 0x5203 : 0x5202;
            unsigned seen = 0;
            for (unsigned n = 4; n < size; n += 2) {
                unsigned value = be16(p + n);
                if (value == first) seen |= 1;
                if (value == second) seen |= 2;
            }
            /* extra counts bytes; each absent ID is two bytes. */
            v->extra = (!(seen & 1u) + !(seen & 2u)) * 2u;
            unsigned k = 0;
            if (!(seen & 1u)) v->ids[k++] = first;
            if (!(seen & 2u)) v->ids[k] = second;
            if (size - 4u + v->extra > 128u) return -1;
        }
        at += size;
    }
    uint32_t features; memcpy(&features, (unsigned char *)dev + 0xac, 4);
    unsigned reserve = (features & 0x8000u) ? 268u : 0u;
    unsigned extra = insert[0].extra + insert[1].extra;
    if (found != 3 || capacity < 20u + used + blob_size + extra + reserve ||
        total > UINT32_MAX - blob_size - 4u - extra) return -1;
    if (add_blob(dev, packet, 30, blob, blob_size)) return -1;
    /* No fallible operation follows the first mutation. */
    used = (uint16_t)(used + blob_size + 4u); total += blob_size + 4u;
    if (insert[0].start < insert[1].start) {
        struct insertion swap = insert[0]; insert[0] = insert[1]; insert[1] = swap;
    }
    for (unsigned i = 0; i < 2; ++i) {
        struct insertion *v = &insert[i];
        unsigned at = 6u + v->start + v->size;
        memmove(control + at + v->extra, control + at, 6u + used - at);
        for (unsigned k = 0; k < v->extra / 2u; ++k) {
            control[at + 2*k] = v->ids[k] >> 8; control[at + 2*k + 1] = v->ids[k];
        }
        unsigned size = v->size + v->extra;
        control[6u + v->start] = size >> 8; control[7u + v->start] = size;
        used = (uint16_t)(used + v->extra); total += v->extra;
    }
    memcpy((unsigned char *)packet + 0x30, &used, 2);
    memcpy((unsigned char *)packet + 0x24, &total, 4);
    return 0;
}

static int build_location(void *dev, void *packet)
{
    int saved = errno;
    disabled = 1;
    errno = saved;
    int result = stock_location(dev, packet); saved = errno;
    uint32_t rejected; memcpy(&rejected, (unsigned char *)dev + 0xb0, 4);
    if (result < 0 || rejected) { lost(); errno = saved; return result; }
    if (pthread_mutex_trylock(&lock)) { lost_queue(&lock_drops); errno = saved; return result; }
    if (generation == UINT32_MAX || queued == SLOTS) {
        if (queued == SLOTS) lost_queue(&full_drops);
        else lost();
        pthread_mutex_unlock(&lock); errno = saved; return result;
    }
    unsigned char b[128];
    size_t n = cp_route_component30_payload(b, sizeof b);
    if (!n) {
        lost();
        pthread_mutex_unlock(&lock);
        errno = saved;
        return result;
    }
    /* The original helper checks capacity before adding this one TLV. */
    if (!append_identification(dev, packet, b, n)) {
        struct event *e = &queue[(head + queued) % SLOTS].event;
        memset(e, 0, sizeof *e); e->kind = BUILD;
        e->generation = ++generation; e->at = milliseconds();
        anchor.build = *e; anchor.closed = 0;
        memset(&anchor.auth, 0, sizeof anchor.auth); memset(&anchor.start, 0, sizeof anchor.start);
        device = (uintptr_t)dev; observed_flags = UINT32_MAX; ++queued;
        __sync_synchronize(); disabled = 0;
    } else lost();
    pthread_mutex_unlock(&lock); errno = saved; return result;
}

/* No callback retains packet or device pointers. The original owner performs
 * its one receive-pool push and its original temporary-buffer free. */
__attribute__((used, noinline)) static uintptr_t copy_frame(uintptr_t *f)
{
    int saved = errno; unsigned captured = generation;
    void *to = (void *)f[0]; const unsigned char *from = (const unsigned char *)f[1];
    size_t bytes = f[2];
    if (installed && f[13] == base + 0x166a4 && from && f[7] == device && !disabled) {
        const unsigned char *packet = (const unsigned char *)f[6], *control = from - 6;
        uint16_t actual; memcpy(&actual, packet + 0x30, 2);
        unsigned id = be16(control + 4);
        if (id == 0x5201 || id == 0x5202) {
            if (actual < 6 || bytes > CP_ROUTE_MAX_PACKET - 6 || bytes + 6 != actual ||
                be16(control) != 0x4040 || be16(control + 2) != actual) {
                __sync_fetch_and_add(&malformed, 1); lost();
                /* The stock unknown-0x52 fall-through never reads this copy.
                 * Preserve its allocation/free and packet return without an
                 * unsafe source read for a contradictory control length. */
                if (bytes <= CP_ROUTE_MAX_PACKET) memset(to, 0, bytes);
                errno = saved; return (uintptr_t)to;
            }
            if ((flags_at((void *)f[7]) & 0x13u) == 3u) {
                struct event e = {0}; e.kind = DATA; e.generation = captured; e.context = f[7];
                e.at = milliseconds(); e.size = actual; push(&e, control);
            }
        }
    }
    errno = saved; return (uintptr_t)stock_copy(to, from, bytes);
}

__attribute__((used, noinline)) static uintptr_t free_frame(uintptr_t *f)
{
    int saved = errno; unsigned captured = generation;
    if (installed && f[13] == base + 0x16bb0 && f[7] == device && !disabled) {
        unsigned state = flags_at((void *)f[7]) & 0x13u;
        if (state != observed_flags) {
            struct event e = {0}; e.kind = AUTH; e.generation = captured; e.context = f[7];
            e.flags = state; e.at = milliseconds();
            if (push(&e, NULL)) observed_flags = state;
        }
    }
    if (f[0] && f[0] == device) {
        pthread_mutex_lock(&lock);
        if (f[0] == device) {
            disabled = 1; device = 0; anchor.closed = 1;
            memset(&anchor.start, 0, sizeof anchor.start);
            lost();
        }
        pthread_mutex_unlock(&lock);
    }
    errno = saved; stock_free((void *)f[0]); return 0;
}

enum { START_TRACE_ROWS = 32 };
static struct event start_trace[START_TRACE_ROWS];
static unsigned start_trace_count;

#ifdef __QNXNTO__
/* The pinned handler has one active resource-manager request per thread.
 * Keep just the kernel receive identity plus local fences, no message bytes. */
enum { START_CONTEXTS = 8, RAW_IPC_TYPE = 0x3000, RAW_IPC_BYTES = 32 };
struct pending_start {
    struct event info;
    pthread_t thread;
    uintptr_t ctp;
    int rcvid;
};
static struct pending_start pending_start[START_CONTEXTS];
static unsigned char consumed_intent[CP_ROUTE_INTENT_SIZE];

static void trace_start_locked(const struct event *e)
{
    start_trace[start_trace_count++ % START_TRACE_ROWS] = *e;
}

static int is_start(const uintptr_t *f)
{
    if (!installed || !f[6] || !f[8] || f[5] != device || disabled) return 0;
    const resmgr_context_t *ctp = (const resmgr_context_t *)f[8];
    if (ctp->rcvid <= 0 || ctp->info.nd || ctp->info.srcmsglen != RAW_IPC_BYTES ||
        ctp->info.msglen < RAW_IPC_BYTES) return 0;
    const unsigned char *request = (const unsigned char *)f[6];
    uint16_t type; uint32_t size;
    memcpy(&type, request + 6, sizeof type);
    memcpy(&size, request + 12, sizeof size);
    const unsigned char *b = request + 20;
    return type == RAW_IPC_TYPE && size == 12 && be16(b) == 0x4040 && be16(b + 2) == 12 &&
        be16(b + 4) == 0x5200 && be16(b + 6) == 6 && be16(b + 8) == 0 &&
        be16(b + 10) == CP_IAP2_ROUTE_COMPONENT;
}

static int message_peer(const resmgr_context_t *ctp, struct _msg_info *info, int *conflict)
{
    *conflict = 0;
    if (MsgInfo(ctp->rcvid, info) != 0) return errno ? errno : EIO;
    *conflict = info->nd || info->pid <= 0 || info->pid != ctp->info.pid ||
        info->tid != ctp->info.tid || info->scoid != ctp->info.scoid ||
        info->coid != ctp->info.coid;
    return *conflict ? EPROTO : 0;
}

/* MsgInfo ESRCH says the reply handle vanished, not that the copied kernel
 * context is invalid. Accept that historical context only with our still-live
 * private connection and the same sealed, fresh pre-send intent at every edge. */
static int intent_peer(const resmgr_context_t *ctp, struct event *e, int first)
{
    unsigned char b[CP_ROUTE_INTENT_SIZE + 1];
    int fd = open(CP_ROUTE_INTENT_PATH, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    struct stat st;
    ssize_t n = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
        (st.st_mode & 0777) == 0600 && st.st_size == CP_ROUTE_INTENT_SIZE ?
        read(fd, b, sizeof b) : -1;
    close(fd);
    uint64_t now = milliseconds();
    const struct _msg_info *m = &ctp->info;
    if (n != CP_ROUTE_INTENT_SIZE || memcmp(b, "CPT1", 4) ||
        cpw32(b + 4) != CP_ROUTE_INTENT_SIZE || cpw32(b + 100) != cpw_crc(b, 100) ||
        !cpw_fresh(now, cpw64(b + 56), CP_ROUTE_START_WINDOW_MS) ||
        cpw64(b + 56) > e->begin || !cpw64(b + 40) || !cpw32(b + 88) || !cpw32(b + 92) ||
        cpw64(b + 8) != boot_token() || cpw64(b + 16) != process_identity_start(getpid()) ||
        cpw64(b + 24) != e->generation || cpw64(b + 32) != e->auth_at ||
        cpw32(b + 96) != e->auth_serial || !e->auth_serial || e->auth_serial > 0x0fffffffu ||
        cpw32(b + 64) != (unsigned)getpid() || m->nd || m->pid <= 0 ||
        cpw32(b + 68) != (unsigned)m->pid || cpw32(b + 72) != (unsigned)m->chid ||
        cpw32(b + 76) != (unsigned)m->coid || cpw32(b + 80) != (unsigned)m->scoid ||
        cpw32(b + 84) != (unsigned)m->tid || !cpw64(b + 48) ||
        cpw64(b + 48) != process_identity_start((unsigned)m->pid) ||
        (!first && memcmp(b, e->intent, CP_ROUTE_INTENT_SIZE))) return 0;
    struct _client_info ci;
    struct _server_info si;
    if (ConnectClientInfo(m->scoid, &ci, 0) || ci.pid != m->pid || ci.nd ||
        ci.cred.euid != geteuid() ||
        ConnectServerInfo(m->pid, m->coid, &si) != m->coid || si.nd ||
        si.pid != getpid() || si.chid != m->chid || si.scoid != m->scoid ||
        (si.flags & _NTO_COF_DEAD)) return 0;
    if (first) {
        memcpy(e->intent, b, CP_ROUTE_INTENT_SIZE);
        e->pid = (unsigned)m->pid; e->scoid = (unsigned)m->scoid;
        e->peer_start = cpw64(b + 48); e->witness = 2;
    }
    return 1;
}
static void begin_start(const uintptr_t *f)
{
    const resmgr_context_t *ctp = (const resmgr_context_t *)f[8];
    struct event e = {.kind = START_BEGIN, .generation = generation, .context = f[5],
        .at = milliseconds()};
    e.begin = e.at;
    pthread_mutex_lock(&lock);
    e.auth_at = anchor.auth.at; e.auth_serial = anchor.auth.auth_serial;
    pthread_mutex_unlock(&lock);
    struct _msg_info info;
    int conflict;
    e.info_error = message_peer(ctp, &info, &conflict);
    if (!e.info_error) {
        e.pid = (unsigned)info.pid;
        e.scoid = (unsigned)info.scoid;
        e.peer_start = process_identity_start(e.pid);
        e.witness = 1;
    } else if (e.info_error == ESRCH && !conflict) {
        (void)intent_peer(ctp, &e, 1);
    }
    pthread_t thread = pthread_self();
    pthread_mutex_lock(&lock);
    if (!disabled && !anchor.closed && e.generation == anchor.build.generation &&
        e.context == device && anchor.auth.flags == 3 && anchor.auth.at &&
        e.auth_at == anchor.auth.at && e.auth_serial == anchor.auth.auth_serial) {
        e.auth_at = anchor.auth.at;
        e.auth_serial = anchor.auth.auth_serial;
        unsigned slot = START_CONTEXTS;
        for (unsigned i = 0; i < START_CONTEXTS; ++i) {
            if (pending_start[i].rcvid &&
                (pending_start[i].info.generation != e.generation ||
                 pending_start[i].info.auth_serial != e.auth_serial))
                pending_start[i].rcvid = 0;
            if (pending_start[i].rcvid && pthread_equal(pending_start[i].thread, thread)) {
                slot = i;
                break;
            }
            if (!pending_start[i].rcvid && slot == START_CONTEXTS) slot = i;
        }
        if (slot < START_CONTEXTS)
            pending_start[slot] = (struct pending_start){e, thread, f[8], ctp->rcvid};
    }
    trace_start_locked(&e);
    pthread_mutex_unlock(&lock);
}

static struct event end_start(const uintptr_t *f, int result, unsigned outcome)
{
    const resmgr_context_t *ctp = (const resmgr_context_t *)f[8];
    struct event e = {.generation = generation, .context = f[5]};
    pthread_t thread = pthread_self();
    pthread_mutex_lock(&lock);
    for (unsigned i = 0; i < START_CONTEXTS; ++i) {
        struct pending_start *p = &pending_start[i];
        if (p->rcvid == (int)f[0] && p->ctp == f[8] && pthread_equal(p->thread, thread)) {
            e = p->info;
            p->rcvid = 0;
            break;
        }
    }
    pthread_mutex_unlock(&lock);

    /* A lost sender can make MsgInfo fail even while the handler still owns
     * the copied context. Only an identity witnessed at entry can survive it. */
    struct _msg_info info;
    int conflict;
    int info_error = message_peer(ctp, &info, &conflict);
    if (!info_error && (e.pid != (unsigned)info.pid || e.scoid != (unsigned)info.scoid ||
        process_identity_start(e.pid) != e.peer_start)) e.peer_start = 0;
    if (conflict || (e.witness == 2 && ((info_error && info_error != ESRCH) ||
        !intent_peer(ctp, &e, 0)))) e.peer_start = 0;
    e.kind = START_END;
    e.at = milliseconds();
    e.flags = outcome;
    e.rc = result;
    e.info_error = info_error;
    return e;
}

static void commit_start(struct event *e, int still_authorized, const resmgr_context_t *ctp)
{
    if (e->witness == 2 && !intent_peer(ctp, e, 0)) e->peer_start = 0;
    pthread_mutex_lock(&lock);
    if (e->witness == 2 && (!cpw_fresh(milliseconds(), cpw64(e->intent + 56),
        CP_ROUTE_START_WINDOW_MS) || !memcmp(e->intent, consumed_intent, sizeof consumed_intent)))
        e->peer_start = 0;
    if (e->begin && e->peer_start && !disabled && !anchor.closed &&
        e->generation == anchor.build.generation && e->context == device &&
        e->auth_at && e->auth_at == anchor.auth.at && anchor.auth.flags == 3 &&
        e->auth_serial == anchor.auth.auth_serial && e->auth_serial != UINT32_MAX &&
        anchor.peer_serial != UINT32_MAX) {
        if (e->witness == 2) memcpy(consumed_intent, e->intent, sizeof consumed_intent);
        e->peer_serial = ++anchor.peer_serial;
        anchor.terminal = *e;
        if (e->flags == CP_ROUTE_START_EXECUTED && still_authorized) {
            struct event start = *e;
            start.kind = START;
            push_locked(&start, NULL);
        }
    }
    trace_start_locked(e);
    pthread_mutex_unlock(&lock);
}

static void trace_reply(struct event e, int rc, int error)
{
    e.kind = START_REPLY;
    e.at = milliseconds();
    e.rc = rc;
    e.error = error;
    pthread_mutex_lock(&lock);
    trace_start_locked(&e);
    pthread_mutex_unlock(&lock);
}
#endif

__attribute__((used, noinline)) static uintptr_t errno_frame(uintptr_t *f)
{
#ifdef __QNXNTO__
    /* Exact entry into iap2_msg, before dispatch and the original raw send. */
    if (f[13] == base + 0x12680 && is_start(f)) {
        int saved = errno;
        begin_start(f);
        errno = saved;
    }
#endif
    return (uintptr_t)stock_errno_ptr();
}

__attribute__((used, noinline)) static uintptr_t reply_frame(uintptr_t *f)
{
#ifdef __QNXNTO__
    /* The only successful reply after the original raw send returned zero. */
    if (f[13] == base + 0x13d3c && f[1] == 0 && is_start(f) &&
        ((const resmgr_context_t *)f[8])->rcvid == (int)f[0]) {
        int saved = errno;
        struct event e = end_start(f, 0, CP_ROUTE_START_EXECUTED);
        commit_start(&e, (flags_at((const void *)f[5]) & 0x13u) == 3u, (const resmgr_context_t *)f[8]);
        errno = saved;
        int rc = stock_reply((int)f[0], (int)f[1], (const void *)f[2], f[3]);
        saved = errno;
        trace_reply(e, rc, rc ? saved : 0);
        errno = saved;
        return (uintptr_t)rc;
    }
#endif
    return (uintptr_t)stock_reply((int)f[0], (int)f[1], (const void *)f[2], f[3]);
}

__attribute__((used, noinline)) static uintptr_t error_frame(uintptr_t *f)
{
#ifdef __QNXNTO__
    if ((f[13] == base + 0x126ec || f[13] == base + 0x13d64) && is_start(f) &&
        ((const resmgr_context_t *)f[8])->rcvid == (int)f[0]) {
        int saved = errno;
        /* 126e8 is the exact pre-dispatch guard. The later MsgError may
         * report a transport error after data has already left the driver. */
        struct event e = end_start(f, (int)f[1],
            f[13] == base + 0x126ec ? CP_ROUTE_START_REJECTED : CP_ROUTE_START_UNKNOWN);
        errno = saved;
        int rc = stock_error((int)f[0], (int)f[1]);
        saved = errno;
        commit_start(&e, 0, (const resmgr_context_t *)f[8]);
        trace_reply(e, rc, rc ? saved : 0);
        errno = saved;
        return (uintptr_t)rc;
    }
#endif
    return (uintptr_t)stock_error((int)f[0], (int)f[1]);
}

#if defined(__arm__)
#define REGISTER_SHIM(name, target) \
__attribute__((naked, used)) static void name(void) { \
    __asm__ volatile("push {r0-r12,lr}\n\tmov r0,sp\n\tbl " #target \
                     "\n\tstr r0,[sp]\n\tpop {r0-r12,lr}\n\tbx lr\n"); \
}
REGISTER_SHIM(copy_shim, copy_frame)
REGISTER_SHIM(free_shim, free_frame)
REGISTER_SHIM(reply_shim, reply_frame)
REGISTER_SHIM(error_shim, error_frame)
REGISTER_SHIM(errno_shim, errno_frame)
#endif

enum { ROUTE_TRACE_ROWS = 48, ROUTE_DROP = 8, ROUTE_PUBLISH, ROUTE_EXPIRE };
enum { ROUTE_TRACE_CANDIDATES = 2, ROUTE_TRACE_CHOSEN = 1, ROUTE_TRACE_CACHED = 2 };
struct route_trace_candidate {
    int index, type, angle;
    unsigned fields, flags;
};
struct route_trace_row {
    struct cp_route_observation observed;
    uint64_t at, gen, before, after;
    unsigned kind;
    int rc, errno_offer, errno_start, errno_snapshot;
    int selected_type, selected_angle, selected_meters, turn_text_bytes;
    enum cp_route_text_source turn_text_source;
    int destination_meters, remaining_seconds;
    unsigned candidate_count;
    struct route_trace_candidate candidates[ROUTE_TRACE_CANDIDATES];
};
struct consumer {
    struct cp_route_guidance route;
    struct cp_iap2_route_identity identity;
    unsigned flags, peer_pid, peer_scoid, peer_serial, packets, accepted, write_failures, rx_seen;
    unsigned ignored, old, invalid, before_start, auth_serial, raw_states[8];
    uint64_t peer_start, last_write, last_trace;
    int active, offer_error, snapshot_error, start_error;
    struct route_trace_row rows[ROUTE_TRACE_ROWS], last_data[2];
    uint64_t row_count, published_row_count;
    unsigned published_start_count, published_peer_serial, published_flags;
};

static void trace_candidates(const struct cp_route_guidance *route, struct route_trace_row *row)
{
    for (unsigned i = 0; i < route->index_count && i < ROUTE_TRACE_CANDIDATES; ++i) {
        int index = route->indexes[i];
        struct route_trace_candidate *candidate = &row->candidates[row->candidate_count++];
        *candidate = (struct route_trace_candidate){.index = index, .type = -1, .angle = 1000,
            .flags = index == route->index ? ROUTE_TRACE_CHOSEN : 0u};
        for (unsigned j = 0; j < route->cache_used; ++j) {
            const struct cp_route_step *step = &route->steps[j];
            if (step->index != index) continue;
            candidate->type = step->type;
            candidate->angle = step->angle;
            candidate->fields = step->addressed_fields;
            candidate->flags |= ROUTE_TRACE_CACHED;
            break;
        }
    }
}

static void trace_route(struct consumer *c, struct route_trace_row row)
{
    struct cp_route_snapshot shown;
    cp_route_get(&c->route, row.at, &shown);
    row.selected_type = shown.maneuver_type;
    row.selected_angle = shown.angle;
    row.selected_meters = shown.meters;
    row.turn_text_source = shown.turn_text_source;
    row.turn_text_bytes = 0;
    while ((unsigned)row.turn_text_bytes < sizeof shown.turn_text &&
           shown.turn_text[row.turn_text_bytes]) ++row.turn_text_bytes;
    row.destination_meters = shown.destination_meters;
    row.remaining_seconds = shown.remaining_seconds;
    if (row.kind == DATA && (row.observed.kind == 0x5201 || row.observed.kind == 0x5202)) {
        struct route_trace_row *prev = &c->last_data[row.observed.kind - 0x5201];
        if (prev->kind && prev->gen == row.gen && prev->before == row.before &&
            prev->after == row.after && prev->rc == row.rc &&
            !memcmp(&prev->observed, &row.observed, sizeof row.observed) &&
            prev->selected_type == row.selected_type && prev->selected_angle == row.selected_angle &&
            prev->selected_meters == row.selected_meters && prev->turn_text_bytes == row.turn_text_bytes &&
            prev->turn_text_source == row.turn_text_source &&
            prev->destination_meters == row.destination_meters && prev->remaining_seconds == row.remaining_seconds &&
            prev->candidate_count == row.candidate_count &&
            !memcmp(prev->candidates, row.candidates, sizeof row.candidates))
            return;
        *prev = row;
    }
    c->rows[c->row_count++ % ROUTE_TRACE_ROWS] = row;
}

static struct cp_route_observation route_observation(void)
{
    return (struct cp_route_observation){.component = -1, .raw_state = -1,
        .raw_index = -1, .index = -1, .raw_type = -1, .raw_angle = 1000,
        .raw_junction = -1, .raw_source_supports = -1, .evicted_index = -1};
}

static void consume(struct consumer *c, const struct event *e, const unsigned char *bytes)
{
    struct route_trace_row row = {.at = e->at, .gen = e->generation,
        .before = c->route.route_epoch, .kind = e->kind, .observed = route_observation()};
    if (e->kind == DATA) {
        enum cp_route_result rc;
        if (e->generation == c->route.generation && (!c->identity.started || (c->flags & 6u) != 6u)) {
            /* Sole-worker diagnostic scratch. Refresh every time and keep it
             * off the 64 KiB stack alongside the live route and packet. */
            static struct cp_route_guidance scratch;
            scratch = c->route;
            cp_route_feed_observed(&scratch, e->generation, e->at, bytes, e->size, &row.observed);
            row.observed.note = CP_ROUTE_NOTE_BEFORE_START;
            row.observed.clear = 0;
            row.observed.index = c->route.index;
            row.observed.state = c->route.state;
            row.observed.meters = row.observed.step = 0;
            ++c->before_start;
            rc = CP_ROUTE_IGNORED;
        } else {
            ++c->packets;
            rc = cp_route_feed_observed(&c->route, e->generation, e->at, bytes, e->size, &row.observed);
        }
        if (row.observed.kind == 0x5201) {
            unsigned state = (unsigned)row.observed.raw_state;
            ++c->raw_states[state < 7 ? state : 7];
        }
        row.rc = rc;
        if (rc == CP_ROUTE_ACCEPTED) {
            ++c->accepted;
            if (row.observed.kind == 0x5201) c->rx_seen = 1;
            trace_candidates(&c->route, &row);
        } else if (rc == CP_ROUTE_INVALID) {
            ++c->invalid; c->rx_seen = 0;
            if (cp_route_gap(&c->route, c->route.generation, e->at)) {
                row.observed.clear |= CP_ROUTE_CLEAR_INVALID;
                row.observed.index = c->route.index;
                row.observed.state = c->route.state;
                row.observed.meters = row.observed.step = 0;
            }
        } else if (rc == CP_ROUTE_OLD) ++c->old;
        else ++c->ignored;
    } else if (e->kind == BUILD && e->generation > c->route.generation) {
        if (!cp_route_open(&c->route, e->generation, CP_IAP2_ROUTE_COMPONENT, e->at)) return;
        row.observed.clear = CP_ROUTE_CLEAR_OPEN;
        c->rx_seen = 0; c->flags = CP_ROUTE_OFFERED; c->identity.started = 0;
        c->identity.authenticated_ms = 0; c->auth_serial = 0;
        c->peer_pid = 0; c->peer_start = 0; c->peer_scoid = 0;
    } else if (e->generation == c->route.generation && e->kind) {
        if (e->kind == AUTH) {
            row.observed.state = (int)e->flags;
            if (e->flags == 3 && (c->flags & CP_ROUTE_OFFERED)) {
                if (c->identity.authenticated_ms && c->auth_serial != e->auth_serial) {
                    c->flags = CP_ROUTE_OFFERED; c->identity.started = c->rx_seen = 0;
                    c->peer_pid = c->peer_scoid = 0; c->peer_start = 0;
                    if (cp_route_gap(&c->route, c->route.generation, e->at))
                        row.observed.clear = CP_ROUTE_CLEAR_AUTH;
                }
                c->flags |= CP_ROUTE_AUTHENTICATED;
                c->identity.authenticated_ms = e->at;
                c->auth_serial = e->auth_serial;
            } else {
                c->flags &= CP_ROUTE_OFFERED; c->identity.started = 0;
                c->identity.authenticated_ms = 0; c->peer_pid = 0; c->peer_scoid = 0; c->peer_start = 0;
                if (cp_route_gap(&c->route, c->route.generation, e->at))
                    row.observed.clear = CP_ROUTE_CLEAR_AUTH;
            }
        } else if (e->kind == START && (c->flags & 3u) == 3u &&
                   e->auth_at == c->identity.authenticated_ms && e->auth_serial == c->auth_serial) {
            if (e->peer_serial != c->peer_serial) {
                if (cp_route_gap(&c->route, c->route.generation, e->at))
                    row.observed.clear = CP_ROUTE_CLEAR_PEER;
                c->rx_seen = 0;
            }
            c->identity.started = 1; c->flags |= CP_ROUTE_START_SENT;
            c->peer_pid = e->pid; c->peer_start = e->peer_start;
            c->peer_scoid = e->scoid; c->peer_serial = e->peer_serial;
        } else if (e->kind == CLOSE) {
            if (cp_route_close(&c->route, c->route.generation))
                row.observed.clear = CP_ROUTE_CLEAR_CLOSE;
            c->flags = 0; c->identity.started = 0;
        } else return;
    } else return;
    row.after = c->route.route_epoch;
    trace_route(c, row);
}
static void recover_control(struct consumer *c, const struct control *a, uint64_t now)
{
    struct route_trace_row row = {.at = now, .gen = a->build.generation, .kind = ROUTE_DROP,
        .before = c->route.route_epoch, .observed = route_observation()};
    c->rx_seen = 0;
    if (a->build.generation > c->route.generation) {
        struct event build = a->build; build.at = now;
        consume(c, &build, NULL);
    } else if (cp_route_gap(&c->route, c->route.generation, now)) {
        row.observed.clear |= CP_ROUTE_CLEAR_GAP;
    }
    if (a->closed || disabled) {
        c->flags = 0; c->identity.started = 0;
        if (cp_route_close(&c->route, c->route.generation)) row.observed.clear |= CP_ROUTE_CLEAR_CLOSE;
    } else {
        consume(c, &a->auth, NULL);
        consume(c, &a->start, NULL);
    }
    row.after = c->route.route_epoch;
    row.rc = (int)drops;
    trace_route(c, row);
}

static int publish_start(const struct consumer *c, const struct event *e)
{
    /* A completed operation remains evidence after AUTH advances. CPO1 and
     * CPQ1 still describe only the current authenticated generation. */
    if (!e->peer_serial) return 0;
    unsigned char b[CP_ROUTE_START_RECORD_SIZE] = {0};
    memcpy(b, "CPR1", 4);
    cpp32(b + 4, sizeof b); cpp64(b + 8, c->identity.boot);
    cpp64(b + 16, c->identity.process_start_ns); cpp64(b + 24, e->generation);
    cpp64(b + 32, e->auth_at); cpp64(b + 40, e->begin);
    cpp64(b + 48, e->at); cpp64(b + 56, e->peer_start);
    cpp32(b + 64, c->identity.pid); cpp32(b + 68, e->pid); cpp32(b + 72, e->scoid);
    cpp32(b + 76, e->peer_serial); cpp32(b + 80, e->flags); cpp32(b + 84, (uint32_t)e->rc);
    cpp32(b + 88, (e->auth_serial <= 0x0fffffffu ? e->auth_serial << 4 : 0) | e->witness);
    cpp32(b + 92, cpw_crc(b, 92));
    return write_ram(CP_ROUTE_START_PATH, b, sizeof b) ? 0 : EIO;
}

static void publish_diagnostics(struct consumer *c, uint64_t now)
{
    if (now - c->last_trace < 250) return;
    struct event starts[START_TRACE_ROWS];
    pthread_mutex_lock(&lock);
    unsigned count = start_trace_count;
    if (count == c->published_start_count && c->row_count == c->published_row_count) {
        pthread_mutex_unlock(&lock);
        return;
    }
    memcpy(starts, start_trace, sizeof starts);
    pthread_mutex_unlock(&lock);
    static char text[49152];
    int n = snprintf(text, sizeof text,
        "CP_ROUTE_DRIVER_EVENTS_2 boot=%" PRIu64 " pid=%u start=%" PRIu64 "\n",
        c->identity.boot, c->identity.pid, c->identity.process_start_ns);
    if (n <= 0 || (size_t)n >= sizeof text) return;
    size_t size = (size_t)n;
    for (unsigned i = count > START_TRACE_ROWS ? count - START_TRACE_ROWS : 0; i < count; ++i) {
        const struct event *e = &starts[i % START_TRACE_ROWS];
        n = snprintf(text + size, sizeof text - size,
            "ipc %u %u %" PRIu64 " %u %" PRIu64 " %u %" PRIu64
            " %u %" PRIu64 " %u %u %u %d %d %d\n",
            i + 1, e->kind, e->at, e->generation, e->auth_at, e->pid, e->peer_start,
            e->scoid, e->begin, e->auth_serial, e->peer_serial, e->flags, e->rc, e->error, e->info_error);
        if (n <= 0 || (size_t)n >= sizeof text - size) return;
        size += (size_t)n;
    }
    for (uint64_t i = c->row_count > ROUTE_TRACE_ROWS ? c->row_count - ROUTE_TRACE_ROWS : 0;
         i < c->row_count; ++i) {
        const struct route_trace_row *row = &c->rows[i % ROUTE_TRACE_ROWS];
        const struct cp_route_observation *o = &row->observed;
        n = snprintf(text + size, sizeof text - size,
            "route %" PRIu64 " %u %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64
            " %d %u %u %u %u %u %u %u %u %d %d %d %d %d %d %d %d %d",
            i + 1, row->kind, row->at, row->gen, row->before, row->after, row->rc,
            o->kind, o->note, o->field, o->mask, o->unsupported_mask, o->clear,
            o->addressed, o->matches, o->component, o->raw_state, o->raw_index,
            o->state, o->index, o->meters, o->step, row->errno_snapshot, row->errno_offer);
        if (n <= 0 || (size_t)n >= sizeof text - size) return;
        size += (size_t)n;
        n = snprintf(text + size, sizeof text - size, " %d", row->errno_start);
        if (n <= 0 || (size_t)n >= sizeof text - size) return;
        size += (size_t)n;
        for (unsigned j = 0; j < CP_ROUTE_FIELD_COUNT; ++j) {
            n = snprintf(text + size, sizeof text - size, " %u", o->width[j]);
            if (n <= 0 || (size_t)n >= sizeof text - size) return;
            size += (size_t)n;
        }
        if (sizeof text - size <= 1) return;
        text[size++] = '\n';
        /* Version2 preserves the old route row and adds values needed to
         * distinguish cursor selection from a missing/evicted step. No text. */
        n = snprintf(text + size, sizeof text - size,
            "detail %" PRIu64 " %d %d %d %d %d %d %d %d %d %u",
            i + 1, row->selected_type, row->selected_angle, row->selected_meters,
            row->turn_text_source == CP_ROUTE_TEXT_AFTER_ROAD ? row->turn_text_bytes : 0,
            row->destination_meters, row->remaining_seconds,
            o->raw_type, o->raw_angle, o->evicted_index, (unsigned)o->index_count);
        if (n <= 0 || (size_t)n >= sizeof text - size) return;
        size += (size_t)n;
        for (unsigned j = 0; j < o->index_count && j < CP_ROUTE_INDEX_LIMIT; ++j) {
            n = snprintf(text + size, sizeof text - size, " %u", (unsigned)o->indexes[j]);
            if (n <= 0 || (size_t)n >= sizeof text - size) return;
            size += (size_t)n;
        }
        /* Optional suffix leaves the version 2 numeric prefix and cursor list intact. */
        if (o->kind == 0x5202 && o->raw_junction >= 0) {
            n = snprintf(text + size, sizeof text - size, " junction=%d", o->raw_junction);
            if (n <= 0 || (size_t)n >= sizeof text - size) return;
            size += (size_t)n;
        }
        if (o->kind == 0x5201 && o->raw_source_supports != -1) {
            n = snprintf(text + size, sizeof text - size, " source_supports=%d", o->raw_source_supports);
            if (n <= 0 || (size_t)n >= sizeof text - size) return;
            size += (size_t)n;
        }
        n = snprintf(text + size, sizeof text - size, " text_source=%u text_bytes=%d",
            (unsigned)row->turn_text_source, row->turn_text_bytes);
        if (n <= 0 || (size_t)n >= sizeof text - size) return;
        size += (size_t)n;
        /* Ordered cache entries after an accepted update. Fields is the
         * component-addressed mask. Flags: 1 = selected, 2 = cached. */
        for (unsigned j = 0; j < row->candidate_count; ++j) {
            const struct route_trace_candidate *candidate = &row->candidates[j];
            n = snprintf(text + size, sizeof text - size, " cursor%u=%d/%d/%d/%x/%u",
                j, candidate->index, candidate->type, candidate->angle,
                candidate->fields, candidate->flags);
            if (n <= 0 || (size_t)n >= sizeof text - size) return;
            size += (size_t)n;
        }
        if (sizeof text - size <= 1) return;
        text[size++] = '\n';
    }
    if (sizeof text - size <= 6) return;
    memcpy(text + size, "end=1\n", 6); size += 6;
    int fd = open(CP_ROUTE_DRIVER_EVENTS_PATH, O_WRONLY | O_NONBLOCK | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        int ok = write(fd, text, size) == (ssize_t)size;
        if (!close(fd) && ok) {
            c->published_start_count = count;
            c->published_row_count = c->row_count;
        }
    }
    c->last_trace = now;
}

static void publish(struct consumer *c, uint64_t now)
{
    if (!c->identity.boot) c->identity.boot = boot_token();
    if (!c->identity.process_start_ns) c->identity.process_start_ns = process_identity_start(c->identity.pid);
    if (!c->identity.boot || !c->identity.process_start_ns || !now ||
        c->identity.serial == UINT64_MAX) return;
    struct cp_route_snapshot snapshot; cp_route_get(&c->route, now, &snapshot);
    if (c->active && !snapshot.active && c->route.state &&
        now >= c->route.status_ms && now - c->route.status_ms >=
        (c->route.state == 2 ? CP_ROUTE_ARRIVAL_MS : CP_ROUTE_SILENCE_MS)) {
        struct route_trace_row row = {.at = now, .gen = c->route.generation, .kind = ROUTE_EXPIRE,
            .before = c->route.route_epoch, .after = c->route.route_epoch, .observed = route_observation()};
        row.observed.clear = CP_ROUTE_CLEAR_EXPIRED;
        row.observed.state = c->route.state;
        trace_route(c, row);
    }
    c->active = snapshot.active;
    c->identity.published_ms = now; ++c->identity.serial;
    unsigned char wire[CP_IAP2_ROUTE_SIZE]; cp_iap2_route_encode(wire, &c->identity, &snapshot);
    int snapshot_error = cp_iap2_route_write(CP_IAP2_ROUTE_PATH, wire);
    unsigned char offer[CP_ROUTE_OFFER_SIZE] = {0}; memcpy(offer, "CPO1", 4);
    cpp32(offer + 4, sizeof offer); cpp64(offer + 8, c->identity.boot);
    cpp64(offer + 16, c->identity.process_start_ns); cpp64(offer + 24, c->route.generation);
    cpp64(offer + 32, c->identity.authenticated_ms); cpp64(offer + 40, now);
    cpp32(offer + 48, c->identity.pid);
    unsigned auth_stamp = c->auth_serial <= 0x0fffffffu ? c->auth_serial << 4 : 0;
    cpp32(offer + 52, auth_stamp | c->flags | (c->rx_seen ? CP_ROUTE_RX_SEEN : 0));
    cpp32(offer + 56, c->peer_pid); cpp64(offer + 60, c->peer_start);
    cpp32(offer + 68, c->peer_serial); cpp32(offer + 72, c->peer_scoid);
    cpp32(offer + 76, cpw_crc(offer, 76));
    int offer_error = write_ram(CP_ROUTE_OFFER_PATH, offer, sizeof offer) ? 0 : EIO;
    pthread_mutex_lock(&lock);
    struct event terminal = anchor.terminal;
    pthread_mutex_unlock(&lock);
    int start_error = publish_start(c, &terminal);
    c->write_failures += !!snapshot_error + !!offer_error + !!start_error;
    if (snapshot_error != c->snapshot_error || offer_error != c->offer_error ||
        start_error != c->start_error || c->last_write == 0 ||
        c->peer_serial != c->published_peer_serial || c->flags != c->published_flags) {
        struct route_trace_row row = {.at = now, .gen = c->route.generation, .kind = ROUTE_PUBLISH,
            .before = c->route.route_epoch, .after = c->route.route_epoch, .rc = (int)c->peer_serial,
            .errno_snapshot = snapshot_error, .errno_offer = offer_error, .errno_start = start_error,
            .observed = route_observation()};
        row.observed.state = (int)c->flags;
        trace_route(c, row);
    }
    c->snapshot_error = snapshot_error; c->offer_error = offer_error; c->start_error = start_error;
    c->published_peer_serial = c->peer_serial; c->published_flags = c->flags;
    char text[768]; int n = snprintf(text, sizeof text,
        "CP_ROUTE_DRIVER_1\nphase=%s installed=%u pid=%u generation=%llu flags=%u "
        "peer_pid=%u peer_serial=%u packets=%u accepted=%u drops=%u malformed=%u "
        "write_failures=%u ignored=%u old=%u invalid=%u before_start=%u stale=%u "
        "raw_states=%u,%u,%u,%u,%u,%u,%u,%u queue_capacity=%u queue_full=%u queue_lock=%u end=1\n",
        phase, installed, c->identity.pid,
        (unsigned long long)c->route.generation, c->flags, c->peer_pid, c->peer_serial,
        c->packets, c->accepted, drops, malformed, c->write_failures, c->ignored, c->old,
        c->invalid, c->before_start, stale, c->raw_states[0], c->raw_states[1], c->raw_states[2],
        c->raw_states[3], c->raw_states[4], c->raw_states[5], c->raw_states[6], c->raw_states[7],
        (unsigned)SLOTS, __atomic_load_n(&full_drops, __ATOMIC_RELAXED),
        __atomic_load_n(&lock_drops, __ATOMIC_RELAXED));
    if (n > 0 && n < (int)sizeof text) {
        int fd = open("/dev/shmem/cp-route.driver.status", O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK, 0600);
        if (fd >= 0) { (void)write(fd, text, (size_t)n); close(fd); }
    }
    c->last_write = now;
}
static void *worker(void *unused)
{
    (void)unused;
    struct consumer c = {0}; c.identity.pid = (uint32_t)getpid(); cp_route_init(&c.route);
    for (;;) {
        struct slot next; memset(&next.event, 0, sizeof next.event);
        uint64_t now; int changed = 0;
        pthread_mutex_lock(&lock);
        if (__sync_lock_test_and_set(&gap, 0)) {
            /* Keep proven lifecycle controls, discard EVERY old queued payload.
             * New callback copies after this cut can form a fresh route again. */
            now = milliseconds();
            head = queued = 0; recover_control(&c, &anchor, now); changed = 1;
        } else if (queued) {
            next.event = queue[head].event;
            if (next.event.size) memcpy(next.bytes, queue[head].bytes, next.event.size);
            head = (head + 1) % SLOTS; --queued;
        }
        pthread_mutex_unlock(&lock);
        if (next.event.kind) { consume(&c, &next.event, next.bytes); changed = 1; }
        /* A callback may enqueue an event after the worker starts this turn.
         * Publication must not precede the event just consumed. */
        now = milliseconds();
        if (changed || !c.last_write || (now >= c.last_write && now - c.last_write >= 1000)) publish(&c, now);
        publish_diagnostics(&c, now);
        if (!next.event.kind) usleep(20000);
    }
    return NULL;
}

static int verified_file(const char *path)
{
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    Sha256 hash; sha256_init(&hash);
    unsigned char b[4096]; ssize_t n; unsigned total = 0;
    while ((n = read(fd, b, sizeof b)) > 0) {
        if ((unsigned)n > 1024u * 1024u - total) { close(fd); return 0; }
        total += (unsigned)n; sha256_update(&hash, b, (size_t)n);
    }
    int closed = close(fd); int ok = n == 0 && closed == 0; unsigned char digest[32]; char hex[65];
    sha256_final(&hash, digest);
    const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; ++i) { hex[2*i] = digits[digest[i] >> 4]; hex[2*i+1] = digits[digest[i] & 15]; }
    hex[64] = 0;
    return ok && !strcmp(hex, DRIVER_SHA);
}

static void setup_note(const char *reason)
{
    phase = reason;
    char text[256]; int n = snprintf(text, sizeof text,
        "CP_ROUTE_DRIVER_1\nphase=%s installed=%u end=1\n", reason, installed);
    int fd = open("/dev/shmem/cp-route.driver.status", O_WRONLY | O_NONBLOCK | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) { if (n > 0 && n < (int)sizeof text) (void)write(fd, text, (size_t)n); close(fd); }
}

#if !defined(CP_ROUTE_NO_AUTOSTART)
__attribute__((constructor))
#endif
static void initialize(void)
{
#if defined(__arm__)
    const char *enabled = getenv("CP_ROUTE_MM_IPOD");
    if (!enabled || strcmp(enabled, "1")) return;
    void *main_image = cp_route_host_image();
    if (!main_image) { setup_note("wrong-host-image"); return; }
    if (!verified_file(CP_ROUTE_DRIVER)) { setup_note("driver-pin-rejected"); return; }
    void *driver = dlopen(CP_ROUTE_DRIVER, RTLD_LAZY | RTLD_GLOBAL);
    void *module = driver ? dlsym(driver, "ipod_module") : NULL;
    if ((uintptr_t)module < 0x302c0) { setup_note("driver-load-failed"); return; }
    uintptr_t image = (uintptr_t)module - 0x302c0;
    uint32_t *location_slot = (uint32_t *)(image + 0xb27d0);
    struct msg_group *group = (struct msg_group *)(image + 0xb5ec0);
    if ((uintptr_t)dlsym(driver, "ident_info_funcs") != image + 0xb2720 ||
        (uintptr_t)dlsym(driver, "iap2_ctrl_msg_table") != image + 0xb5ae8 ||
        (uintptr_t)dlsym(driver, "packet_addparam_blob") != image + 0x226c4 ||
        location_slot[0] != 0x16 || location_slot[1] != image + 0xe1a0 ||
        group->name || group->info || group->count ||
        *(uint32_t *)(image + 0x1267c) != UINT32_C(0xebffccae) ||
        *(uint32_t *)(image + 0x126e8) != UINT32_C(0xebffcc8a) ||
        *(uint32_t *)(image + 0x13d60) != UINT32_C(0xebffc6ec) ||
        *(uint32_t *)(image + 0x166a0) != UINT32_C(0xebffbc51) ||
        *(uint32_t *)(image + 0x16bac) != UINT32_C(0xebffbc22) ||
        *(uint32_t *)(image + 0x13d38) != UINT32_C(0xebffc7aa)) { setup_note("driver-abi-rejected"); return; }
    /* Resolve through the existing host scope. Opening another libc path can
     * load a second heap; freeing an original driver allocation there is invalid. */
    stock_copy = dlsym(main_image, "memcpy"); stock_free = dlsym(main_image, "free");
    stock_reply = dlsym(main_image, "MsgReply");
    stock_error = dlsym(main_image, "MsgError");
    stock_errno_ptr = dlsym(main_image, "__get_errno_ptr");
    stock_location = (void *)(uintptr_t)location_slot[1]; add_blob = dlsym(driver, "packet_addparam_blob");
    if (!stock_copy || !stock_free || !stock_reply || !stock_error || !stock_errno_ptr || !stock_location || !add_blob) { setup_note("driver-import-rejected"); return; }
    pthread_attr_t attributes; pthread_t thread;
    if (pthread_attr_init(&attributes)) { setup_note("worker-attributes-failed"); return; }
    int rc = pthread_attr_setstacksize(&attributes, 65536);
    if (!rc) rc = pthread_create(&thread, &attributes, worker, NULL);
    pthread_attr_destroy(&attributes);
    if (rc) { setup_note("worker-create-failed"); return; }
    pthread_detach(thread); base = image;
    group->info = cp_route_message_descriptors();
    group->count = CP_ROUTE_MESSAGE_DESCRIPTOR_COUNT;
    *(void **)(image + 0xb2500) = (void *)copy_shim;
    *(void **)(image + 0xb2670) = (void *)free_shim;
    *(void **)(image + 0xb2654) = (void *)reply_shim;
    *(void **)(image + 0xb2564) = (void *)error_shim;
    *(void **)(image + 0xb2570) = (void *)errno_shim;
    __sync_synchronize(); installed = 1;
    location_slot[1] = (uint32_t)(uintptr_t)build_location; setup_note("installed");
#endif
}
