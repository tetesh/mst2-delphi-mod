#include "arm_token.h"

/* QNX open flags (match gfx_client/aavideo usage) */
#define A_RDONLY 0x0000
#define A_WRONLY 0x0001
#define A_CREAT  0x0100
#define A_TRUNC  0x0200

static int arm_errno(const struct arm_io *io) {
    int *p = io->errno_ptr ? io->errno_ptr() : (int *)0;
    return p ? *p : 0;
}
static void pcat(char *o, unsigned cap, unsigned *n, const char *s) {
    while (*s && *n + 1 < cap) o[(*n)++] = *s++;
    if (*n < cap) o[*n] = 0;
}
static void pname(char *o, unsigned cap, const char *dir, const char *name) {
    unsigned n = 0; pcat(o, cap, &n, dir); pcat(o, cap, &n, name);
}
static void whyf(char *why, unsigned cap, const char *s, int e) {
    unsigned n = 0; pcat(why, cap, &n, s); pcat(why, cap, &n, " errno=");
    char t[12]; unsigned k = 0; unsigned v = (unsigned)e;
    if (!v) { if (n + 1 < cap) why[n++] = '0'; }
    while (v && k < sizeof t) { t[k++] = '0' + (v % 10); v /= 10; }
    while (k && n + 1 < cap) why[n++] = t[--k];
    if (n < cap) why[n] = 0;
}

/* Consume "armed" -> "armed.claimed". Every path is verified:
 *   1. rename; if that fails (e.g. EXDEV on /dev/shmem), fall back to
 *      write-marker + unlink — each step checked.
 *   2. After ANY path, "armed" must be verifiably absent AND
 *      "armed.claimed" present; otherwise the claim fails and the caller
 *      must not run any control work.
 */
int arm_claim(const struct arm_io *io, const char *dir, char *why, unsigned cap) {
    char a[160], c[160];
    pname(a, sizeof a, dir, "armed");
    pname(c, sizeof c, dir, "armed.claimed");
    if (!io->exists(a)) { whyf(why, cap, "arm absent", 0); return 0; }
    if (io->exists(c)) { whyf(why, cap, "claim exists already", 0); return 0; }
    if (io->rename(a, c) != 0) {
        /* rename unavailable: create claimed marker, then unlink armed */
        int fd = io->open(c, A_WRONLY | A_CREAT | A_TRUNC, 0666);
        if (fd < 0) { whyf(why, cap, "claim open", arm_errno(io)); return 0; }
        /* first line must stay "ws037": the package identifies owned arm
         * markers by content (our_arm), otherwise restore keeps strays */
        const char m[] = "ws037\nclaimed\n";
        long w = io->write(fd, m, sizeof m - 1);
        if (w != (long)(sizeof m - 1)) { io->close(fd); whyf(why, cap, "claim write", arm_errno(io)); return 0; }
        if (io->close(fd) != 0) { whyf(why, cap, "claim close", arm_errno(io)); return 0; }
        if (io->unlink(a) != 0) { whyf(why, cap, "claim unlink", arm_errno(io)); return 0; }
    }
    if (io->exists(a)) { whyf(why, cap, "armed still present", 0); return 0; }
    if (!io->exists(c)) { whyf(why, cap, "claimed missing", 0); return 0; }
    if (why && cap) why[0] = 0;
    return 1;
}

/* A leftover claimed = interrupted session (crash/reboot between claim and
 * retire). Retire it so the marker never re-fires; recovery does not depend
 * on whether a fresh armed exists — the rendezvous below validates armed
 * independently. No automatic rearm. */
int arm_recover(const struct arm_io *io, const char *dir) {
    char c[160], i[160];
    pname(c, sizeof c, dir, "armed.claimed");
    pname(i, sizeof i, dir, "armed.interrupted");
    if (!io->exists(c)) return 0;
    if (io->rename(c, i) != 0) {
        int fd = io->open(i, A_WRONLY | A_CREAT | A_TRUNC, 0666);
        if (fd >= 0) {
            const char m[] = "ws037\ninterrupted\n";
            io->write(fd, m, sizeof m - 1);
            io->close(fd);
        }
        if (io->unlink(c) != 0) return 0;
    }
    return !io->exists(c);
}

int arm_retire(const struct arm_io *io, const char *dir, const char *suffix) {
    char c[160], d[160];
    pname(c, sizeof c, dir, "armed.claimed");
    { unsigned n = 0; pcat(d, sizeof d, &n, dir); pcat(d, sizeof d, &n, "armed."); pcat(d, sizeof d, &n, suffix); }
    if (!io->exists(c)) return 1;
    if (io->rename(c, d) != 0) {
        /* no-rename fs (guest /dev/shmem EXDEV): write the label marker
         * first so the outcome survives, then consume the claim */
        int fd = io->open(d, A_WRONLY | A_CREAT | A_TRUNC, 0666);
        if (fd >= 0) {
            const char m[] = "ws037\nretired\n";
            io->write(fd, m, sizeof m - 1);
            io->close(fd);
        }
        if (io->unlink(c) != 0) return 0;
    }
    return !io->exists(c);
}

/* ---- WS-040 bounded boot/session rendezvous ---- */

static int arm_hex(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

/* Parse "navsd <hexnonce>" from an armed marker; nonce into out (cap>0).
 * Returns nonce length or 0 when content does not match the contract. */
static unsigned arm_nonce(const char *b, unsigned n, char *out, unsigned cap) {
    const char pfx[] = "navsd ";
    unsigned i;
    for (i = 0; pfx[i]; i++) if (i >= n || b[i] != pfx[i]) return 0;
    unsigned k = 0;
    while (i < n && arm_hex((unsigned char)b[i])) {
        if (k + 1 < cap) out[k] = b[i];
        k++; i++;
    }
    if (k == 0 || k + 1 >= cap) return 0;
    while (i < n && (b[i] == ' ' || b[i] == '\t')) i++;
    if (i < n && b[i] != '\n' && b[i] != '\r') return 0;
    out[k] = 0;
    return k;
}

int arm_poll(const struct arm_io *io, const char *dir, const char *shmem,
             char *why, unsigned cap) {
    char a[160], b[64], nonce[40], tok[200];
    pname(a, sizeof a, dir, "armed");
    if (!io->exists(a)) return ARM_POLL_ABSENT;
    int fd = io->open(a, A_RDONLY, 0);
    if (fd < 0) { whyf(why, cap, "armed open", arm_errno(io)); return ARM_POLL_FOREIGN; }
    long nr = io->read ? io->read(fd, b, (ARM_UL)(sizeof b - 1)) : -1;
    io->close(fd);
    if (nr <= 0) { whyf(why, cap, "armed read", nr < 0 ? arm_errno(io) : 0); return ARM_POLL_FOREIGN; }
    if (!arm_nonce(b, (unsigned)nr, nonce, sizeof nonce)) {
        if (why && cap) { unsigned zn = 0; why[0] = 0; pcat(why, cap, &zn, "armed foreign content"); }
        return ARM_POLL_FOREIGN;
    }
    unsigned tn = 0;
    pcat(tok, sizeof tok, &tn, shmem);
    pcat(tok, sizeof tok, &tn, "aidnav-");
    pcat(tok, sizeof tok, &tn, nonce);
    pcat(tok, sizeof tok, &tn, "-armed");
    if (io->exists(tok)) return ARM_POLL_VALID;
    whyf(why, cap, "volatile token absent", 0);
    return ARM_POLL_STALE;
}

int arm_stale(const struct arm_io *io, const char *dir) {
    char a[160], s[160];
    pname(a, sizeof a, dir, "armed");
    pname(s, sizeof s, dir, "armed.stale");
    if (!io->exists(a)) return 1;
    if (io->rename(a, s) != 0) {
        int fd = io->open(s, A_WRONLY | A_CREAT | A_TRUNC, 0666);
        if (fd >= 0) {
            const char m[] = "ws040\nstale\n";
            io->write(fd, m, sizeof m - 1);
            io->close(fd);
        }
        if (io->unlink(a) != 0) return 0;
    }
    return !io->exists(a);
}

int arm_wait(const struct arm_io *io, const char *dir, const char *shmem,
             unsigned wait_ms, unsigned poll_ms, int *clock_bad,
             char *why, unsigned cap) {
    ARM_UL t0 = io->now_ms ? io->now_ms() : 0;
    if (!io->now_ms || !io->ms_sleep) { whyf(why, cap, "no clock", 0); return ARM_WAIT_CLOCKFAIL; }
    for (;;) {
        int s = arm_poll(io, dir, shmem, why, cap);
        if (s != ARM_POLL_ABSENT) return s;
        if (clock_bad && *clock_bad) { whyf(why, cap, "clock", 0); return ARM_WAIT_CLOCKFAIL; }
        if (io->now_ms() - t0 >= wait_ms) { whyf(why, cap, "deadline", 0); return ARM_WAIT_EXPIRED; }
        if (io->ms_sleep(poll_ms) != 0) { whyf(why, cap, "sleep", arm_errno(io)); return ARM_WAIT_SLEEPFAIL; }
    }
}
