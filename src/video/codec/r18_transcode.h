#ifndef R18_TRANSCODE_H
#define R18_TRANSCODE_H

#include "r16_ts.h"

#include <stddef.h>
#include <stdint.h>

#define R18_TRANSCODE_INPUT_MAX 262144u
#define R18_TRANSCODE_AU_MAX R16_TS_MAX_AU_BYTES

struct r18_transcode;
struct aa_h264_snapshot;

enum r18_transcode_event {
    R18_TRANSCODE_EMPTY = 0,
    R18_TRANSCODE_AU = 1,
    R18_TRANSCODE_DISCONTINUITY = 2
};

struct r18_transcode_au {
    uint32_t generation;
    uint64_t captured_ns;
    size_t size;
    unsigned idr;
    const char *failure_stage; /* Static string, set for DISCONTINUITY. */
    int error;
    uint8_t data[R18_TRANSCODE_AU_MAX];
};

/* The engine is the sole caller. All codec and encoder calls run on the worker.
 * The worker_path must be absolute. The module owns a copy. */
int r18_transcode_create(struct r18_transcode **out, const char *worker_path);

/* Synchronously fence all old work, including when repeating a generation.
 * Zero revokes the phone. Only a same-generation reset preserves config.
 * A fenced, in-flight hardware call may finish while the engine serves slate. */
void r18_transcode_reset(struct r18_transcode *worker, uint32_t generation);

/* Fence encoded output while preserving the phone decoder and its references.
 * The next selected decoded picture opens a fresh VE session and emits IDR. */
void r18_transcode_resync_output(struct r18_transcode *worker);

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
/* Take a single tagged result after the worker finishes the AU. PROCESSED
 * means the phone decoder accepted it, even if VE was skipped or safely
 * reset. A reset discards outstanding work and its completion. */
int r18_transcode_completion(struct r18_transcode *worker,
                             struct r18_transcode_completion *out);

/* Consume one output/event. A discontinuity precedes AUs from its new epoch
 * and already carries out the required reset. A caller that subsequently
 * drops an encoded AU must resync output before accepting further AUs. */
int r18_transcode_poll(struct r18_transcode *worker, struct r18_transcode_au *out);

/* Copy boot-process diagnostics, chronological first+latest seven rejects. */
void r18_transcode_h264_snapshot(struct r18_transcode *worker, struct aa_h264_snapshot *out);

/* Join after fencing. A pending call and owned-session cleanup may finish
 * under the existing backend timeout. Call only after the engine stops. */
void r18_transcode_close(struct r18_transcode *worker);

/* Like close, retaining the final snapshot after any in-flight call returns. */
void r18_transcode_close_h264_snapshot(struct r18_transcode *worker, struct aa_h264_snapshot *out);

#endif
