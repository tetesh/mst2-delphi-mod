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
struct hwve_config {
    uint32_t image_width, image_height;
    uint32_t fps_milli, bitrate;
    const char *library_path;
    const char *worker_path; /* absolute package-owned executable, posix_spawn */
    const char *lease_path;
    uint32_t call_timeout_ms;
    FILE *log;
    uint32_t tuned_intra; /* Opt in to the experimental 25-frame intra profile. */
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
