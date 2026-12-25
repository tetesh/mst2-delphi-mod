/* gfxclient — WS-036 native XSAL GfxStreamSink control client (QNX, freestanding).
 *
 * Separate process (its own SAL app/thread identity). Drives the recovered
 * original lifecycle (GFX_CONTROL_CONTRACT / registration table):
 *
 *   init -> queue -> Connect(0,1,0,0) -> correlated 0xCCE non-error
 *        -> setFGLayer(MAP)           -> correlated 0x321 Status
 *        -> RequestSync/DataRate Get  -> 0x400/0x402 {12 Status, 15 Error}
 *        -> session admission ("go" nonce) -> await txdone/deadline
 *        -> Disconnect(0,1)           -> exit
 *
 * Correlation (gfx_reply_matches): context (app<<16|thread) + source 34 +
 * function + registered op subset. Node/handle are NOT gates — the original
 * sends the factory-default address object (0xFFFF/0); owner-side routing is
 * delegated. Envelopes failing ctx are still logged as candidates (they prove
 * transport but never admit TX).
 *
 * TX admission: compile-gated by GFXC_ADMIT and additionally requires the
 * per-session nonce in env AAVIDEO_SESSION written by the preload at claim
 * time; the client writes it into "go" verbatim and the preload compares
 * bytes. A stale or foreign go file cannot open the stream. In the shipped
 * diagnostic build (GFXC_ADMIT=0) "go" is unreachable.
 *
 * Honest labels: a matched Connect response proves the return route carried
 * a correlated envelope back; it does NOT prove an AID window opened or that
 * video decoded — the physical photo is the criterion.
 *
 * Same file compiles for host tests: the io table is injected via
 * gfxc_inject(), and gfxc_fsm() runs synchronously without SAL threads.
 */
typedef unsigned U;
typedef unsigned short U16;
typedef unsigned char U8;
typedef unsigned long UL;

#include "gfx_codec.h"
#include "gfx_reply.h"
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
#include "gfx_control_priority.h"
#endif
#include "../../sender/src-mapped/live_map.h"
#include "../../sender/src-mapped/permanent_control.h"
#include "../../common/disconnect_ack.h"
#include "../../../common/bounded_ring.h"
extern int getpid(void);
extern int getppid(void);
#if defined(NAVSD_CLIENT)
#include "trace_ring.h"   /* WS-042: boundary/direction enums for ctrl-leg egress */
#endif

#if defined(NAV_FULL_IMAGE)
static void navsd_service_message(unsigned,const unsigned char*,unsigned);
static int navsd_abort_requested(void);
static unsigned navsd_abort_kind(void);       /* 0 none, 1 host abort, 2 leg expiry */
static unsigned navsd_leg_remaining_ms(void); /* profile stop_ms budget left */
static int navsd_video_lease_valid(void);
static int navsd_cm_accepted(void);
static int navsd_selection_permitted(void);
static int navsd_d6_forward_allowed(void);
static int navram_manual_current(void);
static int navsd_map_wait_allowed(void);
static void navsd_cleanup_begin(void);
static void navsd_cleanup_mode(void);
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
static void ns_owner_service(void);
static void ns_owner_notice(unsigned,const U8 *,unsigned);
static int ns_owner_before_ccf(int read_only);
static int ns_owner_ccf_unsubmitted(void);
static int ns_owner_allocator_reply(const U8 *,unsigned);
static void ns_owner_cm_remove_terminal(void);
static int ns_owner_raw_deallocate(const U8 *,unsigned);
static void ns_owner_bind_graph(void);
#endif
static void navram_poll(void);
static void navram_map_observed(void);
static void ns_permanent_playing(void);
#endif
/* ---- injectable io (libc + SAL) ---- */
struct gfxc_io {
    /* libc-ish */
    int   (*open)(const char *, int, ...);
    int   (*close)(int);
    long  (*read)(int, void *, UL);
    long  (*write)(int, const void *, UL);
    int   (*nanosleep)(const void *, void *);
    int   (*clock_gettime)(int, void *);
    int   (*unlink)(const char *);
    int   (*rename)(const char *, const char *);
    char *(*getenv)(const char *);
    int  *(*errno_ptr)(void);
    /* XSAL (resolved by dlopen on target, injected on host) */
    int   (*sal_init)(void *cfg);
    void  (*sal_get_config)(void *cfg);
    U     (*sal_app)(void);
    U     (*sal_thread)(void);
    int   (*sal_send)(U app, U thread, U event, const void *buf, U len);
    void *(*sal_recv)(U timeout_ms);
    int   (*sal_queue)(U, U, U, U);
    int   (*sal_stat_queue)(int app, void *out);   /* optional: NULL if absent */
};
static struct gfxc_io g;
void gfxc_inject(const struct gfxc_io *io) { g = *io; }

/* QNX open flags */
#define Q_RDONLY  0x0000
#define Q_WRONLY  0x0001
#define Q_CREAT   0x0100
#define Q_TRUNC   0x0200
#define Q_APPEND  0x0008

/* QNX target ABI: CLOCK_MONOTONIC=2 (R3-verified; id=1 is CLOCK_SOFTTIME) */
#define GFXC_CLOCK_MONOTONIC 2

/* owner Most ingress (proven original sender args: NATIVE_IPC_ROUTE_RESULT) */
#define MOST_APP    34u
#define MOST_THREAD 7u
#define CTRL_EVENT  1435u

/* local result codes (also written into ctrl_result.txt) */
#define GFXC_OK            0
#define GFXC_INIT_FAIL     10
#define GFXC_APP_OCCUPIED  11
#define GFXC_QUEUE_FAIL    12
#define GFXC_IDENTITY_BAD  13
#define GFXC_DLOPEN_FAIL   14   /* libXSAL.so not found in search path */
#define GFXC_DLSYM_FAIL    15   /* lib found, required symbol missing */
#define GFXC_THREAD_FAIL   16   /* SAL_Create_Thread returned 0xffffffff */
#define GFXC_FSM_STALLED   17   /* managed thread never completed the FSM */
#define GFXC_SEND_FAIL     20
#define GFXC_REG_NOREPLY   28   /* F0/F00 registration produced no reply */
#define GFXC_REG_ERROR     29   /* registration reply carried result != 0 */
#define GFXC_LAYER_NOREPLY 30
#define GFXC_LAYER_ERROR   32   /* 0x321 op15 error-class response */
#define GFXC_CONN_NOREPLY  33   /* Connect produced no registered response */
#define GFXC_CONN_ERROR    34   /* 0xCCE op9 error-class response */
#define GFXC_CLOCK_DEAD    40
#define GFXC_DONE          50   /* lifecycle completed (admitted or observed) */

/* bounds */
#define LAYER_WAIT_MS   8000u
#define D6_SETTLE_MS    1500u
#define D6_REG_NOTICE_MS 1250u
#define REG_WAIT_MS     8000u
#define PROBE_WAIT_MS   2000u
#define CONN_WAIT_MS    8000u
#define DISC_WAIT_MS    1500u
/* A replacement child starts at a later source generation. Reserve a
 * disjoint range for each one, including its cleanup methods. */
#define D6_METHODS_PER_GENERATION 4u
#define D6_MAX_TAG_GENERATION (0xffffu / D6_METHODS_PER_GENERATION)
/* R1-1: NAVSD session worst case is ~160s (3x3s regs + 30s alloc +
 * 15s late window + 60s hold + 30s release + 15s release-late +
 * drains). The supervisor deadline must provably exceed it so expiry
 * can never fire mid-lease. */
#if defined(NAVSOURCE_CLIENT)||defined(NAVSD_CLIENT)
#define SESSION_DEAD_MS 170000u
#else
#define SESSION_DEAD_MS 45000u
#endif
#define RECV_SLICE_MS   250u
#define MAX_LOG         400u

/* WS-050/r6 TX contract: admission, wait and revocation accept ONLY a
 * correlated current-session DataRate2. Rate1 no longer admits (r5 LAB
 * allowed it) and an observed drop to Rate0 OR Rate1 mid-TX pauses new
 * submits; resumption requires a newly correlated Rate2 in the same
 * session. Permanent video waits for the sender to establish a fresh
 * slate boundary. The finite clip retains its bounded byte-zero restart.
 * The compile-time LAB flag stays defined (=1) ONLY because the
 * nav_ram_binding.inc HMI-ready watchdog (2500ms after GO) is gated on
 * it; the flag no longer relaxes the rate predicate. No runtime switch. */
#ifndef AIDNAV_LAB_REDUCED_BOOTSTRAP
#define AIDNAV_LAB_REDUCED_BOOTSTRAP 0
#endif
#if AIDNAV_LAB_REDUCED_BOOTSTRAP != 0 && AIDNAV_LAB_REDUCED_BOOTSTRAP != 1
#error AIDNAV_LAB_REDUCED_BOOTSTRAP_must_be_0_or_1
#endif
static int rate_allows_tx(unsigned value){
 return value==2;
}
#define RATE2_WAIT_MS    12000u  /* bounded window to reach correlated Rate2 */
#define RATE_OBS_MS      4000u   /* post-admission rate observation cadence */
#define RATE_OBS_WAIT_MS 1200u   /* per-Get reply window (wait + observe) */
#define PERM_RATE_OBS_MS 5000u   /* playing permanent leg */
#define PERM_RATE_RECHECK_MS 500u
#define PERM_RATE_MISSES 3u
#define PERM_RATE_FRESH_MS 13200u /* independent of scheduling or missed Gets */
#define TX_HOLD_MS       60000u  /* bounded live window after network admission */
#define POSTTX_RESERVE_MS 8000u  /* post-TX probes + disconnect + unreg tail */

/* tx_terminal codes (video_result.txt, name strings below) */
#define TT_NONE        0u
#define TT_RATE_NOT_2  1u   /* window expired, last valid value <2 */
#define TT_RATE_SILENT 2u   /* no valid correlated reply in the window */
#define TT_BUDGET      3u   /* INSUFFICIENT_TX_BUDGET */
#define TT_DONE        4u   /* hold ended (txdone/deadline) — normal */
#define TT_REV_RATE    5u
#define TT_REV_ABORT   6u
#define TT_REV_LEASE   7u
#define TT_REV_EXPIRY  8u
#define TT_REV_SELECTION 10u /* user/default selected a non-video presentation */
#define TT_REV_RATE_SILENCE 11u /* three fully elapsed confirmed Get attempts */
#define TT_REV_RATE_STALE 12u /* last positive status exceeded its validity */
#define TT_DENIED      9u   /* another gate refused (lease/cm/hmi/nonce) */
static const char *tt_name(unsigned t) {
    switch (t) {
    case TT_RATE_NOT_2: return "rate_not_2";
    case TT_RATE_SILENT: return "rate_silent";
    case TT_BUDGET: return "insufficient_tx_budget";
    case TT_DONE: return "done";
    case TT_REV_RATE: return "revoked_rate";
    case TT_REV_ABORT: return "revoked_abort";
    case TT_REV_LEASE: return "revoked_lease";
    case TT_REV_EXPIRY: return "revoked_expiry";
    case TT_DENIED: return "denied";
    case TT_REV_SELECTION: return "revoked_selection";
    case TT_REV_RATE_SILENCE: return "revoked_rate_silence";
    case TT_REV_RATE_STALE: return "revoked_rate_stale";
    default: return "none";
    }
}

/* reply op classes (registration table): */
#define OP_ERROR_PROP 15u   /* 0x321/0x400/0x402 error-class */
#define OP_STATUS     12u   /* property Status response */
#define OP_ERR_METH   9u    /* 0xCCE/0xCCF error-class */

static char g_dir[384] = "/extbin/aavideo/";
static const char *ppath(const char *name) {
    /* rotating buffers: up to 4 paths live at once (publish paths) */
    static char bufs[4][448]; static int sel = 0;
    char *b = bufs[sel]; sel = (sel + 1) & 3;
    unsigned n = 0; const char *p = g_dir;
    while (*p && n < sizeof(bufs[0]) - 40) b[n++] = *p++;
    while (*name && n < sizeof(bufs[0]) - 2) b[n++] = *name++;
    b[n] = 0;
    return b;
}
#define F_SESSION  ppath("session.txt")
#define F_RESULT   ppath("ctrl_result.txt")
#define F_GO       ppath("go")
#define F_PAUSE    ppath("pause")
#define F_FAIL     ppath("ctrl_fail")
#define F_TXDONE   ppath("txdone")

static int g_clock_bad, g_clock_errno;
static int errno_get(void) { int *p = g.errno_ptr ? g.errno_ptr() : (int *)0; return p ? *p : 0; }
#include "nav_monotonic.h"
static uint64_t monotonic_ms(void) {
    uint64_t ms;
    if (!nav_monotonic_read(g.clock_gettime,&ms)) {
        g_clock_bad = 1; g_clock_errno = errno_get(); return 0;
    }
    return ms;
}
static unsigned now_ms(void) { return (unsigned)monotonic_ms(); }
__attribute__((unused))
static int ms_sleep(unsigned ms) {
    struct { long s; long ns; } r = { (long)(ms / 1000u), (long)(ms % 1000u) * 1000000l };
    return g.nanosleep(&r, 0);
}
static int file_exists(const char *p) {
    int fd = g.open(p, Q_RDONLY);
    if (fd < 0) return 0;
    g.close(fd); return 1;
}

/* ---- tiny formatting (bounded, see cat_* below) ---- */

/* Bounded append helpers — every writer checks remaining room; strings are
 * truncated at capacity, never overflowed (R1-2). */
static void cat_ch(char *o, unsigned cap, unsigned *n, char c) {
    if (*n + 1 < cap) o[(*n)++] = c;
}
static void cat_str(char *o, unsigned cap, unsigned *n, const char *s) {
    while (*s && *n + 1 < cap) o[(*n)++] = *s++;
}
static void cat_u(char *o, unsigned cap, unsigned *n, unsigned v) {
    char t[12]; unsigned k = 0;
    if (!v) { cat_ch(o, cap, n, '0'); return; }
    while (v && k < sizeof t) { t[k++] = '0' + (v % 10); v /= 10; }
    while (k) cat_ch(o, cap, n, t[--k]);
}
static void cat_x(char *o, unsigned cap, unsigned *n, unsigned v) {
    char t[10]; unsigned k = 0;
    t[k++]='0'; t[k++]='x';
    for (int i = 7; i >= 0; i--) { unsigned d=(v>>(4*i))&0xf; t[k++]= d<10?'0'+d:'a'+d-10; }
    for (unsigned i = 0; i < k; i++) cat_ch(o, cap, n, t[i]);
}
/* hex bytes, bounded by remaining room (whole bytes only) */
static void cat_hex(char *o, unsigned cap, unsigned *n, const U8 *p, unsigned len) {
    if (!p) return;
    unsigned max = (cap > *n + 1) ? (cap - *n - 1) / 2 : 0;
    if (len > max) len = max;
    for (unsigned i = 0; i < len; i++) {
        U8 b = p[i];
        o[(*n)++] = (b>>4) < 10 ? '0'+(b>>4) : 'a'+(b>>4)-10;
        o[(*n)++] = (b&15) < 10 ? '0'+(b&15) : 'a'+(b&15)-10;
    }
}

static unsigned g_lines;
static int perm_enabled;
static void slog(const char *a, unsigned v1, const char *b, unsigned v2) {
    if (g_lines >= MAX_LOG) return;
    char ln[192]; unsigned n = 0;
    cat_u(ln, sizeof ln, &n, now_ms()); cat_ch(ln, sizeof ln, &n, ' ');
    cat_str(ln, sizeof ln, &n, a);
    if (v1 != 0xffffffffu) { cat_ch(ln, sizeof ln, &n, ' '); cat_x(ln, sizeof ln, &n, v1); }
    if (b) {
        cat_ch(ln, sizeof ln, &n, ' '); cat_str(ln, sizeof ln, &n, b);
        cat_ch(ln, sizeof ln, &n, ' '); cat_x(ln, sizeof ln, &n, v2);
    }
    cat_ch(ln, sizeof ln, &n, '\n');
    ln[n] = 0;
    if (perm_enabled) {
        aa_perm_append_line(F_SESSION, ln, n, MAX_LOG * sizeof(ln));
        ++g_lines;
        return;
    }
    int fd = g.open(F_SESSION, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
    if (fd >= 0) { g.write(fd, ln, n); g.close(fd); }
    g_lines++;
}
/* Bounded one-shot envelope dump line builder. */
static unsigned env_line(char *hb, unsigned cap, const char *tag,
                         const struct gfx_view *ev, const U8 *payload, U len) {
    unsigned k = 0;
    cat_str(hb, cap, &k, tag);
    if (ev) {
        cat_str(hb, cap, &k, " fn");   cat_x(hb, cap, &k, ev->function);
        cat_str(hb, cap, &k, " op");   cat_x(hb, cap, &k, ev->operation);
        cat_str(hb, cap, &k, " node"); cat_x(hb, cap, &k, ev->node);
        cat_str(hb, cap, &k, " hdl");  cat_x(hb, cap, &k, ev->handle);
        cat_str(hb, cap, &k, " pl");   cat_hex(hb, cap, &k, ev->payload, ev->payload_len);
    } else {
        cat_str(hb, cap, &k, " hex");  cat_hex(hb, cap, &k, payload, len);
    }
    hb[k < cap ? k : cap - 1] = 0;
    return k;
}
static void diag_done(void) {
    /* session-concluded marker: separates "FSM finished, marker exists" from
     * a crashed/killed client. Never admits TX. */
    int fd = g.open(ppath("diag_done"), Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
    if (fd >= 0) { g.write(fd, "diag_done\n", 10); g.close(fd); }
}
static void result_write(int rc, unsigned matched, unsigned err) {
    char b[192]; unsigned n = 0;
    cat_str(b, sizeof b, &n, "rc="); cat_u(b, sizeof b, &n, (unsigned)rc);
    cat_str(b, sizeof b, &n, " matched="); cat_u(b, sizeof b, &n, matched);
    cat_str(b, sizeof b, &n, " error_op="); cat_u(b, sizeof b, &n, err);
    cat_str(b, sizeof b, &n, " clock_bad="); cat_u(b, sizeof b, &n, g_clock_bad ? 1u : 0u);
    cat_str(b, sizeof b, &n, " clock_errno="); cat_u(b, sizeof b, &n, (unsigned)g_clock_errno);
    cat_ch(b, sizeof b, &n, '\n'); b[n] = 0;
    int fd = g.open(F_RESULT, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
    if (fd >= 0) { g.write(fd, b, n); g.close(fd); }
    if (rc != GFXC_DONE) {
        fd = g.open(F_FAIL, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
        if (fd >= 0) { g.write(fd, b, n); g.close(fd); }
    }
    diag_done();
}
/* TX admission — "go" authorizes the worker's stream. Session-scoped:
 * written ONLY when (a) a correlated non-error Connect response arrived,
 * (b) the build has GFXC_ADMIT=1, and (c) the env carries the per-session
 * nonce the preload minted at claim time. The nonce is written into "go"
 * verbatim; the preload verifies bytes before any TX. A stale go from an
 * earlier session carries a dead nonce and never re-admits. */
static int g_admitted;
static unsigned g_tx_active;
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
static unsigned g_control_rx_ms, g_control_rx_max_ms, g_control_work_max_ms;
static unsigned g_control_rx_returned_at;
#endif
static unsigned g_paused,g_pause_at,g_resumes;
static unsigned g_tx_terminal,g_rev;
static struct aa_perm_mapping perm_control;
static uint64_t perm_boot;
static uint32_t perm_parent, perm_self, perm_generation;
static unsigned perm_client_loop_at;
/* perm_drained is the revocation latch. Only perm_cleanup_route authorizes
 * lower cleanup mutation. The two are deliberately independent. */
static unsigned perm_cleanup_unknown, perm_drained, perm_d6_unsettled, perm_cleanup_only;
static unsigned perm_orphan;
static uint32_t perm_command_stamp;
static uint32_t perm_playing_stamp, perm_rate_at;
static uint32_t perm_view_epoch;
static enum aa_perm_gate perm_command(struct aa_perm_value *command) {
    struct aa_perm_page *page = perm_control.page;
    if (!aa_perm_matches(page, perm_boot, perm_parent) ||
        aa_perm_get(&page->child_pid) != perm_self ||
        (uint32_t)getppid() != perm_parent)
        return AA_PERM_DENY;
    int stable = aa_perm_read(&page->command, command);
    uint32_t now = now_ms();
    if (g_clock_bad) return AA_PERM_DENY;
    if (!stable)
        return aa_perm_fresh(now, perm_command_stamp, AA_PERM_PARENT_TTL_MS)
            ? AA_PERM_RETRY : AA_PERM_DENY;
    if (!aa_perm_fresh(now, command->stamp_ms, AA_PERM_PARENT_TTL_MS))
        return AA_PERM_DENY;
    perm_command_stamp = command->stamp_ms;
    return AA_PERM_ALLOW;
}
static void perm_publish(enum aa_perm_phase phase, unsigned detail) {
    aa_perm_write(&perm_control.page->reply,
                  (struct aa_perm_value){perm_generation, phase, now_ms(), detail});
}
/* The SAL thread reports only returned receive slices. Do not refresh
 * PLAYING authority or any phase or mutation record here. */
static void *perm_client_receive(unsigned slice) {
    void *message = g.sal_recv(slice);
    if (!perm_enabled || g_clock_bad || !perm_generation) return message;
    struct aa_perm_page *page = perm_control.page;
    if (!aa_perm_matches(page, perm_boot, perm_parent) ||
        aa_perm_get(&page->child_pid) != perm_self) return message;
    struct aa_perm_value reply;
    if (!aa_perm_read(&page->reply, &reply) || reply.generation != perm_generation ||
        (reply.state != AA_PERM_NEGOTIATING && reply.state != AA_PERM_REVOKED)) return message;
    /* A diagnostic read failure must not latch the FSM clock error. */
    uint64_t sampled;
    if (!nav_monotonic_read(g.clock_gettime, &sampled)) return message;
    unsigned now = (unsigned)sampled;
    if (!now || (perm_client_loop_at && (int32_t)(now - perm_client_loop_at) < 1000)) return message;
    aa_perm_put(&page->child_loop_ms, now);
    perm_client_loop_at = now;
    return message;
}
static void perm_publish_live(unsigned now) {
    perm_playing_stamp = now;
    aa_perm_write(&perm_control.page->reply,
                  (struct aa_perm_value){perm_generation, g_paused ? AA_PERM_PAUSED : AA_PERM_PLAYING,
                                         now, perm_view_epoch});
}
static enum aa_perm_gate perm_leg_command(void) {
    struct aa_perm_value command;
    enum aa_perm_gate gate = perm_command(&command);
    if (gate == AA_PERM_ALLOW &&
        (command.generation != perm_generation || command.state != AA_PERM_ROUTE))
        return AA_PERM_DENY;
    return gate;
}
static int perm_stopping(void) {
    return perm_generation && perm_leg_command() == AA_PERM_DENY;
}
static int perm_wait_forward(void) {
    /* An in-progress publication cannot authorize new native work.
     * Poll only the snapshot, so we never consume a pending SAL reply here. */
    for (unsigned i = 0; i <= AA_PERM_PARENT_TTL_MS / 2u; ++i) {
        enum aa_perm_gate gate = perm_leg_command();
        if (gate != AA_PERM_RETRY) return gate == AA_PERM_ALLOW;
        if (ms_sleep(2) != 0) break;
    }
    return 0;
}
static int perm_cleanup_route(void) {
    if (!perm_enabled) return 1;
    struct aa_perm_value command;
    return !perm_orphan && perm_command(&command) == AA_PERM_ALLOW &&
           command.generation == perm_generation &&
           (command.state & AA_PERM_ROUTE) && aa_perm_drain_proven(command.state);
}
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
static int perm_cancel_route(void) {
    struct aa_perm_value command;
    return perm_enabled && !perm_orphan && perm_drained &&
           perm_command(&command) == AA_PERM_ALLOW &&
           command.generation == perm_generation &&
           (command.state & ~AA_PERM_SHUTDOWN) ==
               (AA_PERM_ROUTE | AA_PERM_REVOKE | AA_PERM_TXDONE | AA_PERM_CANCEL_OWN) &&
           aa_perm_get(&perm_control.page->tx_drained_generation) == perm_generation;
}
#endif
static int tx_is_done(void) {
    if (!perm_enabled) return file_exists(F_TXDONE);
    struct aa_perm_value command;
    return perm_command(&command) == AA_PERM_ALLOW && command.generation == perm_generation &&
           aa_perm_drain_proven(command.state);
}
/* Revoke first, then let the sender stop submitting and observe the
 * bounded driver drain before removing our D6 connection. */
static void perm_wait_tx(void);

static void navram_ready_diagnostic(unsigned now);
#if defined(NAVSD_CLIENT)
static void ns_trace_admit(unsigned kind);   /* WS-042: admission trace (nav_sd_probe) */
static int navsd_hmi_confirmed(void);
static int navsd_hmi_playing(void);
static void ns_trace(uint8_t bnd,uint8_t dir,const U8*p,unsigned n,uint8_t result);
#endif
/* New pause markers have explicit ownership. Foreign/malformed files are
 * terminal controls, never cleanup targets belonging to this worker. */
static int control_marker_state(const char *path) {
    char *nonce=g.getenv("AAVIDEO_SESSION"),b[72];unsigned n=0;
    if(!nonce)return -1;
    while(nonce[n]&&n<sizeof(b)-2)n++;
    if(n<4||nonce[n])return -1;
    int fd=g.open(path,Q_RDONLY);
    if(fd<0)return errno_get()==2?0:-1;
    long got=g.read(fd,b,sizeof b);int closed=g.close(fd);
    if(closed||got!=(long)(n+1)||b[n]!='\n')return -1;
    for(unsigned i=0;i<n;i++)if(b[i]!=nonce[i])return -1;
    return 1;
}
static struct aa_map_handle g_live_map;
static enum aa_map_state g_published_control;

static int mapped_publish(enum aa_map_state state) {
    if (!aa_map_publish(g_live_map.record, (unsigned)getpid(), state, aa_map_now())) {
        aa_map_stop(g_live_map.record);
        return 0;
    }
    g_published_control = state;
    return 1;
}

static int pause_marker_state(void) {
    if (perm_enabled) return 0;
    if (g_live_map.record) return g_published_control == AA_MAP_PAUSE;
    return control_marker_state(F_PAUSE);
}

static void clear_own_go(void) {
    if (perm_enabled) {
        if (perm_generation && g_tx_active)
            perm_publish(AA_PERM_REVOKED, g_rev);
        g_tx_active = 0;
        return;
    }
    if (g_live_map.record) {
        /* The batch reset also clears the old GO before negotiation. An
         * untouched shared channel must remain EMPTY through that reset. */
        if (g_published_control == AA_MAP_GO || g_published_control == AA_MAP_PAUSE)
            mapped_publish(AA_MAP_REVOKED);
    } else if (control_marker_state(F_GO) == 1) g.unlink(F_GO);
}

static void clear_own_pause(void) {
    if (perm_enabled || g_live_map.record) return;
    int state=pause_marker_state();
    if(state==1)g.unlink(F_PAUSE);
    else if(state<0)slog("PAUSE_FOREIGN_PRESERVED",0,0,0);
}
static void admit_go(void) {
#if GFXC_ADMIT
#if defined(AIDNAV_REQUIRE_HMI_READY) && AIDNAV_REQUIRE_HMI_READY
    if(!navsd_hmi_confirmed()){
        slog("TX_DENIED_HMI_NOT_READY",0,0,0);
        ns_trace_admit(TRC_ADMIT_DENIED);
        return;
    }
#endif
#if defined(NAV_FULL_IMAGE)
    /* WS-041 live-session gate: TX permission requires (a) a live owned
     * lease — never the post-release latched flag (R15 prohibited), and
     * (b) a CM-accepted BuildConnection (nr_state.flags&2 — a correlated
     * op13 echo of our senderHandle+CD/D6 pair, only settable while the
     * navram machinery is live). Historical ownership or readiness alone
     * is not a session. */
    if(!navsd_selection_permitted()){
        slog("TX_DENIED_SELECTION",0,0,0);
        ns_trace_admit(TRC_ADMIT_DENIED);
        return;
    }
    if(!navsd_video_lease_valid()||!navsd_cm_accepted()){
#if defined(NAVSD_CLIENT)
        ns_trace_admit(TRC_ADMIT_DENIED);   /* gate refused — a failure,
                                               * not a revocation */
#endif
        return;
    }
    if(navsd_abort_requested()){
#if defined(NAVSD_CLIENT)
        ns_trace_admit(TRC_ADMIT_DENIED);
#endif
        return;
    }
#endif
#if defined(NAV_FULL_IMAGE) && defined(NAVSD_CLIENT)
    if (perm_enabled) {
        if (!g_clock_bad && !perm_drained && perm_wait_forward() &&
            navram_manual_current() && navsd_hmi_confirmed() &&
            navsd_selection_permitted() && !navsd_abort_requested()) {
            unsigned now = now_ms();
            if (g_clock_bad || !aa_perm_fresh(now, perm_rate_at,
                                              PERM_RATE_FRESH_MS)) return;
            perm_publish_live(now);
            g_admitted = g_tx_active = 1;
            ns_trace_admit(TRC_ADMIT_GRANTED);
        }
        return;
    }
#endif
    if (!g_live_map.record && control_marker_state(F_GO) < 0) {
        slog("ADMIT_FOREIGN_GO_DENIED", 0, 0, 0);
        return;
    }
    int pause_state=pause_marker_state();
    if(g_paused ? pause_state!=1 : pause_state!=0){slog("ADMIT_PAUSE_CONTROL_DENIED",pause_state,0,0);return;}
    char *nonce = g.getenv("AAVIDEO_SESSION");
    if (!nonce || !nonce[0] || !nonce[1] || !nonce[2] || !nonce[3]) {
        slog("admit no session nonce", 0, 0, 0);
#if defined(NAVSD_CLIENT)
        ns_trace_admit(TRC_ADMIT_DENIED);
#endif
        return;
    }
    if (g_live_map.record) {
        if (g_clock_bad) { aa_map_stop(g_live_map.record); return; }
        /* During resume, PAUSE remains authoritative until the complete
         * second set of policy checks accepts a new GO below. */
        if (!g_paused && !mapped_publish(AA_MAP_GO)) return;
#if defined(NAV_FULL_IMAGE)
        if (navsd_abort_requested()) { clear_own_go(); return; }
#endif
        g_admitted = 1;
        g_tx_active = 1;
#if defined(NAVSD_CLIENT)
        ns_trace_admit(TRC_ADMIT_GRANTED);
#endif
        return;
    }
    char b[72]; unsigned n = 0;
    while (nonce[n] && n < sizeof(b) - 2) { b[n] = (char)nonce[n]; n++; }
    if (nonce[n]) return;
    b[n++] = '\n';
    /* publish atomically: the worker polls `go` every ~250 ms — a direct
     * O_TRUNC+write leaves a window where an empty file reads as a
     * foreign marker and the arm attempt is destroyed. go.tmp+rename
     * closes that race; write result is checked and a post-write abort
     * revokes the marker immediately. */
    int fd = g.open(ppath("go.tmp"), Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
    if (fd >= 0) {
        int w = g.write(fd, b, n); int closed=g.close(fd);
        if (w == (int)n && !closed && g.rename(ppath("go.tmp"), F_GO) == 0) {
#if defined(NAVSD_CLIENT)
            ns_trace_admit(TRC_ADMIT_GRANTED);
#endif
#if defined(NAV_FULL_IMAGE)
            if (navsd_abort_requested()) { clear_own_go(); return; }
#endif
            g_admitted = 1; g_tx_active=1; slog("admitted go nonce len", n - 1, 0, 0);
        } else { g.unlink(ppath("go.tmp")); slog("admit go write fail", w, 0, 0);
#if defined(NAVSD_CLIENT)
            ns_trace_admit(TRC_ADMIT_DENIED);
#endif
        }
    } else { slog("admit go write fail", -1, 0, 0);
#if defined(NAVSD_CLIENT)
        ns_trace_admit(TRC_ADMIT_DENIED);
#endif
    }
#endif
}

/* Session-valid pause is published before GO is withdrawn. The worker reads
 * pause first, so the publication overlap cannot authorize another block. */
static int pause_media(void) {
    if (perm_enabled) {
        if (g_paused) return 1;
        if (perm_view_epoch == UINT32_MAX || !g_admitted) return 0;
        unsigned now = now_ms();
        if (g_clock_bad) return 0;
        ++perm_view_epoch;
        g_paused = 1;
        g_pause_at = now;
        perm_publish_live(now);
        return 1;
    }
    if (g_paused) return pause_marker_state()==1;
    if (!g_admitted || g_resumes || pause_marker_state()!=0) return 0;
    if (g_live_map.record) {
        if (!mapped_publish(AA_MAP_PAUSE)) return 0;
        g_paused = 1;
        g_pause_at = now_ms();
        slog("MEDIA_PAUSE", g_pause_at, "resume_count", g_resumes);
        ns_trace_admit(TRC_ADMIT_REVOKED);
        navram_ready_diagnostic(g_pause_at);
        return 1;
    }
    char *nonce = g.getenv("AAVIDEO_SESSION"); char b[72]; unsigned n=0;
    if (!nonce) return 0;
    while(nonce[n] && n < sizeof(b)-2){b[n]=nonce[n];n++;}
    if(n<4 || nonce[n]) return 0;
    b[n++]='\n';
    int fd=g.open(ppath("pause.tmp"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);
    if(fd<0)return 0;
    int count=g.write(fd,b,n);int closed=g.close(fd);
    if(count!=(int)n || closed || g.rename(ppath("pause.tmp"),F_PAUSE)!=0){g.unlink(ppath("pause.tmp"));return 0;}
    g_paused=1;g_pause_at=now_ms();clear_own_go();
    slog("MEDIA_PAUSE",g_pause_at,"resume_count",g_resumes);
    ns_trace_admit(TRC_ADMIT_REVOKED);
    navram_ready_diagnostic(g_pause_at);
    return 1;
}
static void media_revoke(unsigned reason) {
    g_rev=reason;clear_own_go();g_tx_active=0;clear_own_pause();
}

/* ---- SAL message view ----
 * Target (32-bit QNX ARM, proven in native-client-probe):
 *   +4 len(U)  +8 payload ptr(4B)  +12 event(U)  +18 source(u8)
 * Host (64-bit test builds): pointer is 8B, so event/source shift:
 *   +4 len(U)  +8 payload ptr(8B)  +16 event(U)  +24 source(u8)
 */
struct msg_view { U event, len, source; const U8 *payload; };
static int msg_read(void *m, struct msg_view *v) {
    if (!m) return 0;
#if defined(__LP64__) || defined(_WIN64)
    v->event   = *(U*)((char*)m + 16);
    v->len     = *(U*)((char*)m + 4);
    v->payload = *(const U8**)((char*)m + 8);
    v->source  = *((U8*)m + 24);
#else
    v->event   = *(U*)((char*)m + 12);
    v->len     = *(U*)((char*)m + 4);
    v->payload = *(const U8**)((char*)m + 8);
    v->source  = *((U8*)m + 18);
#endif
    return 1;
}

/* ---- FSM: original lifecycle with registered per-fn reply ops ---- */
static unsigned g_app, g_thread;
static struct gfx_address g_addr;
static uint32_t g_ctx;
static unsigned g_registered;
/* Destination SAL endpoint + expected reply source. Defaults: owner Most
 * ingress app34/thread7. AAVIDEO_DST overrides exist ONLY for the isolated
 * fixture stand (gfxsink on a non-34 app); production never sets them, so
 * the shipped behavior is fixed to the proven 34/7/34 contract. */
static unsigned g_dst_app = MOST_APP, g_dst_thread = MOST_THREAD;

/* WS-039 branch target: 0xd6 = GfxStreamSink control (no remote D6 provider
 * was observed in the R4 capture window — expected NOREPLY, kept as the
 * image-capable leg); 0xd8 = PictureServer probe (a D8 dispatcher
 * notification was observed on the ring from SAL ctx app100/thread1 —
 * whether a routable remote provider stands behind it is exactly what this
 * leg measures). AAVIDEO_FB: "214"/"d6", "216"/"d8", or "both" — both runs
 * the full d6 lifecycle first, then the bounded d8 probe leg. */
static unsigned g_fb = 0xd6;
static int g_rc;   /* FSM outcome recorded by leg functions */
static int do_register(unsigned *matched_io, int last);
static int d6_control_leg(unsigned *matched_io, unsigned *last_err_io, int last);
static int ps_probe_leg(unsigned *matched_io);

struct req {
    uint16_t fn;
    struct gfx_pending pend;
    unsigned matched;            /* gfx_reply_matches hits */
    unsigned wait_expired, rate_silence_exhausted, rate_confirmed;
    unsigned terminal_seen, method_progress;
    unsigned rate_count,rate_first,rate_last,rate_seen2,rate_sequence;
    unsigned map_retry_veto; /* sticky: 1 clock, 2 abort, 4 lease loss, 8 CM loss */
    unsigned map_retry_peer, map_repeated;
    unsigned n_env;              /* well-formed 1435 envelopes seen */
    unsigned n_cand;             /* well-formed, ctx != ours (foreign ctx) */
    unsigned n_reject;           /* our ctx+src but field/op correlation failed */
    unsigned last_op, last_fn;   /* diagnostics of the last addressed envelope */
    uint8_t  last_pl;            /* first payload byte of last addressed env */
    /* Transaction outcome — STRICTLY matched replies only. Sticky: an
     * addressed-but-unmatched envelope may update last_* diagnostics but
     * can NEVER erase a recorded match or error (P1 fix: a foreign-fn
     * envelope in the same batch must not overwrite a matched error). */
    unsigned m_first_op, m_first_fn;
    unsigned m_first_node, m_first_handle, m_first_instance;
    unsigned m_first_len; /* first matched reply (diagnostics) */
    uint8_t  m_first_pl;
    uint8_t  m_pl[4];                /* first matched payload bytes (reg result) */
    unsigned e_seen;             /* a matched error-class op was observed */
    unsigned e_op, e_fn;         /* first matched error op/fn */
    uint8_t  e_pl;
    unsigned method_old_ack;
    unsigned registration_notices;
};
static void permanent_settle_d6(struct req *request);

/* WS-050 session-scoped DataRate journal. Reset at every leg entry; ONLY
 * replies that pass gfx_reply_matches (our ctx + source 34 + pending fn +
 * registered op) update it — a foreign-context, stale or older-session
 * value can never satisfy the gate. first/last stay 0xff until a valid
 * op12 len1 Status lands. */
static struct { unsigned first, last, seen2, gets; } g_rj;
static unsigned g_rate_sequence,g_rate_zero_sequence,g_rate_positive_sequence,g_rate_veto;

static unsigned g_post_a[2], g_post_m[2], g_post_v[2]; /* sync,rate post-TX */
/* WS-050 review P1: session peer = the node/handle OBSERVED on the
 * matched Connect ack of this leg — never a guessed constant. Once
 * armed, every subsequent fblock-0xd6 reply must carry the same peer
 * address; a foreign node/handle is rejected before it can feed the
 * journal or satisfy Rate2 (independent of the ctx/source/fn/op gates). */
static unsigned g_peer_ok;
static uint16_t g_peer_node, g_peer_handle;
static void rate_journal_reset(void) {
    g_rj.first = g_rj.last = 0xff; g_rj.seen2 = g_rj.gets = 0;
    g_tx_terminal = TT_NONE; g_rev = 0; g_paused=g_pause_at=g_resumes=g_tx_active=0;
    g_rate_sequence=g_rate_zero_sequence=g_rate_positive_sequence=g_rate_veto=0;
    g_peer_ok = 0; g_peer_node = g_peer_handle = 0xffff;
    g_post_a[0] = g_post_a[1] = g_post_m[0] = g_post_m[1] = 0;
    g_post_v[0] = g_post_v[1] = 0;
}
static void rate_note(const struct req *r) {
    /* Observation order belongs to each matched status, never m_first_pl.
     * An error/invalid batch keeps truthful observations but latches a
     * separate leg-wide admission veto that no later positive can clear. */
    if(r->rate_count){
        if(g_rj.first==0xff)g_rj.first=r->rate_first;
        if(g_rj.last!=r->rate_last)slog("rate transition",g_rj.last,"to",r->rate_last);
        g_rj.last=r->rate_last;if(r->rate_seen2)g_rj.seen2=1;
    }
}

enum { CTRL_SEND_UNKNOWN = -3, CTRL_SEND_BLOCKED = -2, D6_AUTHORITY_WAIT_MS = 3000u };

static unsigned reg_lane(unsigned fb, int unregister)
{
    unsigned slot = fb == 0xcd ? MUT_REG_CD : fb == 0xf0 ? MUT_REG_F0 :
                    fb == 0x03 ? MUT_REG_CM : MUT_REG_D6;
    return unregister ? slot + MUT_UNREG_CD : slot;
}

static unsigned d6_repeat_map;

static int ns_mutating_send(unsigned app, unsigned tid, unsigned event, const U8 *p, U length)
{
    if (!perm_enabled || !perm_control.page || length < 21)
        return g.sal_send(app, tid, event, p, length);
    unsigned fn = ((unsigned)p[5] << 8) | p[6];
    unsigned slot = MUT_COUNT;
    struct release_record record = {
        .generation = perm_generation, .context = g_ctx, .function = fn,
        .endpoint = ((uint32_t)p[1] << 24) | ((uint32_t)p[2] << 16) |
                    ((uint32_t)p[10] << 8) | p[11],
        .state = SUBMITTING
    };
    if ((fn == 0xf00 || fn == 0xf01) && length >= 24) {
        slot = reg_lane(p[22], fn == 0xf01);
        record.tag = ((unsigned)p[21] << 16) | ((unsigned)p[22] << 8) | p[23];
    } else if (p[3] == 0xd6 && fn == 0x321 && p[7] == 2 && length == 22 && p[21] == 3) {
        /* Count distinct MAP operations on this queue. A same-leg repeat
         * writes the same property and leaves the original pending ledger
         * intact. Later generations still cannot attribute a late Status. */
        static unsigned map_submissions;
        if (d6_repeat_map) {
            struct release_record old;
            if (!release_read(&perm_control.page->mutation[MUT_MAP],&old) ||
                old.generation!=record.generation || old.context!=record.context ||
                old.function!=fn || old.tag!=p[21] || old.endpoint!=record.endpoint ||
                old.state!=SUBMITTED)
                return 0;
            return g.sal_send(app,tid,event,p,length);
        }
        if (map_submissions < 2) ++map_submissions;
        slot = MUT_MAP;
        record.tag = p[21];
        record.resource = map_submissions;
    } else if ((fn == 0xcce || fn == 0xccf) && length >= 24) {
        slot = fn == 0xcce ? MUT_CONNECT : MUT_DISCONNECT;
        record.tag = ((unsigned)p[21] << 8) | p[22];
        if (g_peer_ok)
            record.endpoint = (uint32_t)g_peer_node << 16 | g_peer_handle;
    } else if ((fn == 0xf0a && length == 26) || (fn == 0xf0b && length == 27)) {
        const U8 *tag = p + (fn == 0xf0a ? 22 : 23);
        slot = fn == 0xf0a ? MUT_ALLOCATE : MUT_RELEASE;
        record.tag = ((uint32_t)tag[0] << 24) | ((uint32_t)tag[1] << 16) |
                     ((uint32_t)tag[2] << 8) | tag[3];
        record.resource = ((unsigned)p[4] << 16) |
                          (fn == 0xf0b ? ((unsigned)p[21] << 8) | p[22] : 0);
    }
    if (slot < MUT_COUNT) release_write(&perm_control.page->mutation[slot], record);
    int rc = g.sal_send(app, tid, event, p, length);
    if (slot < MUT_COUNT) {
        record.state = release_transport_result(rc);
        record.result = (uint32_t)rc;
        release_write(&perm_control.page->mutation[slot], record);
        slog("MUTATION_DELIVERY", fn, "state", record.state);
    }
    return rc;
}

static void perm_ledger_ack(unsigned slot, uint32_t tag, uint32_t result)
{
    if (perm_enabled && perm_control.page &&
        release_ack(&perm_control.page->mutation[slot], perm_generation, tag, result))
        slog("MUTATION_ACK", slot, "result", result);
}

#if defined(NAV_FULL_IMAGE)
static int perm_wait_d6_authority(void);
static int navsd_d6_lifecycle_valid(void);
#endif

static int ctrl_send_packet(enum gfx_command cmd, const struct gfx_args *args) {
    U8 pkt[64];
    size_t n = gfx_build(pkt, sizeof pkt, &g_addr, cmd, args);
    if (!n) { slog("build_fail cmd", (unsigned)cmd, 0, 0); return -1; }
    int rc = ns_mutating_send(g_dst_app, g_dst_thread, CTRL_EVENT, pkt, (U)n);
#if defined(NAVSD_CLIENT)
    /* WS-042: the D6/D8 control leg is lower egress too — register /
     * unregister / MAP / layer / connect requests must appear in the
     * session trace, not only their replies. */
    ns_trace(pkt[3]==0xf0?TRC_BND_LEASE:pkt[3]==0x03?TRC_BND_CM:
             (pkt[3]==0xd6||pkt[3]==0xd8)?TRC_BND_D6:TRC_BND_OBS,
             TRC_OUT,pkt,(unsigned)n,rc==1?0:1);
#endif
    slog("send cmd", (unsigned)cmd, "rc", (unsigned)rc);
    return rc == 1 ? 0 : perm_enabled ? CTRL_SEND_UNKNOWN : -1;
}

static int ctrl_send(enum gfx_command cmd, const struct gfx_args *args) {
#if defined(NAV_FULL_IMAGE)
    if (perm_enabled && (cmd == GFX_DISCONNECT || cmd == GFX_UNREGISTER) &&
        !perm_cleanup_route())
        return CTRL_SEND_BLOCKED;
    if (perm_enabled && cmd != GFX_DISCONNECT && cmd != GFX_UNREGISTER) {
        if (perm_drained) return CTRL_SEND_BLOCKED;
        if (cmd == GFX_LAYER || cmd == GFX_CONNECT) {
            if (!perm_wait_d6_authority()) return CTRL_SEND_BLOCKED;
        } else if (!perm_wait_forward() || navsd_abort_requested()) {
            return CTRL_SEND_BLOCKED;
        }
        if (!navram_manual_current()) return CTRL_SEND_BLOCKED;
    }
#endif
    return ctrl_send_packet(cmd,args);
}

static uint32_t bctx(const U8 *b) {
    return ((uint32_t)b[16]<<24)|((uint32_t)b[17]<<16)|((uint32_t)b[18]<<8)|b[19];
}

#if defined(NAV_FULL_IMAGE)
/* Observe only negative state during MAP waits. A later recovery must not
 * turn an interrupted first wait into a clean timeout eligible for retry. */
static void map_retry_check(struct req *r) {
    if (r->fn != 0x321) return;
    if (navsd_abort_requested()) r->map_retry_veto |= 2u;
    if (!navsd_video_lease_valid()) r->map_retry_veto |= 4u;
    if (!navsd_cm_accepted()) r->map_retry_veto |= 8u;
    if (g_clock_bad) r->map_retry_veto |= 1u;
}
#endif

#if defined(NAV_FULL_IMAGE)
/* SAL waits run on the same thread as the PLAYING lane writer. After each
 * RAM poll, recheck the whole live authority before renewing the lane.
 * Use the sampled time in the record: a delay during checks cannot turn
 * old evidence into a newly timestamped grant. */
static int perm_service_playing(void) {
    if (!perm_enabled || !g_tx_active) return 1;
    if (g_rev) return 0;
    unsigned now = now_ms();
    unsigned reason = 0;
    if (g_clock_bad || navsd_abort_requested() ||
        !aa_perm_fresh(now, perm_playing_stamp, AA_PERM_TTL_MS))
        reason = TT_REV_ABORT;
    else if (!navsd_video_lease_valid() || !navsd_cm_accepted() || (!g_paused && !navsd_hmi_playing()))
        reason = TT_REV_LEASE;
    else if (!navsd_selection_permitted())
        reason = TT_REV_SELECTION;
    else if (g_rate_veto)
        reason = TT_REV_RATE;
    else if (!g_paused && !aa_perm_fresh(now, perm_rate_at, PERM_RATE_FRESH_MS))
        reason = TT_REV_RATE_STALE;
    else {
        enum aa_perm_gate command = perm_leg_command();
        if (command == AA_PERM_DENY)
            reason = TT_REV_ABORT;
        else if (command == AA_PERM_ALLOW)
            perm_publish_live(now);
    }
    if (!reason) return 1;
    media_revoke(reason);
    return 0;
}

static int permanent_rate_confirm(void)
{
    if (g_rev || perm_drained) return 0;
    unsigned observed_at = now_ms();
    if (g_clock_bad) return 0;
    if (g_tx_active) {
        /* Prior evidence can expire inside the receive call. */
        if (!g_paused && !aa_perm_fresh(observed_at, perm_rate_at, PERM_RATE_FRESH_MS)) {
            media_revoke(TT_REV_RATE_STALE);
            return 0;
        }
        if (!g_peer_ok || perm_leg_command() != AA_PERM_ALLOW) return 0;
    }
    perm_rate_at = observed_at;
    return 1;
}
#endif

#if defined(NAV_FULL_IMAGE)
enum d6_pending_kind { D6_REGISTRATION, D6_MAP, D6_CONNECT, D6_DISCONNECT, D6_PENDING_COUNT };
static struct gfx_pending d6_parked[D6_PENDING_COUNT];
static unsigned d6_parked_generation[D6_PENDING_COUNT], d6_parked_progress[D6_PENDING_COUNT];
static unsigned d6_map_candidate_at, d6_map_candidate_op;
static unsigned d6_map_ambiguous_generation;
static unsigned d6_parked_map_repeated;
static unsigned d6_parked_count, d6_close_required, d6_close_needs_presence;
static struct gfx_pending d6_close_probe;
static unsigned d6_close_probe_at, d6_close_probe_attempted;
static unsigned d6_presence_node, d6_presence_handle;
static struct gfx_pending d6_map_retry_probe;
static unsigned d6_map_retry_at;
static unsigned d6_method_generation, d6_method_serial;

static unsigned d6_notice_instance, d6_notice_valid, d6_notice_state;

static void d6_drop_parked(unsigned slot)
{
    if(!d6_parked[slot].active)return;
    gfx_pending_end(&d6_parked[slot]);
    if (slot == D6_MAP) d6_map_candidate_at = 0;
    --d6_parked_count;
}

static void d6_observe_availability(const struct gfx_view *ev)
{
    if(!perm_enabled||!d6_notice_valid||ev->fblock!=0xf0||ev->function!=0xf03||
       ev->operation!=12||ev->node!=0xffffu||ev->handle||ev->inst!=d6_notice_instance||
       ev->payload_len!=4||ev->payload[0]>2u)return;
    unsigned state=ev->payload[0];
    if(state==d6_notice_state)return;
    d6_notice_state=state;
    slog("D6_F03_COMMUNICATION",state,"local_node",(ev->payload[1]<<8)|ev->payload[2]);
    /* Owner emits this on local registration availability changes. It
     * cannot alone prove that an already submitted remote command died. */
}

static void d6_retain_request(const struct req *request)
{
    unsigned slot;
    switch(request->fn){
    case 0xf00:slot=D6_REGISTRATION;break;
    case 0x321:slot=D6_MAP;break;
    case 0xcce:slot=D6_CONNECT;break;
    case 0xccf:slot=D6_DISCONNECT;break;
    default:perm_cleanup_unknown=1;return;
    }
    if(!request->pend.active||d6_parked[slot].active){perm_cleanup_unknown=1;return;}
    d6_parked[slot]=request->pend;
    d6_parked_generation[slot]=perm_generation;
    d6_parked_progress[slot]=request->method_progress;
    if(slot==D6_MAP)d6_parked_map_repeated=request->map_repeated;
    ++d6_parked_count;
    perm_d6_unsettled=1;
    slog("WAIT_OLD_D6",request->fn,"generation",perm_generation);
}

/* An untagged MAP is only attributable on the original registered
 * queue when that queue has never submitted another MAP. */
static enum aa_perm_gate d6_old_map_gate(void)
{
    struct release_record pending;
    struct aa_perm_value command;
    if (!d6_parked[D6_MAP].active || d6_parked_generation[D6_MAP] != perm_generation ||
        !g_registered || perm_orphan || !perm_control.page ||
        !release_read(&perm_control.page->mutation[MUT_MAP], &pending) ||
        pending.generation != perm_generation || pending.function != 0x321 ||
        pending.tag != 3 || pending.resource != 1 || pending.context != g_ctx ||
        (pending.state != SUBMITTED && pending.state != DELIVERY_UNKNOWN))
        return AA_PERM_DENY;
    enum aa_perm_gate gate = perm_command(&command);
    if (gate == AA_PERM_ALLOW &&
        (command.generation != perm_generation || !(command.state & AA_PERM_ROUTE)))
        return AA_PERM_DENY;
    return gate;
}

static void d6_finish_old_map(unsigned operation)
{
    perm_ledger_ack(MUT_MAP,3u,operation);
    d6_drop_parked(D6_MAP);
    perm_d6_unsettled=d6_parked_count||d6_close_required;
    slog("OLD_D6_RESOLVED",0x321,"operation",operation);
}

/* The receive queue has already consumed this envelope. Recheck only
 * local custody for the retained observation of the original request. */
static void d6_recheck_old_map(void)
{
    if (!d6_map_candidate_at) return;
    enum aa_perm_gate gate = d6_old_map_gate();
    unsigned now = now_ms();
    if (gate == AA_PERM_DENY || g_clock_bad ||
        !aa_perm_fresh(now,d6_map_candidate_at,AA_PERM_PARENT_TTL_MS)) {
        d6_map_candidate_at = 0;
        return;
    }
    if (gate == AA_PERM_ALLOW) d6_finish_old_map(d6_map_candidate_op);
}

/* The old SAL registration is still live. There is no newer request of
 * this function to which a matching response could belong. Responses
 * here can finish teardown only and must not update the current TX gate. */
static int d6_resolve_old(const struct gfx_view *ev,unsigned source,const U8 *bytes,unsigned n)
{
    if(!perm_enabled||!d6_parked_count)return 0;
    for(unsigned slot=0;slot<D6_PENDING_COUNT;++slot){
        struct gfx_pending *old=&d6_parked[slot];
        if(d6_parked_generation[slot]!=perm_generation ||
           !gfx_reply_matches(old,g_dst_app,source,bytes,n)||!gfx_method_reply_matches(old,ev))continue;
        if(ev->fblock==0xd6 &&
           (ev->node==0 || ev->node>=0xfff0u ||
            (g_peer_ok&&(ev->node!=g_peer_node||ev->handle!=g_peer_handle))))
            continue;
        if(slot==D6_REGISTRATION){
            if(ev->payload_len!=4||ev->payload[0]!=3||ev->payload[1]!=0xd6||ev->payload[2]!=1)continue;
            g_registered=ev->payload[3]<0xfeu;
            perm_ledger_ack(MUT_REG_D6, 0x3d601u, ev->payload[3]);
        }else if(slot==D6_MAP){
            if (d6_presence_node && (ev->inst!=1 || ev->node!=d6_presence_node ||
                ev->handle!=d6_presence_handle)) continue;
            if (ev->operation == 12) {
                if (ev->payload_len != 1 || ev->payload[0] != 3) continue;
            } else if (d6_parked_map_repeated || ev->operation != OP_ERROR_PROP ||
                       ev->context != g_ctx || !ev->payload_len) {
                continue;
            }
            if (d6_map_candidate_at) return 1;
            enum aa_perm_gate gate = d6_old_map_gate();
            if (gate == AA_PERM_DENY) {
                if (d6_map_ambiguous_generation != perm_generation) {
                    d6_map_ambiguous_generation = perm_generation;
                    slog("OLD_MAP_TERMINAL_UNATTRIBUTED",perm_generation,"operation",ev->operation);
                }
                continue;
            }
            if (gate == AA_PERM_ALLOW) d6_finish_old_map(ev->operation);
            else {
                d6_map_candidate_at = now_ms();
                d6_map_candidate_op = ev->operation;
                slog("OLD_MAP_WAIT_ROUTE_SNAPSHOT",perm_generation,"operation",ev->operation);
            }
            return 1;
        }else{
            if(ev->operation==13){
                if(slot==D6_CONNECT)d6_close_required=1;
            }else if(ev->operation==OP_ERR_METH&&ev->payload_len){
                if(slot==D6_DISCONNECT)perm_cleanup_unknown=1;
            }else if(ev->operation==10){
                if(!d6_parked_progress[slot])
                    slog("OLD_D6_PROGRESS",ev->function,"tag",old->sender_handle);
                d6_parked_progress[slot]=1;
                return 1;
            }else continue;
        }
        if (slot == D6_CONNECT || slot == D6_DISCONNECT)
            perm_ledger_ack(slot == D6_CONNECT ? MUT_CONNECT : MUT_DISCONNECT,
                            old->sender_handle, ev->operation);
        d6_drop_parked(slot);
        perm_d6_unsettled=d6_parked_count||d6_close_required;
        slog("OLD_D6_RESOLVED",ev->function,"operation",ev->operation);
        return 1;
    }
    return 0;
}
/* Only the original parked request can consume this terminal observation.
 * It enters the same teardown matcher as a live SAL reply. */
static void d6_resolve_saved_ack(void)
{
    struct gfx_pending *old=&d6_parked[D6_DISCONNECT];
    struct release_record ack, pending;
    if (!old->active || d6_parked_generation[D6_DISCONNECT] != perm_generation ||
        !perm_cleanup_route() || !perm_control.page || !g_peer_ok || g_dst_app != 34 ||
        !release_read(&perm_control.page->disconnect_ack,&ack) ||
        !release_read(&perm_control.page->mutation[MUT_DISCONNECT],&pending) ||
        !disconnect_ack_matches(&ack,&pending,perm_generation,ack.endpoint) ||
        ack.tag != old->sender_handle || pending.context != old->context ||
        ack.resource != ((uint32_t)g_peer_node << 16 | g_peer_handle))
        return;
    U8 packet[D6_DISCONNECT_ACK_BYTES] = {
        21, ack.resource >> 24, ack.resource >> 16, 0xd6, 1, 0x0c, 0xcf,
        D6_DISCONNECT_ACK, 0, 2, ack.resource >> 8, ack.resource,
        0, 0, 0, 0, ack.context >> 24, ack.context >> 16, ack.context >> 8, ack.context,
        0, ack.tag >> 8, ack.tag
    };
    struct gfx_view view;
    if (gfx_view(packet,sizeof packet,&view) && d6_resolve_old(&view,g_dst_app,packet,sizeof packet))
        slog("OLD_D6_SAVED_DISCONNECT_ACK",perm_generation,"tag",ack.tag);
}

#endif

/* The local registration completion carries a notification instance.
 * The physical R6 and R12 registrations delivered these two matching
 * notifications. They do not prove a remote D6 provider or authorize TX. */
static void observe_registration_notice(struct req *r, const struct gfx_view *ev) {
    if (!perm_enabled || !r || r->fn != 0xf00 || !r->matched || g_fb != 0xd6 ||
        ev->fblock != 0xf0 || ev->inst != r->m_pl[3] || ev->operation != 12)
        return;
    if (ev->function == 0xf09 && ev->node == 0xfff0 && ev->payload_len == 1 && !ev->payload[0])
        r->registration_notices |= 1u;
    if (ev->function == 0xf03 && ev->node == 0xffff && ev->payload_len == 4 &&
        ev->payload[0] == 1 && ev->payload[1] == 1 && !ev->payload[2] && !ev->payload[3])
        r->registration_notices |= 2u;
}

/* Drain inbound queue for `win_ms`. Every envelope is classified and logged
 * (bounded). A reply counts ONLY through gfx_reply_matches: our context +
 * source 34 + pending function + registered op. Envelopes with a foreign
 * context are candidates: logged (node/handle/op/payload) but never match.
 * op==stop_op (error class) aborts the window early with r->err set. */
static unsigned collect(unsigned win_ms, struct req *r) {
    /* WS-050: iters is a STRAGGLER bound only — the real constraint is the
     * elapsed window. The old `+8` slices let collect(200) burn ~2 s,
     * which starved the rate-observation and budget accounting. */
    unsigned matched = 0, iters = win_ms / RECV_SLICE_MS + 8;
    unsigned t0 = now_ms();
    char hb[192];
    for (unsigned it = 0; it < iters; it++) {
#if defined(NAV_FULL_IMAGE)
        if (!perm_cleanup_only) navram_poll();
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
        ns_owner_service();
#endif
        if(navsd_abort_requested()||!perm_service_playing())break;
        if(perm_enabled&&r&&r->fn==0x321&&!navsd_map_wait_allowed())break;
#endif
        if (g_clock_bad) { slog("recv abort clock errno", (unsigned)g_clock_errno, 0, 0); break; }
        if (it && now_ms() - t0 >= win_ms) break;
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
        unsigned recv_started = now_ms();
        if (g_control_rx_returned_at && recv_started - g_control_rx_returned_at > g_control_work_max_ms)
            g_control_work_max_ms = recv_started - g_control_rx_returned_at;
#endif
        void *m = perm_client_receive(100u); /* cooperative ANV1 publication at <=100ms */
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
        g_control_rx_returned_at = now_ms();
        g_control_rx_ms = g_control_rx_returned_at - recv_started;
        if (g_control_rx_ms > g_control_rx_max_ms)
            g_control_rx_max_ms = g_control_rx_ms;
#endif
        if (!m) continue;
        struct msg_view v;
        if (!msg_read(m, &v)) continue;
#if defined(NAV_FULL_IMAGE)
        if(v.event==CTRL_EVENT)navsd_service_message(v.source,v.payload,v.len);
#endif
        if (v.event != CTRL_EVENT || !v.payload || v.len < 21) {
            slog("recv other event", v.event, "len", v.len);
            continue;
        }
        struct gfx_view ev;
        if (!gfx_view(v.payload, v.len, &ev)) {
            env_line(hb, sizeof hb, "recv nonenv", 0, v.payload, v.len);
            slog(hb, 0xffffffffu, "src", v.source);
            continue;
        }
        if (r) r->n_env++;
        /* Routed replies zero the wire ctx (owner sets the response object's
         * dst ctx, not the envelope field). ctx==0 is a legitimate routed
         * reply; any other non-ours ctx is foreign. */
        {
            uint32_t wctx = bctx(v.payload);
            if (wctx != g_ctx && wctx != 0) {
                if (r) { r->n_cand++; }
                env_line(hb, sizeof hb, "recv candctx", &ev, 0, 0);
                slog(hb, 0xffffffffu, "src", v.source); continue; }
        }
        if (v.source != g_dst_app) {
            if (r) r->n_reject++;
            env_line(hb, sizeof hb, "recv reject src", &ev, 0, 0);
            slog(hb, 0xffffffffu, "src", v.source); continue; }
#if defined(NAV_FULL_IMAGE)
        d6_observe_availability(&ev);
        if(d6_resolve_old(&ev,v.source,v.payload,v.len))continue;
        if (d6_map_retry_probe.active && ev.node == d6_presence_node &&
            ev.handle == d6_presence_handle && ev.inst == 1 && ev.operation == 12 &&
            ev.payload_len == 1 && ev.payload[0] <= 1 &&
            gfx_reply_matches(&d6_map_retry_probe,g_dst_app,v.source,v.payload,v.len)) {
            d6_map_retry_at = now_ms();
            gfx_pending_end(&d6_map_retry_probe);
        }
#endif
        observe_registration_notice(r, &ev);
        if (r) { r->last_op = ev.operation; r->last_fn = ev.function;
                 r->last_pl = ev.payload_len ? ev.payload[0] : 0xff; }
        env_line(hb, sizeof hb, "recv", &ev, 0, 0);
        slog(hb, 0xffffffffu, "src", v.source);
        if (r && r->pend.active) {
            if (gfx_reply_matches(&r->pend, g_dst_app, v.source, v.payload, v.len)) {
#if defined(NAV_FULL_IMAGE)
                if((ev.function==0xcce||ev.function==0xccf)&&ev.operation==13&&
                   !r->pend.sender_handle&&(ev.payload_len!=2||ev.payload[0]||ev.payload[1]))continue;
                if(ev.function==0x321&&ev.operation==12&&
                   (ev.payload_len!=1 || (perm_enabled && ev.payload[0]!=3)))continue;
                if(r->map_retry_peer&&
                   (ev.inst!=1||ev.node!=d6_presence_node||ev.handle!=d6_presence_handle))continue;
                if(perm_enabled&&ev.function==0x321&&ev.operation==OP_ERROR_PROP&&
                   (ev.context!=g_ctx || !ev.payload_len))continue;
                if(ev.function==0xf00&&(ev.payload_len!=4||ev.payload[0]!=3||ev.payload[1]!=g_fb||ev.payload[2]!=1))continue;
                if (ev.fblock == 0xd6) {
                    if (g_peer_ok && (ev.node != g_peer_node || ev.handle != g_peer_handle)) {
                        r->n_reject++;
                        env_line(hb, sizeof hb, "recv reject peer", &ev, 0, 0);
                        slog(hb, 0xffffffffu, "src", v.source);
                        continue;
                    }
                    int peer_anchor = perm_enabled
                        ? ev.function == 0x321 && ev.operation == 12 && ev.payload[0] == 3
                        : ev.function == 0xcce && ev.operation == 13;
                    if (!g_peer_ok && peer_anchor) {
                        g_peer_ok = 1; g_peer_node = ev.node; g_peer_handle = ev.handle;
                        slog("d6 peer bound node", ev.node, "handle", ev.handle);
                    }
                }
                if(!gfx_method_reply_matches(&r->pend,&ev)){
                    if(ev.inst==1&&ev.payload_len>=2&&
                       (((unsigned)ev.payload[0]<<8)|ev.payload[1])!=r->pend.sender_handle){
                        r->method_old_ack=1;
                        slog("D6_METHOD_OLD_ACK",ev.function,"expected",r->pend.sender_handle);
                    }
                    continue;
                }
                if(r->pend.sender_handle&&ev.operation==10&&!r->method_progress){
                    r->method_progress=1;
                    slog("D6_METHOD_PROGRESS",ev.function,"tag",r->pend.sender_handle);
                }
                if(r->pend.sender_handle&&(ev.operation==9||ev.operation==13))
                    slog(ev.operation==13?"D6_METHOD_ACK":"D6_METHOD_ERROR",ev.function,
                         "sender_handle",r->pend.sender_handle);
#endif
#if defined(NAV_FULL_IMAGE)
                if(ev.function==0x402){
                    if(ev.operation==12 && ev.payload_len==1 && ev.payload[0]<=2){
                        unsigned value=ev.payload[0];g_rate_sequence++;
                        if(!r->rate_count)r->rate_first=value;
                        r->rate_count++;r->rate_last=value;r->rate_sequence=g_rate_sequence;
                        if(value==2){
                            r->rate_seen2=1;
                            if (perm_enabled && permanent_rate_confirm()) r->rate_confirmed = 1;
                        }
                        if(value==0)g_rate_zero_sequence=g_rate_sequence;
                        else g_rate_positive_sequence=g_rate_sequence;
                    }else if(!g_admitted||g_tx_active)g_rate_veto=1;
                }
                /* Apply an observed rate DROP (Rate0 or Rate1) at the matched
                 * receive boundary, before the rest of this reply window can
                 * drain (~250ms previously). r6: Rate1 is a drop too — the
                 * 10fps-profile contract must not keep submitting at Rate1. */
                if(g_admitted && g_tx_active && ev.function==0x402) {
                    if(ev.operation==OP_ERROR_PROP || ev.operation==OP_ERR_METH)
                        media_revoke(TT_REV_RATE);
                    else if(ev.operation==12 && ev.payload_len==1 && ev.payload[0]<2) {
                        if(!pause_media())media_revoke(TT_REV_RATE);
                    } else if(ev.operation!=12 || ev.payload_len!=1 || ev.payload[0]>2)
                        media_revoke(TT_REV_RATE);
                }
#endif
                uint8_t pl = ev.payload_len ? ev.payload[0] : 0xff;
                r->matched++; matched++;
                if(ev.operation==13)r->terminal_seen=1;
                if (r->matched == 1) {
                    r->m_first_op = ev.operation;
                    r->m_first_len = (unsigned)ev.payload_len;
                    r->m_first_fn = ev.function;
                    r->m_first_pl = pl;
                    r->m_first_node = ev.node;
                    r->m_first_handle = ev.handle;
                    r->m_first_instance = ev.inst;
                    for (int i = 0; i < 4; i++)
                        r->m_pl[i] = i < (int)ev.payload_len ? ev.payload[i] : 0;
                }
                if (ev.operation == OP_ERROR_PROP || ev.operation == OP_ERR_METH) {
                    if (!r->e_seen) {
                        r->e_seen = 1;
                        r->e_op = ev.operation;
                        r->e_fn = ev.function;
                        r->e_pl = r->pend.sender_handle && ev.operation==OP_ERR_METH ? ev.payload[2] : pl;
                    }
                    slog("reply matched ERROR fn", ev.function, "op", ev.operation);
                } else {
                    slog("reply matched fn", ev.function, "op", ev.operation);
                }
            } else { r->n_reject++; slog("recv unmatched fn", ev.function, "op", ev.operation); }
        }
    }
    return matched;
}

#if defined(NAV_FULL_IMAGE)
static int perm_wait_d6_authority(void)
{
    unsigned started = now_ms();
    for (unsigned slice = 0; slice <= D6_AUTHORITY_WAIT_MS / RECV_SLICE_MS; ++slice) {
        navram_poll();
        enum aa_perm_gate parent = perm_leg_command();
        if (parent == AA_PERM_DENY || !navsd_d6_lifecycle_valid() ||
            now_ms() - started >= D6_AUTHORITY_WAIT_MS || g_clock_bad)
            return 0;
        if (parent == AA_PERM_ALLOW && navsd_d6_forward_allowed())
            return perm_leg_command() == AA_PERM_ALLOW &&
                   now_ms() - started < D6_AUTHORITY_WAIT_MS && !g_clock_bad;
        collect(RECV_SLICE_MS, 0);
    }
    return 0;
}
#endif

/* Wait for one stage's registered reply set. Outcome is decided ONLY by
 * strictly matched replies (r->e_seen / r->matched), never by the last_*
 * diagnostics of addressed-but-unmatched envelopes:
 *  -1 = a matched error-class op observed (sticky — a later foreign-fn or
 *      unmatched packet in the same batch cannot erase it);
 *   1 = >=1 matched reply and no matched error;
 *   0 = timeout/none.
 * Multiple matched replies: collect drains the whole receive slice before
 * the outcome is read, so a matched error anywhere in the batch wins over
 * a matched success; extra matches are counted and logged. Once a slice
 * produced a decisive outcome we return — replies in later slices are
 * diagnostics only. (err_op kept for API clarity; a matched error-class
 * op is always the stage's error op since registration is per-fn.) */
static int await_reply(unsigned win_ms, struct req *r, unsigned err_op) {
    unsigned t0 = now_ms(), iters = win_ms / RECV_SLICE_MS + 8;
    r->wait_expired = 0;
    (void)err_op;
    for (unsigned i = 0; i < iters; i++) {
#if defined(NAV_FULL_IMAGE)
        map_retry_check(r);
#endif
        collect(RECV_SLICE_MS, r);
#if defined(NAV_FULL_IMAGE)
        map_retry_check(r);
#endif
        if (r->e_seen) return -1;
#if defined(NAV_FULL_IMAGE)
        /* A matched MAP is a fact about this pending transaction.
         * CONNECT makes its own fresh local authorization decision. */
        if((r->fn==0xcce||r->fn==0xccf)?r->terminal_seen:r->matched)return 1;
        if (!perm_cleanup_only) navram_poll();
        if (perm_enabled && r->fn == 0x321 && !navsd_map_wait_allowed()) break;
        if(navsd_abort_requested())break;
#else
        if (r->matched) return 1;
#endif
        if (g_clock_bad) break;
        if (now_ms() - t0 >= win_ms) {
            r->wait_expired = !g_clock_bad;
            break;
        }
    }
    return 0;
}

static int d6_begin_method(struct req *r)
{
    if(!gfx_pending_begin(&r->pend,g_app,g_thread,r->fn,gfx_ops_for(r->fn),g_fb))return 0;
#if defined(NAV_FULL_IMAGE)
    if(perm_enabled){
        if(d6_method_generation!=perm_generation){
            d6_method_generation=perm_generation;
            d6_method_serial=0;
        }
        if(!perm_generation||perm_generation>D6_MAX_TAG_GENERATION||
           d6_method_serial>=D6_METHODS_PER_GENERATION){
            slog("D6_METHOD_TAG_EXHAUSTED",r->fn,"generation",perm_generation);
            perm_cleanup_unknown=1;
            gfx_pending_end(&r->pend);
            return 0;
        }
        r->pend.sender_handle=(uint16_t)((perm_generation-1u)*D6_METHODS_PER_GENERATION+
                                         ++d6_method_serial);
    }
#endif
    return 1;
}

static int d6_wait_method(unsigned window,struct req *r,enum gfx_command cmd,
                          const struct gfx_args *args)
{
    (void)args;
    (void)cmd;
    int result = await_reply(window, r, OP_ERR_METH);
    if (result)
        perm_ledger_ack(r->fn == 0xcce ? MUT_CONNECT : MUT_DISCONNECT,
                        r->pend.sender_handle, result > 0 ? 13u : r->e_op);
    return result;
}

/* Drop the F0 registration created at stage 0. F0/F01 op0 carries a kind=3
 * payload and is silently absorbed by the owner (no reply — owner-emulated),
 * so this is fire-and-forget; a short drain flushes the send path. */
static void drop_registration_now(void) {
    if (!g_registered || !perm_cleanup_route()) return;
    if (ctrl_send(GFX_UNREGISTER, 0) == 0)
        slog("unreg sent", 0, 0, 0);
    else {
        if (perm_enabled) perm_cleanup_unknown = 1;
        slog("unreg send fail", 0, 0, 0);
    }
    collect(200, 0);
    g_registered = 0;
#if defined(NAV_FULL_IMAGE)
    d6_notice_valid=0;
#endif
}

static void drop_registration(void) {
#if defined(NAV_FULL_IMAGE)
    if (perm_enabled) return;
#endif
    drop_registration_now();
}

/* The FSM body. On target it runs inside the SAL managed thread; on host it
 * is called directly. Returns GFXC_* code. */
static int (*publish_private_endpoint)(void);
int gfxc_fsm(void) {
    g_app = g.sal_app(); g_thread = g.sal_thread();
    g_ctx = ((uint32_t)g_app << 16) | g_thread;
    /* fixture-only destination override (isolated sink stand). Production
     * env never sets AAVIDEO_MOST_APP/_THREAD -> fixed 34/7 contract. */
    {
        char *e = g.getenv("AAVIDEO_MOST_APP");
        if (e && e[0]) { unsigned v = 0; const char *p = e;
            while (*p >= '0' && *p <= '9') { v = v*10 + (unsigned)(*p-'0'); p++; }
            if (!*p && v > 0 && v < 256) g_dst_app = v; }
        e = g.getenv("AAVIDEO_MOST_THREAD");
        if (e && e[0]) { unsigned v = 0; const char *p = e;
            while (*p >= '0' && *p <= '9') { v = v*10 + (unsigned)(*p-'0'); p++; }
            if (!*p && v > 0 && v < 65536) g_dst_thread = v; }
    }
    slog("identity app", g_app, "thread", g_thread);
    slog("dst app", g_dst_app, "thread", g_dst_thread);
    if (!g_app || g_app > 255 || !g_thread) { result_write(GFXC_IDENTITY_BAD, 0, 0); return GFXC_IDENTITY_BAD; }
    int qr = g.sal_queue(15, 64, 0, 0);
    slog("queue rc", (unsigned)qr, 0, 0);
    if (!qr) { result_write(GFXC_QUEUE_FAIL, 0, 0); return GFXC_QUEUE_FAIL; }

    if(publish_private_endpoint && !publish_private_endpoint()){result_write(GFXC_IDENTITY_BAD,0,0);return GFXC_IDENTITY_BAD;}

    /* Address object: factory default exactly as the original proxy sends —
     * node 0xFFFF / handle 0; owner-side routing resolves it. NOT a proven
     * AID node by itself. */
    g_addr.node = 0xffff; g_addr.handle = 0;
    g_addr.flags13 = g_addr.flags14 = g_addr.flags15 = 0;
    g_addr.context16 = g_ctx;
    g_addr.flags20 = 0;

    unsigned total_matched = 0, last_err = 0;

    /* Branch selector: AAVIDEO_FB=214/216/both (dec). Only the two proven
     * fblocks admitted — anything else refuses before any send. */
    unsigned run_d6 = 1, run_d8 = 0;
    {
        char *e = g.getenv("AAVIDEO_FB");
        if (e && e[0]) {
            if (e[0]=='b'&&e[1]=='o'&&e[2]=='t'&&e[3]=='h'&&!e[4]) { run_d8 = 1; }
            else {
                unsigned v = 0; const char *p = e;
                while (*p >= '0' && *p <= '9') { v = v*10 + (unsigned)(*p-'0'); p++; }
                if (*p || (v != 214u && v != 216u)) {
                    result_write(GFXC_IDENTITY_BAD, 0, 0); return GFXC_IDENTITY_BAD; }
                run_d6 = (v == 214u); run_d8 = (v == 216u);
            }
        }
    }
    slog("branch d6", run_d6, "d8", run_d8);

    /* --- D6 leg: ALWAYS the full image-capable lifecycle when it runs.
     * In both-mode it stays full — a valid layer reply continues into
     * Connect/probes/admission/session just like the shipped R4 behavior;
     * a bounded failure is logged and the D8 probe leg still runs so the
     * barrier evidence and the remote-route probe both get collected.
     * `last` legs write the session result; non-last legs only log. */
    if (run_d6) {
        g_fb = 0xd6;
        g_addr.fblock = 0xd6; g_addr.inst = 1;
        if (d6_control_leg(&total_matched, &last_err, !run_d8) < 0)
            return g_rc;
        if (!run_d8) return g_rc;
    }

    /* --- D8 PictureServer probe leg --- */
    if (run_d8) {
        g_fb = 0xd8;
        g_addr.fblock = 0xd8; g_addr.inst = 1;
        return ps_probe_leg(&total_matched);
    }
    return g_rc;
}

/* Register {fb=g_fb} via the recovered F0/F00 kind-3 contract and validate
 * the {3,fb,1,idx} reply. Shared by both legs. `last` legs write the
 * session result on failure; a non-last leg logs and records g_rc so the
 * following leg still gets its bounded attempt. 1 ok, 0 reg failed. */
static int do_register(unsigned *matched_io, int last) {
    struct req reg = { .fn = 0xf00 };
    if (!gfx_pending_begin(&reg.pend, g_app, g_thread, reg.fn, gfx_ops_for(reg.fn), g_fb)) {
        if (last) result_write(GFXC_INIT_FAIL, 0, 0);
        g_rc = GFXC_INIT_FAIL; return 0;
    }
    int sent = ctrl_send(GFX_REGISTER, 0);
    if (sent != 0 && sent != CTRL_SEND_UNKNOWN) {
        if (last) result_write(GFXC_SEND_FAIL, 0, 0);
        g_rc = GFXC_SEND_FAIL; return 0; }
    int w = await_reply(REG_WAIT_MS, &reg, 0);
#if defined(NAV_FULL_IMAGE)
    if (perm_enabled && !w && !g_clock_bad && !navsd_abort_requested() &&
        perm_leg_command() == AA_PERM_ALLOW) {
        /* The stock owner installs kind-3 records by {kind,fb,inst,ctx}.
         * Repeating the same tuple on this queue does not add a record. */
        slog("D6 local registration rearm", g_fb, "generation", perm_generation);
        int retry = ctrl_send(GFX_REGISTER, 0);
        if (retry == 0 || retry == CTRL_SEND_UNKNOWN)
            w = await_reply(REG_WAIT_MS, &reg, 0);
    }
#endif
    if (perm_enabled && !w) {
        /* The parked matcher owns any late result on this queue. */
        permanent_settle_d6(&reg);
    }
    if (w > 0) perm_ledger_ack(MUT_REG_D6, 0x30001u | ((unsigned)g_fb << 8), reg.m_pl[3]);
    gfx_pending_end(&reg.pend);
    *matched_io += reg.matched;
    slog("phase reg matched", reg.matched, "env", reg.n_env);
    if (w <= 0) {
        slog("reg no reply env", reg.n_env, "cand", reg.n_cand);
        if (last) result_write(GFXC_REG_NOREPLY, 0, 0);
        g_rc = GFXC_REG_NOREPLY; return 0; }
    if (reg.m_pl[0] != 3 || reg.m_pl[1] != g_fb || reg.m_pl[2] != 1 ||
        (perm_enabled && reg.m_pl[3]>=0xfeu)) {
        slog("reg malformed pl", reg.m_pl[0], "pl1", reg.m_pl[1]);
        if (last) result_write(GFXC_REG_ERROR, *matched_io, 0xff);
        g_rc = GFXC_REG_ERROR; return 0; }
    slog("reg notify rc", reg.m_pl[3], 0, 0);
    g_registered = 1;
    slog("registered ok fb", g_fb, 0, 0);
#if defined(NAV_FULL_IMAGE)
    if (perm_enabled && g_fb == 0xd6) {
        d6_notice_instance=reg.m_pl[3];
        d6_notice_valid=d6_notice_instance<0xfeu;
        d6_notice_state=3u;
        unsigned start = now_ms();
        for (unsigned turns = 0; reg.registration_notices != 3u && turns < 20u; ++turns) {
            if (g_clock_bad || navsd_abort_requested() || now_ms() - start >= D6_REG_NOTICE_MS)
                break;
            collect(100u, &reg);
        }
        slog("D6 local register notices", reg.registration_notices, "wait_ms", now_ms() - start);
    }
#endif
    return 1;
}

#if defined(NAV_FULL_IMAGE)
/* Register on the current local SAL route, then issue the existing
 * read-only RequestSync. This can delay new allocations; it never admits
 * video, installs a peer anchor, or changes an old lease. */
static int d6_probe_presence(void)
{
    d6_presence_node = d6_presence_handle = 0;
    g_addr = (struct gfx_address){.node=0xffff,.context16=g_ctx,.fblock=0xd6,.inst=1};
    g_fb = 0xd6;
    unsigned matched=0;
    if (!do_register(&matched,0)) return 0;
    struct req sync = {.fn=0x400};
    if (!gfx_pending_begin(&sync.pend,g_app,g_thread,sync.fn,gfx_ops_for(sync.fn),g_fb))
        return 0;
    int result=0;
    if (ctrl_send(GFX_SYNC_GET,0)==0)
        result=await_reply(PROBE_WAIT_MS,&sync,OP_ERROR_PROP);
    gfx_pending_end(&sync.pend);
    if (result>0 && sync.m_first_op==12 && sync.m_first_len==1 && sync.m_first_pl<=1u) {
        if (sync.m_first_instance == 1 && sync.m_first_node && sync.m_first_node < 0xfff0u) {
            d6_presence_node = sync.m_first_node;
            d6_presence_handle = sync.m_first_handle;
        }
        slog("D6_PRESENCE_CONFIRMED",sync.m_first_pl,"matched",sync.matched);
        return 1;
    }
    if (!result) slog("D6_OBSERVATION_EXPIRED", sync.fn, "generation", perm_generation);
    slog("WAIT_D6_PRESENCE",sync.matched,"error",sync.e_op);
    return 0;
}

static int d6_map_retry_allowed(void)
{
    /* A forward-admission wait receives with no MAP matcher. Use a current
     * snapshot here, since the original property request is still pending. */
    return !perm_drained && navram_manual_current() && navsd_d6_forward_allowed() &&
           perm_leg_command() == AA_PERM_ALLOW;
}

/* Keep the original MAP matcher active while checking the same peer.
 * The probe is read-only and cannot settle a MAP or admit video. */
static int d6_map_can_retry(struct req *layer)
{
    unsigned start = now_ms();
    d6_map_retry_at = 0;
    if (!d6_presence_node || !d6_map_retry_allowed() ||
        !gfx_pending_begin(&d6_map_retry_probe,g_app,g_thread,0x400,gfx_ops_for(0x400),g_fb))
        return 0;
    layer->map_retry_peer = 1;
    if (ctrl_send_packet(GFX_SYNC_GET,0) == 0) {
        for (unsigned i = 0; i < PROBE_WAIT_MS / RECV_SLICE_MS; ++i) {
            collect(RECV_SLICE_MS,layer);
            map_retry_check(layer);
            if (layer->matched || layer->map_retry_veto || d6_map_retry_at ||
                now_ms()-start >= PROBE_WAIT_MS || perm_leg_command()!=AA_PERM_ALLOW)
                break;
        }
    }
    gfx_pending_end(&d6_map_retry_probe);
    return !layer->matched && !layer->map_retry_veto && d6_map_retry_at;
}

/* In cleanup, a read-only 400 is a reachability hint for sending the
 * first outstanding close. It never resolves a mutation or permits TX. */
static void d6_observe_cleanup_presence(const struct gfx_view *ev, unsigned source,
                                        const U8 *packet, unsigned size)
{
    if (!d6_close_needs_presence || !d6_close_probe.active || !g_peer_ok ||
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
        ev->inst != 1 ||
#endif
        now_ms() - d6_close_probe_at >= PROBE_WAIT_MS ||
        ev->node != g_peer_node || ev->handle != g_peer_handle ||
        ev->operation != 12 || ev->payload_len != 1 || ev->payload[0] > 1 ||
        !gfx_reply_matches(&d6_close_probe, g_dst_app, source, packet, size))
        return;
    gfx_pending_end(&d6_close_probe);
    d6_close_needs_presence = 0;
    slog("D6_CLEANUP_PRESENCE", ev->payload[0], "generation", perm_generation);
}

static void d6_cleanup_close_step(void)
{
    if (!perm_cleanup_route() || d6_parked[D6_CONNECT].active ||
        d6_parked[D6_DISCONNECT].active) return;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    if (!ns_owner_ccf_unsubmitted() || !ns_owner_before_ccf(1)) return;
#endif
    /* A revoke can arrive while a quiet peer disappears, before the next
     * rate poll detects it. Check the original peer before the first CCF
     * in every permanent cleanup path. Presence cannot settle a sent CCF. */
    unsigned now = now_ms();
    if (g_clock_bad) return;
    if (!d6_close_probe_attempted || now - d6_close_probe_at >= PROBE_WAIT_MS)
        d6_close_needs_presence = 1;
    if (d6_close_needs_presence) {
        if (d6_close_probe_attempted && now - d6_close_probe_at < PROBE_WAIT_MS) return;
        gfx_pending_end(&d6_close_probe);
        d6_close_probe_at = now;
        d6_close_probe_attempted = 1;
        if (g_registered && g_peer_ok && !perm_cleanup_unknown &&
            gfx_pending_begin(&d6_close_probe, g_app, g_thread, 0x400, gfx_ops_for(0x400), g_fb) &&
            ctrl_send_packet(GFX_SYNC_GET, 0) != 0)
            gfx_pending_end(&d6_close_probe);
        return;
    }

    /* The single pending close is submitted once. A lost reply keeps
     * that tag active. A late successful CCE uses this same path. */
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    if (!ns_owner_before_ccf(0)) return;
#endif
    if (now_ms() - d6_close_probe_at >= PROBE_WAIT_MS || g_clock_bad) return;
    struct req close = {.fn = 0xccf};
    d6_close_required = 0;
    if (!d6_begin_method(&close)) {
        perm_cleanup_unknown = 1;
    } else {
        const struct gfx_args args = {.a = close.pend.sender_handle, .b = 1};
        int sent = ctrl_send(GFX_DISCONNECT, &args);
        if (sent == 0 || sent == CTRL_SEND_UNKNOWN)
            d6_retain_request(&close);
        else
            d6_close_required = 1;
        gfx_pending_end(&close.pend);
    }
    perm_d6_unsettled = d6_parked_count || d6_close_required;
}

#endif

/* Candidate: native NAV starts Connect from the DSI layer request.
 * We additionally require correlated layer status before finite TX; this is
 * a conservative experimental gate, not a claim of complete stock lifecycle.
 * A connection accepted before a later failure must always be released. */
/* An unanswered Get closes its observation window and revokes video.
 * Only mutating operations can leave an obligation in the old ledger. */
static void permanent_settle_d6(struct req *request)
{
#if defined(NAV_FULL_IMAGE)
    if (!perm_enabled) return;
    if (request->fn == 0x400 || request->fn == 0x402) {
        slog("D6_OBSERVATION_EXPIRED", request->fn, "generation", perm_generation);
        gfx_pending_end(&request->pend);
        if (request->fn == 0x402) {
            d6_close_required = d6_close_needs_presence = perm_d6_unsettled = 1;
            slog("D6_CLOSE_WAIT_PRESENCE", request->fn, "generation", perm_generation);
        }
        media_revoke(request->rate_silence_exhausted ? TT_REV_RATE_SILENCE : TT_REV_RATE);
        navsd_cleanup_begin();
        return;
    }
    clear_own_go();
    perm_publish(AA_PERM_REVOKED, g_rev);
    navsd_cleanup_mode();
    d6_retain_request(request);
    perm_wait_tx();
#else
    (void)request;
#endif
}

#if defined(NAV_FULL_IMAGE)
/* A remote miss requires a sent request and an entire observation window in
 * the same playing leg. A locally interrupted wait cannot count as silence. */
static unsigned permanent_rate_recheck(struct req *request, unsigned *misses)
{
    if (!request->wait_expired || !g_tx_active || g_rev || perm_drained || g_paused ||
        !perm_service_playing() || perm_leg_command() != AA_PERM_ALLOW)
        return PERM_RATE_OBS_MS;
    ++*misses;
    slog("D6_RATE_REPLY_MISSING", *misses, "generation", perm_generation);
    if (*misses < PERM_RATE_MISSES) return PERM_RATE_RECHECK_MS;

    request->rate_silence_exhausted = 1;
    permanent_settle_d6(request);
    return PERM_RATE_OBS_MS;
}

static unsigned permanent_rate_observe(struct req *request, unsigned *misses)
{
    if (ctrl_send(GFX_RATE_GET, 0) != 0) return PERM_RATE_RECHECK_MS;
    if (await_reply(RATE_OBS_WAIT_MS, request, OP_ERROR_PROP)) {
        if (request->rate_confirmed || g_paused) *misses = 0;
        else if (!g_rev) return PERM_RATE_RECHECK_MS;
        return PERM_RATE_OBS_MS;
    }
    if (!g_paused) return permanent_rate_recheck(request, misses);
    permanent_settle_d6(request);
    return PERM_RATE_OBS_MS;
}

static void permanent_rate_resume(const struct req *request, unsigned paused_before,
                                  uint32_t view_before, unsigned *resume_rate2)
{
    /* A Get has no per-request echo. Require two separately started Gets
     * in the same paused view before trusting the second positive. */
    if (!paused_before || !g_paused || view_before != perm_view_epoch || g_rate_veto ||
        !request->rate_confirmed || request->rate_count != 1u || request->matched != 1u ||
        !rate_allows_tx(request->rate_last)) {
        *resume_rate2 = 0;
        return;
    }
    if (!*resume_rate2) {
        *resume_rate2 = 1;
        return;
    }
    navram_poll();
    if (g_tx_active && navsd_hmi_confirmed() && perm_service_playing() &&
        perm_leg_command() == AA_PERM_ALLOW && aa_perm_fresh(now_ms(), perm_rate_at, RATE_OBS_WAIT_MS)) {
        g_paused = 0;
        perm_publish_live(now_ms());
        slog("MEDIA_RESUME_SLATE", perm_view_epoch, "pause_ms", now_ms() - g_pause_at);
    }
}
#endif

static void release_connection(void) {
#if defined(NAV_FULL_IMAGE)
    navsd_cleanup_begin();
    if (perm_enabled) {
        /* An old pending Connect can still install state. Its later close,
         * including a reply received inside perm_wait_tx, belongs to the
         * same single cleanup step and its reachability gate. */
        if (!d6_parked[D6_CONNECT].active && !d6_parked[D6_DISCONNECT].active) {
            d6_close_required = perm_d6_unsettled = 1;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
            if (perm_cancel_route()) return;
#endif
            d6_cleanup_close_step();
        }
        return;
    }
#endif
    struct req disc = { .fn = 0xccf };
    if (!d6_begin_method(&disc)) {
        if (perm_enabled) perm_cleanup_unknown = 1;
        return;
    }
    const struct gfx_args a = {.a=disc.pend.sender_handle,.b=1};
    int sent = ctrl_send(GFX_DISCONNECT, &a);
    int result = sent == 0 || sent == CTRL_SEND_UNKNOWN
        ? d6_wait_method(DISC_WAIT_MS, &disc, GFX_DISCONNECT, &a) : -1;
    if (perm_enabled && result < 0 && sent != CTRL_SEND_BLOCKED)
        perm_cleanup_unknown = 1;
    gfx_pending_end(&disc.pend);
    slog("release disconnect matched", disc.matched, "env", disc.n_env);
}

/* The original R4 lifecycle on fb=0xd6: reg -> setFGLayer -> Connect ->
 * probes -> session hold -> Disconnect -> unregister. `last` selects
 * whether failures write the session result (sole-leg modes) or log the
 * bounded failure and let the D8 probe leg run (both-mode). Returns <0
 * when the FSM should exit with g_rc, 0 to continue. */
static int d6_control_leg(unsigned *matched_io, unsigned *last_err_io, int last) {
    unsigned total_matched = *matched_io, last_err = *last_err_io;
    rate_journal_reset();
    if (!g_registered && !do_register(&total_matched, last)) {
        *matched_io = total_matched;
        return last ? -1 : 0;
    }

    /* R9 factory order (controller-sequence-cpu + A5 lifecycle): the
     * stock NAV DSI setter emits 0x321 setFGLayer FIRST; the received
     * FGLayer_Status then invokes ConnectCCE. R4-R8 ran Connect-first —
     * the physical R8 result (Connect answered, layer silent) matches
     * the sink expecting this order. */

    /* R10 presence probe: a read-only RequestSync Get before setFGLayer.
     * A refusal/error still proves a D6 responder exists — silence at this
     * stage means the remote FBlock is absent or the route is not built
     * (CM03 refused upstream). Non-fatal: measurement only.
     * NAVSD_PRESENCE=0 disables (host test harnesses pin exact send order). */
    {
        char *pe = g.getenv ? g.getenv("NAVSD_PRESENCE") : 0;
        if (!perm_enabled && (!pe || pe[0] != '0')) {
            struct req pres = { .fn = 0x400 };
            if (gfx_pending_begin(&pres.pend, g_app, g_thread, pres.fn, gfx_ops_for(pres.fn), g_fb)) {
                if (ctrl_send(GFX_SYNC_GET, 0) == 0) {
                    await_reply(PROBE_WAIT_MS, &pres, OP_ERROR_PROP);
                    total_matched += pres.matched;
                    slog("presence probe matched", pres.matched, "env", pres.n_env);
                }
                gfx_pending_end(&pres.pend);
            }
        }
    }

    /* 1. setFGLayer(MAP) — expects 0x321 op12 Status (u8 layer) or op15 */
    struct req layer = { .fn = 0x321 };
    if (!gfx_pending_begin(&layer.pend, g_app, g_thread, layer.fn, gfx_ops_for(layer.fn), g_fb)) {
        drop_registration();
        if (last) result_write(GFXC_INIT_FAIL, 0, 0);
        g_rc = GFXC_INIT_FAIL; return last ? -1 : 0;
    }
    {
        int w;
        unsigned attempt = 0;
        const unsigned window = LAYER_WAIT_MS + (perm_enabled ? D6_SETTLE_MS : 0u);
        for (;;) {
            struct gfx_args a; a.a = 3; a.b = a.c = a.d = 0;
            int sent;
            attempt++;
            slog("MAP attempt", attempt, "reason", attempt == 1 ? 0u : 1u);
#if defined(NAV_FULL_IMAGE)
            /* Logging samples the clock too. Recheck after logging so a
             * failure at the retry boundary cannot authorize a send. */
            if (attempt > 1) {
                map_retry_check(&layer);
                if (layer.map_retry_veto) {
                    slog("MAP retry send blocked", layer.map_retry_veto, "attempt", attempt);
                    w = 0; break;
                }
            }
#endif
#if defined(NAV_FULL_IMAGE)
            if (attempt > 1 && perm_enabled) {
                if (!d6_map_can_retry(&layer)) {
                    w = layer.e_seen ? -1 : layer.matched ? 1 : 0;
                    break;
                }
                slog("MAP retry same reachable peer",d6_presence_node,"attempt",attempt);
                if (!d6_map_retry_allowed() ||
                    !aa_perm_fresh(now_ms(),d6_map_retry_at,PROBE_WAIT_MS) || g_clock_bad) {
                    w = 0;
                    break;
                }
                d6_repeat_map = layer.map_repeated = 1;
                sent = ctrl_send_packet(GFX_LAYER,&a);
                d6_repeat_map = 0;
            } else
#endif
            {
                sent = ctrl_send(GFX_LAYER,&a);
            }
            if (sent != 0 && sent != CTRL_SEND_UNKNOWN) {
                gfx_pending_end(&layer.pend);
                drop_registration();
                if (last) result_write(GFXC_SEND_FAIL, 0, 0);
                g_rc = GFXC_SEND_FAIL; return last ? -1 : 0;
            }
            unsigned started = now_ms();
            w = await_reply(window, &layer, OP_ERROR_PROP);
#if defined(NAV_FULL_IMAGE)
            if (w != 0 || attempt >= 2) {
                /* An error after a repeat cannot settle the other send. */
                if (perm_enabled && attempt > 1 && w < 0) w = 0;
                break;
            }
            unsigned elapsed = now_ms() - started;
            map_retry_check(&layer);
            if (layer.map_retry_veto || elapsed < window ||
                (perm_enabled && (sent != 0 || !layer.wait_expired))) {
                slog("MAP retry blocked", layer.map_retry_veto, "elapsed", elapsed);
                break;
            }
            /* Exactly one identical resend after a full clean timeout.
             * Either MAP status can confirm this same property request.
             * Only the separately tagged Connect and Rate gate admit TX. */
            slog("MAP retry clean timeout", elapsed, "attempt", 2);
#else
            (void)started;
            break;
#endif
        }
        if (w == 0) permanent_settle_d6(&layer);
        else perm_ledger_ack(MUT_MAP,3u,w > 0 ? 12u : layer.e_op);
        gfx_pending_end(&layer.pend);
        total_matched += layer.matched;
        slog("phase layer matched", layer.matched, "env", layer.n_env);
        if (w == -1) { last_err = layer.e_op;
            slog("layer error op", layer.e_op, "pl", layer.e_pl);
            drop_registration();
            if (last) { result_write(GFXC_LAYER_ERROR, total_matched, last_err); g_rc = GFXC_LAYER_ERROR; return -1; }
            slog("d6 leg end error", layer.e_op, 0, 0);
            *matched_io = total_matched; *last_err_io = last_err; g_rc = GFXC_LAYER_ERROR; return 0; }
        if (w <= 0
#if defined(NAV_FULL_IMAGE)
            ||layer.m_first_pl!=3
#endif
        ) {
            slog("layer no reply env", layer.n_env, "cand", layer.n_cand);
            drop_registration();
            if (last) { result_write(GFXC_LAYER_NOREPLY, 0, 0); g_rc = GFXC_LAYER_NOREPLY; return -1; }
            slog("d6 leg end noreply", 0, 0, 0);
            *matched_io = total_matched; *last_err_io = last_err; g_rc = GFXC_LAYER_NOREPLY; return 0; }
    }

    /* 2. Connect with original sink/stream defaults and a per-method SenderHandle. */
    struct req conn = { .fn = 0xcce };
    if(!d6_begin_method(&conn)){
        drop_registration();
        g_rc=GFXC_SEND_FAIL;
        if(last)result_write(g_rc,total_matched,0);
        return last?-1:0;
    }
    const struct gfx_args connect_args={.a=conn.pend.sender_handle,.b=1};
    {
        int sent = ctrl_send(GFX_CONNECT, &connect_args);
        if (sent != 0 && sent != CTRL_SEND_UNKNOWN) {
            gfx_pending_end(&conn.pend);
            slog("CONNECT blocked before submit", 0, 0, 0);
            drop_registration();
            if (last) result_write(GFXC_SEND_FAIL, total_matched, 0);
            g_rc = GFXC_SEND_FAIL; return last ? -1 : 0; }
    }
    int conn_ok = 0;
    {
        int w = d6_wait_method(CONN_WAIT_MS,&conn,GFX_CONNECT,&connect_args);
        if (w == 0) permanent_settle_d6(&conn);
        gfx_pending_end(&conn.pend);
        total_matched += conn.matched;
        slog("phase connect matched", conn.matched, "env", conn.n_env);
        if (w == -1) { last_err = conn.e_op;
            release_connection();
            slog("connect error op", conn.e_op, "pl", conn.e_pl);
            drop_registration();
            if (last) result_write(GFXC_CONN_ERROR, total_matched, last_err);
            g_rc = GFXC_CONN_ERROR; return last ? -1 : 0; }
        if (w <= 0) {
            release_connection();
            slog("connect no reply env", conn.n_env, "cand", conn.n_cand);
            drop_registration();
            if (last) result_write(GFXC_CONN_NOREPLY, total_matched, 0);
            g_rc = GFXC_CONN_NOREPLY; return last ? -1 : 0; }
        conn_ok = 1;
    }

#if defined(NAV_FULL_IMAGE)
    navram_map_observed();
    /* Connect publishes a new native phase. The preceding ready pulse
     * only covered negotiation, and an immediate Rate2 can beat ready23. */
    if (perm_enabled && !perm_wait_d6_authority()) {
        g_tx_terminal = TT_DENIED;
        slog("POST_CONNECT_READY_WAIT_ENDED", perm_generation, 0, 0);
        ns_trace_admit(TRC_ADMIT_DENIED);
        goto d6_cleanup;
    }
#endif

    /* 3. readiness probes. WS-050: under NAV_FULL_IMAGE the rate Get feeds
     *    the admission journal — the gate below requires a correlated
     *    current-session rate allowed by the compile-time policy. Non-NAVFULL builds keep the original
     *    non-gating probe semantics. */
    struct req sync = { .fn = 0x400 }, rate = { .fn = 0x402 };
    gfx_pending_begin(&sync.pend, g_app, g_thread, sync.fn, gfx_ops_for(sync.fn), g_fb);
    if (!perm_enabled && ctrl_send(GFX_SYNC_GET, 0) == 0)
        await_reply(PROBE_WAIT_MS, &sync, OP_ERROR_PROP);
    gfx_pending_end(&sync.pend);
    gfx_pending_begin(&rate.pend, g_app, g_thread, rate.fn, gfx_ops_for(rate.fn), g_fb);
#if defined(NAV_FULL_IMAGE)
    g_rj.gets++;
#endif
    if (ctrl_send(GFX_RATE_GET, 0) == 0 &&
        !await_reply(PROBE_WAIT_MS, &rate, OP_ERROR_PROP)) permanent_settle_d6(&rate);
    gfx_pending_end(&rate.pend);
    total_matched += sync.matched + rate.matched;
#if defined(NAV_FULL_IMAGE)
    rate_note(&rate);
    const unsigned rate_needed = perm_enabled && perm_generation > 1u ? 2u : 1u;
    unsigned positive_gets = !rate.e_seen && rate.matched == 1u && rate.rate_count == 1u &&
                             rate_allows_tx(rate.rate_last);
    /* Bounded rate-wait: re-poll until the journal holds a policy-permitted
     * value or the original window expires. Invalid/silent/error replies
     * never update the correlated journal or authorize TX. */
    {
        unsigned rate_end = now_ms() + RATE2_WAIT_MS;
        while (!perm_drained && !g_rate_veto &&
               (!rate_allows_tx(g_rj.last) || (rate_needed == 2u && positive_gets < rate_needed)) &&
               !g_clock_bad && !navsd_abort_requested() &&
               navsd_video_lease_valid() && (int32_t)(now_ms() - rate_end) < 0) {
            struct req rg = { .fn = 0x402 };
            if (!gfx_pending_begin(&rg.pend, g_app, g_thread, rg.fn,
                                   gfx_ops_for(rg.fn), g_fb)) break;
            g_rj.gets++;
            if (ctrl_send(GFX_RATE_GET, 0) == 0 &&
                !await_reply(RATE_OBS_WAIT_MS, &rg, OP_ERROR_PROP)) permanent_settle_d6(&rg);
            gfx_pending_end(&rg.pend);
            rate_note(&rg);
            if (!rg.e_seen && rg.matched == 1u && rg.rate_count == 1u && rate_allows_tx(rg.rate_last))
                ++positive_gets;
            else
                positive_gets = 0;
        }
        slog("rate wait done last", g_rj.last, "gets", g_rj.gets);
    }
#endif
    slog("phase probes sync", sync.matched, "rate", rate.matched);
    slog("probe sync last op", sync.last_op, "pl", sync.last_pl);
    slog("probe rate last op", rate.last_op, "pl", rate.last_pl);

    /* 4. session admission. conn_ok is provably 1 here (all w<=0 paths
     *    returned early). WS-050 adds two preconditions inside
     *    NAV_FULL_IMAGE: (a) the CURRENT-session correlated rate journal
     *    must hold a policy-permitted value — Rate0, silence, error and
     *    foreign/stale values all deny (Rate1 also denies by default);
     *    (b) the remaining profile budget must cover the
     *    pump window plus the mandatory post-TX/disconnect reserve —
     *    otherwise the honest INSUFFICIENT_TX_BUDGET terminal is recorded
     *    and no TX is authorized (mandatory release still runs, bounded
     *    by the same leg-expiry machinery as every other path). */
    if (conn_ok) {
#if defined(NAV_FULL_IMAGE)
        if (perm_drained || g_rate_veto || !rate_allows_tx(g_rj.last) ||
            (rate_needed == 2u && positive_gets < rate_needed)) {
            g_tx_terminal = g_rj.last == 0xff ? TT_RATE_SILENT : TT_RATE_NOT_2;
            slog("tx denied rate", g_rj.last, "first", g_rj.first);
            ns_trace_admit(TRC_ADMIT_DENIED);
        } else if (!perm_enabled && navsd_leg_remaining_ms() < TX_HOLD_MS + POSTTX_RESERVE_MS) {
            g_tx_terminal = TT_BUDGET;
            slog("TX_DENIED_BUDGET remaining", navsd_leg_remaining_ms(), 0, 0);
            ns_trace_admit(TRC_ADMIT_DENIED);
        } else {
            admit_go();
            if (!g_admitted) g_tx_terminal = TT_DENIED;
        }
#else
        admit_go();
#endif
    }

    /* 5. hold until TX completes or deadline, collecting notifications.
     *    WS-050 post-admission observation: a bounded
     *    Get re-samples DataRate; a matched policy-denied value, lease loss,
     *    abort or leg expiry revokes `go` BEFORE any further submit (the
     *    pump polls `go` ~250 ms — unlink is the real revocation; an
     *    already-fetched block still in flight is not recallable). One
     *    clip, one attempt — the gate is never re-armed. */
    {
        unsigned t0 = now_ms();
#if defined(NAV_FULL_IMAGE)
        /* no live admitted session -> TX is unreachable; keep the
         * post-connect window bounded for late sink replies instead of
         * waiting for txdone. WS-041: the long hold exists only when the
         * pump was actually authorized. */
        const unsigned image_wait=g_admitted?TX_HOLD_MS:8000u;
        unsigned playing_observation_ms = perm_enabled ? PERM_RATE_OBS_MS : RATE_OBS_MS;
        unsigned next_obs = now_ms() + (g_paused ? 500u : playing_observation_ms);
        unsigned resume_rate2 = 0, rate_misses = 0;
        if (perm_enabled && g_admitted) ns_permanent_playing();
#else
        const unsigned image_wait=SESSION_DEAD_MS;
#endif
        unsigned iters=image_wait/200u+8;
        const int persistent_playing = perm_enabled && g_admitted;
        unsigned unchanged_ticks = 0, previous_tick = t0;
        for (unsigned it = 0; persistent_playing || it < iters; it++) {
            if (persistent_playing) {
                unsigned tick = now_ms();
                if (tick != previous_tick) unchanged_ticks = 0;
                previous_tick = tick;
                if (++unchanged_ticks > 1024u) g_clock_bad = 1;
            }
            if (tx_is_done() || g_clock_bad) break;
            if (!persistent_playing && now_ms() - t0 >= image_wait) break;
#if defined(NAV_FULL_IMAGE)
            navram_poll();
            {
                unsigned ak = navsd_abort_kind();
                if (ak) { g_rev = ak == 1 ? TT_REV_ABORT : TT_REV_EXPIRY; break; }
            }
            if (g_rev) break;
            if (g_admitted && (!navsd_video_lease_valid() || !navsd_cm_accepted())) { g_rev = TT_REV_LEASE; break; }
            if (!perm_enabled && g_paused && now_ms()-g_pause_at>=8000u) { g_rev=TT_REV_RATE;break; }
            if (g_admitted && !navsd_selection_permitted()) { g_rev = TT_REV_SELECTION; break; }
            if (g_admitted && (int32_t)(now_ms() - next_obs) >= 0) {
                struct req ro = { .fn = 0x402 };
                unsigned paused_before = g_paused;
                uint32_t view_before = perm_view_epoch;
                unsigned observation_delay = playing_observation_ms;
                if (gfx_pending_begin(&ro.pend, g_app, g_thread, ro.fn,
                                      gfx_ops_for(ro.fn), g_fb)) {
                    g_rj.gets++;
                    if (perm_enabled) {
                        observation_delay = permanent_rate_observe(&ro, &rate_misses);
                    } else if (ctrl_send(GFX_RATE_GET, 0) == 0 &&
                        !await_reply(RATE_OBS_WAIT_MS, &ro, OP_ERROR_PROP)) permanent_settle_d6(&ro);
                    gfx_pending_end(&ro.pend);
                    rate_note(&ro);
                    if (perm_drained) { media_revoke(TT_REV_RATE); break; }
                    if(ro.e_seen){media_revoke(TT_REV_RATE);break;}
                    if(g_rev)break;
                    if (perm_enabled) {
                        permanent_rate_resume(&ro, paused_before, view_before, &resume_rate2);
                    } else if(g_paused && !g_rate_veto && ro.rate_count && rate_allows_tx(ro.rate_last) &&
                       ro.rate_sequence>g_rate_zero_sequence &&
                       g_rate_positive_sequence==ro.rate_sequence) {
                        navram_poll();
                        if(g_clock_bad || navsd_abort_requested() || file_exists(F_TXDONE) ||
                           now_ms()-t0>=image_wait || now_ms()-g_pause_at>=8000u ||
                           !navsd_cm_accepted() || !navsd_video_lease_valid() ||
                           !navsd_selection_permitted() || !navsd_hmi_confirmed()) {
                            media_revoke(TT_REV_RATE);break;
                        }
                        /* Same session and source: no new Allocate, CM or Connect.
                         * GO publication happens while valid pause still dominates. */
                        if (!g_live_map.record) clear_own_go();
                        g_admitted=0;admit_go();
                        if(!g_admitted){media_revoke(TT_DENIED);break;}
                        /* GO publication may block. Pause still dominates it;
                         * recheck the actual clock and every admission gate
                         * before removing that last submission barrier. */
                        navram_poll();
                        if(g_clock_bad || navsd_abort_requested() || file_exists(F_TXDONE) ||
                           now_ms()-t0>=image_wait || now_ms()-g_pause_at>=8000u ||
                           !navsd_cm_accepted() || !navsd_video_lease_valid() ||
                           !navsd_selection_permitted() || !navsd_hmi_confirmed() ||
                           pause_marker_state()!=1) {
                            media_revoke(TT_REV_RATE);break;
                        }
                        if (g_live_map.record && !mapped_publish(AA_MAP_GO)) {
                            media_revoke(TT_DENIED); break;
                        }
                        g_resumes++;g_paused=0;clear_own_pause();
                        slog("MEDIA_RESUME_RESTART",g_resumes,"pause_ms",now_ms()-g_pause_at);
                    }
                }
                next_obs = now_ms() + (g_paused ? 500u : observation_delay);
            }
            if (persistent_playing && !perm_service_playing()) break;
            if (g_live_map.record && g_admitted && g_tx_active && !g_paused) {
                if (g_clock_bad || g_rev || navsd_abort_requested() ||
                    !navsd_video_lease_valid() || !navsd_cm_accepted() ||
                    !navsd_selection_permitted() || !mapped_publish(AA_MAP_GO)) {
                    media_revoke(TT_REV_LEASE); break;
                }
            }
#endif
            struct req tail = { 0 };
            collect(200, &tail);
        }
    }

#if defined(NAV_FULL_IMAGE)
d6_cleanup:
    /* revoke live pump permission before disconnect/lease release —
     * normal end (txdone/deadline) and every revocation share this path */
    if (!perm_enabled) g_tx_active=0;
    if (g_admitted && !g_rev) g_rev = TT_DONE;
    if (g_rev && g_rev != TT_BUDGET) {
        clear_own_go();
        ns_trace_admit(TRC_ADMIT_REVOKED);
        slog("go revoked reason", g_rev, 0, 0);
        if (!g_tx_terminal) g_tx_terminal = g_rev == TT_DONE ? TT_DONE : g_rev;
    } else {
        clear_own_go();
    }
    clear_own_pause();g_paused=0;
    navram_ready_diagnostic(now_ms());
    /* Bounded, read-only post-TX observation. No request before the existing
     * admission/TX path; no diagnostic can authorize or prolong the pump.
     * Reply bytes are observations, never decode/image success evidence.
     * Registration and the live lease remain owned until normal cleanup. */
    if (!perm_enabled && g_admitted && file_exists(F_TXDONE) && navsd_video_lease_valid() &&
        !navsd_abort_requested()) {
        const unsigned fns[2] = {0x400, 0x402};
        const enum gfx_command cmds[2] = {GFX_SYNC_GET, GFX_RATE_GET};
        slog("posttx probes begin", 2, 0, 0);
        for (unsigned k = 0; k < 2; k++) {
            if (navsd_abort_requested() || !navsd_video_lease_valid()) break;
            struct req post = { .fn = (uint16_t)fns[k] };
            if (!gfx_pending_begin(&post.pend, g_app, g_thread, post.fn,
                                   gfx_ops_for(post.fn), g_fb)) continue;
            int sent = ctrl_send(cmds[k], 0);
            g_post_a[k]++;
            if (sent == 0) await_reply(PROBE_WAIT_MS, &post, OP_ERROR_PROP);
            gfx_pending_end(&post.pend);
            unsigned valid = post.matched && !post.e_seen &&
                post.m_first_op == 12 && post.m_first_len == 1 && post.m_first_pl <= (k ? 2 : 1);
            g_post_m[k] = post.matched;
            g_post_v[k] = valid ? post.m_first_pl : 0xff;
            if (k == 1 && valid) rate_note(&post);
            slog("posttx status fn", fns[k], "valid", valid);
            slog("posttx matched", post.matched, "value", post.m_first_pl);
            slog("posttx error", post.e_seen, "send_failed", sent != 0);
        }
        slog("posttx probes end", 0, 0, 0);
    }
    navsd_cleanup_begin();
#endif
    /* 6. own disconnect — same connection we opened */
    if (perm_enabled) release_connection();
    else {
        struct req disc = { .fn = 0xccf };
        gfx_pending_begin(&disc.pend, g_app, g_thread, disc.fn, gfx_ops_for(disc.fn), g_fb);
        struct gfx_args a; a.a = 0; a.b = 1;
        ctrl_send(GFX_DISCONNECT, &a);
        await_reply(DISC_WAIT_MS, &disc, OP_ERR_METH);
        gfx_pending_end(&disc.pend);
        slog("phase disconnect matched", disc.matched, "env", disc.n_env);
    }

    /* 7. drop the F0 registration (kind=3 unregister is silent by contract) */
    drop_registration();

    if (last) result_write(GFXC_DONE, total_matched, last_err);
    slog("d6 leg exit matched", total_matched, "admitted", (unsigned)g_admitted);
    g_rc = GFXC_DONE;
    *matched_io = total_matched; *last_err_io = last_err;
    return last ? -1 : 0;
}

/* D8 PictureServer probe leg (WS-039): register {fb=d8,inst1} as kind-3
 * client, then run a bounded read-only probe sequence over the recovered
 * open question "does the remote-provider route deliver replies at all".
 * Every outcome is logged; no replies fabricated; unregister always runs.
 * R1-4: default probe restricted to proven zero-arg contracts — 0x500 only.
 * Picture Gets ({string id,u8,u8} args, unproven serialization) are not
 * sent until argument recovery + native parser fixture + exact tests. */
static int ps_probe_leg(unsigned *matched_io) {
    /* R1-4: default physical probe is restricted to fns with a PROVEN
     * complete zero-argument request contract — 0x500 PictureServerAbilities
     * only. Picture Gets require {string resourceId,u8,u8} whose wire
     * serialization is unproven; an empty request cannot diagnose routing
     * and is not sent. Other fns re-enter only after argument recovery +
     * a bounded native parser fixture. */
    static const uint16_t fns[] = {0x500};
    unsigned total = *matched_io;
    if (!do_register(&total, 1)) return g_rc;
    for (unsigned i = 0; i < sizeof(fns)/sizeof(fns[0]); i++) {
        struct req r = { .fn = fns[i] };
        if (!gfx_pending_begin(&r.pend, g_app, g_thread, r.fn, gfx_ops_for(r.fn), g_fb))
            continue;
        struct gfx_args a; a.a = fns[i]; a.b = 1; a.c = a.d = 0;
        if (ctrl_send(GFX_PS_CALL, &a) != 0) {
            gfx_pending_end(&r.pend);
            slog("ps probe send fail fn", r.fn, 0, 0); break;
        }
        int w = await_reply(PROBE_WAIT_MS, &r, OP_ERROR_PROP);
        gfx_pending_end(&r.pend);
        total += r.matched;
        slog("ps probe fn", r.fn, "w", (unsigned)w);
        slog("ps probe matched", r.matched, "env", r.n_env);
        if (r.e_seen) slog("ps probe err op", r.e_op, "pl", r.e_pl);
        if (r.matched) slog("ps probe first op", r.m_first_op, "pl", r.m_first_pl);
    }
    drop_registration();
    result_write(GFXC_DONE, total, 0);
    slog("ps probe exit matched", total, 0, 0);
    g_rc = GFXC_DONE; return g_rc;
}

#if defined(NAVSOURCE_CLIENT)
#include "nav_source_probe.inc"
#elif defined(NAVSD_CLIENT)
static void navsd_snapshot(const char*stage,unsigned state){
 char b[128];unsigned n=0;
 cat_str(b,sizeof b,&n,stage);cat_str(b,sizeof b,&n," lease=");cat_u(b,sizeof b,&n,state);
 cat_str(b,sizeof b,&n," tick=");cat_u(b,sizeof b,&n,now_ms());cat_ch(b,sizeof b,&n,'\n');
 int fd=g.open(ppath("navsd_state.txt"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);
 if(fd>=0){g.write(fd,b,n);g.close(fd);}
}
static void navfull_record_result(unsigned rc,unsigned admitted,unsigned matched,unsigned err){
 char b[512];unsigned n=0;
 cat_str(b,sizeof b,&n,"control_rc=");cat_u(b,sizeof b,&n,rc);
 cat_str(b,sizeof b,&n," admitted=");cat_u(b,sizeof b,&n,admitted);
 cat_str(b,sizeof b,&n," matched=");cat_u(b,sizeof b,&n,matched);
 cat_str(b,sizeof b,&n," error_op=");cat_u(b,sizeof b,&n,err);
 /* WS-050 terminal summary: rate journal + admission terminal + post-TX
  * reads. rate_first/last=255 means no valid correlated value seen.
  * rate2_correlated reports OBSERVED correlation (a valid peer-bound
  * current-session 2) independently of admission — a later budget/HMI/
  * lease denial keeps correlated=1 with admitted=0 (review P2).
  * revocation names WHY `go` was pulled. */
 cat_str(b,sizeof b,&n," rate_first=");cat_u(b,sizeof b,&n,g_rj.first);
 cat_str(b,sizeof b,&n," rate_last=");cat_u(b,sizeof b,&n,g_rj.last);
 cat_str(b,sizeof b,&n," rate2_seen=");cat_u(b,sizeof b,&n,g_rj.seen2);
 cat_str(b,sizeof b,&n," rate2_correlated=");cat_u(b,sizeof b,&n,g_rj.seen2);
 cat_str(b,sizeof b,&n," rate_veto=");cat_u(b,sizeof b,&n,g_rate_veto);
 cat_str(b,sizeof b,&n," rate_epoch=");cat_u(b,sizeof b,&n,g_rate_sequence);
 cat_str(b,sizeof b,&n," rate_zero_epoch=");cat_u(b,sizeof b,&n,g_rate_zero_sequence);
 cat_str(b,sizeof b,&n," rate_positive_epoch=");cat_u(b,sizeof b,&n,g_rate_positive_sequence);
 cat_str(b,sizeof b,&n," resumes=");cat_u(b,sizeof b,&n,g_resumes);
 cat_str(b,sizeof b,&n," tx_terminal=");cat_str(b,sizeof b,&n,tt_name(g_tx_terminal));
 cat_str(b,sizeof b,&n," revocation=");cat_str(b,sizeof b,&n,tt_name(g_rev));
 cat_str(b,sizeof b,&n," post_sync=");cat_u(b,sizeof b,&n,g_post_a[0]);
 cat_ch(b,sizeof b,&n,'/');cat_u(b,sizeof b,&n,g_post_m[0]);
 cat_ch(b,sizeof b,&n,'/');cat_u(b,sizeof b,&n,g_post_v[0]);
 cat_str(b,sizeof b,&n," post_rate=");cat_u(b,sizeof b,&n,g_post_a[1]);
 cat_ch(b,sizeof b,&n,'/');cat_u(b,sizeof b,&n,g_post_m[1]);
 cat_ch(b,sizeof b,&n,'/');cat_u(b,sizeof b,&n,g_post_v[1]);
 cat_ch(b,sizeof b,&n,'\n');
 int fd=g.open(ppath("video_result.txt"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);
 if(fd>=0){g.write(fd,b,n);g.close(fd);}
}
#define NAV_VIDEO_RESULT(rc,admitted,matched,err) navfull_record_result((rc),(admitted),(matched),(err))
#define NAV_PROGRESS(stage,state) navsd_snapshot((stage),(state))
#include "trial_profile.h"   /* WS-043: bounded profile matrix */
#include "batch_runner.h"    /* WS-043: sequential isolation contract */
#include "nav_sd_probe.inc"
static void ns_permanent_playing(void){ns_leg_end=0;}
static void navram_map_observed(void){if(nr_enabled){nav_native_map(&nr_state,1);nr_emitted=0;navram_poll();}}
#if defined(NAV_FULL_IMAGE)
int navfull_fsm(void){return nav_source_probe();}
#if defined(GFXC_HOST)
void navfull_test_abort(unsigned tick){ns_abort=1;ns_cleanup_end=tick+27000u;clear_own_go();}
#endif
#endif
#endif

#ifndef GFXC_HOST
/* ================= target entry ================= */
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern int   open(const char *, int, ...);
extern int   close(int);
extern long  read(int, void *, UL);
extern long  write(int, const void *, UL);
extern int   nanosleep(const void *, void *);
extern int   clock_gettime(int, void *);
extern int   unlink(const char *);
extern int   rename(const char *, const char *);
extern char *getenv(const char *);
extern int  *__get_errno_ptr(void);
extern void *memcpy(void *, const void *, UL);
extern void *memset(void *, int, UL);
extern void  _exit(int);

static void (*sal_attr_fn)(void *);
static U (*sal_create_fn)(void (*)(void *), void *, void *);
static int (*sal_run_fn)(void);
static void *g_salh;
static volatile int fsm_done, fsm_rc;

#include "direct_endpoint.h"
static int publish_endpoint(void){
 char*enabled=g.getenv("AAVIDEO_DIRECT");if(!enabled||enabled[0]!='1')return 1;
 unsigned*ch=(unsigned*)dlsym(g_salh,"SAL_I_RT_Channel");void*h=dlopen("libc.so.3",1);
 int(*pid_fn)(void)=h?(int(*)(void))dlsym(h,"getpid"):0;
 unsigned char b[64];if(!ch||!pid_fn||ch[0]!=(unsigned)pid_fn()||!de_pack(b,ch[0],ch[1],g_app,g_thread,g.getenv("AAVIDEO_SESSION")))return 0;
 int f=g.open(ppath("reply_endpoint.bin"),Q_WRONLY|Q_CREAT|Q_TRUNC,0600);if(f<0)return 0;
 long n=g.write(f,b,64);int rc=g.close(f);slog("private endpoint bytes",(unsigned)n,"channel",ch[1]);return n==64&&rc==0;
}
static void fsm_trampoline(void *arg) {
    (void)arg;
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
    if (perm_enabled) {
        struct gfx_control_priority priority = gfx_control_raise_priority(AIDNAV_GFX_CONTROL_PRIORITY);
        slog("CONTROL_THREAD_PRIORITY", (unsigned)priority.before, "effective", (unsigned)priority.after);
        slog("CONTROL_THREAD_POLICY", (unsigned)priority.policy, "error", (unsigned)priority.error);
    }
#endif
#if defined(NAVSOURCE_CLIENT)||defined(NAVSD_CLIENT)
    fsm_rc = nav_source_probe();
#else
    fsm_rc = gfxc_fsm();
#endif
    __atomic_store_n(&fsm_done, 1, __ATOMIC_RELEASE);
}

static unsigned env_app(void) {
    char *e = getenv("AAVIDEO_APP");
    if (!e || !e[0]) return 107;
    unsigned v = 0;
    for (; *e >= '0' && *e <= '9'; e++) v = v * 10 + (unsigned)(*e - '0');
    if (*e || v == 0 || v > 255) return 107;
    return v;
}

int probe_main(int ac, char **av, void *sp, void *arg) {
    (void)ac; (void)av; (void)sp; (void)arg;

    /* libc io */
    g.open = open; g.close = close; g.read = read; g.write = write;
    g.nanosleep = nanosleep; g.clock_gettime = clock_gettime;
    g.unlink = unlink; g.rename = rename; g.getenv = getenv;
    g.errno_ptr = __get_errno_ptr;

    /* output dir override (fixture only; production default unchanged) */
    {
        char *d = getenv("AAVIDEO_DIR");
        if (d && d[0]) { unsigned n = 0; while (d[n] && n < sizeof(g_dir)-1) { g_dir[n]=d[n]; n++; } g_dir[n]=0; }
    }

    const char *permanent = getenv(AA_PERM_ENV);
    perm_enabled = permanent && permanent[0] == '1' && !permanent[1];
    if (perm_enabled) {
        const char *offered = getenv(AA_PERM_PAGE_ENV);
        const char *expected = ppath(AA_PERM_PAGE_FILE);
        unsigned same = 0;
        if (offered) while (offered[same] && offered[same] == expected[same]) ++same;
        perm_parent = (uint32_t)getppid();
        perm_self = (uint32_t)getpid();
        if (!offered || expected[same] || offered[same] || getenv(AA_MAP_ENV) ||
            !aa_perm_boot_from_env(getenv(AA_RING_BOOT_ENV), &perm_boot) ||
            !aa_perm_join(&perm_control, expected, perm_boot, perm_parent)) {
            slog("PERMANENT_CONTROL_DENIED", 0, 0, 0);
            return GFXC_INIT_FAIL;
        }
    }

    if (!perm_enabled) {
        const char *offered = getenv(AA_MAP_ENV);
        if (offered) {
            const char *nonce = getenv("AAVIDEO_SESSION");
            char path[AA_MAP_PATH_CAP];
            int valid = aa_map_name(path, nonce);
            if (valid) {
                unsigned i = 0;
                while (path[i] && path[i] == offered[i]) i++;
                valid = path[i] == offered[i] &&
                        aa_map_join(&g_live_map, path, nonce, (unsigned)getppid());
            }
            if (!valid) {
                slog("MAPPED_CONTROL_DENIED", 0, 0, 0);
                result_write(GFXC_INIT_FAIL, 0, 0);
                return GFXC_INIT_FAIL;
            }
        }
    }
    slog("init dlopen", 0, 0, 0);
    /* libDebugTrace provides the DTS_Client_* syms libXSAL calls inside
     * SAL_Init (ws036fx-c: without it loaded, ldd FATAL kills the process).
     * Load it first so lazy binding finds the symbols in global scope. */
    {
        void *dts = dlopen("libDebugTrace.so", 1);
        slog("init dts", dts ? 1u : 0u, 0, 0);
    }
    /* RTLD_LAZY=1 on QNX: mode 2 is NOW -> eager binding -> dlopen fails on
     * libXSAL's unresolvable DTS_Client_* data refs (they resolve on the
     * real unit via the DTS provider, absent in guest). Lazy matches how
     * NEEDED loading tolerates them (Most runs with the same warnings). */
    g_salh = dlopen("libXSAL.so", 1);
    if (!g_salh) { result_write(GFXC_DLOPEN_FAIL, 0, 0); return 2; }
    slog("init dlopen ok", 0, 0, 0);
    g.sal_get_config = (void(*)(void*))dlsym(g_salh, "SAL_Get_Config");
    g.sal_init       = (int(*)(void*))dlsym(g_salh, "SAL_Init");
    g.sal_app        = (U(*)(void))dlsym(g_salh, "SAL_Get_App_Id");
    g.sal_thread     = (U(*)(void))dlsym(g_salh, "SAL_Get_Thread_Id");
    g.sal_send       = (int(*)(U,U,U,const void*,U))dlsym(g_salh, "SAL_Send");
    g.sal_recv       = (void*(*)(U))dlsym(g_salh, "SAL_Receive_Timeout");
    g.sal_queue      = (int(*)(U,U,U,U))dlsym(g_salh, "SAL_Create_Queue");
    g.sal_stat_queue = (int(*)(int,void*))dlsym(g_salh, "SAL_Stat_Queue");
    sal_attr_fn      = (void(*)(void*))dlsym(g_salh, "SAL_Init_Thread_Attr");
    sal_create_fn    = (U(*)(void(*)(void*),void*,void*))dlsym(g_salh, "SAL_Create_Thread");
    sal_run_fn       = (int(*)(void))dlsym(g_salh, "SAL_Run");
    if (!g.sal_get_config || !g.sal_init || !g.sal_app || !g.sal_thread ||
        !g.sal_send || !g.sal_recv || !g.sal_queue || !sal_attr_fn ||
        !sal_create_fn || !sal_run_fn) { result_write(GFXC_DLSYM_FAIL, 0, 0); return 3; }
    slog("init syms ok statq", g.sal_stat_queue ? 1u : 0u, 0, 0);

    /* App id: fixed 107 only (env override for the isolated fixture).
     * No range scan — the original send showed SAL max 107, and the
     * collision semantics of SAL_Init above that are unproven. A failed
     * init = occupied/conflict, not "try the next id". */
    unsigned app = env_app();
    {
        U cfg[16]; memset(cfg, 0, sizeof cfg);
        g.sal_get_config(cfg);
        cfg[0] = (cfg[0] & ~255u) | app; cfg[1] = 1;
        if (!g.sal_init(cfg)) { result_write(GFXC_APP_OCCUPIED, 0, 0); return 4; }
    }
    slog("init app ok", app, 0, 0);
    publish_private_endpoint=publish_endpoint;

    U attr[8]; memset(attr, 0, sizeof attr);
    sal_attr_fn(attr); attr[1] = 1;
    U tid = sal_create_fn(fsm_trampoline, 0, attr);
    if (tid == 0xffffffffu) { result_write(GFXC_THREAD_FAIL, 0, 0); return 11; }
    slog("init thread ok", tid, 0, 0);
    /* WS-041: no event1495/1498 sends at all — the inspected NAV's 1496
     * ACK is hardcoded to app100/thread2 and this owner Most has no
     * TSAPIL adapter; the R15 blind send was a rejected guess. Session
     * proof is CM op13 accept + live lease + correlated Connect only. */

    /* SAL_Create_Thread only enters its callback while the process sits in
     * SAL_Run (proven by the self-IPC probe). Run it — it returns when the
     * managed context ends — then keep a bounded supervisor window. */
    {
        slog("SAL_RUN_BEGIN",0,0,0);
        int rr = sal_run_fn();
        if (!perm_enabled) slog("SAL_RUN_RETURN",(unsigned)rr,"fsm_done",fsm_done);
        if (perm_enabled) {
            /* The managed thread checks the parent lease itself. SAL_Run
             * can return early on this SDK, so keep its one process alive. */
            while (!__atomic_load_n(&fsm_done, __ATOMIC_ACQUIRE))
                if (ms_sleep(200) != 0) {
                    __atomic_store_n(&ns_abort, 1, __ATOMIC_RELEASE);
                    break;
                }
        }
        if (!fsm_done) {
            /* SAL_Run returned while the managed thread still runs — the
             * thread keeps executing (probe-proven). Bounded wait for the
             * FSM to conclude on its own. */
            unsigned t0 = now_ms();
            /* R4-review: batch mode budgets the WHOLE matrix
             * (sum profile stops + per-profile cleanup + slack), never
             * below the legacy single-session deadline. */
#if defined(NAVSD_CLIENT)
            unsigned dead_ms = navsd_supervisor_deadline_ms();
#else
            unsigned dead_ms = SESSION_DEAD_MS;
#endif
            unsigned iters = (dead_ms + 5000u) / 200u + 8;
            for (unsigned i = 0; i < iters && !fsm_done; i++) {
                if (g_clock_bad) break;
                if (now_ms() - t0 >= dead_ms + 5000u) break;
                ms_sleep(200);
            }
        }
#if defined(NAVSD_CLIENT)
        /* R1-1: supervisor expiry must not exit while the probe could be
         * mid-lease. Request cooperative cleanup (release if owned +
         * unregister) and grant one bounded grace window first. */
        if (!fsm_done) {
            ns_abort = 1;
#if defined(NAV_FULL_IMAGE)
            ns_cleanup_end=now_ms()+27000u;
            if (g_live_map.record) aa_map_stop(g_live_map.record);
            else clear_own_go();
#endif
            unsigned t0 = now_ms();
            for (unsigned i = 0; i < 160 && !fsm_done; i++) {
                if (g_clock_bad) break;
                if (now_ms() - t0 >= 30000u) break;
                ms_sleep(200);
            }
        }
#endif
        if (!fsm_done) { result_write(GFXC_FSM_STALLED, 0, 0); return 13; }
        (void)rr;
    }
    return fsm_rc == GFXC_DONE ? 0 : fsm_rc;
}
#endif /* !GFXC_HOST */
