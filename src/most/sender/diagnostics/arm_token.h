/* One-shot arm token lifecycle — verified claim before ANY control work.
 *
 * Contract (R1-3):
 *   arm_claim  : consume "armed" -> "armed.claimed" with every step checked;
 *                armed must be verifiably absent afterwards. Only a
 *                successful claim permits the control session.
 *   arm_recover: a stale "armed.claimed" (interrupted session, crash or
 *                reboot between claim and retire) is retired to
 *                "armed.interrupted" — never re-fired, never auto-rearmed.
 *   arm_retire : "armed.claimed" -> final name (used/failed/observed).
 *                "armed" itself is never touched here — it was consumed.
 *
 * The io table keeps the module host-testable: the same claim runs under
 * injected failing rename/write/unlink to prove fail-closed behaviour.
 */
#ifndef ARM_TOKEN_H
#define ARM_TOKEN_H
typedef unsigned long ARM_UL;
struct arm_io {
    int   (*open)(const char *, int, ...);
    long  (*read)(int, void *, ARM_UL);
    int   (*close)(int);
    long  (*write)(int, const void *, ARM_UL);
    int   (*unlink)(const char *);
    int   (*rename)(const char *, const char *);
    int   (*exists)(const char *);          /* 1 = path present/readable */
    int  *(*errno_ptr)(void);
    /* Optional clock/sleep for arm_wait; NULL entries fail the wait safely. */
    ARM_UL (*now_ms)(void);
    int   (*ms_sleep)(unsigned);
};
/* Returns 1 on verified claim; on 0 `why` holds a bounded reason string. */
int arm_claim(const struct arm_io *, const char *dir, char *why, unsigned whycap);
/* Recover an interrupted claim; returns 1 if a stale claim was retired. */
int arm_recover(const struct arm_io *, const char *dir);
/* Move claimed -> "armed." + suffix; 1 on success or benign no-claim. */
int arm_retire(const struct arm_io *, const char *dir, const char *suffix);

/* ---- WS-040 bounded boot/session rendezvous -------------------------
 * "armed" alone is never sufficient: the arm action mints it together
 * with a volatile per-boot token under <shmem> that cannot survive a
 * reboot. Content contract: armed = "navsd <hexnonce>" and the volatile
 * token path is "<shmem>aidnav-<nonce>-armed".
 *   ARM_POLL_ABSENT  — no armed marker: keep waiting.
 *   ARM_POLL_VALID   — armed + matching volatile token: claimable.
 *   ARM_POLL_STALE   — armed present but volatile token absent: leftover
 *                      or late arm; must be retired to armed.stale and
 *                      never claimed.
 *   ARM_POLL_FOREIGN — armed present with unexpected/unreadable content:
 *                      never claimed, never removed.
 */
#define ARM_POLL_ABSENT  0
#define ARM_POLL_VALID   1
#define ARM_POLL_STALE   2
#define ARM_POLL_FOREIGN 3
#define ARM_WAIT_EXPIRED  (-1)
#define ARM_WAIT_CLOCKFAIL (-2)
#define ARM_WAIT_SLEEPFAIL (-3)
int arm_poll(const struct arm_io *, const char *dir, const char *shmem,
             char *why, unsigned whycap);
/* Retire a stale armed marker -> "armed.stale"; verified like claim. */
int arm_stale(const struct arm_io *, const char *dir);
/* Bounded rendezvous wait: polls arm_poll every poll_ms until wait_ms.
 * Returns the terminal poll state or ARM_WAIT_EXPIRED/CLOCKFAIL/
 * SLEEPFAIL. Never waits past wait_ms plus one poll step. */
int arm_wait(const struct arm_io *, const char *dir, const char *shmem,
             unsigned wait_ms, unsigned poll_ms, int *clock_bad,
             char *why, unsigned whycap);
#endif
