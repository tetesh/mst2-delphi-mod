#include "trial_profile.h"

/* stop_ms: per-profile hard budget. Covers grant wait + CM window
 * (~5 s observed for Processing->error in b4) + D6 probe + cleanup
 * grace; far below the old session budget — there is no stock
 * justification for a longer wait (recovered waits are <=1000 ms). */
/* P2 keeps the baseline 60 s hold (hold_mode=1) so timing is NOT a
 * second variable in that profile; P1/P3 remove it (hold_mode=0 —
 * proven: no stock timer justifies the advisory wait). */
static const struct trial_profile profiles[] = {
    { TP_P1_IMMEDIATE_CM, 0x01, "p1-immediate-cm",
      0, 0,     0, 30000, "session-token (b4 baseline)" },
    { TP_P2_SOURCENR,     0x02, "p2-sourcenr-14",
      1, 0x14,  1,
#if defined(AIDNAV_ONESHOT) && AIDNAV_ONESHOT
      120000,
#else
      90000,
#endif
      "stock SourceNr=0x14 (fixture-exact)" },
    { TP_P3_COMBINED,     0x03, "p3-sourcenr-immediate",
      1, 0x14,  0, 30000, "stock SourceNr=0x14 (fixture-exact)" },
};

#define N_PROFILES (sizeof profiles / sizeof profiles[0])

static const enum tp_kind order[] = {
#if defined(AIDNAV_TWO_PROFILES) && AIDNAV_TWO_PROFILES
    /* One armed run, two finite internally owned profiles. Stop after a
     * clean admitted cycle, or immediately if ownership cannot be released. */
    TP_P1_IMMEDIATE_CM, TP_P2_SOURCENR
#elif defined(AIDNAV_ONESHOT) && AIDNAV_ONESHOT
    TP_P2_SOURCENR
#else
    TP_P1_IMMEDIATE_CM, TP_P2_SOURCENR, TP_P3_COMBINED
#endif
};

const struct trial_profile *tp_get(enum tp_kind kind) {
    for (unsigned i = 0; i < N_PROFILES; i++)
        if (profiles[i].kind == kind) return &profiles[i];
    return 0;
}

const char *tp_omitted_reason(enum tp_kind kind) {
    if (kind == TP_B_CAPS)
        return "stock cold-path cap byte is already 0x41 (what we "
               "reply); positive mask needs the 6090-gated init chain "
               "which has no production caller — nothing proven to "
               "change, OMITTED per plan Task 2";
    return 0;
}

unsigned tp_alloc_u32(const struct trial_profile *p, unsigned token) {
    return p->use_sourcenr ? p->sourcenr : token;
}

unsigned tp_release_u32(const struct trial_profile *p, unsigned token) {
    return p->use_sourcenr ? p->sourcenr : token;
}

unsigned tp_hold_ms(const struct trial_profile *p, unsigned configured_ms) {
    if (!p) return 0;
    return p->hold_mode ? configured_ms : 0;
}

unsigned tp_count(void) { return sizeof order / sizeof order[0]; }

enum tp_kind tp_at(unsigned index) {
    return index < N_PROFILES ? order[index] : TP_B_CAPS;
}
