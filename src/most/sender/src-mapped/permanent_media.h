#ifndef AA_PERMANENT_MEDIA_H
#define AA_PERMANENT_MEDIA_H

#include "../../../common/bounded_ring.h"
#include "permanent_control.h"

#define AA_PERM_BLOCK_BYTES 6392u
#define AA_PERM_BUSY_TIMEOUT_MS 4000u
#define AA_PERM_RECOVERY_WAIT_NS UINT64_C(500000000)
#define AA_PERM_VIEW_WAIT_MS 2000u
#define AA_PERM_VIEW_WAIT_NS (AA_PERM_VIEW_WAIT_MS * UINT64_C(1000000))

struct aa_perm_pes {
    struct aa_ring_record ts;
    uint64_t captured_ns, media_pts90;
    uint32_t type, phone_generation, flags, au_bytes;
    int startup, startup_tables;
};

enum { AA_PERM_TX_COMPLETE_PENDING = 2, AA_PERM_TX_CANCELLED = 3, AA_PERM_TX_EXPIRED = 4,
       AA_PERM_TX_CLOCK_FAULT = 5, AA_PERM_TX_VIEW_EXPIRED = 6, AA_PERM_TX_RECOVERY_EXPIRED = 7 };

enum aa_perm_pts_phase { AA_PERM_PTS_ORDER, AA_PERM_PTS_PREPARE, AA_PERM_PTS_TX_ENTRY };

struct aa_perm_pts_fault {
    uint64_t pts90, pcr90;
    uint32_t needed90, blocks, total, source, phone_generation;
    enum aa_perm_pts_phase phase;
};

struct aa_perm_prepared {
    uint64_t ns, pcr, pts, entry_deadline_ns, view_started_ns, recovery_started_ns;
    uint32_t now;
    uint32_t phone_generation, phone_pid, phone_binding, phone_state;
    uint8_t continuity[3];
    int first, clock_only, final_aa, active;
};

/* Mappings and fd remain owned by the controller until this job returns. */
struct aa_perm_tx_fence {
    const struct aa_perm_page *control;
    const struct aa_ring *output, *input;
    uint64_t boot, entry_deadline_ns, view_started_ns, recovery_started_ns;
    uint32_t parent, child, coid, output_pid, output_generation, phone_pid, phone_generation;
    uint32_t phone_binding, phone_state;
    int record_accepted_aa;
};

int aa_perm_tx_entry_allowed(const struct aa_perm_tx_fence *, uint32_t generation,
                             uint32_t view_epoch, aa_perm_clock);

/* Zero allows entry. View start, recovery start and PTS have separate deadlines. */
int aa_perm_tx_deadline_status(const struct aa_perm_tx_fence *, uint64_t now_ns);

struct aa_perm_phone {
    uint32_t pid, generation, binding;
};

struct aa_perm_view_resume {
    struct aa_perm_phone prior;
    uint32_t phone_generation;
    uint64_t after_ns, request_ns;
};

struct aa_perm_stream {
    struct aa_ring_record record;
    struct aa_perm_pes pes;
    uint64_t media_pts90, tx_pts90, anchor_media_pts90, anchor_tx_pts90;
    uint64_t clock_base_ns, last_pcr27, recovery_request_ns;
    uint32_t generation, owner, offset, anchor_ms, due_ms, last_submit;
    uint32_t accepted_start_ms, busy_at, busy_start_ms;
    uint32_t blocks, busy, discarded, last_source, last_phone_generation;
    uint32_t aa_runs, aa_frames, slate_frames, clock_blocks, fault;
    uint64_t aa_stable_at_ns, aa_last_ns;
    uint32_t aa_stable_frames;
    int have_pts, new_epoch, submitted, waiting_busy, resume_slate, discontinuity;
    int skip_recovery_slate;
    uint8_t continuity[3];
    struct aa_perm_prepared prepared;
    struct aa_perm_view_resume view;
    struct aa_perm_phone recovery_phone;
    uint32_t recovery_phone_state;
    struct aa_perm_pts_fault pts_fault;
    uint8_t block[AA_PERM_BLOCK_BYTES];
};

enum { AA_PERM_AA_FRAME_SAMPLES = 12, AA_PERM_AA_HIST_BINS = 16,
       AA_PERM_AA_PAUSE_MS = 75, AA_PERM_AA_PAUSE_SAMPLE_MS = 20 };

struct aa_perm_aa_frame {
    uint64_t accepted_ms;
    uint32_t leg, view, phone, gap_ms, au_bytes, blocks;
};

struct aa_perm_aa_distribution {
    uint32_t bins[AA_PERM_AA_HIST_BINS], count, max;
};

struct aa_perm_aa_pause {
    uint32_t elapsed_ms, samples, empty, unavailable, max_depth;
    uint32_t pending, busy, driver_unready, view_not_playing;
};

enum aa_perm_aa_pause_flags {
    AA_PERM_AA_TX_PENDING = 1u, AA_PERM_AA_TX_BUSY = 2u,
    AA_PERM_AA_DRIVER_READY = 4u, AA_PERM_AA_VIEW_PLAYING = 8u
};

/* Controller-owned data for one debug lease epoch. The adjacent-frame gap
 * uses the worker's CLOCK_MONOTONIC driver return within one leg/view/phone. */
struct aa_perm_aa_timing {
    uint64_t last_return_ns, last_capture_ns;
    unsigned recent_next, recent_count;
    struct aa_perm_aa_distribution au_bytes, gaps;
    struct aa_perm_aa_frame recent[AA_PERM_AA_FRAME_SAMPLES], worst_frame;
    struct aa_perm_aa_pause pause, worst_pause;
};

int aa_perm_aa_timing_accept(struct aa_perm_aa_timing *, const struct aa_perm_stream *,
                             int result, uint64_t returned_ns, uint32_t leg, uint32_t view);
void aa_perm_aa_timing_p95(const struct aa_perm_aa_timing *, uint32_t *gap_ms, uint32_t *au_bytes);
int aa_perm_aa_pause_due(const struct aa_perm_aa_timing *, uint32_t leg, uint32_t view,
                         uint32_t phone, uint32_t now_ms);
void aa_perm_aa_timing_pause(struct aa_perm_aa_timing *, uint32_t now_ms,
                             uint32_t depth, unsigned flags);

struct aa_perm_pes_retry {
    struct aa_perm_phone phone;
    uint32_t view_epoch;
    int attempted, pending;
};

/* A started attempt remains ineligible until its new AA picture is sent.
 * Rearming requires a new consecutive run of complete AA frames. */
int aa_perm_pes_retry_allowed(const struct aa_perm_pes_retry *,
                             const struct aa_perm_stream *, struct aa_perm_phone phone,
                             uint32_t view, uint64_t now_ns);
void aa_perm_pes_retry_started(struct aa_perm_pes_retry *);
void aa_perm_pes_retry_resumed(struct aa_perm_pes_retry *, struct aa_perm_stream *,
                               struct aa_perm_phone phone, uint32_t view);
void aa_perm_pes_retry_view_accepted(struct aa_perm_pes_retry *, struct aa_perm_stream *,
                                     struct aa_perm_phone phone, uint32_t view);

enum aa_perm_stream_result {
    AA_PERM_STREAM_STOP = -2, AA_PERM_STREAM_ERROR = -1,
    AA_PERM_STREAM_WAIT = 0, AA_PERM_STREAM_PROGRESS = 1, AA_PERM_STREAM_EXPIRED = 2,
    AA_PERM_STREAM_VIEW_FALLBACK = 3
};

enum aa_perm_media_fault {
    AA_PERM_FAULT_NONE, AA_PERM_FAULT_RING, AA_PERM_FAULT_RECORD, AA_PERM_FAULT_CLOCK,
    AA_PERM_FAULT_STAMP, AA_PERM_FAULT_BUSY, AA_PERM_FAULT_TX, AA_PERM_FAULT_OWNER,
    AA_PERM_FAULT_PTS, AA_PERM_FAULT_PROGRESS
};

struct aa_perm_stream_io {
    enum aa_perm_gate (*permit)(void *context, uint32_t generation);
    int (*tx)(void *context, const void *block, unsigned short bytes);
    int (*producer_alive)(uint32_t pid);
    void *context;
    aa_perm_clock current_ms;
    uint64_t (*current_ns)(void *context);
    enum aa_perm_gate (*permit_final)(void *context, uint32_t generation, uint32_t now);
};

enum aa_perm_gate aa_perm_media_current(const struct aa_ring *output, uint64_t boot,
                                        uint32_t owner, uint32_t generation,
                                        aa_perm_clock current_ms, int (*producer_alive)(uint32_t));

/* Read a complete whole-PES R16 record, retaining its original ring identity
 * separately from the borrowed TS payload. */
int aa_perm_pes_info(const struct aa_ring_record *record, struct aa_perm_pes *pes);

/* Discard the bounded snapshot already queued at the view boundary.
 * Keep the accepted transport clock/continuity for this same connection. */
int aa_perm_stream_flush_view(struct aa_perm_stream *stream, struct aa_ring *output, uint32_t count);

/* Save the current focused phone before STOP and the view queue flush.
 * A zero phone selects the ordinary slate path. */
void aa_perm_stream_view_pause(struct aa_perm_stream *, struct aa_perm_phone);
int aa_perm_stream_view_playing(struct aa_perm_stream *, uint64_t confirmed_ns);
void aa_perm_stream_view_focus(struct aa_perm_stream *, struct aa_ring *output,
                               uint32_t phone_generation, uint64_t now_ns);

/* After confirmed retirement of the input generation, discard the output
 * snapshot (including the partially accepted AA PES) for a same-leg restart. */
int aa_perm_stream_resume_deadline(struct aa_perm_stream *stream, struct aa_ring *output,
                                   uint32_t count);

/* Retire an expired AA head, then admit only a fresh tagged IDR. */
int aa_perm_stream_recover_idr(struct aa_perm_stream *stream, struct aa_ring *output,
                              struct aa_perm_phone phone, uint64_t request_ns);

uint32_t aa_perm_pes_timing_epoch(const char *boot, uint64_t now_ns);

enum aa_perm_stream_result aa_perm_stream_complete(struct aa_perm_stream *stream,
                        struct aa_ring *output, int rc, uint32_t completed_ms, uint64_t result_ns);

enum aa_perm_stream_result aa_perm_stream_step(struct aa_perm_stream *stream,
                        const struct aa_ring *input, struct aa_ring *output,
                        uint64_t boot, uint32_t now, const struct aa_perm_stream_io *io);

#endif
