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
/* Input planes contain exactly image_width × image_height YUV420P with stated
 * positive strides. Output is an owned private Annex B copy valid until next
 * encode/close. On failure output is zeroed, no damaged packet may be published.
 */
int hwve_encode(struct hwve *encoder,
                const unsigned char *y, size_t stride_y,
                const unsigned char *u, size_t stride_u,
                const unsigned char *v, size_t stride_v,
                struct hwve_packet *packet);
/* Close only this known-owned session. Ambiguous IPC is quarantined rather
 * than destructively closing/deinitializing an unknown or foreign session.
 * close consumes encoder even on error. Caller must not reuse it.
 */
int hwve_close(struct hwve *encoder);
#endif
