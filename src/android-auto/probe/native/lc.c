#include "lc.h"

#include <stdatomic.h>

#if defined(__arm__)
/* Let the freestanding target's libc initialize its opaque mutex storage. */
typedef union {
    uint64_t alignment;
    uint8_t storage[64];
} lc_mutex;

extern int pthread_mutex_init(lc_mutex *, const void *);
extern int pthread_mutex_lock(lc_mutex *);
extern int pthread_mutex_unlock(lc_mutex *);
extern void *memcpy(void *, const void *, size_t);
extern void *malloc(size_t);
#else
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef pthread_mutex_t lc_mutex;
#endif

_Static_assert(sizeof(struct lc_record) == 24, "unexpected record layout");
_Static_assert(offsetof(struct lc_record, source_stamp) == 8, "unexpected source stamp offset");
_Static_assert(offsetof(struct lc_record, monotonic_ns) == 16, "unexpected monotonic time offset");
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "mutex initialization requires lock-free atomics");

enum init_status {
    INIT_PENDING,
    INIT_RUNNING,
    INIT_READY,
    INIT_FAILED,
};

static atomic_uint init_state;

static struct {
    lc_mutex lock;
    enum lc_status status;
    enum lc_stop_reason stop_reason;
    uint32_t frame_count;
    uint32_t data_size;
    uint32_t config_size;
    struct lc_record records[LC_MAX_FRAMES];
    uint8_t config[LC_MAX_CONFIG_BYTES];
    uint8_t *data;
} recorder;

bool lc_init(void)
{
    unsigned state = INIT_PENDING;

    if (atomic_compare_exchange_strong_explicit(&init_state, &state, INIT_RUNNING,
                                                memory_order_acq_rel, memory_order_acquire)) {
        state = pthread_mutex_init(&recorder.lock, NULL) == 0 &&
                (recorder.data = malloc(LC_MAX_BYTES)) ? INIT_READY : INIT_FAILED;
        atomic_store_explicit(&init_state, state, memory_order_release);
    }
    while (state == INIT_RUNNING)
        state = atomic_load_explicit(&init_state, memory_order_acquire);
    return state == INIT_READY;
}

static bool lock_recorder(void)
{
    return atomic_load_explicit(&init_state, memory_order_acquire) == INIT_READY &&
           pthread_mutex_lock(&recorder.lock) == 0;
}

static void freeze_locked(enum lc_stop_reason reason)
{
    recorder.stop_reason = reason;
    recorder.status = LC_FROZEN;
}

bool lc_config(const void *data, size_t size)
{
    bool accepted = false;

    if (data == NULL || size == 0 || !lock_recorder())
        return false;

    if (recorder.status == LC_RECORDING) {
        freeze_locked(LC_STOP_CONFIG_CHANGE);
    } else if (recorder.status == LC_WAIT) {
        if (size > LC_MAX_CONFIG_BYTES - recorder.config_size) {
            freeze_locked(LC_STOP_CONFIG_LIMIT);
        } else {
            memcpy(recorder.config + recorder.config_size, data, size);
            recorder.config_size += (uint32_t)size;
            accepted = true;
        }
    }

    (void)pthread_mutex_unlock(&recorder.lock);
    return accepted;
}

bool lc_push(const void *data, size_t size, bool is_idr,
             uint64_t source_stamp, uint64_t monotonic_ns)
{
    bool accepted = false;

    if (data == NULL || size == 0 || !lock_recorder())
        return false;

    if (recorder.status == LC_FROZEN ||
        (recorder.status == LC_WAIT && (!is_idr || recorder.config_size == 0)))
        goto unlock;

    const uint32_t offset = recorder.status == LC_WAIT ? recorder.config_size : recorder.data_size;
    if (size > LC_MAX_BYTES - offset) {
        freeze_locked(LC_STOP_BYTE_LIMIT);
        goto unlock;
    }

    if (recorder.status == LC_WAIT) {
        memcpy(recorder.data, recorder.config, recorder.config_size);
        recorder.status = LC_RECORDING;
    }
    memcpy(recorder.data + offset, data, size);
    recorder.records[recorder.frame_count++] = (struct lc_record){
        .offset = offset,
        .size = (uint32_t)size,
        .source_stamp = source_stamp,
        .monotonic_ns = monotonic_ns,
    };
    recorder.data_size = offset + (uint32_t)size;
    accepted = true;

    if (recorder.frame_count == LC_MAX_FRAMES)
        freeze_locked(LC_STOP_FRAME_LIMIT);
    else if (recorder.data_size == LC_MAX_BYTES)
        freeze_locked(LC_STOP_BYTE_LIMIT);

unlock:
    (void)pthread_mutex_unlock(&recorder.lock);
    return accepted;
}

void lc_freeze(enum lc_stop_reason reason)
{
    if ((reason != LC_STOP_END && reason != LC_STOP_TIMEOUT) || !lock_recorder())
        return;
    if (recorder.status != LC_FROZEN)
        freeze_locked(reason);
    (void)pthread_mutex_unlock(&recorder.lock);
}

enum lc_status lc_get_status(void)
{
    if (!lock_recorder())
        return LC_WAIT;
    enum lc_status status = recorder.status;
    (void)pthread_mutex_unlock(&recorder.lock);
    return status;
}

bool lc_ready(void)
{
    return lc_get_status() == LC_FROZEN;
}

bool lc_snapshot(struct lc_snapshot *out)
{
    if (out == NULL || !lock_recorder())
        return false;

    const bool frozen = recorder.status == LC_FROZEN;
    if (frozen) {
        *out = (struct lc_snapshot){
            .data = recorder.data,
            .records = recorder.records,
            .data_size = recorder.data_size,
            .frame_count = recorder.frame_count,
            .config_size = recorder.frame_count > 0 ? recorder.config_size : 0,
            .stop_reason = recorder.stop_reason,
        };
    }

    (void)pthread_mutex_unlock(&recorder.lock);
    return frozen;
}
