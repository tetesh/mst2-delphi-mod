/* WS-037 R1 observer core — host-testable, all memory access via injected
 * seams. See observer.c for the lifecycle contract (static shadows, never
 * freed; ownership-verified restore; scalar-only callbacks). */
#ifndef OBSERVER_H
#define OBSERVER_H

struct obs_io {
    /* 0 = ok, nonzero = access failure. On target these wrap /proc/self/as;
     * in host tests they memcpy a synthetic address space. */
    int (*mem_read)(unsigned long addr, void *dst, unsigned n);
    int (*mem_write)(unsigned long addr, const void *src, unsigned n);
    unsigned char (*mem_rd8)(unsigned long addr);
    /* only entries inside [text_lo,text_hi) are accepted as code pointers */
    unsigned long text_lo, text_hi;
};

struct obs_chain {
    unsigned long app, emb_vt, recv_vt, runflag;
    unsigned long handler, hvt, disp8, reply, rvt, rvt4, gate, valid;
};

/* obs_remove() result bits — low nibble dispatch slot, high nibble reply */
#define OBS_R_OK            0x0    /* vptr restored to original + verified */
#define OBS_R_WRITE_FAIL    0x1    /* restore write/readback failed — object
                                    * still points at the (static) shadow;
                                    * hook still forwards to the original */
#define OBS_R_FOREIGN       0x2    /* vptr is neither shadow nor original —
                                    * another component changed it; NOT
                                    * overwritten */
#define OBS_R_ALREADY       0x3    /* vptr already equals the original table */
#define OBS_R_NOACCESS      0x4    /* vptr itself unreadable */
#define OBS_R_SHIFT         4

/* classification of an observation window (P1-3: zero dispatch count is
 * NOT proof of a drop — the client intentionally sends handle=0 which
 * legitimately skips vt[8] dispatch on the real ingress path) */
#define OBS_C_NODATA        0      /* hooks never published — no coverage */
#define OBS_C_DISPATCH      1      /* >=1 vt[8] call (ring decodes args) */
#define OBS_C_ENQUEUE_ONLY  2      /* vt[4] fired without vt[8] — consistent
                                    * with the valid handle0 branch */
#define OBS_C_POSSIBLE_DROP 3      /* nothing observed, gate sampled 0 —
                                    * cannot separate gate-drop from a
                                    * packet that never arrived */
#define OBS_C_INCONCLUSIVE  4      /* nothing observed, gate!=0 or unknown —
                                    * handle0 skips dispatch AND a missing
                                    * listener leaves no reply: arrival is
                                    * unproven in BOTH directions */

void  obs_bind(const struct obs_io *io);
void  obs_reset(void);                 /* test/init only: before any install */
void  obs_snapshot(struct obs_chain *o);
int   obs_install(const struct obs_chain *o);
int   obs_remove(void);                /* OBS_R_* bitmap; never frees */
unsigned obs_disp_count(void);
unsigned obs_reply_count(void);
int   obs_disp_entry(unsigned idx, unsigned long out[4]);  /* 1 = valid */
int   obs_repl_entry(unsigned idx, unsigned long out[4]);
unsigned obs_hooks_installed(void);
unsigned obs_hooks_seen(void);         /* survives obs_remove for postmortem */
int   obs_classify(unsigned disp, unsigned repl, int gate);

/* Selected receiver context and opaque post-call r0, NOT a status or SAL rc. */
unsigned obs_return_enabled(void);
unsigned obs_return_count(void);
int obs_return_entry(unsigned idx,unsigned long out[4]);

#endif
