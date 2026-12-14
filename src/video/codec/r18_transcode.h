#ifndef R18_TRANSCODE_H
#define R18_TRANSCODE_H

#include "aa_debug_timing.h"
#include "r16_ts.h"

#include <stddef.h>
#include <stdint.h>

#define R18_TRANSCODE_INPUT_MAX 262144u
#define R18_TRANSCODE_AU_MAX R16_TS_MAX_AU_BYTES
#define R18_VIDEO_MAX_CAPTURE_AGE_NS UINT64_C(1800000000)

struct r18_transcode;
struct aid_widget_runtime;
void r18_transcode_set_widgets(struct r18_transcode *worker, struct aid_widget_runtime *widgets);
struct aa_h264_snapshot;
struct hwve_fault;
struct hwve_intra_result;
/* Preserve the first hardware failure across subsequent generations.
 * Unresolved shutdown is separate from historical failure. */
void r18_transcode_hw_snapshot(struct r18_transcode *worker, struct hwve_fault *first,
                               struct hwve_fault *last, unsigned *blocked,
                               struct hwve_intra_result *intra);

#if AID10_SPEED_LIMIT
struct aa_ring;
/* The attached input ring remains mapped until the transcode worker closes. */
void r18_transcode_set_speed_limit_source(struct r18_transcode *worker, const struct aa_ring *source);
#endif

enum r18_timing_stage {
    R18_TIMING_DECODE, /* Sum of FFmpeg send/receive calls for the input AU. */
    R18_TIMING_CANVAS,
    R18_TIMING_VE_OPEN,
    R18_TIMING_VE_CALL, /* Includes the hardware wrapper's NV12 packing and IPC. */
    R18_TIMING_VE_WAIT, /* From committed decode handoff to VE dequeue. */
#if HWVE_WORKER_DIAGNOSTICS
    R18_TIMING_HWVE_QUEUE, /* Command write to worker receipt. */
    R18_TIMING_HWVE_SERVICE, /* Worker receipt to validated VE encode response. */
    R18_TIMING_HWVE_RETURN, /* VE response through the host-side copy and check. */
    R18_TIMING_HWVE_EASYLINK, /* Blocking ENCODE response read. */
    R18_TIMING_HWVE_CODEC_WAKE, /* Reply pipe write to read by codec. */
#endif
    R18_TIMING_STAGES
};

#if R18_DECODER_TARGET_PRIORITY
struct r18_thread_priority {
    int policy, before, after, error;
};
#endif

struct r18_codec_timing {
    uint32_t selection, generation, ticket;
    uint32_t replaced;
    unsigned last_stages;
    uint64_t last_ns[R18_TIMING_STAGES];
    struct aa_debug_timing_stat stages[R18_TIMING_STAGES];
    struct aa_debug_timing_stat decode_cpu, ready_interval, output_wait;
    uint64_t ready_last_ns, ready_output_epoch;
    struct {
        uint64_t end_ns, easy_ns, wake_ns, handoff_ns, call_ns;
        uint32_t ticket;
        unsigned ve_detail;
    } ready_worst;
#if R18_DECODER_TARGET_PRIORITY
    struct r18_thread_priority decoder_priority, caller_priority;
#endif
#if HWVE_WORKER_DIAGNOSTICS
    int ve_priority_policy, ve_priority_before, ve_priority_after, ve_priority_error;
    struct {
        uint64_t queue_ns, service_ns, return_ns, easylink_wait_ns, codec_wake_ns;
        uint32_t ticket, bytes;
        unsigned idr, detail_valid;
    } ve_worst;
#endif
};

enum r18_transcode_event {
    R18_TRANSCODE_EMPTY = 0,
    R18_TRANSCODE_AU = 1,
    R18_TRANSCODE_DISCONTINUITY = 2
};

struct r18_transcode_au {
    uint32_t generation;
    uint64_t captured_ns, scheduled_ns;
    uint64_t output_epoch; /* Epoch is local, never on the wire. */
    size_t size;
    unsigned idr, recovery;
    const char *failure_stage; /* Static string, set for DISCONTINUITY. */
    int error;
    uint8_t data[R18_TRANSCODE_AU_MAX];
};

enum r18_transcode_start_result {
    R18_TRANSCODE_START_OK = 0,
    R18_TRANSCODE_START_FAILED = -1,
    R18_TRANSCODE_START_TIMEOUT = -2
};

/* Success means the decoder and VE workers are running. No phone or VE is
 * needed. The engine is the sole caller; each worker owns its codec resources.
 * The worker_path must be absolute. The module owns a copy. */
int r18_transcode_create(struct r18_transcode **out, const char *worker_path);

/* Synchronously fence all old work, including when repeating a generation.
 * Zero revokes the phone. Only a same-generation reset preserves config.
 * A fenced, in-flight hardware call may finish while the engine serves slate. */
void r18_transcode_reset(struct r18_transcode *worker, uint32_t generation);

/* Fence encoded output while preserving the phone decoder and its references.
 * The next selected decoded picture opens a fresh VE session and emits IDR. */
void r18_transcode_resync_output(struct r18_transcode *worker);

/* Drop queued output and force an IDR from the first eligible picture captured
 * at or after this request. Preserve the active phone decoder and encoder. */
void r18_transcode_request_idr(struct r18_transcode *worker, uint64_t captured_at_or_after);

/* Only one frame can be queued, running or awaiting completion. The worker
 * copies the submitted AU. The caller retains the matching input-ring record.
 * A busy slot is left untouched, and a rejected submit schedules no work. */
enum r18_transcode_submit_result {
    R18_TRANSCODE_REFUSED = -1,
    R18_TRANSCODE_BUSY = 0,
    R18_TRANSCODE_SUBMITTED = 1
};

enum r18_transcode_frame_result {
    R18_TRANSCODE_PENDING = 0,
    R18_TRANSCODE_PROCESSED = 1,
    R18_TRANSCODE_REJECTED = 2
};

struct r18_transcode_completion {
    uint32_t generation, ticket;
    const char *failure_stage;
    int error;
};

int r18_transcode_config(struct r18_transcode *worker, uint32_t generation,
                         const uint8_t *data, size_t size);
int r18_transcode_submit(struct r18_transcode *worker, uint32_t generation, uint32_t ticket,
                         const uint8_t *data, size_t size, uint64_t captured_ns,
                         int allow_encode);
/* Take a tagged result once the AU is decoded and any selected picture is
 * handed off. PROCESSED does not wait for VE. A reset discards outstanding
 * work and its completion. */
int r18_transcode_completion(struct r18_transcode *worker,
                             struct r18_transcode_completion *out);

/* Consume one output/event. A discontinuity precedes AUs from its new epoch
 * and already carries out the required reset. A caller that subsequently
 * drops an encoded AU must resync output before accepting further AUs. */
int r18_transcode_poll(struct r18_transcode *worker, struct r18_transcode_au *out);
/* Set downstream free slots, excluding an AU already held by the caller. */
void r18_transcode_set_output_room(struct r18_transcode *worker, unsigned room);

/* Guard the short output-ring commit against an asynchronous output fence,
 * including an AU retained across a ring RETRY. Unlock only on success. */
int r18_transcode_lock_output(struct r18_transcode *worker, uint64_t epoch);
void r18_transcode_unlock_output(struct r18_transcode *worker);

/* Copy boot-process diagnostics, chronological first+latest seven rejects. */
void r18_transcode_h264_snapshot(struct r18_transcode *worker, struct aa_h264_snapshot *out);

/* The report thread owns the lease check. The worker samples its selection. */
void r18_transcode_timing_select(struct r18_transcode *worker, uint32_t selection);
int r18_transcode_timing_snapshot(struct r18_transcode *worker, struct r18_codec_timing *out);

/* Join after fencing. A pending call and owned-session cleanup may finish
 * under the existing backend timeout. Call only after the engine stops. */
void r18_transcode_close(struct r18_transcode *worker);

/* Join both workers and collect final status, including cleanup. Nonzero
 * means a latched quarantine, even if engine shutdown itself was clean. */
int r18_transcode_close_snapshot(struct r18_transcode *worker, struct aa_h264_snapshot *out,
                                  struct hwve_fault *first, struct hwve_fault *last);

#endif
