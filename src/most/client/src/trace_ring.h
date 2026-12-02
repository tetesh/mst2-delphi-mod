/* WS-042 Gate B: bounded session-trace ring — the logical schema required
 * by the independent audit's trace interface. Static preallocation only
 * (≤256KiB per native process), no allocation or file I/O in any callback
 * path; the drain happens outside critical paths via trace_dump().
 *
 * Rotation cannot erase the decisive evidence: the FIRST record (initial
 * state), the FIRST FAILURE and the TERMINAL record are sticky slots
 * written once and never overwritten, in addition to the rotating ring. */
#ifndef TRACE_RING_H
#define TRACE_RING_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* boundaries — NOTE: SRC/LEASE/CM/D6 records are captured at the CLIENT
 * enqueue/delivery point (our sal_send/sal_recv calls), NOT at the
 * host->INIC transport egress. The lower boundary is uninstrumented;
 * decode_session must never present these as lower-interface facts. */
enum { TRC_BND_SRC=1, TRC_BND_LEASE, TRC_BND_CM, TRC_BND_D6,
       TRC_BND_LOWER_TX, TRC_BND_ADMIT, TRC_BND_OBS, TRC_BND_JAVA };
/* direction */
enum { TRC_OUT=0, TRC_IN=1 };
/* lookup kinds (registry handoff classification) */
enum { TRC_LK_NONE=0, TRC_LK_LOCAL, TRC_LK_REMOTE_NODE, TRC_LK_MISS };
/* admission record kinds (m.operation on TRC_BND_ADMIT records — a
 * revoked admission during normal teardown is not a failure; only a
 * gate-refused admission is) */
enum { TRC_ADMIT_GRANTED=1, TRC_ADMIT_REVOKED=2, TRC_ADMIT_DENIED=3 };
/* TX producer record kinds (m.fb on TRC_BND_LOWER_TX records — a
 * terminal/producer-ended record is not a submission) */
enum { TRC_TXK_SUBMIT=1, TRC_TXK_ENDED=2, TRC_TXK_PAUSE=3, TRC_TXK_RESTART=4 };

#define TRC_RAW_MAX 256u
/* ring capacity and the exact worst-case serialized dump bound. The
 * collector's per-file cap for trace.bin/txtrace.bin must be >=
 * TRC_DUMP_MAX (12B header + (2 sticky + TRC_RING_MAX) records at
 * TRC_REC_MAX each). */
#define TRC_RING_MAX 512u
#define TRC_REC_MAX  (43u + TRC_RAW_MAX)
#define TRC_DUMP_MAX (12u + (2u + TRC_RING_MAX) * TRC_REC_MAX)
struct trace_meta {
    uint32_t ms;
    uint64_t session;
    uint8_t boundary, direction;
    uint16_t node;
    uint8_t fb, instance;
    uint16_t function;
    uint8_t operation;
    uint16_t sender_handle;
    uint32_t local_context;
    uint8_t lookup_kind;
    uint32_t lookup_destination;
    uint8_t result;
};

/* Append one record. raw==0 with original_length==0 marks a pure state
 * record. Safe from callbacks: no allocation, no I/O, one atomic claim. */
void trace_put(const struct trace_meta *m, const uint8_t *raw,
               unsigned original_length);
/* Explicit terminal record (session end state). */
void trace_terminal(const struct trace_meta *m, const uint8_t *raw,
                    unsigned original_length);

/* drain-side readback (single reader, outside callbacks) */
unsigned trace_count(void);          /* records ever claimed (incl. dropped) */
unsigned trace_dropped(void);        /* claims beyond the ring capacity */
int trace_first_failure(struct trace_meta *m, uint8_t *raw, unsigned *olen,
                        unsigned *orig_len);
int trace_terminal_rec(struct trace_meta *m, uint8_t *raw, unsigned *olen,
                       unsigned *orig_len);
int trace_rec(unsigned i, struct trace_meta *m, uint8_t *raw, unsigned *olen,
              unsigned *orig_len);
void trace_reset(void);
unsigned trace_seq_of(unsigned i);

/* One-shot dump of the whole ring: 'TRC1' header (count, dropped), then
 * the sticky first-failure and terminal records (presence flag first),
 * then every published ring record. Writer receives (ctx, bytes, len). */
typedef long (*trace_write_fn)(void *ctx, const void *p, unsigned n);
int trace_dump(void *ctx, trace_write_fn wr);

/* Bounded publication (review P2): the dump goes to a temporary file and
 * is committed by rename ONLY after a fully-written dump AND a clean
 * close. On any failure the partial temp is unlinked, a prior complete
 * final file is preserved (renamed aside as stale evidence), and an
 * error marker carrying the failed stage is published. */
struct trace_io {
    int  (*open_w)(const char *path);            /* create/truncate write */
    long (*write)(int fd, const void *p, unsigned n);
    int  (*close)(int fd);
    int  (*rename)(const char *oldp, const char *newp);
    int  (*unlink)(const char *path);
};
/* 0 ok; -(stage): 1 open, 2 dump/short-write, 3 close, 4 rename */
int trace_publish(const char *tmp, const char *final, const char *stale,
                  const char *err_marker, const struct trace_io *io);

#ifdef __cplusplus
}
#endif
#endif
