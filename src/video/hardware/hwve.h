#ifndef AA_HWVE_H
#define AA_HWVE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
/* Owned persistent VE session. Primary-screen VP is never opened by this API.
 * Exact boot maxima are validated before mapping. Physical range is the
 * previously proved 0x86000000..0x88000000. A failed/uncertain exchange stops
 * encoding and keeps ownership guards; caller never silently switches codec.
 */
struct hwve;
/* Owner-thread only. A copy can be published after the call returns.
 * Keep the first operation failure separate from its teardown result. */
struct hwve_fault {
    uint32_t op, sequence, stage, status, late, result, safe_release;
    uint32_t stop_sent, stop_result, stop_safe, lease_released, lease_busy;
};
enum hwve_tuning {
    HWVE_TUNE_DEFAULT = 0, /* Open defaults (intra 5). */
    HWVE_TUNE_LEGACY = 1,  /* Intra 25 and optional periodic IDR. */
    HWVE_TUNE_INTRA10 = 10 /* Readback-verified intra 10, with no periodic IDR. */
};
/* Worker-local fallback status for a successful, correlated parameter
 * readback with only intra differing. The wire status for rejection is 19. */
enum { HWVE_INTRA_READBACK_MISMATCH = 0x10000 };
struct hwve_intra_result {
    uint32_t effective; /* Zero until START is accepted on time. */
    uint32_t fallback_status; /* Zero when the requested profile is active. */
};
struct hwve_config {
    uint32_t image_width, image_height;
    uint32_t fps_milli, bitrate;
    const char *library_path;
    const char *worker_path; /* absolute package-owned executable, posix_spawn */
    const char *lease_path;
    uint32_t call_timeout_ms; /* limit for publishing a frame or accepting START */
    FILE *log;
    uint32_t tuned_intra; /* enum hwve_tuning */
    struct hwve_fault *fault; /* Optional. Must outlive this encoder. */
    struct hwve_intra_result *intra_result; /* Optional output for hwve_create only. */
};
struct hwve_packet {
    const unsigned char *data;
    size_t bytes;
    uint32_t frame;
};
/* Success0, failure<0; functions are serialized by one caller.
 * create validates image geometry and actual MCP caps. It may supervise an
 * owned child so a blocked API call cannot stall the codec indefinitely.
 */
int hwve_create(struct hwve **out, const struct hwve_config *config);
/* Writable NV12 input owned by this session. Fill every byte of the Y and UV
 * rows at the returned stride before encode. Access only on the owning thread
 * and never during or after a failed encode or after close. */
uint8_t *hwve_input(struct hwve *encoder, size_t *stride);
/* Output is an owned private Annex B copy valid until next encode/close.
 * On failure output is zeroed, no damaged packet may be published. */
int hwve_encode(struct hwve *encoder, int force_idr, struct hwve_packet *packet);
#if HWVE_WORKER_DIAGNOSTICS
struct hwve_frame_timing {
    uint64_t queue_ns, service_ns, return_ns;
    /* get() wait is part of service_ns; pipe reply delivery is part of return_ns. */
    uint64_t easylink_wait_ns, codec_wake_ns;
    int priority_policy, priority_before, priority_after, priority_error;
    unsigned valid, detail_valid;
};
/* A null timing pointer uses the untimed path. An invalid sample does not
 * affect the hardware result or the packet. */
int hwve_encode_timed(struct hwve *encoder, int force_idr, struct hwve_packet *packet,
                      struct hwve_frame_timing *timing);
#endif
/* Close only this known-owned session. Ambiguous IPC is quarantined rather
 * than destructively closing/deinitializing an unknown or foreign session.
 * close consumes encoder even on error. Caller must not reuse it.
 */
int hwve_close(struct hwve *encoder);
#endif
