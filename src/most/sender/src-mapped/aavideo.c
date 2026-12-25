/* aavideo.so — WS-036 bounded in-process test-image sender inside owner Most.
 *
 * Loaded only via shadow launcher /extbin/apps/bin/Most which execve's
 * /ifs2/Most with LD_PRELOAD (fail-open: no .so -> pure stock).
 *
 * Gates (all must pass before ANY call into Most internals):
 *   1. env AAVIDEO_ARM=1 (set only by the launcher for this process)
 *   2. /proc/self/exefile resolves to a path ending in "/Most"
 *   3. pinned original instruction words at 0x1f4b2c/0x1f5574/0x1f9dfc
 *      match exactly (fail-close on any other Most build)
 *
 * Worker phases:
 *   INV   bounded sampling of the TX state words -> inv.txt/log.txt
 *   CTRL  if "armed" token exists (created by install only): VERIFIED claim
 *         first (armed -> armed.claimed, checked absence) BEFORE spawning
 *         the separate gfxclient process; wait bounded for its
 *         "go"/"fail"/"diag_done" markers. A stale claimed token from an
 *         interrupted session is retired to armed.interrupted and never
 *         re-fires; there is no automatic rearm.
 *   PAT   on "go" ONLY (this client revision never writes "go"): retire
 *         the claim (armed.used) then pump test.ts through owner TX fn,
 *         bounded. Reboots cannot re-fire: the token is gone.
 *
 * Writes: /extbin/aavideo/{status.txt,log.txt,inv.txt,pat_done,txdone}
 * status.txt rewritten (~<=40x, <=2KB). log.txt hard-capped.
 * No per-frame I/O, no /ffs writes, no unbounded files.
 */

extern int   open(const char *, int, ...);
extern int   close(int);
extern long  read(int, void *, unsigned long);
extern long  write(int, const void *, unsigned long);
extern long  readlink(const char *, char *, unsigned long);
extern int   nanosleep(const void *, void *);
extern int   clock_gettime(int, void *);
extern void *malloc(unsigned long);
extern void  free(void *);
extern void *memcpy(void *, const void *, unsigned long);
extern void *memset(void *, int, unsigned long);
extern unsigned long strlen(const char *);
extern int   pthread_create(void *, const void *, void *(*)(void *), void *);
extern int   pthread_detach(void *);
extern int  *__get_errno_ptr(void);
extern char *getenv(const char *);
extern int   unlink(const char *);
extern long  lseek(int, long, int);
extern int   rename(const char *, const char *);
extern int   spawnl(int, const char *, const char *, ...);
extern int   unsetenv(const char *);
extern int   getpid(void);
extern int   setenv(const char *, const char *, int);

#include "qnx_open_flags.h"

/* spawnl modes (QNX <spawn.h>) */
#define P_NOWAIT 1

/* contract addresses (owner Most sha256 fbddae60..., ET_EXEC @0x100000) */
#define A_TX_FN      0x1f4b2c
#define A_READY_FN   0x1f5574
#define A_LEN_FN     0x1f9dfc
#define A_READY_ST   0x24d228u   /* ==7 means ready */
#define A_BUSY       0x24d1c4u   /* struct+40 */
#define A_SEL        0x24d1c0u   /* struct+36, u8 */
#define A_DESTTBL    0x24d1e8u   /* ptr[sel+10] */

/* WS-037 ingress-chain anchors (all read-only observations inside this
 * process; the only WRITE is a per-object vtable shadow pointer on heap).
 * The chain itself lives in observer.c/observer.h (host-testable core);
 * this file only provides the /proc/self/as IO seams + file drains.
 *   0x24c274  app singleton ptr (main -> create+start)
 *   app+152   app-receiver member        (vt == 0x217d90, ctor 0x1ac738)
 *   app+168   embedded receive-ctx       (vt == 0x20f570, ctor 0x16b214)
 *   app+196   ctx+0x1c run flag (u8; 1 while loop 0x16ae30 lives)
 *   app+200   ctx+0x20 dispatch object — written by start fn 0x16b2bc:
 *             0x147bbc()=singleton ptr, 0x147cd8(app)=app+0xf0 — i.e. an
 *             EMBEDDED dispatcher member (vt 0x20e4e0, vt[8]=0x151b0c is
 *             the fb->listener registry lookup); never NULL post-start
 *   app+204   ctx+0x24 reply-enqueue object (vt[4] called post-dispatch;
 *             ctor initialises it to the app-receiver at app+152)
 *   0x24cc0c  NS config-state byte; ingress 0x16b384 drops FBlock!=0xF0/0xF1
 *             packets silently while it is 0 */

/* pinned original instruction bytes (little-endian words) */
static const unsigned char PIN_TX[32] = {
    0x10,0x40,0x2d,0xe9, 0x18,0xd0,0x4d,0xe2, 0x0c,0x00,0x8d,0xe5, 0x01,0x30,0xa0,0xe1,
    0xba,0x30,0xcd,0xe1, 0x00,0x30,0xa0,0xe3, 0x15,0x30,0xcd,0xe5, 0x89,0x02,0x00,0xeb
};
static const unsigned char PIN_RDY[32] = {
    0x08,0xd0,0x4d,0xe2, 0x00,0x30,0xa0,0xe3, 0x07,0x30,0xcd,0xe5, 0x28,0x32,0x0d,0xe3,
    0x24,0x30,0x40,0xe3, 0x00,0x30,0x93,0xe5, 0x07,0x00,0x53,0xe3, 0x01,0x00,0x00,0x1a
};
static const unsigned char PIN_LEN[16] = {
    0x10,0xd0,0x4d,0xe2, 0x00,0x30,0xa0,0xe1, 0xb6,0x30,0xcd,0xe1, 0xb6,0x20,0xdd,0xe1
};

/* WS-037: pins for the observed ingress chain. If any differs, the chain
 * anchors are meaningless for this build -> refuse to observe (fail-closed),
 * diagnostics state the mismatch offset. */
#define A_INGRESS    0x16b384u
#define A_GATEFN     0x1a6fe8u
#define A_RXLOOP     0x16ae30u
#define A_DISPCALL   0x16b550u   /* vt[8] dispatch call site inside ingress */
static const unsigned char PIN_INGRESS[16] = {
    0xf0,0x40,0x2d,0xe9, 0x3c,0xd0,0x4d,0xe2, 0x24,0x00,0x8d,0xe5, 0x20,0x10,0x8d,0xe5
};
static const unsigned char PIN_GATEF[16] = {
    0x0c,0x3c,0x0c,0xe3, 0x24,0x30,0x40,0xe3, 0x00,0x30,0xd3,0xe5, 0x00,0x00,0x53,0xe3
};
static const unsigned char PIN_LOOP[12] = {
    0x10,0x40,0x2d,0xe9, 0x38,0xd0,0x4d,0xe2, 0x1c,0x00,0x8d,0xe5
};
/* 0x16b550..0x16b5bf: ldr ctx->[32]; ldr vt; +32; ldr vt[8]; accessors;
 * blx r4 — the exact instruction sequence our shadow-vtable intercepts */
static const unsigned char PIN_DISP[112] = {
    0x24,0x30,0x9d,0xe5, 0x20,0x30,0x93,0xe5, 0x00,0x30,0x93,0xe5, 0x20,0x30,0x83,0xe2,
    0x00,0x40,0x93,0xe5, 0x24,0x30,0x9d,0xe5, 0x20,0x70,0x93,0xe5, 0x30,0x00,0x9d,0xe5,
    0x4d,0x12,0x00,0xeb, 0x00,0x30,0xa0,0xe1, 0x03,0x60,0xa0,0xe1, 0x30,0x00,0x9d,0xe5,
    0x58,0x12,0x00,0xeb, 0x00,0x30,0xa0,0xe1, 0x03,0x50,0xa0,0xe1, 0x30,0x00,0x9d,0xe5,
    0x75,0x12,0x00,0xeb, 0x00,0x30,0xa0,0xe1, 0x08,0x00,0x53,0xe3, 0x00,0x30,0xa0,0x83,
    0x01,0x30,0xa0,0x93, 0x73,0x30,0xef,0xe6, 0x34,0x20,0x9d,0xe5, 0x00,0x20,0x8d,0xe5,
    0x07,0x00,0xa0,0xe1, 0x06,0x10,0xa0,0xe1, 0x05,0x20,0xa0,0xe1, 0x34,0xff,0x2f,0xe1
};

typedef int (*tx_fn_t)(const void *, unsigned short);

#include "pump_core.h"
#include "live_spool.h"
#include "live_posix.h"
#include "live_map.h"
#include "ts_rebase.h"
#include "arm_token.h"
#include "observer.h"
#include "trace_ring.h"
#include "permanent_control.h"
#include "status_writer.h"
#include "control_probe.h"
#include "permanent_media.h"
#include "../../common/ring_posix.h"

static int g_perm_enabled;
static struct aa_perm_mapping g_perm_map;
static uint64_t g_perm_boot;
static unsigned g_perm_pid, g_perm_tx_generation;
static char g_perm_boot_hex[17] = "0000000000000000";

/* WS-042: producer-side trace — channel70 submit arguments/state at the
 * existing driver call sites. TX_ENDED (producer terminated) is a
 * distinct record class from TX_ALL_SUBMITTED and from DMA_DRAINED
 * (local busy-deassertion evidence — never remote acceptance). */
static unsigned now_ms(void);
static unsigned char rd8(unsigned a);
/* WS-042 review: TX records carry an explicit record kind in m.fb
 * (submit vs producer-ended terminal — never conflated) and a real
 * session identity: an FNV-1a fingerprint of the AAVIDEO_SESSION nonce
 * minted at claim time, so submissions correlate to the session that
 * admitted them. m.function stays the channel id (70); the submit
 * outcome class lives in m.result. */
static char g_nonce[24];              /* tentative defn — real slot below */
static uint64_t tx_session_id(void) {
    static uint64_t s;                  /* computed once on first use */
    if (g_perm_enabled)
        return ((uint64_t)(uint32_t)g_perm_boot << 32) | g_perm_tx_generation;
    if (!s) {
        uint64_t h = 1469598103934665603ull;
        for (unsigned i = 0; g_nonce[i]; i++) { h ^= (unsigned char)g_nonce[i]; h *= 1099511628211ull; }
        s = h ? h : 1;
    }
    return s;
}
static void tx_trace_submit(unsigned n, unsigned cls, const void *b) {
    struct trace_meta m;
    {unsigned char*x=(unsigned char*)&m;unsigned i;for(i=0;i<sizeof m;i++)x[i]=0;}
    m.ms = now_ms();
    m.session = tx_session_id();
    m.boundary = TRC_BND_LOWER_TX;
    m.direction = TRC_OUT;
    m.fb = TRC_TXK_SUBMIT;             /* record kind: driver submission */
    m.function = 70;                   /* channel 70 */
    m.operation = (uint8_t)rd8(A_SEL); /* selector at the call site */
    m.sender_handle = (uint16_t)n;
    m.result = (uint8_t)cls;           /* 0 acc, 1 rej_rdy, 2 rej_busy,
                                         3 rej_unk, 0x41 hard error */
    trace_put(&m, (const unsigned char *)b, n);
}
/* bounded dump publication io (review P2): txtrace.part is committed by
 * rename only after a fully-written dump AND a clean close; a failure
 * keeps the prior file (renamed to .stale), drops the partial temp and
 * publishes an error marker with the failed stage. */
static int  av_tio_open(const char*p){return open(p,Q_WRONLY|Q_CREAT|Q_TRUNC,0666);}
static long av_tio_write(int fd,const void*p,unsigned n){return write(fd,p,n);}
static int  av_tio_close(int fd){return close(fd);}
static int  av_tio_rename(const char*a,const char*b){return rename(a,b);}
static int  av_tio_unlink(const char*p){return unlink(p);}
static const struct trace_io AV_TIO={av_tio_open,av_tio_write,av_tio_close,av_tio_rename,av_tio_unlink};

static unsigned now_ms(void);
static int ms_sleep(unsigned ms);
static int file_exists(const char *p);
static void status_write(const char *state, unsigned sent, unsigned busy, unsigned misc);
static unsigned rd32(unsigned a);
static unsigned char rd8(unsigned a);
static int errno_get(void);
static int g_clock_bad;
static void log_line(const char *a,unsigned v1,const char *b,unsigned v2);
static int session_marker(const char *path);
static void session_clear_go(void);
static enum aa_map_state mapped_state(void);
static struct aa_map_handle g_live_map;
static struct aa_map_cursor g_map_cursor;
static unsigned g_map_creator;
static unsigned g_restart_safe,g_worker_paused,g_worker_resumes,g_worker_pause_at;

static char g_dir[96] = "/extbin/aavideo/";
static char g_shmem[96] = "/dev/shmem/";
static const char *ppath(const char *name) {
    /* rotating buffers: up to 4 paths live at once (publish paths) */
    static char bufs[4][160]; static int sel = 0;
    char *b = bufs[sel]; sel = (sel + 1) & 3;
    unsigned n = 0; const char *p = g_dir;
    while (*p && n < sizeof(bufs[0]) - 40) b[n++] = *p++;
    while (*name && n < sizeof(bufs[0]) - 2) b[n++] = *name++;
    b[n] = 0;
    return b;
}
#define F_STATUS  ppath("status.txt")
#define F_LOG     ppath("log.txt")
#define F_LOGPREV ppath("log.prev.txt")
#define F_INV     ppath("inv.txt")
#define F_BOOTS   ppath("boots.txt")
#define F_ARMED   ppath("armed")
#define F_ARMUSED ppath("armed.used")
#define F_ARMFAIL ppath("armed.failed")
#define F_GO      ppath("go")
#define F_PAUSE   ppath("pause")
#define F_CF_FAIL ppath("ctrl_fail")
#define F_DIAG    ppath("diag_done")
#define F_PATTERN ppath("test.ts")
#define F_META    ppath("test.meta")
#define F_DONE    ppath("pat_done")
#define F_TXDONE  ppath("txdone")
#define F_SKEY    ppath("session.key")
#define F_SESP    ppath("session.prev.txt")
#define F_SESSION ppath("session.txt")
#define F_ARMEXP  ppath("armed.expired")
#define F_CLIENT  "/extbin/apps/bin/gfxclient"

#define MAX_LOG_LINES   300
#define MAX_PATTERN     (8u*1024u*1024u)
#define MAX_BLOCK       6392u          /* 34*188 */
#define PAT_DEADLINE_MS 30000u
#define LIVE_DEADLINE_MS 60000u
#define RDY_WINDOW_MS   90000u
#define INV_WINDOW_MS   10000u
#define INV_STEP_MS     250u
#ifndef ARM_WAIT_MS
#define ARM_WAIT_MS     240000u         /* bounded rendezvous for armed: covers
                                         * runHMI-time arm (normal path) and a
                                         * late boot-hook fallback arm. Never
                                         * unbounded; expiry is explicit. */
#endif
#define ARM_POLL_MS     250u
#ifndef CTRL_WAIT_MS
#define CTRL_WAIT_MS    120000u        /* client negotiation budget — both-mode
                                        * worst case = full D6 (~75s incl.
                                        * session hold) + bounded D8 leg */
#endif
#define BUSY_SLEEP_MS   2u
#define BUSY_SAME_MAX   3000u          /* ~6s stuck on one block -> abort */
#define SLEEP_FAIL_MAX  4u             /* consecutive failed sleeps -> abort */

/* AAVIDEO_TX is the explicit build switch for the transmit machinery.
 * Discovery builds compile without ANY TX code (no tx_fn cast, no pump
 * calls) so the diagnostic package is physically incapable of transmitting.
 * The final package is built with -DAAVIDEO_TX=1 and separately evidenced. */
#ifndef AAVIDEO_TX
#define AAVIDEO_TX 0
#endif

/* pump io shims over platform — TX build only (discovery compiles without) */
#if AAVIDEO_TX
/* R10: two bounded TX routes. Preferred is the stock producer interface —
 * /dev/transport_server/spawn/isoTX (exact path from NavigationServer
 * initFPK) — a plain fd write, no private-address call. Fallback is the
 * in-process owner lower-TX entry (valid only while this .so is preloaded
 * inside the real Most). Both are measured, not assumed. */
/* WS-041: the pump counts rejections at the same synchronized boundary
 * the driver itself checks — a return-0 from the private entry is NOT a
 * single "busy" class (R12 conflated ready!=7 and real busy). Classes:
 * acc = accepted submission, rej_rdy = state word !=7, rej_busy = ready
 * but busy word asserted, rej_unk = neither observed (reported, never
 * interpreted). drain_obs/sel_changes are coarse samples taken at the
 * ~1 Hz progress hook — a busy deassertion is local queue drain evidence,
 * explicitly NOT remote/display acceptance. */
enum live_stage {
    LIVE_CONTROL, LIVE_CURRENT, LIVE_READ, LIVE_SLEEP,
    LIVE_DRIVER, LIVE_TX, LIVE_PROGRESS, LIVE_STAGE_COUNT
};

struct live_timing {
    unsigned calls, total_ms, max_ms, invalid_clock;
};

struct live_profile {
    struct live_timing stage[LIVE_STAGE_COUNT];
    unsigned requested_sleep_ms, prior_tx_ms, max_tx_gap_ms, tx_seen;
};

static void live_sample(struct live_profile *profile, enum live_stage stage, unsigned start) {
    unsigned end = now_ms();
    struct live_timing *timing = &profile->stage[stage];
    timing->calls++;
    if (g_clock_bad || end < start) {
        timing->invalid_clock++;
        return;
    }
    unsigned elapsed = end - start;
    timing->total_ms += elapsed;
    if (elapsed > timing->max_ms) timing->max_ms = elapsed;
}

struct tx_route {
    unsigned char *clip;
    unsigned clip_size;
    tx_fn_t fn; int fd;
    struct live_profile *live_profile;
    unsigned acc, rej_rdy, rej_busy, rej_unk;
    unsigned drain_obs, sel_changes, last_sel, prev_busy;
};
static int pump_tx_shim(const void *b, unsigned short n, void *ctx) {
    struct tx_route *r = (struct tx_route *)ctx;
    if (r->fd >= 0) {
        /* fd opened O_NONBLOCK: w==n accepted; EAGAIN/w==0 counts as a
         * busy retry; a short write (0<w<n) can never be retried without
         * duplicating bytes on the wire -> hard TX error, never resend. */
        unsigned start = r->live_profile ? now_ms() : 0;
        if (r->live_profile && g_clock_bad) return -1;
        long w = write(r->fd, b, n);
        int err = w < 0 ? errno_get() : 0;
        if (r->live_profile) live_sample(r->live_profile, LIVE_DRIVER, start);
        if (w == (long)n) { r->acc++; tx_trace_submit(n, 0, b); return 1; }
        if (w == 0 || (w < 0 && err == Q_EAGAIN)) { tx_trace_submit(n, 2, b); return 0; }
        tx_trace_submit(n, 0x41, b);
        return -1;
    }
    unsigned start = r->live_profile ? now_ms() : 0;
    if (r->live_profile && g_clock_bad) return -1;
    int rc = r->fn(b, n);
    if (r->live_profile) live_sample(r->live_profile, LIVE_DRIVER, start);
    if (rc == 1) { r->acc++; tx_trace_submit(n, 0, b); }
    else if (rc == 0) {
        /* classify only genuine rejections — error returns reach the
         * pump as TXERR and are reported by its own reason field */
        unsigned st = rd32(A_READY_ST), bz = rd32(A_BUSY);
        if (st != 7u) { r->rej_rdy++; tx_trace_submit(n, 1, b); }
        else if (bz)  { r->rej_busy++; tx_trace_submit(n, 2, b); }
        else          { r->rej_unk++; tx_trace_submit(n, 3, b); }
    } else tx_trace_submit(n, 0x41, b);
    return rc;
}
static unsigned pump_now(void *ctx) { (void)ctx; return now_ms(); }
static void pump_sleep(unsigned ms, void *ctx) { (void)ctx; ms_sleep(ms); }
/* the arm token is consumed (renamed) before TX starts; the live predicate
 * for the pump is the client's "go" marker which survives the session */
static void tx_trace_control(unsigned kind) {
    struct trace_meta m;
    {unsigned char*x=(unsigned char*)&m;for(unsigned i=0;i<sizeof m;i++)x[i]=0;}
    m.ms=now_ms();m.session=tx_session_id();m.boundary=TRC_BND_LOWER_TX;
    m.direction=TRC_OUT;m.fb=(uint8_t)kind;m.function=70;
    m.local_context=g_worker_resumes;trace_put(&m,0,0);
}
static int pump_armed(void *ctx) {
    (void)ctx;
    if(g_clock_bad)return 0;
    if (g_live_map.record) return mapped_state() == AA_MAP_GO;
    int paused=session_marker(F_PAUSE);
    if(paused!=0){
        if(paused<0 || session_marker(F_GO)<0 || rd32(A_READY_ST)!=7u || !g_restart_safe || g_worker_resumes)return 0;
        if(g_worker_paused && now_ms()-g_worker_pause_at>=8000u)return 0;
        if(!g_worker_paused){g_worker_pause_at=now_ms();g_worker_paused=1;tx_trace_control(TRC_TXK_PAUSE);status_write("PAT_PAUSE",0,0,0);log_line("MEDIA_PAUSE_OBSERVED",now_ms(),0,0);}
        return 2;
    }
    if(session_marker(F_GO)!=1)return 0;
    if(g_worker_paused){
        if(now_ms()-g_worker_pause_at>=8000u || rd32(A_READY_ST)!=7u)return 0;
        g_worker_paused=0;g_worker_resumes++;}
    return 1;
}
/* The clip is an owned mutable RAM copy. Retiming changes clock bits only,
 * before the core resets its offset and before another driver call. */
static int pump_restart_clock(unsigned elapsed,unsigned submitted,void *ctx) {
    struct tx_route *route=(struct tx_route*)ctx;struct ts_rebase_result r;
    if(!g_restart_safe || !ts_rebase_clip(route->clip,route->clip_size,submitted,elapsed,&r)){
        log_line("MEDIA_REBASE_REFUSED",submitted,"elapsed_ms",elapsed);return 0;
    }
    log_line("MEDIA_REBASE_SHIFT90",(unsigned)r.shift90,"prefix_bytes",submitted);
    log_line("MEDIA_REBASE_FRAME90",(unsigned)r.frame90,"elapsed_ms",elapsed);
    tx_trace_control(TRC_TXK_RESTART);status_write("PAT_RESTART",0,0,g_worker_resumes);
    log_line("MEDIA_RESTART_BYTE0",g_worker_resumes,0,0);return !g_clock_bad;
}
static void pump_progress(unsigned s, unsigned b, unsigned k, void *ctx) {
    struct tx_route *r = (struct tx_route *)ctx;
    unsigned bz = rd32(A_BUSY), sel = rd8(A_SEL);
    if (r->prev_busy && !bz) r->drain_obs++;
    if (sel != r->last_sel) { r->sel_changes++; r->last_sel = sel; }
    r->prev_busy = bz;
    status_write("PAT_RUN", s, b, k);
}
#endif /* AAVIDEO_TX (pump shims) */

static unsigned g_log_lines;
static int      g_log_broken;

static unsigned env_uint(const char *name, unsigned dflt, unsigned lo, unsigned hi) {
    char *e = getenv(name);
    if (!e || !e[0]) return dflt;
    unsigned v = 0;
    for (; *e >= '0' && *e <= '9'; e++) v = v * 10 + (unsigned)(*e - '0');
    if (*e) return dflt;
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return v;
}

/* ---- tiny formatting ---- */
static unsigned u2s(char *o, unsigned v) {
    char t[12]; unsigned n = 0;
    if (!v) { o[0]='0'; return 1; }
    while (v) { t[n++] = '0' + (v % 10); v /= 10; }
    for (unsigned i = 0; i < n; i++) o[i] = t[n-1-i];
    return n;
}
static unsigned x2s(char *o, unsigned v) {
    unsigned n = 0; o[n++]='0'; o[n++]='x';
    for (int i = 7; i >= 0; i--) { unsigned d=(v>>(4*i))&0xf; o[n++]= d<10?'0'+d:'a'+d-10; }
    return n;
}
static unsigned scpy(char *o, const char *s) { unsigned n=0; while(*s) o[n++]=*s++; return n; }
static unsigned b2h(char *o, const unsigned char *p, unsigned n) {
    unsigned r = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned hi = p[i] >> 4, lo = p[i] & 0xf;
        o[r++] = hi < 10 ? '0' + hi : 'a' + hi - 10;
        o[r++] = lo < 10 ? '0' + lo : 'a' + lo - 10;
    }
    return r;
}

static void log_line(const char *a, unsigned v1, const char *b, unsigned v2) {
    if (g_log_broken || g_log_lines >= MAX_LOG_LINES) return;
    char b8[160]; unsigned n = 0;
    n += scpy(b8+n, a); if (v1 != 0xffffffffu) { b8[n++]=' '; n += x2s(b8+n, v1); }
    if (b) { b8[n++]=' '; n += scpy(b8+n, b); b8[n++]=' '; n += x2s(b8+n, v2); }
    b8[n++]='\n';
    if (g_perm_enabled) {
        (void)status_writer_append(F_LOG, b8, n, MAX_LOG_LINES * sizeof(b8));
        ++g_log_lines;
        return;
    }
    int fd = open(F_LOG, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
    if (fd < 0) { g_log_broken = 1; return; }
    write(fd, b8, n); close(fd);
    g_log_lines++;
}

static void status_write(const char *state, unsigned sent, unsigned busy, unsigned misc) {
    char b8[256]; unsigned n = 0;
    n += scpy(b8+n, "state="); n += scpy(b8+n, state);
    n += scpy(b8+n, "\nsent="); n += u2s(b8+n, sent);
    n += scpy(b8+n, "\nbusy="); n += u2s(b8+n, busy);
    n += scpy(b8+n, "\nmisc="); n += x2s(b8+n, misc);
    if (g_perm_enabled) {
        n += scpy(b8+n, "\nboot="); n += scpy(b8+n, g_perm_boot_hex);
        n += scpy(b8+n, "\nparent="); n += u2s(b8+n, (unsigned)getpid());
        n += scpy(b8+n, "\nend=1");
    }
    b8[n++]='\n';
    if (g_perm_enabled) { (void)status_writer_offer(F_STATUS,b8,n);return; }
    int fd = open(F_STATUS, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
    if (fd < 0 && !g_perm_enabled) fd = open(F_STATUS, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
    if (fd >= 0) { write(fd, b8, n); close(fd); }
}

static int file_exists(const char *p) {
    int fd = open(p, Q_RDONLY);
    if (fd < 0) return 0;
    close(fd); return 1;
}

/* clock failure is latched: any loop polling now_ms() can test
 * g_clock_bad and abort instead of spinning on a dead clock */
static int g_clock_bad;
static int g_clock_errno;

/* QNX target ABI: CLOCK_MONOTONIC=2 (id=1 is CLOCK_SOFTTIME — Linux has it
 * swapped). Verified against qnx_tls_probe.c:124 and guest_main.c:35, both
 * running under the same guest kernel. */
#define AAV_CLOCK_MONOTONIC 2

static int errno_get(void) {
    int *p = __get_errno_ptr();
    return p ? *p : 0;
}

static unsigned now_ms(void) {
    struct { long s; long ns; } ts;
    if (clock_gettime(AAV_CLOCK_MONOTONIC, &ts) != 0) {
        g_clock_bad = 1;
        g_clock_errno = errno_get();
        return 0;
    }
    return (unsigned)(ts.s * 1000u + ts.ns / 1000000u);
}
static int ms_sleep(unsigned ms) {
    struct { long s; long ns; } r = { ms / 1000u, (long)(ms % 1000u) * 1000000l };
    return nanosleep(&r, 0);
}

/* safe address-space read via /proc/self/as — never faults in a foreign
 * process (unmapped ranges just fail the read), unlike a raw deref */
static int as_read(unsigned addr, unsigned char *dst, unsigned n) {
    int fd = open("/proc/self/as", Q_RDONLY);
    if (fd < 0) return -1;
    if (lseek(fd, (long)addr, 0) < 0) { close(fd); return -1; }
    long r = read(fd, dst, n);
    close(fd);
    return r == (long)n ? 0 : -1;
}

static int pin_check(void) {
    unsigned char buf[32];
    if (as_read(A_TX_FN, buf, 32) != 0) return 1;
    for (int i = 0; i < 32; i++) if (buf[i] != PIN_TX[i]) {
        log_line("pin_tx got", (unsigned)(buf[0]<<24|buf[1]<<16|buf[2]<<8|buf[3]), "want",
                 (unsigned)(PIN_TX[0]<<24|PIN_TX[1]<<16|PIN_TX[2]<<8|PIN_TX[3]));
        return i;
    }
    if (as_read(A_READY_FN, buf, 32) != 0) return 100;
    for (int i = 0; i < 32; i++) if (buf[i] != PIN_RDY[i]) return 100 + i;
    if (as_read(A_LEN_FN, buf, 16) != 0) return 200;
    for (int i = 0; i < 16; i++) if (buf[i] != PIN_LEN[i]) return 200 + i;
    /* WS-037 observer pins: ingress fn, gate reader, receive loop, and the
     * vt[8] dispatch call site. Mismatch -> observation refused, TX pins
     * above already decide the armed path independently. */
    if (as_read(A_INGRESS, buf, 16) != 0) return 300;
    for (int i = 0; i < 16; i++) if (buf[i] != PIN_INGRESS[i]) return 300 + i;
    if (as_read(A_GATEFN, buf, 16) != 0) return 400;
    for (int i = 0; i < 16; i++) if (buf[i] != PIN_GATEF[i]) return 400 + i;
    if (as_read(A_RXLOOP, buf, 12) != 0) return 500;
    for (int i = 0; i < 12; i++) if (buf[i] != PIN_LOOP[i]) return 500 + i;
    {
        unsigned char big[sizeof PIN_DISP];
        if (as_read(A_DISPCALL, big, sizeof big) != 0) return 600;
        for (unsigned i = 0; i < sizeof big; i++) if (big[i] != PIN_DISP[i]) return 600 + i;
    }
    return -1;
}

static int in_most_process(void) {
    char buf[128]; long n;
    memset(buf, 0, sizeof buf);
    n = readlink("/proc/self/exefile", buf, sizeof buf - 1);
    if (n > 0) {
        buf[n] = 0;
        /* basename must start with "Most" (covers Most and Most_real) */
        char *base = buf; for (long i = n - 1; i >= 0; i--) if (buf[i]=='/') { base = buf + i + 1; break; }
        return (base[0]=='M' && base[1]=='o' && base[2]=='s' && base[3]=='t') ? 1 : 0;
    }
    /* exefile unresolvable (this guest's procfs): verify identity by the
     * first pin bytes at the owner TX address — fail-closed either way,
     * never trust the inherited env alone */
    {
        unsigned char pb[4];
        if (as_read(A_TX_FN, pb, 4) == 0 &&
            pb[0]==PIN_TX[0] && pb[1]==PIN_TX[1] && pb[2]==PIN_TX[2] && pb[3]==PIN_TX[3])
            return 1;
        return 0;
    }
}

static unsigned rd32(unsigned a) { return *(volatile unsigned *)a; }
static unsigned char rd8(unsigned a) { return *(volatile unsigned char *)a; }

/* WS-037: procfs write into our own address space — used ONLY for the
 * heap-object vtable pointer swap (shadow vtable). Never faults the owner
 * on a stale pointer, unlike a raw deref-store. */
static int as_write(unsigned addr, const unsigned char *src, unsigned n) {
    /* QNX procfs /proc/self/as expects O_RDWR for writes */
    int fd = open("/proc/self/as", 0x0002 /*O_RDWR*/);
    if (fd < 0) return -1;
    if (lseek(fd, (long)addr, 0) < 0) { close(fd); return -1; }
    long r = write(fd, src, n);
    close(fd);
    return r == (long)n ? 0 : -1;
}

/* -------- WS-037 ingress-chain observation --------
 * Core lives in observer.c (host-testable). Seams below: /proc/self/as
 * backed read/write so a stale owner pointer can never fault this process.
 * R1 contract: shadows are static and never freed; restore verifies vptr
 * ownership + write/read-back and never clobbers a foreign vptr; callbacks
 * record scalars only — no memory access, no I/O — and always forward the
 * original arguments/return value. */
#include "registry_snapshot.h"
#include "send_probe.h"
#include "../../common/disconnect_ack.h"
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
#define OWNER_TEXT_LO 0x100000u
#define OWNER_TEXT_HI 0x245984u
#define A_GATE        0x24cc0cu    /* NS config-state byte (gate_sample only) */
#define GATE_RING_MAX 40u

static int aav_mem_read(unsigned long a, void *d, unsigned n) {
    return as_read((unsigned)a, (unsigned char *)d, n);
}
static int aav_mem_write(unsigned long a, const void *s, unsigned n) {
    return as_write((unsigned)a, (const unsigned char *)s, n);
}
static unsigned char aav_rd8(unsigned long a) { return rd8((unsigned)a); }
static const struct obs_io g_obs_io = {
    aav_mem_read, aav_mem_write, aav_rd8, OWNER_TEXT_LO, OWNER_TEXT_HI
};

/* ---- bounded observation files (worker context only) ---- */
#define F_CHAIN ppath("chain.txt")
#define F_GATE  ppath("gate.txt")
#define F_DISP  ppath("disp.txt")

static struct { unsigned ms; unsigned char v; } g_gate_ring[GATE_RING_MAX];
static unsigned g_gate_n;
static unsigned char g_gate_last = 0xff;

static void gate_sample(void) {
    unsigned g = rd8(A_GATE);
    if (g != g_gate_last) {
        if (g_gate_n < GATE_RING_MAX) {
            g_gate_ring[g_gate_n].ms = now_ms();
            g_gate_ring[g_gate_n].v = (unsigned char)g;
            g_gate_n++;
        }
        log_line("gate", g, 0, 0);
        g_gate_last = (unsigned char)g;
    }
}

static void chain_write(const char *tag, const struct obs_chain *o) {
    int fd = open(F_CHAIN, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
    if (fd < 0) return;
    if (lseek(fd, 0, 2) > 3800) { close(fd); return; }
    char b[256]; unsigned n = 0;
    n += scpy(b+n, tag); n += scpy(b+n, " app="); n += x2s(b+n, (unsigned)o->app);
    n += scpy(b+n, " embvt="); n += x2s(b+n, (unsigned)o->emb_vt);
    n += scpy(b+n, " recvvt="); n += x2s(b+n, (unsigned)o->recv_vt);
    n += scpy(b+n, " run="); n += u2s(b+n, (unsigned)o->runflag);
    n += scpy(b+n, " gate="); n += u2s(b+n, (unsigned)o->gate);
    n += scpy(b+n, " handler="); n += x2s(b+n, (unsigned)o->handler);
    n += scpy(b+n, " hvt="); n += x2s(b+n, (unsigned)o->hvt);
    n += scpy(b+n, " disp8="); n += x2s(b+n, (unsigned)o->disp8);
    n += scpy(b+n, " reply="); n += x2s(b+n, (unsigned)o->reply);
    n += scpy(b+n, " rvt="); n += x2s(b+n, (unsigned)o->rvt);
    n += scpy(b+n, " rvt4="); n += x2s(b+n, (unsigned)o->rvt4);
    n += scpy(b+n, " valid="); n += x2s(b+n, (unsigned)o->valid);
    b[n++]='\n';
    write(fd, b, n); close(fd);
}

/* Worker context only: two bounded raw-registry snapshots per claimed session.
 * No hook callback calls this reader, and its output never affects TX gates. */
static int registry_mem_read(uint32_t a, void *dst, unsigned n, void *ctx) {
    (void)ctx; return as_read(a, (unsigned char *)dst, n);
}
static void registry_write(const char *tag, const struct obs_chain *o) {
    struct registry_snapshot snap;
    int rc = -100;
    if (o->valid == 15 && o->app && o->handler == o->app + 0xf0ul)
        rc = registry_snapshot_read(registry_mem_read, 0,
             (uint32_t)o->handler + 4u, 0x006b0001u, &snap);
    char b[512]; unsigned n=0;
    n+=scpy(b+n,tag);n+=scpy(b+n," rc=");n+=x2s(b+n,(unsigned)rc);
    if (!rc) {
        n+=scpy(b+n," count=");n+=u2s(b+n,snap.count);
        n+=scpy(b+n," raw_matches=");n+=u2s(b+n,snap.matches);
        n+=scpy(b+n," first_raw_index=");n+=x2s(b+n,snap.first_match);
        n+=scpy(b+n," index255_context=");n+=x2s(b+n,snap.indexed255_context);
        n+=scpy(b+n," begin=");n+=x2s(b+n,snap.begin);
        n+=scpy(b+n," end=");n+=x2s(b+n,snap.end);
    }
    b[n++]='\n';
    int fd=open(ppath("registry.txt"),Q_WRONLY|Q_CREAT|Q_APPEND,0666);
    if(fd<0)return;
    long size=lseek(fd,0,2);
    if(size>=0 && size<=2048 && n<=2048u-(unsigned)size){write(fd,b,n);size+=n;}
    /* Extended per-record dump (WS-039): bounded to 24 entries / file 4 KiB.
     * Answers "is there a remote-provider record (regtype0) for any fb" on
     * the live box without guessing — read-only. */
    {
        struct registry_entry_view ev[24];int ne=-1;
        if(o->valid==15 && o->app && o->handler==o->app+0xf0ul)
            ne=registry_snapshot_dump(registry_mem_read,0,
                (uint32_t)o->handler+4u,ev,24);
        for(int i=0;i<ne && size<3800;i++){
            char l[192];unsigned m=0;
            m+=scpy(l+m,tag);m+=scpy(l+m," rec");m+=u2s(l+m,(unsigned)i);
            m+=scpy(l+m," k=");m+=x2s(l+m,ev[i].kind);
            m+=scpy(l+m," fb=");m+=x2s(l+m,ev[i].fb);
            m+=scpy(l+m," i=");m+=x2s(l+m,ev[i].inst);
            m+=scpy(l+m," t=");m+=x2s(l+m,ev[i].regtype);
            m+=scpy(l+m," dst=");m+=x2s(l+m,ev[i].target);
            m+=scpy(l+m," a=");m+=x2s(l+m,ev[i].active);
            m+=scpy(l+m," v=");m+=x2s(l+m,ev[i].avail);
            m+=scpy(l+m," sctx=");m+=x2s(l+m,ev[i].selctx);
            m+=scpy(l+m," conn=");m+=x2s(l+m,ev[i].conn);
            l[m++]='\n';
            if(m<=3800u-(unsigned)size){write(fd,l,m);size+=m;}
        }
    }
    close(fd);
}

/* Pinned owner JUMP_SLOT245b88 for MsgSendvs_r. Atomic RW-data update;
 * no executable instructions are changed and no instruction-cache work is
 * needed. libc handle is retained for process lifetime. */
static int send_read_word(unsigned long a,unsigned long *v) {return aav_mem_read(a,v,sizeof *v);}
static int send_cas_word(unsigned long a,unsigned long old,unsigned long value) {
    return __sync_bool_compare_and_swap((unsigned long*)a,old,value);
}
static void send_install(int disconnect_only) {
    unsigned insn=0;int rc=-10;
    if(as_read(0x1e92b8u,(unsigned char*)&insn,4)==0 && insn==0xebfc7197u) {
        void *h=dlopen("libc.so.3",1);
        probe_send_fn fn=h?(probe_send_fn)dlsym(h,"MsgSendvs_r"):0;
        struct send_probe_io io={send_read_word,send_cas_word};
        if (disconnect_only) send_probe_disconnect_enable();
        else send_probe_capture_enable(0x26ddf8ul+107u*4u);
        if(fn)rc=send_probe_install(&io,0x245b88ul,fn,0x1e92bcul);
    }
    log_line("send probe install rc",(unsigned)rc,0,0);
}
#include "endpoint_info.h"
static endpoint_query_fn endpoint_fn;
static int (*endpoint_self_pid)(void);
static int endpoint_client_pid;
static unsigned endpoint_seen[24];
static struct endpoint_info endpoint_samples[24];
/* Query from the existing bounded worker while gfxclient is still alive.
 * A sample describes observation time, not necessarily the send instant. */
static void endpoint_sample(void){
 if(!endpoint_fn||!endpoint_self_pid)return;
 for(unsigned i=0;i<24;i++){
  unsigned long e[4];if(endpoint_seen[i]||!send_probe_entry(i,e))continue;
  endpoint_samples[i]=endpoint_query(endpoint_fn,endpoint_self_pid(),(int)e[0]);
  endpoint_seen[i]=1;
 }
}
static void endpoint_start(void){
 void*h=dlopen("libc.so.3",1);
 endpoint_fn=h?(endpoint_query_fn)dlsym(h,"ConnectServerInfo_r"):0;
 endpoint_self_pid=h?(int(*)(void))dlsym(h,"getpid"):0;
}
#include "egress_observer.h"
#include "rx_observer.h"
static int rx_install_result=-999,rx_remove_result=-999;
static int eg_install_result=-999,eg_remove_result=-999;
static int eg_rd(unsigned long a,void*p,unsigned n){int*e=__get_errno_ptr();int old=e?*e:0;int rc=aav_mem_read(a,p,n);if(e)*e=old;return rc;}
/* RX runs only after exact Most pinning. Descriptor/payload are alive for
 * this original callback; CM globals are in its pinned mapped RW segment.
 * Do NOT use as_read here: procfs open/lseek/read is worker-only. */
static int rx_rd(unsigned a,void*p,unsigned n){
 if(!a||n>136u||a+n<a)return -1;
 const volatile unsigned char*s=(const volatile unsigned char*)a;unsigned char*d=p;
 for(unsigned j=0;j<n;j++)d[j]=s[j];return 0;
}
static int rx_cas(unsigned a,unsigned old,unsigned value){return __sync_bool_compare_and_swap((unsigned*)a,old,value);}
static int eg_cas(unsigned long a,unsigned long old,unsigned long value){return __sync_bool_compare_and_swap((unsigned long*)a,old,value);}
/* Callback-time CM snapshot read: pinned ops globals live in the same
 * mapped RW segment as the hooked process — bounded direct volatile copy.
 * Do NOT use the worker as_read adapter here: procfs open/lseek/read
 * inside the NS callback perturbs the timing under observation.
 * Range is validated to the exact pinned ops table (0x24bffc..0x24c026):
 * any address outside it, or a length that would overrun, is refused. */
static int eg_mem(unsigned long a,void*p,unsigned n){
 if(!n||n>42u||a<0x24bffcul||a>0x24c026ul-n)return -1;
 const volatile unsigned char*s=(const volatile unsigned char*)a;unsigned char*d=p;
 for(unsigned j=0;j<n;j++)d[j]=s[j];return 0;
}
static unsigned eg_time(void){int*p=__get_errno_ptr();int saved=p?*p:0;struct {long s;long ns;} ts;unsigned t=clock_gettime(AAV_CLOCK_MONOTONIC,&ts)==0?(unsigned)(ts.s*1000u+ts.ns/1000000u):0u;if(p)*p=saved;return t;}
#if AIDNAV_ROUTE_DIAGNOSTICS
#include "route_diag.inc"
#endif
static void eg_start(void){
 struct eg_io io={eg_rd,eg_cas,eg_time,eg_mem};eg_install_result=eg_install(&io);log_line("egress install",(unsigned)eg_install_result,0,0);struct rx_io ri={rx_rd,rx_cas,eg_time};rx_install_result=rx_install(&ri);log_line("cmrx install",(unsigned)rx_install_result,0,0);}
/* Worker-only POSIX cksum proof binds rotated session.prev to this package.
 * O(64KiB) bounded read; proof is committed only after full read/write/close. */
static void eg_session_proof(void){
 const char*nonce=getenv("AIDNAV_NONCE_HEX");if(!nonce)return;
 unsigned crc=0,total=0;unsigned char buf[1024];int fd=open(F_SESSION,Q_RDONLY);if(fd<0)return;long nr;
 while((nr=read(fd,buf,sizeof buf))>0){total+=(unsigned)nr;if(total>65536){close(fd);return;}
  for(unsigned i=0;i<(unsigned)nr;i++){crc^=(unsigned)buf[i]<<24;for(unsigned j=0;j<8;j++)crc=crc&0x80000000u?(crc<<1)^0x04c11db7u:crc<<1;}}
 int cr=close(fd);if(nr<0||cr||!total)return;
 for(unsigned v=total;v;v>>=8){crc^=(v&255u)<<24;for(unsigned j=0;j<8;j++)crc=crc&0x80000000u?(crc<<1)^0x04c11db7u:crc<<1;}crc=~crc;
 char b[128];unsigned n=0;n+=scpy(b+n,nonce);b[n++]='\n';n+=u2s(b+n,crc);b[n++]=' ';n+=u2s(b+n,total);b[n++]='\n';
 fd=open(ppath("egress-session.tmp"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);if(fd<0)return;long nw=write(fd,b,n);cr=close(fd);if(nw!=(long)n||cr){unlink(ppath("egress-session.tmp"));return;}
 char from[128];scpy(from,ppath("egress-session.tmp"));from[strlen(ppath("egress-session.tmp"))]=0;
 if(rename(from,ppath("egress-session.proof")))unlink(from);
}
static void rx_drain(void){
 /* Worker-only fixed-schema binary capture. Callback has no file I/O. */
 static unsigned char dump[96+RX_MAX*sizeof(struct rx_record)];
 struct rx_info inf;rx_info(&inf);unsigned count=0,limit=rx_count();
 for(unsigned i=0;i<limit;i++){struct rx_record r;if(rx_get(i,&r)){memcpy(dump+96+count*sizeof r,&r,sizeof r);count++;}}
 unsigned h[24]={0x31585243u,1u,sizeof(struct rx_record),count,inf.dropped,inf.calls,inf.selected,inf.read_errors,(unsigned)rx_install_result,(unsigned)rx_remove_result,inf.original,inf.slot,inf.initial.node,inf.initial.gate,inf.current.node,inf.current.gate,inf.initial.valid,inf.current.valid,0,0,0,0,0,0};
 memcpy(dump,h,96);const char*pn=getenv("AIDNAV_NONCE_HEX");if(!pn||strlen(pn)!=16)return;memcpy(dump+80,pn,16);unsigned n=96+count*sizeof(struct rx_record),at=0;
 char tmp[128],dest[128];scpy(tmp,ppath("cmrx.tmp"));tmp[strlen(ppath("cmrx.tmp"))]=0;scpy(dest,ppath("cmrx.bin"));dest[strlen(ppath("cmrx.bin"))]=0;
 int fd=open(tmp,Q_WRONLY|Q_CREAT|Q_TRUNC,0666);if(fd<0)return;
 while(at<n){long z=write(fd,dump+at,n-at);if(z<=0)break;at+=(unsigned)z;}
 int cr=close(fd);if(at!=n||cr){unlink(tmp);return;}if(rename(tmp,dest))unlink(tmp);
}
static void eg_drain(void){
 rx_drain();
 int fd=open(ppath("egress.txt"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);if(fd<0)return;
 char b[384];unsigned n=0;
 n+=scpy(b+n,"nonce=");n+=scpy(b+n,g_nonce);n+=scpy(b+n," install=");n+=x2s(b+n,(unsigned)eg_install_result);
 n+=scpy(b+n," remove=");n+=x2s(b+n,(unsigned)eg_remove_result);n+=scpy(b+n," count=");n+=u2s(b+n,eg_count());n+=scpy(b+n," dropped=");n+=u2s(b+n,eg_dropped());n+=scpy(b+n," cm_dropped=");n+=u2s(b+n,eg_cm_dropped());n+=scpy(b+n," cm_err=");n+=u2s(b+n,eg_cm_err());b[n++]='\n';write(fd,b,n);
 for(unsigned i=0;i<eg_count();i++){struct eg_record r;if(!eg_get(i,&r))continue;n=0;
 n+=u2s(b+n,r.sequence);b[n++]=' ';n+=u2s(b+n,r.ms);n+=scpy(b+n," stage=");n+=u2s(b+n,r.stage);n+=scpy(b+n," link=");n+=u2s(b+n,r.link);
 n+=scpy(b+n," fb=");n+=x2s(b+n,r.fb);n+=scpy(b+n," inst=");n+=u2s(b+n,r.inst);n+=scpy(b+n," fn=");n+=x2s(b+n,r.fn);n+=scpy(b+n," op=");n+=u2s(b+n,r.op);n+=scpy(b+n," node=");n+=x2s(b+n,r.node);n+=scpy(b+n," identity=");n+=x2s(b+n,r.identity);n+=scpy(b+n," result=");n+=x2s(b+n,r.result);n+=scpy(b+n," len=");n+=u2s(b+n,r.length);n+=scpy(b+n," data=");n+=b2h(b+n,r.payload,r.length<32?r.length:32);b[n++]='\n';write(fd,b,n);
 }
 for(unsigned i=0;i<eg_cm_count();i++){struct cm_snap s;if(!eg_cm_get(i,&s))continue;n=0;
 n+=scpy(b+n,"cm seq=");n+=u2s(b+n,s.seq);n+=scpy(b+n," ms=");n+=u2s(b+n,s.ms);
 n+=scpy(b+n," bv=");n+=u2s(b+n,s.bv);n+=scpy(b+n," av=");n+=u2s(b+n,s.av);
 n+=scpy(b+n," before=");n+=b2h(b+n,s.before,42);n+=scpy(b+n," after=");n+=b2h(b+n,s.after,42);b[n++]='\n';write(fd,b,n);
 }
 close(fd);
#if AIDNAV_ROUTE_DIAGNOSTICS
 route_diag_dump();
#endif
}
static void send_drain(void) {
    eg_drain();eg_session_proof();
    int fd=open(ppath("send_result.txt"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);
    if(fd<0)return;
    char b[192];unsigned n=0;
    n+=scpy(b+n,"matching_syscalls=");n+=u2s(b+n,send_probe_count());b[n++]='\n';write(fd,b,n);
    for(unsigned i=0;i<24;i++) {
        unsigned long e[4];if(!send_probe_entry(i,e))continue;
        n=0;n+=scpy(b+n,"coid=");n+=x2s(b+n,(unsigned)e[0]);
        n+=scpy(b+n," MsgSendvs_r_result=");n+=x2s(b+n,(unsigned)e[1]);
        n+=scpy(b+n," destination_thread=");n+=u2s(b+n,(unsigned)e[2]);
        b[n++]='\n';write(fd,b,n);n=0;
        struct endpoint_info q=endpoint_samples[i];
        n+=scpy(b+n,"endpoint_sampled=");n+=u2s(b+n,endpoint_seen[i]);
        n+=scpy(b+n," query_rc=");n+=x2s(b+n,(unsigned)q.result);
        n+=scpy(b+n," valid=");n+=u2s(b+n,(unsigned)q.valid);
        n+=scpy(b+n," server_pid=");n+=u2s(b+n,q.pid);
        n+=scpy(b+n," child_pid=");n+=u2s(b+n,(unsigned)endpoint_client_pid);
        n+=scpy(b+n," same_pid=");n+=u2s(b+n,q.valid&&endpoint_client_pid>0&&q.pid==(unsigned)endpoint_client_pid);
        n+=scpy(b+n," channel=");n+=u2s(b+n,q.channel);
        b[n++]='\n';write(fd,b,n);
        {   unsigned char hdr[32]; unsigned char pl[1048]; unsigned plen=0;
            if(send_probe_copy(i,hdr,pl,&plen)==0){
                char hb[256];n=0;
                n+=scpy(hb+n,"envelope_len=");n+=u2s(hb+n,plen);
                n+=scpy(hb+n," header_hex=");n+=b2h(hb+n,hdr,32);
                hb[n++]='\n';write(fd,hb,n);
                unsigned show=plen<48u?plen:48u;
                n=0;n+=scpy(hb+n,"payload_hex=");n+=b2h(hb+n,pl,show);
                if(plen>show)n+=scpy(hb+n,"..");
                hb[n++]='\n';write(fd,hb,n);
            }
        }
    }
    close(fd);
}

static const char *obs_class_name(int c) {
    switch (c) {
    case OBS_C_DISPATCH:      return "DISPATCH_OBSERVED";
    case OBS_C_ENQUEUE_ONLY:  return "ENQUEUE_OBSERVED";
    case OBS_C_POSSIBLE_DROP: return "POSSIBLE_DROP";
    case OBS_C_NODATA:        return "NO_DATA";
    default:                  return "INCONCLUSIVE";
    }
}

static void obs_drain(const struct obs_chain *o, int install_rc, int remove_rc) {
    int fd;
    /* sentinel rcs (<=-900) mark boots with no session (IDLE, clock-fail,
     * interrupted recovery): the last armed window's gate/disp evidence
     * must survive — collect may only run a full boot later. */
    if (install_rc <= -900) { chain_write("final", o); return; }
    fd = open(F_GATE, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
    if (fd >= 0) {
        char b[160]; unsigned n = 0;
        n += scpy(b+n, "gate timeline (ms value)\n");
        write(fd, b, n);
        for (unsigned i = 0; i < g_gate_n; i++) {
            n = 0; n += u2s(b+n, g_gate_ring[i].ms);
            b[n++]=' '; n += u2s(b+n, g_gate_ring[i].v); b[n++]='\n';
            write(fd, b, n);
        }
        close(fd);
    }
    fd = open(F_DISP, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
    if (fd >= 0) {
        char b[192]; unsigned n = 0;
        unsigned dn = obs_disp_count(), rn = obs_reply_count();
        /* P1-3: disp==0 can never prove a drop — the client deliberately
         * sends handle=0 which SKIPS vt[8] dispatch on the valid branch.
         * classification therefore reports what the window actually
         * established, not what it hoped for. */
        int cls = (install_rc == 0 && obs_hooks_seen())
            ? obs_classify(dn, rn, g_gate_last == 0xff ? -1 : (int)g_gate_last)
            : OBS_C_NODATA;
        n += scpy(b+n, "disp install_rc="); n += u2s(b+n, (unsigned)install_rc);
        n += scpy(b+n, " hooks="); n += u2s(b+n, obs_hooks_seen());
        n += scpy(b+n, " remove_rc="); n += u2s(b+n, (unsigned)remove_rc);
        n += scpy(b+n, "\ndisp_count="); n += u2s(b+n, dn);
        n += scpy(b+n, " reply_count="); n += u2s(b+n, rn);
        n += scpy(b+n, " class="); n += scpy(b+n, obs_class_name(cls));
        b[n++]='\n';
        write(fd, b, n);
        for (unsigned i = 0; i < dn && i < 24; i++) {
            unsigned long e[4];
            if (!obs_disp_entry(i, e)) continue;
            n = 0; n += scpy(b+n, "d fb="); n += x2s(b+n, (unsigned)e[0]);
            n += scpy(b+n, " inst="); n += x2s(b+n, (unsigned)e[1]);
            n += scpy(b+n, " opf="); n += x2s(b+n, (unsigned)e[2]);
            n += scpy(b+n, " id="); n += x2s(b+n, (unsigned)e[3]); b[n++]='\n';
            write(fd, b, n);
        }
        for (unsigned i = 0; i < rn && i < 24; i++) {
            unsigned long e[4];
            if (!obs_repl_entry(i, e)) continue;
            n = 0; n += scpy(b+n, "r self="); n += x2s(b+n, (unsigned)e[0]);
            n += scpy(b+n, " buf="); n += x2s(b+n, (unsigned)e[1]); b[n++]='\n';
            write(fd, b, n);
        }
        close(fd);
    }
    fd=open(ppath("return.txt"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);
    if(fd>=0) {
        char b[192];unsigned n=0;
        n+=scpy(b+n,"selected_receiver_hook=");n+=u2s(b+n,obs_return_enabled());
        n+=scpy(b+n," selected_receiver_calls=");n+=u2s(b+n,obs_return_count());b[n++]='\n';
        write(fd,b,n);
        for(unsigned i=0;i<24;i++) {
            unsigned long e[4];if(!obs_return_entry(i,e))continue;
            n=0;n+=scpy(b+n,"selected_context=");n+=x2s(b+n,(unsigned)e[0]);
            n+=scpy(b+n," receiver_r0_opaque=");n+=x2s(b+n,(unsigned)e[3]);
            b[n++]='\n';write(fd,b,n);
        }
        close(fd);
    }
    chain_write("final", o);
}

/* -------- inventory phase -------- */
static void inv_write_final(unsigned last_st, unsigned last_busy, unsigned last_sel,
                            unsigned last_dest, unsigned samples, unsigned st7_seen) {
    /* first-boot capture only: keep the bring-up trace, do not overwrite */
    if (file_exists(F_INV)) return;
    char b8[512]; unsigned n = 0;
    n += scpy(b8+n, "aavideo inventory (bounded)\n");
    n += scpy(b8+n, "state_last="); n += x2s(b8+n, last_st);
    n += scpy(b8+n, " busy_last="); n += x2s(b8+n, last_busy);
    n += scpy(b8+n, " sel_last="); n += x2s(b8+n, last_sel);
    n += scpy(b8+n, " dest_last="); n += x2s(b8+n, last_dest);
    /* clock failure must be visible: a dead clock truncates the window and
     * must never be read as "channel stayed unready" */
    n += scpy(b8+n, " clock_bad="); n += u2s(b8+n, g_clock_bad ? 1u : 0u);
    n += scpy(b8+n, " clock_errno="); n += u2s(b8+n, (unsigned)g_clock_errno);
    n += scpy(b8+n, "\nsamples="); n += u2s(b8+n, samples);
    n += scpy(b8+n, " state7_seen="); n += u2s(b8+n, st7_seen);
    b8[n++]='\n';
    int fd = open(F_INV, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
    if (fd < 0 && !g_perm_enabled) fd = open(F_INV, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
    if (fd >= 0) { write(fd, b8, n); close(fd); }
}

/* one bounded line per boot */
static void boots_append(unsigned st) {
    int fd = open(F_BOOTS, Q_WRONLY|Q_APPEND, 0666);
    if (fd < 0) fd = open(F_BOOTS, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
    if (fd < 0) return;
    if (lseek(fd, 0, 2) > 1900) { close(fd); return; }
    char b[64]; unsigned n = 0;
    n += scpy(b+n, "boot st="); n += x2s(b+n, st); b[n++]='\n';
    write(fd, b, n); close(fd);
}

/* -------- pattern phase (TX build only) -------- */
#if AAVIDEO_TX
#define LIVE_WAIT_MS 200000u
#define LIVE_WAIT_STEP_MS 50u

static unsigned long long g_live_generation;

static int spool_open_read(const char *path, void *ctx) {
    (void)ctx;
    int fd = open(path, Q_RDONLY);
    return fd >= 0 ? fd : (errno_get() == 2 ? -1 : -2);
}

static int spool_read(int fd, unsigned char *buf, unsigned len, void *ctx) {
    (void)ctx;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        long n = read(fd, buf, len);
        if (n >= 0 || errno_get() != 4) return (int)n;
    }
    return -1;
}

static void spool_close(int fd, void *ctx) {
    (void)ctx;
    close(fd);
}

static int spool_journal_snapshot(int fd, live_spool_snapshot_t *out, void *ctx) {
    (void)ctx;
    return live_file_snapshot(AA_LIVE_JOURNAL, fd, out);
}

static const live_spool_io_t spool_io = {
    .open_read = spool_open_read, .read = spool_read, .close = spool_close,
    .journal_snapshot = spool_journal_snapshot
};

static int live_wait_first_commit(void) {
    live_spool_t spool;
    live_spool_init(&spool, &spool_io, 0);
    status_write("LIVE_WAIT_SOURCE", 0, 0, 0);
    unsigned start = now_ms(), fails = 0;
    int rc = PUMP_SOURCE_WAIT;
    for (unsigned i = 0; i < LIVE_WAIT_MS / LIVE_WAIT_STEP_MS + 1u; i++) {
        unsigned now = now_ms();
        if (g_clock_bad || now < start || now - start >= LIVE_WAIT_MS) break;
        rc = live_spool_current(&spool);
        if (rc) break;
        if (ms_sleep(LIVE_WAIT_STEP_MS) != 0 && ++fails > SLEEP_FAIL_MAX) break;
    }
    if (rc == 1) {
        g_live_generation = spool.generation;
        log_line("LIVE_FIRST_COMMIT", spool.committed, "elapsed_ms", now_ms() - start);
    } else {
        status_write(rc < 0 ? "LIVE_SOURCE_ERROR" : "LIVE_SOURCE_TIMEOUT", 0, 0, (unsigned)(-rc));
        log_line("LIVE_NO_FIRST_COMMIT", (unsigned)(-rc), "elapsed_ms", now_ms() - start);
    }
    live_spool_close(&spool);
    return rc == 1;
}

static int live_armed(void *ctx) {
    if (rd32(A_READY_ST) != 7u) {
        if (g_live_map.record) g_map_cursor.denial = AA_MAP_DENY_READY;
        return 0;
    }
    int authorized = g_live_map.record ? mapped_state() == AA_MAP_GO :
                     pump_armed(ctx) == 1 && live_owner_running(endpoint_client_pid);
    if (authorized && rd32(A_READY_ST) != 7u) {
        if (g_live_map.record) g_map_cursor.denial = AA_MAP_DENY_READY;
        return 0;
    }
    return authorized;
}

struct live_source_profile {
    live_spool_t spool;
    struct live_profile *profile;
};

static int live_current_profile(void *ctx) {
    struct live_source_profile *source = ctx;
    unsigned start = now_ms();
    int rc = live_spool_current(&source->spool);
    live_sample(source->profile, LIVE_CURRENT, start);
    return rc;
}

static int live_read_profile(void *ctx, unsigned char *dst, unsigned limit) {
    struct live_source_profile *source = ctx;
    unsigned start = now_ms();
    int rc = live_spool_read(&source->spool, dst, limit);
    live_sample(source->profile, LIVE_READ, start);
    return rc;
}

static int live_control_profile(void *ctx) {
    struct tx_route *route = ctx;
    unsigned start = now_ms();
    int rc = live_armed(ctx);
    live_sample(route->live_profile, LIVE_CONTROL, start);
    return !g_clock_bad && rc;
}

static void live_sleep_profile(unsigned ms, void *ctx) {
    struct tx_route *route = ctx;
    unsigned start = now_ms();
    route->live_profile->requested_sleep_ms += ms;
    pump_sleep(ms, ctx);
    live_sample(route->live_profile, LIVE_SLEEP, start);
}

static int live_tx_profile(const void *data, unsigned short n, void *ctx) {
    struct tx_route *route = ctx;
    unsigned start = now_ms();
    int rc = pump_tx_shim(data, n, ctx);
    struct live_profile *profile = route->live_profile;
    if (rc == 1 && !g_clock_bad) {
        if (profile->tx_seen && start >= profile->prior_tx_ms) {
            unsigned gap = start - profile->prior_tx_ms;
            if (gap > profile->max_tx_gap_ms) profile->max_tx_gap_ms = gap;
        }
        profile->prior_tx_ms = start;
        profile->tx_seen = 1;
    }
    live_sample(profile, LIVE_TX, start);
    return rc;
}

static void live_progress_profile(unsigned sent, unsigned busy, unsigned blocks, void *ctx) {
    struct tx_route *route = ctx;
    unsigned start = now_ms();
    pump_progress(sent, busy, blocks, ctx);
    live_sample(route->live_profile, LIVE_PROGRESS, start);
}

static void live_profile_publish(const struct live_profile *profile, unsigned wall_ms) {
    static const char *const names[LIVE_STAGE_COUNT] = {
        "control", "source_current", "source_read", "sleep", "driver", "tx", "progress"
    };
    /* One terminal append to the existing collected log. TX includes DRIVER
     * and trace recording. Clock samples measure elapsed time, so process
     * descheduling within any stage is counted with that stage. */
    char buf[1152];
    unsigned n = scpy(buf, "LIVE_TIMING version=1 wall_ms=");
    n += u2s(buf + n, wall_ms);
    n += scpy(buf + n, " requested_sleep_ms=");
    n += u2s(buf + n, profile->requested_sleep_ms);
    buf[n++] = '\n';
    for (unsigned i = 0; i < LIVE_STAGE_COUNT; i++) {
        const struct live_timing *t = &profile->stage[i];
        n += scpy(buf + n, "LIVE_STAGE ");
        n += scpy(buf + n, names[i]);
        n += scpy(buf + n, " calls=");
        n += u2s(buf + n, t->calls);
        n += scpy(buf + n, " total_ms=");
        n += u2s(buf + n, t->total_ms);
        n += scpy(buf + n, " max_ms=");
        n += u2s(buf + n, t->max_ms);
        n += scpy(buf + n, " invalid_clock=");
        n += u2s(buf + n, t->invalid_clock);
        buf[n++] = '\n';
    }
    if (g_live_map.record) {
        static const char *const denial_names[] = {
            "none", "empty", "abi", "nonce", "generation", "owner", "localstop",
            "transientdeadline", "clock", "expiry", "pause", "revoked", "ready"
        };
        enum aa_map_denial denial = g_clock_bad ? AA_MAP_DENY_CLOCK : g_map_cursor.denial;
        n += scpy(buf + n, "LIVE_MAP mode=mapped control_fs_calls=0 denial=");
        n += scpy(buf + n, denial_names[denial]);
        n += scpy(buf + n, " waitid=");
        n += u2s(buf + n, g_map_cursor.owner_checks);
        n += scpy(buf + n, " retries=");
        n += u2s(buf + n, g_map_cursor.retries);
        n += scpy(buf + n, " max_tx_gap_ms=");
        n += u2s(buf + n, profile->max_tx_gap_ms);
        buf[n++] = '\n';
    }
    int fd = open(F_LOG, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
    if (fd >= 0) { write(fd, buf, n); close(fd); }
}

static unsigned parse_meta_field(const char *key, unsigned keylen,
                                 unsigned dflt, unsigned lo, unsigned hi) {
    /* test.meta: "bytes_per_sec=N duration_ms=M loops=K" (space separated) */
    int fd = open(F_META, Q_RDONLY);
    if (fd < 0) return dflt;
    char b[128]; long nr = read(fd, b, sizeof b - 1); close(fd);
    if (nr <= 0) return dflt;
    b[nr] = 0;
    unsigned v = 0; int found = 0;
    for (long i = 0; i + (long)keylen < nr; i++) {
        unsigned k = 0;
        while (k < keylen && i + (long)k < nr && b[i + (long)k] == key[k]) k++;
        if (k == keylen && i + (long)k < nr && b[i + (long)k] == '=') {
            i += keylen + 1; v = 0; found = 1;
            while (i < nr && b[i] >= '0' && b[i] <= '9') { v = v*10 + (unsigned)(b[i]-'0'); i++; }
            break;
        }
    }
    if (!found || v < lo || v > hi) v = dflt;
    return v;
}

/* Restart is a stronger contract than legacy pacing metadata. Require one
 * complete literal token, reject duplicate/malformed tokens and oversize files.
 * Other supported metadata remains interpreted by the original parser. */
static int restart_meta_valid(void) {
    char b[512];int fd=open(F_META,Q_RDONLY);if(fd<0)return 0;
    long n=read(fd,b,sizeof b);close(fd);if(n<=0||n>=(long)sizeof b)return 0;
    unsigned found=0;
    for(long i=0;i<n;){
        while(i<n&&(b[i]==' '||b[i]=='\n'||b[i]=='\r'||b[i]=='\t'))i++;
        long start=i;while(i<n&&b[i]!=' '&&b[i]!='\n'&&b[i]!='\r'&&b[i]!='\t')i++;
        long len=i-start;if(!len)continue;
        const char *key="restart_safe";unsigned k=0;
        while(k<12&&(long)k<len&&b[start+k]==key[k])k++;
        if(k==12){
            if(len!=14||b[start+12]!='='||b[start+13]!='1'||found)return 0;
            found=1;
        }
    }
    return found==1;
}

static void pattern_run(void) {
    const int live = g_live_generation != 0;
    status_write(live ? "LIVE_LOAD" : "PAT_LOAD", 0, 0, 0);
    unsigned long sz = 0;
    unsigned char *buf;
    unsigned bps, loops;
    if (live) {
        buf = (unsigned char *)malloc(PUMP_LIVE_BUFFER_BYTES);
        if (!buf) { status_write("LIVE_NOMEM", 0, 0, PUMP_LIVE_BUFFER_BYTES); return; }
        bps = 750000u;
        loops = 1;
        g_restart_safe = 0;
    } else {
        int fd = open(F_PATTERN, Q_RDONLY);
        if (fd < 0) { log_line("pat open fail", 0, 0, 0); status_write("PAT_NOFILE", 0,0,0); return; }
        /* size via lseek END (QNX SEEK_END=2) */
        long e = lseek(fd, 0, 2);
        if (e > 0) sz = (unsigned long)e;
        lseek(fd, 0, 0);
        if (sz == 0 || sz > MAX_PATTERN || (sz % 188u) != 0) {
            log_line("pat bad size", sz, 0, 0); close(fd);
            status_write("PAT_BADSIZE", 0, 0, sz); return;
        }
        buf = (unsigned char *)malloc(sz);
        if (!buf) { log_line("pat nomem", sz, 0, 0); close(fd); status_write("PAT_NOMEM",0,0,sz); return; }
        unsigned long got = 0;
        while (got < sz) {
            long r = read(fd, buf + got, sz - got);
            if (r <= 0) break;
            got += (unsigned)r;
        }
        close(fd);
        if (got != sz) { log_line("pat short read", got, 0, 0); free(buf); status_write("PAT_SHORT",0,0,got); return; }

        /* Frame pacing follows the clip's PTS. test.meta carries the byte rate
         * for the leading/trailing blocks outside the frame timeline. */
        bps = parse_meta_field("bytes_per_sec", 13, 20000u, 4000u, 4000000u);
        loops = parse_meta_field("loops", 5, 1u, 1u, 4u);
        g_restart_safe=restart_meta_valid();
    }
    g_worker_paused=g_worker_resumes=g_worker_pause_at=0;
    /* WS-041 single-session contract: the client hold window is 45 s and
     * revokes `go` at its end — extra passes would only die mid-pass as
     * PAT_DISARM. One finite pass is the measured unit. */
    if (loops > 1u) loops = 1u;
    struct tx_route route; memset(&route, 0, sizeof route);
    route.clip=buf;route.clip_size=(unsigned)sz;
    route.fn = (tx_fn_t)A_TX_FN; route.fd = -1; route.last_sel = 0xff;

    /* WS-041: single-mode pump — the retired txprobe marker no longer
     * exists (nothing writes it, admission never consults it). A session
     * is always required: `go` (written by admit_go only after live
     * lease + CM op13 accept + correlated Connect) arms the pump, and
     * ready-state 7 is mandatory — no session means no `go`, which is
     * caught below as PAT_DISARMED before any ready wait matters. */

    /* wait ready-state 7 — bounded independently of the clock:
     * iteration ceiling covers frozen time, g_clock_bad covers dead clock */
    const unsigned rdy_window = RDY_WINDOW_MS;
    unsigned t0 = now_ms();
    unsigned ready_seen = 0, rdy_iters = rdy_window / 100u + 16u, sfail = 0;
    for (unsigned it = 0; it < rdy_iters; it++) {
        if (rd32(A_READY_ST) == 7u) { ready_seen = 1; break; }
        /* abort early if the go marker vanished (operator/session abort) */
        if (!pump_armed(0)) { free(buf); status_write("PAT_DISARMED",0,0,0); return; }
        if (g_clock_bad) { log_line("rdy abort clock errno", (unsigned)g_clock_errno, 0, 0); break; }
        if (now_ms() - t0 >= rdy_window) break;
        if (ms_sleep(100) != 0 && ++sfail > SLEEP_FAIL_MAX) {
            log_line("rdy abort sleep", 0, 0, 0); break;
        }
    }
    if (!ready_seen) {
        log_line("ready timeout last", rd32(A_READY_ST), 0, 0);
        free(buf); status_write("PAT_NOREADY", 0, 0, rd32(A_READY_ST)); return;
    }
    log_line("ready7 at ms", now_ms() - t0, 0, 0);

    /* Stock producer path: open the transport-server isoTX channel for
     * write. Absent node -> fall back to the private lower-TX entry
     * (in-process contract already recovered) — reachable only with
     * `go` armed and ready7 observed, i.e. inside a live session. */
    {
        int isofd = open("/dev/transport_server/spawn/isoTX", Q_WRONLY|Q_NONBLOCK);
        if (isofd >= 0) { route.fd = isofd; log_line("tx route isotx fd", isofd, 0, 0); }
        else log_line("tx route private isotx_absent", 0, 0, 0);
    }

    /* Stream via testable core with finite bounded loops and frame pacing. */
    unsigned total_sent = 0, total_busy = 0, total_ms = 0, passes = 0;
    int last_reason = 0;
    struct live_profile profile = {0};
    for (unsigned lp = 0; lp < loops; lp++) {
        static pump_io_t io;
        static pump_cfg_t cfg;
        pump_result_t res;
        io.tx = live ? live_tx_profile : pump_tx_shim;
        io.now_ms = pump_now;
        io.msleep = live ? live_sleep_profile : pump_sleep;
        io.armed = live ? live_control_profile : pump_armed;
        io.progress = live ? live_progress_profile : pump_progress;
        io.ctx = &route;
        cfg.deadline_ms = live ? LIVE_DEADLINE_MS : PAT_DEADLINE_MS; cfg.bytes_per_sec = bps;
        cfg.busy_sleep_ms = BUSY_SLEEP_MS; cfg.busy_max = BUSY_SAME_MAX;
        cfg.max_block = MAX_BLOCK;
        if (live) {
            route.live_profile = &profile;
            struct live_source_profile spool = {.profile = &profile};
            live_spool_init(&spool.spool, &spool_io, g_live_generation);
            const pump_source_t source = {live_read_profile, live_current_profile, &spool};
            pump_run_live(&source, &io, &cfg, buf, &res);
            live_spool_close(&spool.spool);
        } else {
            pump_run_frames_controlled(buf, sz, &io, &cfg, &res,pump_restart_clock,&route);
        }
        total_sent += res.sent; total_busy += res.busy; total_ms += res.elapsed_ms;
        last_reason = res.reason; passes++;
        if (res.reason != 0) break;             /* only DONE continues a pass */
        if (!file_exists(F_GO)) break;          /* session aborted between passes */
    }
    free(buf);
    if (route.fd >= 0) close(route.fd);
    {
        static const char *RS[] = { "PAT_DONE", "PAT_DEADLINE", "PAT_BUSY", "PAT_DISARM", "PAT_TXERR" };
        static const char *LIVE_RS[] = {"LIVE_DONE", "LIVE_DEADLINE", "LIVE_BUSY",
            "LIVE_DISARM", "LIVE_TXERR", "LIVE_SOURCE_STALL",
            "LIVE_SOURCE_CHANGE", "LIVE_SOURCE_ERROR"};
        const char *rs = live ? LIVE_RS[last_reason <= 7 ? last_reason : PUMP_DONE_TXERR]
                              : RS[last_reason <= 4 ? last_reason : PUMP_DONE_TXERR];
        status_write(rs, total_sent, total_busy, total_ms);
        log_line("pat end sent", total_sent, "busy", total_busy);
        log_line("elapsed ms", total_ms, "passes", passes);
        /* WS-041 boundary counters: submissions/rejections separated at
         * the driver call site, drain observations labelled honestly. */
        log_line("tx acc", route.acc, "rejrdy", route.rej_rdy);
        log_line("tx rejbusy", route.rej_busy, "rejunk", route.rej_unk);
        log_line("tx drain_obs", route.drain_obs, "selchg", route.sel_changes);
        if (live) live_profile_publish(&profile, total_ms);
        int d = open(F_DONE, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
        if (d < 0) d = open(F_DONE, Q_WRONLY|Q_CREAT|Q_APPEND, 0666);
        if (d >= 0) { char x[96]; unsigned k=scpy(x,"sent="); k+=u2s(x+k,total_sent);
            k+=scpy(x+k," passes="); k+=u2s(x+k,passes); x[k++]='\n'; write(d,x,k); close(d); }
        /* WS-042: TX-end terminal record — TX_ENDED (producer terminated)
         * vs TX_ALL_SUBMITTED (result==0) vs DMA_DRAINED evidence
         * (lookup_kind==LOCAL when a busy deassertion was observed).
         * TXDONE alone is NOT success. */
        {struct trace_meta m;
         {unsigned char*x=(unsigned char*)&m;unsigned i;for(i=0;i<sizeof m;i++)x[i]=0;}
         m.ms=now_ms();m.session=tx_session_id();
         m.boundary=TRC_BND_LOWER_TX;m.direction=TRC_OUT;
         m.fb=TRC_TXK_ENDED;            /* record kind: producer ended */
         m.function=70;m.operation=(uint8_t)rd8(A_SEL);
         m.sender_handle=(uint16_t)route.drain_obs;
         m.local_context=total_sent;
         m.lookup_kind=route.drain_obs?TRC_LK_LOCAL:TRC_LK_NONE;
         m.lookup_destination=route.acc;
         m.result=(uint8_t)(last_reason==0?0:1);
         trace_terminal(&m,0,0);}
        {int prc=trace_publish(ppath("txtrace.part"),ppath("txtrace.bin"),
                               ppath("txtrace.stale"),ppath("txtrace.err"),&AV_TIO);
         if(prc)log_line("txtrace publish fail",(unsigned)(-prc),0,0);}
        /* tell the control client the stream attempt concluded */
        d = open(F_TXDONE, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
        if (d >= 0) { write(d, "1\n", 2); close(d); }
    }
}
#else  /* !AAVIDEO_TX — discovery build: no TX machinery compiled in */
static void pattern_run(void) {
    log_line("pat tx disabled build", 0, 0, 0);
    status_write("PAT_TXOFF", 0, 0, 0);
}
#endif /* AAVIDEO_TX */

/* -------- session-scoped admission --------
 * A per-session nonce minted at claim time. Written to session.key and
 * exported to the spawned client as AAVIDEO_SESSION. The client may only
 * write "go" containing this exact nonce; we byte-compare before any TX.
 * A foreign/stale "go" file can never carry a valid nonce. */
static char g_nonce[24];
#include "direct_endpoint.h"
#include "direct_replay.h"
#include "../../client/src/route_binding.h"
static struct rb_state direct_binding;
static struct endpoint_info direct_base_endpoint, direct_bound_endpoint;
static unsigned direct_retry_base_coid, direct_retry_route_conflict;
#define APP107_SLOT (0x26ddf8ul+107u*4u)
static int (*direct_registry_trylock)(void *),(*direct_registry_unlock)(void *);
static int rb_worker_lock(void *p)
{
 (void)p;
 if(!direct_registry_trylock || !direct_registry_unlock) {
  void *lib=dlopen("libc.so.3",1);
  if(!lib)return 0;
  direct_registry_trylock=(int(*)(void*))dlsym(lib,"pthread_mutex_trylock");
  direct_registry_unlock=(int(*)(void*))dlsym(lib,"pthread_mutex_unlock");
 }
 return direct_registry_trylock && direct_registry_unlock &&
        direct_registry_trylock((void*)0x26ddf0)==0;
}
static void rb_worker_unlock(void *p)
{
 (void)p;
 if(direct_registry_unlock((void*)0x26ddf0))direct_retry_route_conflict=1;
}
static unsigned rb_worker_read(void*p){(void)p;return *(volatile unsigned*)APP107_SLOT;}
static int rb_worker_cas(void*p,unsigned old,unsigned val){(void)p;return __sync_bool_compare_and_swap((unsigned*)APP107_SLOT,old,val);}
static const struct rb_io direct_binding_io={rb_worker_lock,rb_worker_unlock,rb_worker_read,rb_worker_cas,0};
static int direct_coid=-1;
static unsigned direct_seq[24]; /* per-slot last-replayed generation seq */
static int(*direct_attach)(unsigned,int,int,unsigned,int),(*direct_detach)(int);
static int(*direct_timeout)(int,int,const void*,const void*,void*);
static probe_send_fn direct_send;
static int direct_stop(void){
 int rr=rb_restore(&direct_binding,&direct_binding_io);
    if(rr==RB_LOCK_FAILED)return rr; /* No mutation: keep the endpoint for the next turn. */
    log_line("route restore",(unsigned)rr,0,0);
    if(direct_coid>=0&&direct_detach&&!direct_binding.published){int rc=direct_detach(direct_coid);log_line("direct detach rc",(unsigned)rc,0,0);}
    /* A previously published coid can still be held by a native sender.
     * Keep this one connection until Most exits; never detach it early. */
    if(direct_binding.published)log_line("route coid retained",(unsigned)direct_coid,0,0);
    direct_coid=-1;
 unlink(ppath("reply_endpoint.bin"));
 return rr;
}
static int direct_base_matches(unsigned coid)
{
 if(!endpoint_fn||!endpoint_self_pid||!coid||coid>0x7fffffffu)return 0;
 struct endpoint_info current=endpoint_query(endpoint_fn,endpoint_self_pid(),(int)coid);
 return current.valid&&direct_base_endpoint.valid&&current.pid==direct_base_endpoint.pid&&
        current.channel==direct_base_endpoint.channel;
}
static int direct_retry_route(void)
{
 unsigned slot=rb_worker_read(0), old=direct_binding.old_coid;
 if(!direct_binding.published||
    (slot!=old&&(!direct_binding.owned||slot!=direct_binding.new_coid))||
    !direct_base_matches(old))return 0;
 return slot==old ? RB_BASE_PRESENT : RB_BOUND;
}
/* The exact original route can return while our child is still alive.
 * Re-publish the same connection under the slot lock. No ConnectAttach,
 * detach, or overwrite of a third-party route is involved. */
static int direct_known_base_return(void)
{
 return direct_retry_route()==RB_BASE_PRESENT;
}

static int direct_rebind_known_base(void)
{
 if(!direct_known_base_return()||direct_coid<0||!endpoint_fn||!endpoint_self_pid||
    !live_owner_running(endpoint_client_pid)||!direct_bound_endpoint.valid)return 0;
 struct endpoint_info child=endpoint_query(endpoint_fn,endpoint_self_pid(),direct_coid);
 if(!child.valid||child.pid!=(unsigned)endpoint_client_pid||
    child.pid!=direct_bound_endpoint.pid||child.channel!=direct_bound_endpoint.channel)return 0;
 struct rb_state fresh={0};
 if(rb_bind(&fresh,&direct_binding_io,direct_base_endpoint.pid,child.pid,
            direct_binding.old_coid,(unsigned)direct_coid)!=RB_BOUND)return 0;
 direct_binding=fresh;
 log_line("route rebound existing coid",(unsigned)direct_coid,0,0);
 return 1;
}

static int direct_fresh_coid(int previous, unsigned channel)
{
 /* QNX allocates the first free side-channel coid. Reserve that value
  * until the second attach if it could collide with a retired coid. */
 const unsigned side_channel = 0x40000000u;
 const int private_flags = 0x41; /* _NTO_COF_CLOEXEC | _NTO_COF_NOSHARE */
 int coid = direct_attach(0,endpoint_client_pid,(int)channel,side_channel,private_flags);
 if (coid < 0 || coid > previous) return coid;
 int reserved = coid;
 coid = direct_attach(0,endpoint_client_pid,(int)channel,side_channel,private_flags);
 direct_detach(reserved);
 if (coid < 0 || coid > previous) return coid;
 direct_detach(coid);
 return -1;
}

/* Recover only the verified private endpoint of the old cleanup client.
 * Following detach, request a distinct coid so a cached native integer
 * cannot submit against the new binding. */
static int direct_recover_disconnect_route(void)
{
 unsigned present = rb_worker_read(0);
 if (!direct_binding.published || direct_coid <= 0 ||
     (unsigned)direct_coid != direct_binding.new_coid || direct_coid >= 0x7fffffff ||
     (present && present != direct_binding.old_coid) ||
     !direct_attach || !direct_detach || !direct_bound_endpoint.valid ||
     !direct_base_matches(direct_binding.old_coid))
  return RB_REFUSED;
 int previous = direct_coid;
 int coid = previous;
 struct endpoint_info endpoint = endpoint_query(endpoint_fn,endpoint_self_pid(),previous);
 if (!endpoint.valid) {
  coid = direct_fresh_coid(previous,direct_bound_endpoint.channel);
  if (coid < 0) return RB_LOCK_FAILED;
  endpoint = endpoint_query(endpoint_fn,endpoint_self_pid(),coid);
 }
 if (!endpoint.valid || endpoint.pid != direct_bound_endpoint.pid ||
     endpoint.channel != direct_bound_endpoint.channel || !live_owner_running(endpoint_client_pid)) {
  if (coid != previous) direct_detach(coid);
  return RB_REFUSED;
 }
 int result = rb_recover_route(&direct_binding,&direct_binding_io,(unsigned)previous,(unsigned)coid);
 if (result != RB_BOUND) {
  if (coid != previous) direct_detach(coid);
  return result;
 }
 direct_coid = coid;
 direct_bound_endpoint = endpoint;
 log_line("Disconnect SAL route recovered",(unsigned)previous,"coid",(unsigned)coid);
 return result;
}

static int direct_retire_for_retry(void)
{
 int route=direct_retry_route();
 unsigned old=direct_binding.old_coid;
 if(route==RB_BOUND){
  /* Restore by CAS, and retain the dead child coid until Most exits.
   * Native senders may still hold it. The successor gets a new coid. */
  int stopped=direct_stop();
  if(stopped==RB_LOCK_FAILED)return 0;
  if(stopped!=RB_RESTORED)return -1;
 }else if(route==RB_BASE_PRESENT){
  int confirmed=rb_confirm_base(&direct_binding,&direct_binding_io);
  if(confirmed==RB_LOCK_FAILED)return 0;
  if(confirmed!=RB_BASE_PRESENT)return -1;
  log_line("route already at known base",old,"retained",(unsigned)direct_coid);
  direct_coid=-1;
  unlink(ppath("reply_endpoint.bin"));
 }else return -1;
 direct_retry_base_coid=old;
 direct_binding=(struct rb_state){0};
 return 1;
}
static void direct_poll(void){
 if(endpoint_client_pid<=0||!endpoint_fn||!endpoint_self_pid)return;
 if(direct_coid<0){
   if(direct_binding.published)return; /* one publication per one-shot process */
   unsigned old=rb_worker_read(0);
   if(direct_retry_base_coid&&(old!=direct_retry_base_coid||!direct_base_matches(old))){
    direct_retry_route_conflict=1;
    return;
   }
   unsigned char b[65];unsigned channel=0;int f=open(ppath("reply_endpoint.bin"),Q_RDONLY);if(f<0)return;
   long nr=read(f,b,sizeof b);close(f);
   if(!de_unpack(b,(unsigned)nr,(unsigned)endpoint_client_pid,g_nonce,&channel))return;
   if(!old||old>0x7fffffffu)return;
   struct endpoint_info prior=endpoint_query(endpoint_fn,endpoint_self_pid(),(int)old);
   if(!prior.valid)return;
   if(direct_retry_base_coid&&(prior.pid!=direct_base_endpoint.pid||
                              prior.channel!=direct_base_endpoint.channel)){
    direct_retry_route_conflict=1;
    return;
   }
   /* A native route to this child already works; leave it untouched. */
   if(prior.pid==(unsigned)endpoint_client_pid)return;
   if(!direct_attach){
   void*l=dlopen("libc.so.3",1);if(!l)return;
   direct_attach=(int(*)(unsigned,int,int,unsigned,int))dlsym(l,"ConnectAttach_r");direct_detach=(int(*)(int))dlsym(l,"ConnectDetach_r");
   direct_timeout=(int(*)(int,int,const void*,const void*,void*))dlsym(l,"TimerTimeout_r");direct_send=(probe_send_fn)dlsym(l,"MsgSendvs_r");
   }
   if(!direct_attach||!direct_detach||!direct_timeout||!direct_send)return;
   int c=direct_attach(0,endpoint_client_pid,(int)channel,0x40000000u,1);
   if(c<0){log_line("direct attach failed",(unsigned)c,0,0);return;}
   struct endpoint_info q=endpoint_query(endpoint_fn,endpoint_self_pid(),c);
   if(!q.valid||q.pid!=(unsigned)endpoint_client_pid||q.channel!=channel){direct_detach(c);return;}
   int rc=rb_bind(&direct_binding,&direct_binding_io,prior.pid,(unsigned)endpoint_client_pid,old,(unsigned)c);
   if(rc!=RB_BOUND){direct_detach(c);log_line("route bind refused",(unsigned)rc,0,0);return;}
   direct_base_endpoint=prior;
   direct_bound_endpoint=q;
   direct_coid=c;log_line("route bound",old,"new",(unsigned)c);
   log_line("route endpoint old pid",prior.pid,"child",q.pid);
 }
 if(direct_binding.owned&&rb_worker_read(0)!=direct_binding.new_coid){
   /* Foreign replacement or SAL reconnect: never fight its new owner. */
   session_clear_go();direct_binding.owned=0;
   log_line("route ownership lost",rb_worker_read(0),0,0);return;
 }
 if(direct_binding.published&&!direct_binding.owned)return;
 /* In permanent mode acquisition runs before the first control command.
  * Replay can deliver an old completion in a later leg, so only the live
  * direct connection is used. The finite legacy graph keeps its replay. */
 if(g_perm_enabled)return;
 for(unsigned i=0;i<24;i++){
  unsigned long e[4];unsigned char h[32],p[1048];unsigned n;
  unsigned seq=send_probe_seq(i);
  if(!seq||seq==direct_seq[i]||!send_probe_entry(i,e)||!send_probe_copy(i,h,p,&n))continue;
  if(send_probe_seq(i)!=seq)continue;
  direct_seq[i]=seq;
  /* Never duplicate a send which already targeted the real child. */
  struct endpoint_info sent=endpoint_query(endpoint_fn,endpoint_self_pid(),(int)e[0]);
  if(sent.valid&&sent.pid==(unsigned)endpoint_client_pid)continue;
  struct direct_replay_io io={endpoint_fn,direct_timeout,direct_send};
  int rc=direct_replay_once(&io,endpoint_self_pid(),endpoint_client_pid,direct_coid,(int)e[0],(int)e[1],h,p,n);
  log_line("direct replay entry",i,"result",(unsigned)rc);
 }
}

static int session_mint_endpoint(char prefix) {
    unsigned v = now_ms() ^ ((unsigned)(unsigned long)&v) ^ (unsigned)g_log_lines * 2654435761u;
    unsigned w = rd32(A_BUSY) ^ rd32(A_READY_ST);
    unsigned n = 0;
    g_nonce[n++]=prefix; g_nonce[n++]='s';
    n += x2s(g_nonce + n, v);
    n += x2s(g_nonce + n, w ^ (v >> 7));
    g_nonce[n] = 0;
    int fd = open(F_SKEY, Q_WRONLY|Q_CREAT|Q_TRUNC, 0600);
    int saved = 0;
    if (fd >= 0) {
        int written = write(fd, g_nonce, n);
        saved = close(fd) == 0 && written == (int)n;
    }
    return setenv("AAVIDEO_SESSION", g_nonce, 1) == 0 && saved;
}
static void session_mint(void) { (void)session_mint_endpoint('w'); }
static void session_end(void) {
    aa_map_close(&g_live_map);
    direct_stop();
    unsetenv(AA_MAP_ENV);
    unsetenv("AAVIDEO_SESSION");
    unlink(F_SKEY);
}
/* go admission check: file must exist AND contain exactly our nonce. */
static int session_marker(const char *path) {
    int fd = open(path, Q_RDONLY);
    if (fd < 0) return errno_get()==2 ? 0 : -1;
    char b[40]; long nr = read(fd, b, sizeof b - 1); int closed=close(fd);
    if (closed || nr <= 0) return -1;
    unsigned nl = 0; while (g_nonce[nl]) nl++;
    /* nonce + '\n' exactly; invalid is distinct from absent. */
    if (!nl || nr != (long)(nl + 1)) return -1;
    for (unsigned i = 0; i < nl; i++) if (b[i] != g_nonce[i]) return -1;
    return b[nl] == '\n' ? 1 : -1;
}
static void session_clear_go(void) {
    if (g_live_map.record) aa_map_stop(g_live_map.record);
    else if (session_marker(F_GO) == 1) unlink(F_GO);
}

static enum aa_map_state mapped_state(void) {
#if AAVIDEO_TX
    const unsigned retry_ms = 20u;
    unsigned long long begin = 0;
    for (unsigned i = 0; i <= retry_ms; i++) {
        if (!g_live_map.record || g_clock_bad) {
            g_map_cursor.denial = g_clock_bad ? AA_MAP_DENY_CLOCK : AA_MAP_DENY_EMPTY;
            return AA_MAP_EMPTY;
        }
        g_map_cursor.owner_checks++;
        if (!live_owner_running(endpoint_client_pid)) {
            g_map_cursor.denial = AA_MAP_DENY_OWNER;
            return AA_MAP_EMPTY;
        }
        struct aa_map_sample sample = aa_map_snapshot(g_live_map.record, g_nonce, g_live_generation,
                                                       g_map_creator, (unsigned)endpoint_client_pid);
        /* Sample the clock after the record to avoid future timestamps
         * from a healthy publisher that ran just before the snapshot. */
        unsigned long long now = aa_map_now();
        enum aa_map_state state = aa_map_fresh(&g_map_cursor, sample, now);
        if (g_map_cursor.invalid_clock) return AA_MAP_EMPTY;
        if (i && now - begin >= retry_ms) {
            g_map_cursor.denial = AA_MAP_DENY_TRANSIENT;
            return AA_MAP_EMPTY;
        }
        if (!sample.transient) return state;
        if (!i) begin = now;
        if (i == retry_ms) break;
        g_map_cursor.retries++;
        if (ms_sleep(1) != 0) break;
    }
#endif
    return AA_MAP_EMPTY;
}
static int session_go(void) {
    if (g_live_map.record) return mapped_state() == AA_MAP_GO;
    return session_marker(F_PAUSE)==0 && session_marker(F_GO)==1;
}

/* -------- ctrl phase: spawn the separate XSAL client -------- */
static int ctrl_spawn(void) {
    /* client resolves SAL itself; env (AAVIDEO_DIR fixture override +
     * AAVIDEO_SESSION nonce) is inherited from Most by spawn. P_NOWAIT:
     * we poll its markers. */
    /* strip the preload hooks from the child env: they must not arm the
     * module inside gfxclient (ws036fx-a logged PIN_MISMATCH there) */
    unsetenv("LD_PRELOAD");
    unsetenv("AAVIDEO_ARM");
    unlink(ppath("reply_endpoint.bin"));
    setenv("AAVIDEO_DIRECT","1",1);
    /* WS-039 branch select: optional /extbin/aavideo/fb file holds
     * "214" (d6 control only), "216" (d8 probe only) or "both" (default:
     * d6 control leg then d8 PictureServer probe leg, one bounded session). */
    {
        char fb[8]; int n = -1;
        int fd = open(ppath("fb"), Q_RDONLY);
        if (fd >= 0) { n = (int)read(fd, fb, sizeof fb - 1); close(fd); }
        if (n > 0) { fb[n] = 0; for (int i = 0; i < n; i++) if (fb[i] < ' ') fb[i] = 0; }
        setenv("AAVIDEO_FB", n > 0 ? fb : "both", 1);
    }
    if (unsetenv(AA_MAP_ENV) != 0) return -1;
#if AAVIDEO_TX
    if (g_live_generation) {
        char path[AA_MAP_PATH_CAP];
        g_map_creator = (unsigned)getpid();
        if (!aa_map_name(path, g_nonce) ||
            !aa_map_create(&g_live_map, path, g_nonce, g_live_generation, g_map_creator) ||
            setenv(AA_MAP_ENV, path, 1) != 0) return -1;
        g_map_cursor = (struct aa_map_cursor){0};
    }
#endif
    if (g_perm_enabled &&
        (setenv(AA_PERM_PAGE_ENV, ppath(AA_PERM_PAGE_FILE), 1) != 0 ||
         setenv("AAVIDEO_DIR", AA_PERM_DEFAULT_DIR, 1) != 0))
        return -1;
    int pid = spawnl(P_NOWAIT, F_CLIENT, "gfxclient", (char *)0);
    int spawn_error = pid <= 0 ? errno_get() : 0;
    if (g_perm_enabled) unsetenv(AA_PERM_PAGE_ENV);
    unsetenv(AA_MAP_ENV);
    unsetenv("AAVIDEO_DIRECT");
    unsetenv("AAVIDEO_FB");
    endpoint_client_pid=pid;
    if (pid > 0 || !g_perm_enabled) log_line("ctrl spawn pid", (unsigned)pid, 0, 0);
    if (spawn_error) {
        int *error = __get_errno_ptr();
        if (error) *error = spawn_error;
    }
    return pid;
}

/* arm-token lifecycle delegated to arm_token.c (host-tested): the claim is
 * verified — "armed" must be verifiably absent afterwards — BEFORE any
 * control command. A failed claim or retirement failure never permits TX. */
static ARM_UL arm_now_ms(void) { return (ARM_UL)now_ms(); }
static const struct arm_io *arm_table(void) {
    static struct arm_io t; static int filled;
    if (!filled) {
        t.open = open; t.read = read; t.close = close; t.write = write;
        t.unlink = unlink; t.rename = rename; t.exists = file_exists;
        t.errno_ptr = __get_errno_ptr;
        t.now_ms = arm_now_ms; t.ms_sleep = ms_sleep;
        filled = 1;
    }
    return &t;
}

static int ctrl_wait(void) {
    unsigned win = env_uint("AAVIDEO_CTRL_MS", CTRL_WAIT_MS, 3000u, CTRL_WAIT_MS);
    unsigned t0 = now_ms(), iters = win / 250u + 8u, sfail = 0;
    unsigned pause_waiting=0,pause_begin=0;
    for (unsigned it = 0; it < iters; it++) {
        gate_sample();
        endpoint_sample();
        direct_poll();
        int pause, go;
        if (g_live_map.record) {
            enum aa_map_state state = mapped_state();
            if (state == AA_MAP_REVOKED) return 0;
            pause = state == AA_MAP_PAUSE;
            go = state == AA_MAP_GO;
        } else {
            pause=session_marker(F_PAUSE);
            go=session_marker(F_GO);
        }
        if(pause<0||go<0)return 4; /* foreign/malformed controls fail closed */
        if(pause==1){
            if(!pause_waiting){pause_waiting=1;pause_begin=now_ms();}
            if(now_ms()-pause_begin>=8000u)return -2;
        } else if(go==1) return 1;
        else if(pause_waiting)return 0; /* pause removed without own GO */
        if (file_exists(F_CF_FAIL)) return 0;
        if (file_exists(F_DIAG))    return 2;   /* session ended, no admission */
#if AIDNAV_ROUTE_DIAGNOSTICS
        if(!pause)route_diag_poll(); /* pre-GO only, never a paused admitted session */
#endif
        if (g_clock_bad) { log_line("ctrl abort clock errno", (unsigned)g_clock_errno, 0, 0); return -1; }
        if (now_ms() - t0 >= win) return -2;
        if (ms_sleep(250) != 0 && ++sfail > SLEEP_FAIL_MAX) {
            log_line("ctrl abort sleep", it, 0, 0); return -3;
        }
    }
    return -2;
}

#if AAVIDEO_TX
#include "permanent_runtime.inc"
#endif

/* -------- worker -------- */
static void *worker_run(void *arg) {
    (void)arg;
#if AAVIDEO_TX
    if (g_perm_enabled) {
        int prepared = permanent_prepare();
        if (!prepared) return 0;
        if (prepared == 2) {
            (void)permanent_worker();
            return 0;
        }
    }
#endif
    g_log_lines = 0;
    /* rotate previous boot's log so collect can fetch both */
    if (g_perm_enabled) aa_perm_retire_snapshot(F_LOG, F_LOGPREV, MAX_LOG_LINES * 160u);
    else if (file_exists(F_LOG)) rename(F_LOG, F_LOGPREV);
    /* stale session evidence must never pass as current: rotate the client
     * session file every boot so a collect can tell old from fresh */
    if (!g_perm_enabled && file_exists(F_SESSION)) rename(F_SESSION, F_SESP);
    log_line("aavideo worker start", 0, 0, 0);
    status_write("INV", 0, 0, 0);
    boots_append(rd32(A_READY_ST));

    obs_bind(&g_obs_io);
    obs_reset();
    struct obs_chain oc;
    int obs_rc = -999, obs_rrc = -999;
    obs_snapshot(&oc);
    chain_write("inv0", &oc);
    log_line("chain app", oc.app, "gate", oc.gate);

    unsigned samples = 0, st7_seen = 0;
    unsigned last_st = 0xffffffffu, last_busy = 0, last_sel = 0, last_dest = 0;
    unsigned inv_win = env_uint("AAVIDEO_INV_MS", INV_WINDOW_MS, 1000u, INV_WINDOW_MS);
    /* bounded independently of the clock: iteration ceiling covers frozen
     * time, g_clock_bad covers dead clock, sfail covers dead sleep */
    unsigned iters = inv_win / INV_STEP_MS + 16u, sfail = 0;
    unsigned t0 = now_ms();
    for (unsigned it = 0; it < iters; it++) {
        unsigned st = rd32(A_READY_ST);
        unsigned busy = rd32(A_BUSY);
        unsigned sel = rd8(A_SEL);
        unsigned dest = rd32(A_DESTTBL + 4u * ((sel + 10u) & 0xff));
        if (st != last_st) { log_line("st", st, "busy", busy); last_st = st; }
        if (st == 7u) st7_seen++;
        last_busy = busy; last_sel = sel; last_dest = dest;
        gate_sample();
        endpoint_sample();
        samples++;
        if (g_clock_bad) { log_line("inv abort clock it", it, "errno", (unsigned)g_clock_errno); break; }
        if (now_ms() - t0 >= inv_win) break;
        if (ms_sleep(INV_STEP_MS) != 0 && ++sfail > SLEEP_FAIL_MAX) {
            log_line("inv abort sleep", it, 0, 0); break;
        }
    }
    inv_write_final(last_st, last_busy, last_sel, last_dest, samples, st7_seen);
    log_line("inv done samples", samples, "st7", st7_seen);
    obs_snapshot(&oc);
    chain_write("inv_end", &oc);

    if (g_clock_bad) { status_write("IDLE_CLOCKFAIL", 0, 0, (unsigned)g_clock_errno); obs_drain(&oc, -998, -999); log_line("worker exit",0,0,0); return 0; }

    /* recovery: a stale armed.claimed = interrupted session (crash/reboot
     * between claim and retire). Retire to armed.interrupted — never
     * re-fires, never auto-rearmed. */
    if (arm_recover(arm_table(), g_dir))
        log_line("arm recovered interrupted", 0, 0, 0);

    /* WS-040 bounded rendezvous: "armed" alone is never claimable. The arm
     * action (trial launcher at runHMI time, boot-hook fallback otherwise)
     * mints it together with a volatile per-boot token under /dev/shmem —
     * RAM content cannot survive a reboot, so a leftover armed from a
     * previous boot is provably stale and rejected. The wait is bounded:
     * expiry writes armed.expired and ARM_EXPIRED instead of a silent
     * "TRIAL_ARMED" illusion after the worker has exited. */
    {
        char why[96]; why[0] = 0;
        unsigned arm_win = env_uint("AAVIDEO_ARM_MS", ARM_WAIT_MS, 5000u, 480000u);
        int arm_state;
#if AAVIDEO_TX
        if (g_perm_enabled) arm_state = permanent_wait_arm(arm_win, why, sizeof why);
        else
#endif
        arm_state = arm_wait(arm_table(), g_dir, g_shmem, arm_win,
                             ARM_POLL_MS, &g_clock_bad, why, sizeof why);
        log_line("arm wait", (unsigned)arm_state, why, 0);
        if (arm_state == ARM_WAIT_EXPIRED) {
            status_write("ARM_EXPIRED", 0, 0, last_st);
            int fd = open(F_ARMEXP, Q_WRONLY|Q_CREAT|Q_TRUNC, 0666);
            if (fd >= 0) { write(fd, "expired\n", 8); close(fd); }
            obs_drain(&oc, -996, -999);
            log_line("worker exit", 0, 0, 0);
            return 0;
        }
        if (arm_state == ARM_POLL_STALE) {
            /* leftover/late arm: retire so it can never fire on a later
             * boot; the worker does not claim it this boot either */
            if (!arm_stale(arm_table(), g_dir))
                log_line("arm stale retire fail", 0, 0, 0);
            status_write("ARM_STALE", 0, 0, last_st);
            obs_drain(&oc, -995, -999);
            log_line("worker exit", 0, 0, 0);
            return 0;
        }
        if (arm_state != ARM_POLL_VALID) {
            status_write(arm_state == ARM_POLL_FOREIGN ? "ARM_FOREIGN" : "ARM_FAIL",
                         0, 0, (unsigned)arm_state);
            obs_drain(&oc, -994, -999);
            log_line("worker exit", 0, 0, 0);
            return 0;
        }
    }
    log_line("arm accepted", 0, 0, 0);

    /* one-shot session: verified claim BEFORE any control command. Only a
     * consumed token permits the client to run; a failed claim means no
     * client, no go, no TX. */
    status_write("CTRL", 0, 0, 0);
    log_line("ctrl status written", 0, 0, 0);
    unlink(F_GO); if(session_marker(F_PAUSE)==1)unlink(F_PAUSE); unlink(F_CF_FAIL); unlink(F_DIAG); unlink(F_TXDONE);
    log_line("claim begin", 0, 0, 0);
    {
        char why[96]; why[0] = 0;
        if (!arm_claim(arm_table(), g_dir, why, sizeof why)) {
            log_line("arm claim fail", 0, why, 0);
            status_write("CTRL_NOCLAIM", 0, 0, 0);
            log_line("worker exit", 0, 0, 0);
            return 0;
        }
    }
    log_line("arm claimed", 0, 0, 0);
#if AAVIDEO_TX
    if (g_perm_enabled) {
        if (!permanent_worker()) arm_retire(arm_table(), g_dir, "failed");
        return 0;
    }
    {
        const char *live = getenv("AAVIDEO_LIVE");
        if (live && live[0] == '1' && live[1] == 0 && !live_wait_first_commit()) {
            arm_retire(arm_table(), g_dir, "failed");
            obs_drain(&oc, obs_rc, obs_rrc);
            log_line("worker exit", 0, 0, 0);
            return 0;
        }
    }
#endif
    session_mint();                    /* per-session nonce for go admission */
#if AIDNAV_ROUTE_DIAGNOSTICS
    /* Initialize before either observer publishes a callback. The route
     * ring is BSS-zero and never reset while callbacks may be active. */
    route_diag_start();
#endif
    /* WS-037: bounded ingress observation for exactly this session.
     * Installed AFTER the verified claim, removed on every exit below —
     * never lives outside an armed one-shot session. */
    obs_snapshot(&oc);
    chain_write("pre_ctrl", &oc);
    registry_write("pre_ctrl", &oc);
    obs_rc = obs_install(&oc);
    log_line("obs install rc", (unsigned)obs_rc, "hooks", obs_hooks_installed());
    /* env-gated fixture selftest: call through the installed shadow vt[8]
     * with a guaranteed-unregistered fblock — exercises hook->original
     * forwarding on the REAL dispatcher (silent return on unregistered
     * fb). Never enabled on the shipped unit; the 0x6ee ring entry is the
     * recognizable marker that this callback was synthetic. */
    if ((obs_hooks_installed() & 1)) {
        char *st = getenv("AAVIDEO_OBS_ST");
        if (st && st[0] == '1') {
            unsigned long vp = 0, fn = 0;
            if (aav_mem_read(oc.handler, &vp, sizeof vp) == 0 && vp &&
                aav_mem_read(vp + 8ul * sizeof(unsigned long), &fn, sizeof fn) == 0 && fn) {
                typedef int (*fn5)(unsigned long, unsigned long, unsigned long,
                                   unsigned long, unsigned long);
                int r = ((fn5)fn)(oc.handler, 0x6ee, 0, 0, 0);
                log_line("obs selftest rc", (unsigned)r, "disp", obs_disp_count());
            }
        }
    }
    if ((oc.valid & 2) && oc.handler == 0 && oc.gate != 0) {
        /* verified chain, null dispatch target, open gate: a reaching
         * packet would deref a null vtable at 0x16b550 — do not send */
        log_line("ctrl refused: handler null gate open", 0, 0, 0);
        status_write("CTRL_NOHANDLER", 0, 0, 0);
        eg_session_proof();
    session_end();
        rx_remove_result=rx_remove();eg_remove_result=eg_remove();eg_drain();
        obs_rrc = obs_remove();
        obs_snapshot(&oc); obs_drain(&oc, obs_rc, obs_rrc);
        arm_retire(arm_table(), g_dir, "failed");
        log_line("worker exit", 0, 0, 0);
        return 0;
    }
    endpoint_start();
    send_install(0);
    eg_start();
    if (ctrl_spawn() < 0) {
        log_line("send probe remove rc",(unsigned)send_probe_remove(),0,0);
        endpoint_sample();
    send_drain();
        status_write("CTRL_NOSPAWN", 0, 0, 0);
        eg_session_proof();
    session_end();
        rx_remove_result=rx_remove();eg_remove_result=eg_remove();eg_drain();
        obs_rrc = obs_remove();
        obs_snapshot(&oc); obs_drain(&oc, obs_rc, obs_rrc);
        arm_retire(arm_table(), g_dir, "failed");
        log_line("worker exit", 0, 0, 0);
        return 0;
    }
    int w = ctrl_wait();
    log_line("ctrl wait rc", (unsigned)w, 0, 0);
    if(w!=1){
      log_line("send probe remove rc",(unsigned)send_probe_remove(),0,0);
      endpoint_sample();send_drain();
    }
    rx_remove_result=rx_remove();eg_remove_result=eg_remove();eg_drain();
        obs_rrc = obs_remove();            /* interception ends with the wait window */
    log_line("obs remove rc", (unsigned)obs_rrc, 0, 0);
    obs_snapshot(&oc);
    chain_write("post_ctrl", &oc);
    registry_write("post_ctrl", &oc);
    if (w == 4) {
        /* a "go" file exists but does not carry this session's nonce —
         * foreign/stale marker, never authorizes TX */
        log_line("ctrl foreign go rejected", 0, 0, 0);
        if(session_marker(F_GO)==1)unlink(F_GO); if(session_marker(F_PAUSE)==1)unlink(F_PAUSE);
        eg_session_proof();
    session_end();
        obs_drain(&oc, obs_rc, obs_rrc);
        arm_retire(arm_table(), g_dir, "failed");
        status_write("CTRL_FOREIGN_GO", 0, 0, 0);
        log_line("worker exit", 0, 0, 0);
        return 0;
    }
    if (w == 2) {
        /* client session completed without TX admission */
        eg_session_proof();
    session_end();
        obs_drain(&oc, obs_rc, obs_rrc);
        arm_retire(arm_table(), g_dir, "observed");
        status_write("CTRL_OBSERVED", 0, 0, 0);
        log_line("worker exit", 0, 0, 0);
        return 0;
    }
    if (w != 1) {
        /* fail-closed: no go marker -> retire the claim, never transmit */
        eg_session_proof();
    session_end();
        obs_drain(&oc, obs_rc, obs_rrc);
        arm_retire(arm_table(), g_dir, "failed");
        status_write(w == 0 ? "CTRL_FAIL" : "CTRL_TIMEOUT", 0, 0, (unsigned)w);
        log_line("worker exit", 0, 0, 0);
        return 0;
    }

    /* admitted: verified session nonce in go. Retire the claim to used,
     * then run the bounded pattern pump (TX build only). */
    if (!arm_retire(arm_table(), g_dir, "used")) {
        /* retirement must succeed before TX — the claim being gone is the
         * one-shot guarantee; a leftover claim is retired but the failure
         * is still recorded and TX proceeds only if armed is verifiably
         * absent (it was consumed at claim). */
        log_line("arm retire warn", 0, 0, 0);
    }
    log_line("arm consumed", 0, 0, 0);

    pattern_run();
    if (g_live_map.record) aa_map_stop(g_live_map.record);
#if defined(AAVIDEO_NAVFULL)
    /* Complete the control handshake even when pattern load/readiness fails. */
    {int fd=open(F_TXDONE,Q_WRONLY|Q_CREAT|Q_TRUNC,0666);if(fd>=0){write(fd,"1\n",2);close(fd);}}
#endif
    /* Keep addressed replies available for the client's Disconnect result.
     * No more than five seconds; the original client deadline still applies. */
#if defined(AAVIDEO_NAVFULL)
    const unsigned cleanup_iters=240; /*60s covers D6 disconnect + native release*/
#else
    const unsigned cleanup_iters=20;
#endif
    for(unsigned it=0;it<cleanup_iters;it++){
      endpoint_sample();direct_poll();if(file_exists(F_DIAG))break;
      if(ms_sleep(250)!=0)break;
    }
    log_line("send probe remove rc",(unsigned)send_probe_remove(),0,0);
    endpoint_sample();send_drain();
    eg_session_proof();
    session_end();
    if(session_marker(F_GO)==1)unlink(F_GO); if(session_marker(F_PAUSE)==1)unlink(F_PAUSE);
    obs_snapshot(&oc);
    obs_drain(&oc, obs_rc, obs_rrc);

    status_write("DONE", 0, 0, last_st);
    log_line("worker exit", 0, 0, 0);
    return 0;
}

/* unconditional diagnostics in /dev/shmem (flat ns, no dir needed):
 * one tiny file per gate — tells us where the constructor stopped
 * without relying on /extbin/aavideo existing yet */
static void gate_mark(const char *name) {
    char path[96]; unsigned n = 0;
    const char *pfx = "/dev/shmem/avv_gate_";
    while (*pfx) path[n++] = *pfx++;
    while (*name && n < sizeof(path) - 2) path[n++] = *name++;
    path[n] = 0;
    /* Permanent diagnostics are presence markers. Repeated loads on the
     * same boot keep exactly one record at each fixed path. */
    int fd = open(path, Q_WRONLY | Q_CREAT | (g_perm_enabled ? Q_TRUNC : Q_APPEND), 0666);
    if (fd >= 0) { write(fd, "1\n", 2); close(fd); }
}

/* Stop the independent observer on terminal pre-controller returns as well.
 * Their stop operations are idempotent and do not release any lower resource. */
static void *worker(void *arg)
{
    void *result = worker_run(arg);
#if AAVIDEO_TX
    if (g_perm_enabled) {
        control_probe_stop();
        recovery_fault_writer_stop();
    }
#endif
    return result;
}

__attribute__((constructor))
static void aavideo_init(void) {
    const char *permanent = getenv(AA_PERM_ENV);
    g_perm_enabled = permanent && permanent[0] == '1' && !permanent[1];
    gate_mark("ctor");
    /* gate 1: env arm */
    char *e = getenv("AAVIDEO_ARM");
    if (!e || e[0] != '1') { gate_mark("env_fail"); return; }
    /* gate 2: in Most */
    if (in_most_process() != 1) { gate_mark("proc_fail"); return; }
    gate_mark("gates_pass");
    /* fixture hook: AAVIDEO_DIR overrides the output prefix
     * (default /extbin/aavideo/ unchanged for the real unit) */
    {
        char *d = getenv("AAVIDEO_DIR");
        if (d && d[0]) {
            unsigned n = 0;
            while (d[n] && n < sizeof(g_dir) - 1) { g_dir[n] = d[n]; n++; }
            g_dir[n] = 0;
        }
        char *sm = getenv("AAVIDEO_SHMEM");
        if (sm && sm[0]) {
            unsigned n = 0;
            while (sm[n] && n < sizeof(g_shmem) - 1) { g_shmem[n] = sm[n]; n++; }
            g_shmem[n] = 0;
            if (n && g_shmem[n-1] != '/') { g_shmem[n] = '/'; g_shmem[n+1] = 0; }
        }
    }
    if (g_perm_enabled) {
        const char *boot = getenv(AA_RING_BOOT_ENV);
        if (aa_ring_parse_boot_hex(boot, &g_perm_boot) == AA_RING_OK)
            for (unsigned i = 0; i < sizeof(g_perm_boot_hex); ++i) g_perm_boot_hex[i] = boot[i];
        unsigned n = scpy(g_dir, AA_PERM_DEFAULT_DIR);
        g_dir[n] = 0;
    }
    /* gate 3: exact original code pins */
    int pc = pin_check();
    if (pc != -1) {
        log_line("PIN_MISMATCH at", (unsigned)pc, 0, 0);
        status_write("PIN_MISMATCH", 0, 0, (unsigned)pc);
        return;
    }
    /* constructor evidence: gates 1-3 passed in THIS process */
    status_write("PIN_OK", 0, 0, 0);
    void *tid = 0;
    if (pthread_create(&tid, 0, worker, 0) == 0) {
        pthread_detach(tid);
    } else {
        status_write("NO_THREAD", 0, 0, 0);
    }
}
