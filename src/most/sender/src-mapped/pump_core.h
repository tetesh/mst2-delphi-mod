/* pump_core — platform-free streaming logic for the aavideo pattern phase.
 * Compiled into aavideo.so (QNX) and into the host unit test.
 * All platform I/O is injected via function pointers; the core owns
 * block splitting, pacing, busy-retry and deadline policy.
 */
#ifndef PUMP_CORE_H
#define PUMP_CORE_H

typedef struct {
    /* send one complete 188*N block (n<=6392). return 1 accepted, 0 busy/fail */
    int  (*tx)(const void *buf, unsigned short n, void *ctx);
    /* wall clock ms (monotonic-ish, 30s horizon) */
    unsigned (*now_ms)(void *ctx);
    /* sleep ms */
    void (*msleep)(unsigned ms, void *ctx);
    /* 0=terminal, 1=exact current-session GO, 2=validated bounded pause.
     * Unknown values fail closed. Pause requires a restart-safe clip. */
    int  (*armed)(void *ctx);
    /* periodic progress: sent/busy/blocks — may be 0 */
    void (*progress)(unsigned sent, unsigned busy, unsigned blocks, void *ctx);
    void *ctx;
} pump_io_t;

typedef struct {
    unsigned deadline_ms;      /* wall cap on streaming */
    unsigned bytes_per_sec;    /* pacing rate */
    unsigned busy_sleep_ms;    /* sleep on busy return */
    unsigned busy_max;         /* abort after this many consecutive-ish busy */
    unsigned max_block;        /* <=6392, 188-multiple enforced by caller data */
} pump_cfg_t;

typedef struct {
    unsigned sent;             /* bytes accepted */
    unsigned busy;             /* total busy returns */
    unsigned blocks;           /* accepted blocks */
    unsigned elapsed_ms;
    unsigned reason;           /* PUMP_* code */
} pump_result_t;

#define PUMP_DONE_FULL     0   /* entire buffer transmitted */
#define PUMP_DONE_DEADLINE 1   /* hit deadline_ms */
#define PUMP_DONE_BUSY     2   /* busy-stuck abort */
#define PUMP_DONE_DISARM  3    /* armed() went false */
#define PUMP_DONE_TXERR   4    /* tx returned something other than 0/1 */

/* Stream `sz` bytes of complete 188-byte TS packets (sz % 188 == 0,
 * sz>0). Blocks are 188-aligned, <= cfg.max_block. No partial packet
 * is ever submitted. */
void pump_run(const unsigned char *data, unsigned long sz,
              const pump_io_t *io, const pump_cfg_t *cfg,
              pump_result_t *res);

/* Optional restart transaction runs while pause still blocks submissions.
 * Return zero to terminate before byte zero; no deadline is reset. */
typedef int (*pump_restart_fn)(unsigned elapsed_ms,unsigned submitted_bytes,void *context);
void pump_run_controlled(const unsigned char *data,unsigned long sz,
                         const pump_io_t *io,const pump_cfg_t *cfg,
                         pump_result_t *res,pump_restart_fn restart,void *context);

/* Pace blocks containing video PES starts by their relative 90 kHz PTS.
 * Keep block boundaries, interpolate between frame starts, and use the
 * configured byte rate only before the first and after the last frame. */
void pump_run_frames_controlled(const unsigned char *data,unsigned long sz,
                                const pump_io_t *io,const pump_cfg_t *cfg,
                                pump_result_t *res,pump_restart_fn restart,void *context);

#define PUMP_LIVE_BLOCK_BYTES 6392u
/* The exact r10 fixture has eleven blocks after its last video PTS. */
#define PUMP_LIVE_BLOCKS 16u
#define PUMP_LIVE_BUFFER_BYTES (PUMP_LIVE_BLOCK_BYTES * PUMP_LIVE_BLOCKS)

#define PUMP_SOURCE_WAIT    0
#define PUMP_SOURCE_END    -1
#define PUMP_SOURCE_CHANGE -2
#define PUMP_SOURCE_ERROR  -3

#define PUMP_DONE_SOURCE_STALL 5u
#define PUMP_DONE_SOURCE_CHANGE 6u
#define PUMP_DONE_SOURCE_ERROR 7u

typedef struct {
    /* Read up to limit bytes. A positive result is the byte count. */
    int (*read)(void *ctx, unsigned char *dst, unsigned limit);
    /* Return 1 when the generation still owns the source. */
    int (*current)(void *ctx);
    void *ctx;
} pump_source_t;

/* The caller owns PUMP_LIVE_BUFFER_BYTES for the duration of the call. */
void pump_run_live(const pump_source_t *source, const pump_io_t *io,
                   const pump_cfg_t *cfg, unsigned char *workspace,
                   pump_result_t *res);
#endif
