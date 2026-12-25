#ifndef __QNXNTO__
#define _POSIX_C_SOURCE 200809L
#endif
#include "control_probe.h"
#include "permanent_control.h"
#include "process_identity.h"

#include <errno.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

enum { SLOT_COUNT = CP_ID_CONNECTION + 1, PATH_BYTES = 256 };
enum worker_state { WORKER_NEW, WORKER_STARTING, WORKER_RUNNING, WORKER_FAILED, WORKER_STOPPED };

struct probe_request {
    struct control_probe_key key;
    uint64_t sequence;
    uint64_t submitted_at;
    char path[PATH_BYTES];
};

struct probe_result {
    enum control_probe_state state;
    uint64_t start;
    uint64_t submitted_at;
    int error;
};

struct probe_slot {
    struct probe_request request;
    struct probe_result result;
    uint64_t active_sequence;
    int queued;
};

/* A detached worker can outlive the controller stack if lower I/O stalls. */
static struct {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    struct probe_slot slots[SLOT_COUNT];
    uint64_t elapsed_ms;
    uint32_t last_ms;
    int have_clock;
    unsigned next_slot;
    unsigned state, incarnation;
    int worker_error;
} probe = {
    .lock = PTHREAD_MUTEX_INITIALIZER,
    .ready = PTHREAD_COND_INITIALIZER,
};

_Static_assert(CONTROL_PROBE_POLL_MS*2<CONTROL_PROBE_DISABLE_MAX_AGE_MS,
               "controller polling needs freshness headroom");
_Static_assert(__atomic_always_lock_free(sizeof(probe.state), 0),
               "control probe lifecycle requires lock-free atomic words");

static unsigned worker_state(void)
{
    return __atomic_load_n(&probe.state, __ATOMIC_ACQUIRE);
}

static int same_key(const struct control_probe_key *a, const struct control_probe_key *b)
{
    return a->boot == b->boot && a->parent_start == b->parent_start &&
           a->start == b->start && a->generation == b->generation &&
           a->parent_pid == b->parent_pid && a->pid == b->pid &&
           a->kind == b->kind && a->source == b->source;
}

static enum control_probe_state check_parent(const struct control_probe_key *key)
{
    if (worker_state() == WORKER_STOPPED) return CP_PENDING;
    uint64_t actual = process_identity_start(key->parent_pid);
    if (!actual) return CP_PENDING;
    return actual == key->parent_start ? CP_VALID : CP_INVALID;
}

static enum control_probe_state check_identity(const struct control_probe_key *key,
                                                uint64_t *observed)
{
    enum control_probe_state parent = check_parent(key);
    if (parent != CP_VALID) return parent;

    uint64_t first = key->pid == key->parent_pid ? key->parent_start :
                     process_identity_start(key->pid);
    if (!first || worker_state() == WORKER_STOPPED) return CP_PENDING;
    if (key->start && first != key->start) return CP_INVALID;

    uint64_t second = process_identity_start(key->pid);
    if (!second) return CP_PENDING;
    if (key->start && second != key->start) return CP_INVALID;
    if (key->pid == key->parent_pid && second != key->parent_start) return CP_INVALID;
    if (second != first) return CP_PENDING;

    if (key->pid != key->parent_pid) {
        parent = check_parent(key);
        if (parent != CP_VALID) return parent;
    }
    *observed = first;
    return CP_VALID;
}

static struct probe_slot *take_request(void)
{
    for (unsigned offset = 0; offset < SLOT_COUNT; ++offset) {
        unsigned kind = (probe.next_slot + offset) % SLOT_COUNT;
        struct probe_slot *slot = &probe.slots[kind];
        if (!slot->queued) continue;
        probe.next_slot = (kind + 1) % SLOT_COUNT;
        slot->queued = 0;
        slot->active_sequence = slot->request.sequence;
        return slot;
    }
    return NULL;
}

static void *probe_loop(void *unused)
{
    (void)unused;
    while (worker_state() != WORKER_STOPPED) {
        /* Stop signals without waiting for the mutex. A timed wait closes
         * the race between its signal and a worker about to sleep. */
        struct timespec deadline;
        if (clock_gettime(CLOCK_REALTIME, &deadline) != 0) {
            __atomic_store_n(&probe.worker_error, errno ? errno : EIO, __ATOMIC_RELAXED);
            /* Last access by this worker. The CAS preserves a concurrent
             * deliberate stop, and only then may a replacement start. */
            unsigned expected = worker_state();
            if (expected == WORKER_STARTING || expected == WORKER_RUNNING)
                (void)__atomic_compare_exchange_n(&probe.state, &expected, WORKER_FAILED, 0,
                                                  __ATOMIC_RELEASE, __ATOMIC_RELAXED);
            return NULL;
        }
        ++deadline.tv_sec;
        pthread_mutex_lock(&probe.lock);
        struct probe_slot *slot = take_request();
        if (!slot) {
            if (worker_state() != WORKER_STOPPED)
                (void)pthread_cond_timedwait(&probe.ready, &probe.lock, &deadline);
            pthread_mutex_unlock(&probe.lock);
            continue;
        }
        struct probe_request request = slot->request;
        pthread_mutex_unlock(&probe.lock);

        struct probe_result result = {.submitted_at = request.submitted_at};
        if (worker_state() == WORKER_STOPPED) break;
        if (request.key.kind == CP_DISABLE) {
            enum aa_perm_disable_state state = aa_perm_disable_check(request.path, &result.error);
            result.state = state == AA_PERM_DISABLE_PRESENT ? CP_INVALID :
                           state == AA_PERM_DISABLE_ABSENT ? CP_VALID : CP_UNAVAILABLE;
        } else
            result.state = check_identity(&request.key, &result.start);

        pthread_mutex_lock(&probe.lock);
        if (worker_state() != WORKER_STOPPED &&
            request.sequence == slot->request.sequence &&
            same_key(&request.key, &slot->request.key) &&
            strcmp(request.path, slot->request.path) == 0)
            slot->result = result;
        slot->active_sequence = 0;
        pthread_mutex_unlock(&probe.lock);
    }
    return NULL;
}

int control_probe_start(void)
{
    unsigned expected = worker_state();
    if (expected != WORKER_NEW && expected != WORKER_FAILED) return 0;
    if (!__atomic_compare_exchange_n(&probe.state, &expected, WORKER_STARTING, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return 0;
    (void)__atomic_add_fetch(&probe.incarnation, 1u, __ATOMIC_ACQ_REL);

    /* No other observer can still access these slots after WORKER_FAILED.
     * Retain only a terminal marker observation for its exact original scope;
     * cached positive permits and in-flight requests never cross a restart. */
    pthread_mutex_lock(&probe.lock);
    struct probe_slot disabled = {0};
    if (probe.slots[CP_DISABLE].result.state == CP_INVALID) {
        disabled.request = probe.slots[CP_DISABLE].request;
        disabled.result.state = CP_INVALID;
    }
    memset(probe.slots, 0, sizeof(probe.slots));
    probe.slots[CP_DISABLE] = disabled;
    probe.have_clock = 0;
    probe.elapsed_ms = 0;
    probe.last_ms = 0;
    probe.next_slot = 0;
    pthread_mutex_unlock(&probe.lock);
    pthread_t thread;
    pthread_attr_t attr;
    int error = pthread_attr_init(&attr);
    if (!error) {
        error = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (!error) error = pthread_create(&thread, &attr, probe_loop, NULL);
        (void)pthread_attr_destroy(&attr);
    }

    if (error) __atomic_store_n(&probe.worker_error, error, __ATOMIC_RELAXED);
    expected = WORKER_STARTING;
    unsigned next = error ? WORKER_FAILED : WORKER_RUNNING;
    return __atomic_compare_exchange_n(&probe.state, &expected, next, 0,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) && !error;
}

int control_probe_ensure_running(void)
{
    return worker_state() == WORKER_RUNNING || control_probe_start();
}

void control_probe_stop(void)
{
    __atomic_store_n(&probe.state, WORKER_STOPPED, __ATOMIC_RELEASE);
    (void)pthread_cond_signal(&probe.ready);
}

static int valid_scope(const struct control_probe_key *key)
{
    return key && key->boot && key->parent_start && key->generation &&
           key->parent_pid && key->parent_pid <= INT32_MAX;
}

/* Called while the mailbox lock is held. Only an observed marker on this
 * exact owner/scope/path is terminal. Identity failures are unrelated. */
static int marker_latched(const struct control_probe_key *key, const char *path)
{
    const struct probe_slot *slot = &probe.slots[CP_DISABLE];
    return key->kind == CP_DISABLE && slot->result.state == CP_INVALID &&
           same_key(key, &slot->request.key) && strcmp(path, slot->request.path) == 0;
}

static struct probe_result unavailable_result(const struct control_probe_key *key, const char *path)
{
    if (worker_state() == WORKER_STOPPED)
        return (struct probe_result){.state = CP_INVALID};
    if (key->kind != CP_DISABLE)
        return (struct probe_result){.state = worker_state() == WORKER_NEW ? CP_INVALID : CP_PENDING};
    if (pthread_mutex_trylock(&probe.lock) == 0) {
        int latched = marker_latched(key, path);
        pthread_mutex_unlock(&probe.lock);
        if (latched) return (struct probe_result){.state = CP_INVALID};
    }
    int error = __atomic_load_n(&probe.worker_error, __ATOMIC_RELAXED);
    return (struct probe_result){.state = CP_UNAVAILABLE, .error = error ? error : EAGAIN};
}

static struct probe_result poll_request(const struct control_probe_key *key, const char *path,
                                        size_t path_bytes, uint32_t now, uint32_t max_age,
                                        uint32_t *age_ms)
{
    struct probe_result result = {.state = CP_INVALID};
    unsigned incarnation = __atomic_load_n(&probe.incarnation, __ATOMIC_ACQUIRE);
    if (worker_state() != WORKER_RUNNING) return unavailable_result(key, path);
    result.state = CP_PENDING;
    if (pthread_mutex_trylock(&probe.lock) != 0) return result;

    /* Calls from the controller advance the same clock even while one
     * consumer is idle or its worker is stuck across a full 32-bit epoch. */
    uint32_t advance = now - probe.last_ms;
    if (probe.have_clock && advance > INT32_MAX) {
        /* A caller can sample before another caller and acquire the slot
         * after it. An older sample cannot advance time or grant authority,
         * nor erase a confirmed terminal stop. */
        if (marker_latched(key, path)) result.state = CP_INVALID;
        pthread_mutex_unlock(&probe.lock);
        return result;
    }
    if (probe.have_clock) probe.elapsed_ms += advance;
    probe.have_clock = 1;
    probe.last_ms = now;
    struct probe_slot *slot = &probe.slots[key->kind];
    if (!same_key(key, &slot->request.key) || strcmp(path, slot->request.path) != 0) {
        slot->request.key = *key;
        memcpy(slot->request.path, path, path_bytes);
        if (!++slot->request.sequence) ++slot->request.sequence;
        slot->result = (struct probe_result){0};
        slot->queued = 0;
    }
    uint64_t age = probe.elapsed_ms - slot->result.submitted_at;
    /* A delayed positive check cannot grant authority. A scoped negative
     * disable observation still forbids work, even after slow I/O; never
     * turn a confirmed stop into an indefinitely pending refresh. */
    if (age > max_age && !(key->kind == CP_DISABLE &&
        (slot->result.state == CP_INVALID || slot->result.state == CP_UNAVAILABLE)))
        slot->result = (struct probe_result){0};
    result = slot->result;
    /* Refresh within the authority window, while retaining the timestamp of
     * the previous completed sample until a new observation returns. */
    if (!marker_latched(key, path) && (result.state == CP_PENDING || age >= max_age / 2) &&
        !slot->queued && slot->active_sequence != slot->request.sequence) {
        slot->request.submitted_at = probe.elapsed_ms;
        slot->queued = 1;
        (void)pthread_cond_signal(&probe.ready);
    }
    pthread_mutex_unlock(&probe.lock);
    if (worker_state() != WORKER_RUNNING ||
        incarnation != __atomic_load_n(&probe.incarnation, __ATOMIC_ACQUIRE))
        return unavailable_result(key, path);
    if (age_ms && result.state == CP_VALID) *age_ms = (uint32_t)age;
    return result;
}

enum control_probe_state control_probe_disable_result(const struct control_probe_key *key,
                                                       const char *path, uint32_t now,
                                                       uint32_t *age_ms, int *error)
{
    struct probe_result result = {.state = CP_INVALID, .error = EINVAL};
    size_t length = 0;
    uint32_t age = UINT32_MAX;
    if (valid_scope(key) && key->kind == CP_DISABLE && path && path[0] == '/') {
        while (length < PATH_BYTES && path[length]) ++length;
        if (length < PATH_BYTES)
            result = poll_request(key, path, length + 1, now,
                                  CONTROL_PROBE_DISABLE_MAX_AGE_MS, &age);
    }
    if (age_ms) *age_ms = age;
    if (error) *error = result.error;
    return result.state;
}

enum control_probe_state control_probe_disable_sample(const struct control_probe_key *key,
                                                       const char *path, uint32_t now,
                                                       uint32_t *age_ms)
{
    return control_probe_disable_result(key, path, now, age_ms, NULL);
}

enum control_probe_state control_probe_disable(const struct control_probe_key *key,
                                                const char *path, uint32_t now)
{
    return control_probe_disable_sample(key, path, now, NULL);
}

enum control_probe_state control_probe_identity(const struct control_probe_key *key,
                                                 uint32_t now, uint64_t *observed_start)
{
    struct probe_result result = {.state = CP_INVALID};
    if (valid_scope(key) && key->kind >= CP_ID_READY && key->kind <= CP_ID_CONNECTION &&
        key->pid && key->pid <= INT32_MAX)
        result = poll_request(key, "", 1, now, CONTROL_PROBE_IDENTITY_MAX_AGE_MS, NULL);
    if (observed_start) *observed_start = result.start;
    return result.state;
}
