#ifndef AA_PROBE_OWNER_GATE_H
#define AA_PROBE_OWNER_GATE_H

#include <stdint.h>

#define AA_OWNER_CLOSING UINT32_C(0x80000000)

struct aa_owner_gate {
    uint32_t token, state;
};

/* Only the connection setup/retirement thread opens or closes this gate.
 * An old callback delayed before taking a reference revalidates its token
 * after acquisition, including if the new VideoCallback address was reused. */
static inline void aa_owner_open(struct aa_owner_gate *gate, uint32_t token)
{
    __atomic_store_n(&gate->token, token, __ATOMIC_RELAXED);
    __atomic_store_n(&gate->state, 0, __ATOMIC_RELEASE);
}

static inline void aa_owner_leave(struct aa_owner_gate *gate)
{
    __atomic_fetch_sub(&gate->state, 1u, __ATOMIC_RELEASE);
}

static inline int aa_owner_enter(struct aa_owner_gate *gate, uint32_t token)
{
    if (!token || token != __atomic_load_n(&gate->token, __ATOMIC_ACQUIRE))
        return 0;
    uint32_t state = __atomic_load_n(&gate->state, __ATOMIC_RELAXED);
    /* A contended callback returns immediately. The source treats a missing
     * own FRAME as overload and retires its reference chain. */
    if (state >= AA_OWNER_CLOSING - 1u ||
        !__atomic_compare_exchange_n(&gate->state, &state, state + 1u, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return 0;
    if (token != __atomic_load_n(&gate->token, __ATOMIC_ACQUIRE)) {
        aa_owner_leave(gate);
        return 0;
    }
    return 1;
}

static inline void aa_owner_close(struct aa_owner_gate *gate)
{
    __atomic_fetch_or(&gate->state, AA_OWNER_CLOSING, __ATOMIC_ACQ_REL);
}

static inline int aa_owner_is_open(const struct aa_owner_gate *gate, uint32_t token)
{
    return token && token == __atomic_load_n(&gate->token, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&gate->state, __ATOMIC_ACQUIRE) < AA_OWNER_CLOSING;
}

static inline int aa_owner_drained(const struct aa_owner_gate *gate)
{
    return __atomic_load_n(&gate->state, __ATOMIC_ACQUIRE) == AA_OWNER_CLOSING;
}

#endif
