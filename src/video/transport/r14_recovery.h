#ifndef AA_R14_RECOVERY_H
#define AA_R14_RECOVERY_H

#include <stdint.h>

enum {
    R14_CLEAN_RETRY_MS = 900,
    R14_CLEAN_RETRY_MAX_MS = 12000,
    R14_CLEAN_RETRY_MAX_STEP = 5
};

static inline uint32_t r14_retry_delay(uint32_t failures)
{
    if (failures >= R14_CLEAN_RETRY_MAX_STEP)
        return R14_CLEAN_RETRY_MAX_MS;
    return R14_CLEAN_RETRY_MS << (failures ? failures - 1u : 0u);
}

struct r14_recovery {
    uint32_t source_pid, source_generation, leg, epoch, attempts, ended_ms;
    uint32_t connection_pid, connection_token;
    uint64_t admitted_at_ns;
    int active, replugged;
};

/* Armed only when a leg that accepted video is revoked. An empty first
 * boot cannot arm this budget, and empty legs cannot replenish it. */
static inline void r14_recovery_arm_replug(struct r14_recovery *state, uint32_t owner, uint32_t token)
{
    state->connection_pid = owner;
    state->connection_token = token;
    state->replugged = 0;
}

static inline int r14_recovery_new_connection(const struct r14_recovery *state,
                                               uint32_t owner, uint32_t token)
{
    return state->connection_token && owner == state->connection_pid &&
           token > state->connection_token;
}

static inline int r14_recovery_replug(struct r14_recovery *state, uint32_t owner, uint32_t token)
{
    if (!r14_recovery_new_connection(state, owner, token)) return 0;
    state->connection_token = token;
    state->replugged = 1;
    return 1;
}

static inline uint32_t r14_recovery_start(struct r14_recovery *state, uint32_t producer,
                                          uint32_t generation, uint32_t now)
{
    if (!producer || !generation || !now || state->active || state->leg == UINT32_MAX ||
        (state->source_pid && producer != state->source_pid) ||
        generation < state->source_generation)
        return 0;
    if (generation == state->source_generation) {
        if (now - state->ended_ms < r14_retry_delay(state->attempts))
            return 0;
    } else {
        state->source_pid = producer;
        state->source_generation = generation;
        state->attempts = 0;
        state->replugged = 0;
    }
    state->admitted_at_ns = 0;
    if (state->attempts < R14_CLEAN_RETRY_MAX_STEP)
        ++state->attempts;
    state->active = 1;
    return ++state->leg;
}

/* The parent calls this only after retirement of the old endpoint and
 * binding of a fresh endpoint. Start an independent leg on the verified route. */
static inline void r14_recovery_replace_endpoint(struct r14_recovery *state, uint32_t now)
{
    state->active = 0;
    state->attempts = 0;
    state->ended_ms = now - R14_CLEAN_RETRY_MS;
}

static inline int r14_recovery_matches(const struct r14_recovery *state, uint32_t leg,
                                       uint32_t producer, uint32_t generation)
{
    return state->active && leg == state->leg && producer == state->source_pid &&
           generation == state->source_generation;
}

/* Only confirmed CLEAN makes the same endpoint reusable. */
static inline void r14_recovery_end(struct r14_recovery *state, uint32_t now)
{
    state->active = 0;
    state->ended_ms = now;
}

static inline int r14_recovery_focused(struct r14_recovery *state, uint64_t admitted_at_ns)
{
    if (!state->active || !admitted_at_ns || state->admitted_at_ns ||
        state->epoch == UINT32_MAX)
        return 0;
    state->admitted_at_ns = admitted_at_ns;
    ++state->epoch;
    return 1;
}

/* A retained route gets fresh phone focus after its resumed slate. */
static inline int r14_recovery_refocus(struct r14_recovery *state)
{
    if (!state->active || !state->admitted_at_ns || state->epoch == UINT32_MAX)
        return 0;
    ++state->epoch;
    return 1;
}

#endif
