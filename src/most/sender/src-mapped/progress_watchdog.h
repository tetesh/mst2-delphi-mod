#ifndef AA_PERMANENT_PROGRESS_WATCHDOG_H
#define AA_PERMANENT_PROGRESS_WATCHDOG_H

#include <stdint.h>

#define AA_PERM_PROGRESS_TIMEOUT_MS 5000u
#define AA_PERM_PROGRESS_SAMPLE_GAP_MS 1000u

/* Controller-local observation, never a receiver display acknowledgment. */
struct aa_perm_progress_sample {
    uint32_t leg, view, phone_pid, phone_generation, phone_binding;
    uint32_t aa_frames;
    int permitted, pending;
};

struct aa_perm_progress_watchdog {
    struct aa_perm_progress_sample last;
    uint32_t since_ms, sampled_ms;
    int armed, fired;
};

static inline int aa_perm_progress_stalled(struct aa_perm_progress_watchdog *state,
                                           struct aa_perm_progress_sample sample,
                                           uint32_t now)
{
    if (!sample.permitted || !sample.pending || !sample.leg || !sample.view ||
        !sample.phone_pid || !sample.phone_generation || !sample.phone_binding) {
        state->armed = state->fired = 0;
        return 0;
    }
    const struct aa_perm_progress_sample *last = &state->last;
    int changed = !state->armed || last->leg != sample.leg || last->view != sample.view ||
        last->phone_pid != sample.phone_pid || last->phone_generation != sample.phone_generation ||
        last->phone_binding != sample.phone_binding || last->aa_frames != sample.aa_frames;
    /* The clock is modulo 2^32. A scheduling/power gap or reversed clock
     * cannot establish continuously expected work during the missing samples. */
    if (changed || (uint32_t)(now - state->sampled_ms) > AA_PERM_PROGRESS_SAMPLE_GAP_MS) {
        state->since_ms = now;
        state->fired = 0;
    }
    state->last = sample;
    state->sampled_ms = now;
    state->armed = 1;
    if (!state->fired && (uint32_t)(now - state->since_ms) >= AA_PERM_PROGRESS_TIMEOUT_MS) {
        state->fired = 1;
        return 1;
    }
    return 0;
}

#endif
