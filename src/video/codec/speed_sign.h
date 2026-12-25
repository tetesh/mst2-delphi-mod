#ifndef AA_SPEED_SIGN_H
#define AA_SPEED_SIGN_H

#include <stddef.h>
#include <stdint.h>

enum {
    SPEED_SIGN_SIZE = 40,
    SPEED_SIGN_TILE_BYTES = SPEED_SIGN_SIZE * SPEED_SIGN_SIZE * 3 / 2,
};

struct speed_sign_surface {
    unsigned width, height;
    uint8_t *pixels[3];
    size_t stride[3];
    int interleaved_chroma;
};

struct speed_sign_span {
    uint8_t left, width;
};

struct speed_sign {
    uint8_t tile[SPEED_SIGN_TILE_BYTES], saved[SPEED_SIGN_TILE_BYTES];
    uint8_t coverage[SPEED_SIGN_TILE_BYTES];
    struct speed_sign_span spans[2][SPEED_SIGN_SIZE];
    struct speed_sign_surface surface;
    unsigned cached_kmh;
    unsigned cached_red;
    int applied;
};

/* Apply over writable I420 or NV12. For NV12, pixels[1] and pixels[2] address
 * the first U and V samples in the interleaved plane. Restore before reuse. */
void speed_sign_apply(struct speed_sign *sign, const struct speed_sign_surface *surface,
                      unsigned kmh);
/* red=1 mirrors a recognized red app sign with white digits. It is not
 * calculated from vehicle speed. Other values are rejected. */
void speed_sign_apply_state(struct speed_sign *sign, const struct speed_sign_surface *surface,
                            unsigned kmh, unsigned red);
void speed_sign_restore(struct speed_sign *sign);
/* Draw on an input buffer that will be fully overwritten before reuse. */
void speed_sign_bake(struct speed_sign *sign, const struct speed_sign_surface *surface,
                     unsigned kmh);
void speed_sign_bake_state(struct speed_sign *sign, const struct speed_sign_surface *surface,
                           unsigned kmh, unsigned red);

#endif
