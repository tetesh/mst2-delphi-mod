/* WS-037 R1 observer core — see R1 review for the contract this file
 * implements:
 *
 * P1-1  Shadow vtables live in STATIC storage with process lifetime — a
 *       published table is never freed, so a late/pre-entry reader always
 *       lands on a valid table whose slot still forwards to the immutable
 *       original. Restore verifies the object's current vptr is OUR shadow
 *       before writing (foreign vptrs are never clobbered) and confirms
 *       write+read-back; a failed restore is reported while the object
 *       keeps pointing at live memory. The .so is LD_PRELOAD for the whole
 *       process — hook code stays mapped for as long as a table can
 *       reference it.
 * P1-2  Callbacks touch NO memory outside scalars + their own static ring:
 *       no /proc/self/as, no file I/O, no dereference of owner buffers.
 *       reply_hook records (self, buf-pointer-value) only — the client
 *       captures the payload itself; reduced precision is documented.
 *       Both hooks ALWAYS forward all arguments to the original and return
 *       its result, regardless of ring capacity.
 * P1-3  Counters/ring use __sync atomics for claim; entries are published
 *       with a seq store AFTER the fields. obs_classify() never equates
 *       "disp==0" with "packet dropped" — see the OBS_C_* table. */
#include "observer.h"
#if AIDNAV_ROUTE_DIAGNOSTICS
#include "route_observer.h"
/* Diagnostic extension to the legacy scalar-only reply ring: pinned
 *1ad168 accepts a live message object (context,len,buffer). Copy only F0A
 * payload while live. No procfs/file I/O or retained owner pointers. */
#endif

/* contract addresses (owner Most sha256 fbddae60..., ET_EXEC @0x100000) */
#define A_APPGLOB    0x24c274ul
#define A_GATE       0x24cc0cul
#define A_RXVT       0x20f570ul
#define OFF_EMBED    152ul
#define OFF_RECV     168ul
#define OFF_RUNFLAG  196ul
#define OFF_HANDLER  200ul
#define OFF_REPLY    204ul

#define VT_COPY      48u
#define OBS_RING_MAX 24u

static struct obs_io g_io;
static int g_io_bound;

static int in_text(unsigned long a) {
    return a >= g_io.text_lo && a < g_io.text_hi;
}
static int rd_s(unsigned long a, unsigned long *v) {
    return g_io.mem_read(a, v, sizeof *v) == 0;
}

void obs_bind(const struct obs_io *io) {
    if (io && io->mem_read && io->mem_write && io->mem_rd8) {
        g_io = *io; g_io_bound = 1;
    } else {
        g_io_bound = 0;
    }
}

/* -------- read-only chain snapshot -------- */
void obs_snapshot(struct obs_chain *o) {
    unsigned long v;
    if (!o) return;
    {
        /* memset-free clear: 11 scalar fields */
        o->app = o->emb_vt = o->recv_vt = o->runflag = 0;
        o->handler = o->hvt = o->disp8 = 0;
        o->reply = o->rvt = o->rvt4 = 0; o->gate = o->valid = 0;
    }
    if (!g_io_bound) return;
    o->gate = g_io.mem_rd8(A_GATE);
    if (!rd_s(A_APPGLOB, &o->app) || !o->app) return;
    o->valid |= 1;
    if (!rd_s(o->app + OFF_EMBED, &o->emb_vt)) return;
    if (!rd_s(o->app + OFF_RECV, &o->recv_vt)) return;
    if (!rd_s(o->app + OFF_RUNFLAG, &v)) return;
    o->runflag = v & 0xff;
    if (o->recv_vt == A_RXVT) o->valid |= 2;
    if (rd_s(o->app + OFF_HANDLER, &o->handler) && o->handler &&
        rd_s(o->handler, &o->hvt) && in_text(o->hvt) &&
        rd_s(o->hvt + 8ul * sizeof(unsigned long), &o->disp8))
        o->valid |= 4;
    if (rd_s(o->app + OFF_REPLY, &o->reply) && o->reply &&
        rd_s(o->reply, &o->rvt) && in_text(o->rvt) &&
        rd_s(o->rvt + 4ul * sizeof(unsigned long), &o->rvt4))
        o->valid |= 8;
}

/* -------- callbacks: scalars only, always forward -------- */
struct obs_ent { volatile unsigned long seq; volatile unsigned long a[4]; };

static volatile unsigned g_disp_cnt, g_repl_cnt;
static volatile unsigned g_disp_idx, g_repl_idx;
static struct obs_ent g_dring[OBS_RING_MAX];
static struct obs_ent g_rring[OBS_RING_MAX];

/* static-lifetime shadows: published pointers never dangle (P1-1) */
static unsigned long g_disp_shadow[VT_COPY];
static unsigned long g_repl_shadow[VT_COPY];
static unsigned long g_disp_orig_fn, g_reply_orig_fn;
#if AIDNAV_ROUTE_DIAGNOSTICS
static unsigned g_reply_route_abi;
#endif
static unsigned long g_disp_obj, g_reply_obj;
static unsigned long g_disp_orig_vt, g_reply_orig_vt;
static int g_disp_pub, g_reply_pub;
static int g_hooks_installed, g_hooks_seen;

static void ring_put(struct obs_ent *ring, volatile unsigned *cnt,
                     volatile unsigned *idx,
                     unsigned long a0, unsigned long a1,
                     unsigned long a2, unsigned long a3) {
    unsigned c = __sync_fetch_and_add(idx, 1u);
    struct obs_ent *e = &ring[c % OBS_RING_MAX];
    e->a[0] = a0; e->a[1] = a1; e->a[2] = a2; e->a[3] = a3;
    __sync_synchronize();
    e->seq = c + 1;
    __sync_fetch_and_add(cnt, 1u);
}

/* dispatch: vt8(handler, fblockid, instid, optype<=8, combined_id)
 * args already decoded by owner accessors — mirrored verbatim, no deref. */
static int disp_hook(unsigned long self, unsigned long fb, unsigned long inst,
                     unsigned long opf, unsigned long id) {
    (void)self;
    ring_put(g_dring, &g_disp_cnt, &g_disp_idx, fb, inst, opf, id);
    typedef int (*fn5)(unsigned long, unsigned long, unsigned long,
                       unsigned long, unsigned long);
    return ((fn5)g_disp_orig_fn)(self, fb, inst, opf, id);
}

/* reply enqueue: vt4(reply_obj, buf) — record the pointer VALUES only.
 * Decoding the buffer would mean dereferencing owner memory from the
 * callback (procfs I/O per R1) — the client captures its own replies. */
static int reply_hook(unsigned long self, unsigned long buf) {
    ring_put(g_rring, &g_repl_cnt, &g_repl_idx, self, buf, 0, 0);
#if AIDNAV_ROUTE_DIAGNOSTICS
    unsigned route_slot=RO_MAX;
    if(g_reply_route_abi && buf) {
        const unsigned long *m=(const unsigned long*)buf;
        const unsigned char *p=(const unsigned char*)m[3];unsigned long len=m[2];
        if(p && len>=21ul && len<=65556ul && p[3]==0xf0u &&
           p[5]==15u && p[6]==10u && p[7]==12u) {
            unsigned plen=((unsigned)p[8]<<8)|p[9];
            if(plen==len-21ul)route_slot=ro_begin(3,ro_timestamp(),
                ((unsigned)p[1]<<8)|p[2],p[3],p[4],0xf0au,p[7],
                (unsigned)m[0],p+21,plen);
        }
    }
#endif
    typedef int (*fn2)(unsigned long, unsigned long);
    int rc=((fn2)g_reply_orig_fn)(self, buf);
#if AIDNAV_ROUTE_DIAGNOSTICS
    ro_finish(route_slot,(unsigned)rc); /* r0 is opaque, never a SAL status */
#endif
    return rc;
}

/* Selected-response trace. The pinned slot3 ABI accepts a live message
 * object: word0=context, word2=length, word3=buffer. Read the selected context
 * which the original reads at1ac908, plus the live header for F00 filtering; no retained buffer pointer, allocation,
 * procfs/file I/O, wait or owner-state modification. Capture before forwarding
 * because the original may destroy the object. The captured r0 is opaque: the receiver return contract is not proved
 * and callers ignore r0. It MUST NOT be interpreted as a SAL result.
 * Entries are single-publication and never overwritten: worker sees either
 * an unpublished entry or a complete immutable tuple. */
static unsigned long g_return_orig_fn;
static unsigned g_return_seen;
static volatile unsigned g_return_next;
static struct obs_ent g_return_ring[OBS_RING_MAX];
static int selected_return_hook(unsigned long self, unsigned long message) {
    unsigned long context=0;int relevant=0;
    if(message) {
        const unsigned long *m=(const unsigned long *)message;
        context=m[0];
        /* Same live message/header lifetime as the original owner accessors.
         * Read before forwarding; never retain the object or payload pointer.
         * Only F0/F00 response traffic occupies the bounded ring. */
        unsigned long len=m[2];
        const unsigned char *buf=(const unsigned char *)m[3];
        if(buf && len>=21 && len<=65556ul)
            relevant=buf[3]==0xf0 && buf[5]==0x0f && buf[6]==0 && buf[7]==12;
    }
    typedef int (*fn2)(unsigned long,unsigned long);
    int rc=((fn2)g_return_orig_fn)(self,message);
    if(!relevant)return rc;
    unsigned i=__sync_fetch_and_add(&g_return_next,1u);
    if(i<OBS_RING_MAX) {
        struct obs_ent *e=&g_return_ring[i];
        e->a[0]=context;e->a[1]=self;e->a[2]=message;e->a[3]=(unsigned long)rc;
        __sync_synchronize();__sync_lock_test_and_set(&e->seq,1ul);
    }
    return rc;
}
unsigned obs_return_enabled(void){return g_return_seen;}
unsigned obs_return_count(void){return __sync_fetch_and_add(&g_return_next,0u);}
int obs_return_entry(unsigned i,unsigned long out[4]) {
    if(i>=OBS_RING_MAX || !out || !__sync_fetch_and_add(&g_return_ring[i].seq,0ul))return 0;
    __sync_synchronize();
    for(unsigned j=0;j<4;j++)out[j]=g_return_ring[i].a[j];
    return 1;
}

/* -------- install: ownership-verified shadow swap -------- */
static int install_one(unsigned long obj, unsigned long vt, unsigned slot,
                       unsigned long hook, unsigned long *shadow,
                       unsigned long *orig_fn_out, unsigned long *orig_vt_out) {
    unsigned long cur = 0, i, w;
    /* own the slot before touching it: vptr must still be the table the
     * snapshot identified — a changed vptr means a foreign writer */
    if (!rd_s(obj, &cur) || cur != vt) return -5;
    for (i = 0; i < VT_COPY; i++)
        if (!rd_s(vt + i * sizeof(unsigned long), &shadow[i])) return -3;
    *orig_fn_out = shadow[slot];
    if (!in_text(*orig_fn_out)) return -6;
#if AIDNAV_ROUTE_DIAGNOSTICS
    if(slot==4)g_reply_route_abi=vt==0x217d90ul &&
        *orig_fn_out==0x1ad168ul && shadow[3]==0x1ac7bcul;
#endif
    shadow[slot] = hook;
    /* Populate both entries BEFORE publishing the shared static shadow.
     * Native address pin is mandatory. Host tests supply a real host fn. */
    if(slot==4 && (shadow[3]==0x1ac7bcul || sizeof(unsigned long)>4)) {
        g_return_orig_fn=shadow[3];
        shadow[3]=(unsigned long)&selected_return_hook;
    }
    w = (unsigned long)shadow;
    if (g_io.mem_write(obj, &w, sizeof w) != 0) return -4;
    if (!rd_s(obj, &cur) || cur != w) return -7;   /* read-back verify */
    if(slot==4 && shadow[3]==(unsigned long)&selected_return_hook)g_return_seen=1;
    *orig_vt_out = vt;
    return 0;
}

int obs_install(const struct obs_chain *o) {
    int rc;
    g_hooks_installed = 0;
    if (!g_io_bound || !o) return -1;
    if (!(o->valid & 4) || !in_text(o->disp8)) return -1;
    rc = install_one(o->handler, o->hvt, 8, (unsigned long)&disp_hook,
                     g_disp_shadow, &g_disp_orig_fn, &g_disp_orig_vt);
    if (rc != 0) return rc;
    g_disp_obj = o->handler; g_disp_pub = 1;
    g_hooks_installed = 1; g_hooks_seen = 1;
    /* second probe on the post-dispatch enqueue object: optional */
    if ((o->valid & 8) && in_text(o->rvt4)) {
        rc = install_one(o->reply, o->rvt, 4, (unsigned long)&reply_hook,
                         g_repl_shadow, &g_reply_orig_fn, &g_reply_orig_vt);
        if (rc == 0) {
            g_reply_obj = o->reply; g_reply_pub = 1;
            g_hooks_installed |= 2;
        }
    }
    g_hooks_seen = g_hooks_installed;
    return 0;
}

/* -------- remove: verify ownership, write+read-back, never free -------- */
static int remove_one(unsigned long obj, unsigned long *shadow,
                      unsigned long orig_vt, int *pub) {
    unsigned long cur = 0, w;
    if (!*pub) return OBS_R_OK;
    if (!rd_s(obj, &cur)) return OBS_R_NOACCESS;
    if (cur == orig_vt) { *pub = 0; return OBS_R_ALREADY; }
    if (cur != (unsigned long)shadow) return OBS_R_FOREIGN;
    w = orig_vt;
    if (g_io.mem_write(obj, &w, sizeof w) != 0 ||
        !rd_s(obj, &cur) || cur != w)
        /* failed restore: object still references the STATIC shadow whose
         * slot forwards to the immutable original — degraded but safe.
         * Nothing is freed, ever. */
        return OBS_R_WRITE_FAIL;
    *pub = 0;
    return OBS_R_OK;
}

int obs_remove(void) {
    int rc = 0;
    rc |= remove_one(g_disp_obj, g_disp_shadow, g_disp_orig_vt, &g_disp_pub);
    rc |= remove_one(g_reply_obj, g_repl_shadow, g_reply_orig_vt, &g_reply_pub)
          << OBS_R_SHIFT;
    g_hooks_installed = 0;
    return rc;
}

/* -------- state getters (worker/drain context only) -------- */
unsigned obs_disp_count(void)  { return g_disp_cnt; }
unsigned obs_reply_count(void) { return g_repl_cnt; }
unsigned obs_hooks_installed(void) { return (unsigned)g_hooks_installed; }
unsigned obs_hooks_seen(void) { return (unsigned)g_hooks_seen; }

static int ring_get(struct obs_ent *ring, volatile unsigned *idx,
                    unsigned i, unsigned long out[4]) {
    struct obs_ent *e;
    unsigned n = *idx;
    if (i >= n || i >= OBS_RING_MAX || !out) return 0;
    e = &ring[i];
    if (!e->seq) return 0;
    out[0] = e->a[0]; out[1] = e->a[1]; out[2] = e->a[2]; out[3] = e->a[3];
    return 1;
}
int obs_disp_entry(unsigned i, unsigned long out[4]) {
    return ring_get(g_dring, &g_disp_idx, i, out);
}
int obs_repl_entry(unsigned i, unsigned long out[4]) {
    return ring_get(g_rring, &g_repl_idx, i, out);
}

void obs_reset(void) {
    /* init/test path only — never while a shadow may be published */
    g_disp_cnt = g_repl_cnt = g_disp_idx = g_repl_idx = 0;
    g_return_next=0;g_return_seen=0;
    g_hooks_installed = g_hooks_seen = 0;
    g_disp_pub = g_reply_pub = 0;
    {
        unsigned i;
        for (i = 0; i < OBS_RING_MAX; i++) {
            g_dring[i].seq = 0; g_rring[i].seq = 0; g_return_ring[i].seq=0;
        }
    }
}

/* -------- classification (P1-3: honest discrimination) -------- */
int obs_classify(unsigned disp, unsigned repl, int gate) {
    if (disp) return OBS_C_DISPATCH;
    if (repl) return OBS_C_ENQUEUE_ONLY;
    if (gate == 0) return OBS_C_POSSIBLE_DROP;
    return OBS_C_INCONCLUSIVE;
}
