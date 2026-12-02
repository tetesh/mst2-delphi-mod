/* WS-043 Task 2 — bounded trial-profile matrix.
 *
 * Each profile changes exactly ONE proven prerequisite vs the b4
 * baseline (or is a declared combination of proven changes):
 *
 *  P1 IMMEDIATE_CM — CM03 immediately after the confirmed F0A grant;
 *     removes the 60 s advisory wait for the Java HMI. Stock has no
 *     such timer (only <=1000 ms callback waits, <=3 retries).
 *  P2 SOURCENR     — F0A/F0B u32 = SourceNr 0x14, the stock byte-exact
 *     value (executed original fixture). b4 sent the session token.
 *  P3 COMBINED     — P1+P2 (independent deltas, declared combination).
 *  B  CAPS         — OMITTED: stock cold-path cap byte is already 0x41
 *     (what we reply); the positive mask needs the 6090-gated chain
 *     with no production caller. Nothing proven to change.
 */
#ifndef TRIAL_PROFILE_H
#define TRIAL_PROFILE_H

enum tp_kind {
    TP_P1_IMMEDIATE_CM = 0,
    TP_P2_SOURCENR,
    TP_P3_COMBINED,
    TP_B_CAPS            /* sentinel for the omitted profile */
};

struct trial_profile {
    enum tp_kind kind;
    unsigned    id;          /* stable per-profile trace/session tag */
    const char *name;
    unsigned    use_sourcenr; /* 1 => F0A/F0B u32 = sourcenr */
    unsigned    sourcenr;     /* stock SourceNr = 0x14 */
    unsigned    hold_mode;    /* 0 = no advisory hold, 1 = configured */
    unsigned    stop_ms;      /* bounded per-profile stop budget */
    const char *u32_desc;     /* provenance string for the u32 field */
};

/* NULL for omitted profiles — never a silent copy of another variant. */
const struct trial_profile *tp_get(enum tp_kind kind);
const char *tp_omitted_reason(enum tp_kind kind);

/* u32 to place in the F0A allocate / F0B deallocate payload. */
unsigned tp_alloc_u32(const struct trial_profile *p, unsigned token);
unsigned tp_release_u32(const struct trial_profile *p, unsigned token);

/* Effective advisory hold before CM03 (0 removes it). */
unsigned tp_hold_ms(const struct trial_profile *p, unsigned configured_ms);

/* Declared sequential order of live profiles. */
unsigned tp_count(void);
enum tp_kind tp_at(unsigned index);

#endif
