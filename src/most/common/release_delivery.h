#ifndef AA_RELEASE_DELIVERY_H
#define AA_RELEASE_DELIVERY_H

#include <stdint.h>

/* On a torn or unreadable lane, readers must act as DELIVERY_UNKNOWN.
 * SUBMITTING is published before the lower call and survives process death. */
enum release_delivery {
    NOT_SUBMITTED, SUBMITTED, DELIVERY_UNKNOWN, ACKED, SUBMITTING
};

enum release_lane_id {
    MUT_REG_CD, MUT_REG_F0, MUT_REG_CM, MUT_REG_D6, MUT_ALLOCATE, MUT_CONNECT,
    MUT_DISCONNECT, MUT_RELEASE, MUT_UNREG_CD, MUT_UNREG_F0, MUT_UNREG_CM,
    MUT_UNREG_D6, MUT_TX, MUT_MAP, MUT_COUNT
};

struct release_record {
    uint32_t generation, context, function, tag, resource, endpoint, state, result;
};

struct release_lane {
    uint32_t sequence;
    struct release_record record;
};

static inline void release_write(struct release_lane *lane, struct release_record record)
{
    uint32_t serial = __atomic_load_n(&lane->sequence, __ATOMIC_ACQUIRE);
    __atomic_store_n(&lane->sequence, serial + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#define RELEASE_STORE(field) __atomic_store_n(&lane->record.field, record.field, __ATOMIC_RELAXED)
    RELEASE_STORE(generation);
    RELEASE_STORE(context);
    RELEASE_STORE(function);
    RELEASE_STORE(tag);
    RELEASE_STORE(resource);
    RELEASE_STORE(endpoint);
    RELEASE_STORE(state);
    RELEASE_STORE(result);
#undef RELEASE_STORE
    __atomic_store_n(&lane->sequence, serial + 2u, __ATOMIC_RELEASE);
}

static inline int release_read(const struct release_lane *lane, struct release_record *record)
{
    uint32_t first = __atomic_load_n(&lane->sequence, __ATOMIC_ACQUIRE);
    if (!first || (first & 1u)) return 0;
#define RELEASE_LOAD(field) __atomic_load_n(&lane->record.field, __ATOMIC_RELAXED)
    const struct release_record snapshot = {
        RELEASE_LOAD(generation), RELEASE_LOAD(context), RELEASE_LOAD(function), RELEASE_LOAD(tag),
        RELEASE_LOAD(resource), RELEASE_LOAD(endpoint), RELEASE_LOAD(state), RELEASE_LOAD(result)
    };
#undef RELEASE_LOAD
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (__atomic_load_n(&lane->sequence, __ATOMIC_RELAXED) != first) return 0;
    *record = snapshot;
    return 1;
}

static inline enum release_delivery release_transport_result(int rc)
{
    return rc == 1 ? SUBMITTED : DELIVERY_UNKNOWN;
}

static inline int release_ack(struct release_lane *lane, uint32_t generation,
                              uint32_t tag, uint32_t result)
{
    struct release_record old;
    if (!release_read(lane, &old) || old.generation != generation || old.tag != tag ||
        old.function == 0xf01u || (old.state != SUBMITTED && old.state != DELIVERY_UNKNOWN))
        return 0;
    old.state = ACKED;
    old.result = result;
    release_write(lane, old);
    return 1;
}

#endif
