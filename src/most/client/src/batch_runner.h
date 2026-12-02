/* WS-043 Task 3 — sequential batch runner.
 *
 * Runs the live trial profiles (tp_at order) in ONE process, one
 * profile at a time, with mandatory confirmed release between
 * attempts. Aborts the whole batch on unresolved ownership/release
 * or an internal session error. Stops searching after the first
 * admitted+closed profile. Never re-attempts a profile kind.
 *
 * Ruling: release is verified BEFORE admission is recorded — a
 * claimed session admission without a completed release cycle is not
 * a clean success; the batch aborts and the admission is not
 * credited (cost if wrong: a session that DID admit but failed to
 * release is reported as abort, not success — safer ordering).
 */
#ifndef BATCH_RUNNER_H
#define BATCH_RUNNER_H

#include "trial_profile.h"

struct batch_deps {
    /* Run ONE bounded session attempt under profile `kind` with the
     * per-profile unique `nonce`. Returns the session outcome (>=0)
     * or <0 on internal error. */
    int  (*run_once)(enum tp_kind kind, unsigned profile_id,
                     unsigned long long nonce, void *ctx);
    /* 0 = lease/resource confirmed released and drained.
     * nonzero = still owned / release unresolved. */
    int  (*verify_released)(void *ctx);
    /* nonzero = this attempt achieved genuine session admission
     * (correlated CM accept + D6 connect + bounded video attempt). */
    int  (*admitted)(void *ctx);
    void *ctx;
};

struct batch_report {
    unsigned n_run;          /* attempts actually started */
    int      admitted_idx;   /* index into tp order, -1 none */
    int      aborted;        /* 1 = batch aborted (no further profiles) */
    enum tp_kind outcomes[8];/* kinds attempted, in order */
};

/* Returns 1 = a profile was admitted and closed cleanly (stop the
 * search), 0 = matrix exhausted without admission, -1 = aborted. */
int batch_run(const struct batch_deps *d, struct batch_report *r,
              unsigned long long base_nonce);

/* Per-profile nonce derivation — deterministic, unique per kind. */
unsigned long long br_profile_nonce(unsigned long long base,
                                    enum tp_kind kind);

#endif
