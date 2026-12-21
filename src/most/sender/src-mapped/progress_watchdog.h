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

enum aa_perm_progress_phase {
    AA_PERM_PROGRESS_NO_WORK,
    AA_PERM_PROGRESS_INPUT,
    AA_PERM_PROGRESS_OUTPUT,
    AA_PERM_PROGRESS_TX_QUEUED,
    AA_PERM_PROGRESS_TX_ENTERED
};

struct aa_perm_live_progress {
    uint32_t leg, view, source, phone_pid, phone_generation, phone_binding;
    uint32_t output_ticket, input_pending, output_pending, blocks, frames, tx_id;
    enum aa_perm_progress_phase phase;
};

struct aa_perm_live_observer {
    struct aa_perm_live_progress last;
    uint32_t since_ms, sampled_ms;
    int reported;
};

/* A local observation only. The accepted block and full frame counts are
 * separate, and TX_ENTERED proves only that the worker owns the job. */
static inline int aa_perm_live_observe(struct aa_perm_live_observer *observer,
                                       struct aa_perm_live_progress sample, uint32_t now)
{
    if (!now || !sample.leg || !sample.view || !sample.source || !sample.phone_pid ||
        !sample.phone_generation || sample.phase == AA_PERM_PROGRESS_NO_WORK) {
        *observer = (struct aa_perm_live_observer){0};
        return 0;
    }
    const struct aa_perm_live_progress *last = &observer->last;
    if (!observer->sampled_ms || now - observer->sampled_ms > AA_PERM_PROGRESS_SAMPLE_GAP_MS ||
        sample.leg != last->leg || sample.view != last->view || sample.source != last->source ||
        sample.phone_pid != last->phone_pid || sample.phone_generation != last->phone_generation ||
        sample.phone_binding != last->phone_binding || sample.output_ticket != last->output_ticket ||
        (sample.phase < AA_PERM_PROGRESS_TX_QUEUED &&
         (sample.input_pending != last->input_pending || sample.output_pending != last->output_pending)) ||
        sample.blocks != last->blocks || sample.frames != last->frames ||
        sample.tx_id != last->tx_id || sample.phase != last->phase) {
        observer->since_ms = now;
        observer->reported = 0;
    }
    observer->last = sample;
    observer->sampled_ms = now;
    unsigned limit = sample.phase >= AA_PERM_PROGRESS_TX_QUEUED ? 1000u : AA_PERM_PROGRESS_TIMEOUT_MS;
    if (observer->reported || now - observer->since_ms < limit) return 0;
    observer->reported = 1;
    return 1;
}

#endif
