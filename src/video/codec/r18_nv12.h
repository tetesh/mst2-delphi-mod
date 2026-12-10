#ifndef AA_R18_NV12_H
#define AA_R18_NV12_H

#include "r22_layout.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Form the visible crop and fill the encoder stride in the same pass.
 * The decoder's input planes remain read-only. */
static inline int r18_prepare_nv12(uint8_t *destination, size_t stride,
                                  const uint8_t *const planes[3], const size_t strides[3])
{
    if (!destination || stride < R22_LAYOUT_OUTPUT_WIDTH || (stride & 1u) ||
        stride > PTRDIFF_MAX / (R22_LAYOUT_OUTPUT_HEIGHT * 3u / 2u))
        return -EINVAL;
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        if (!planes[plane] || strides[plane] < (R22_LAYOUT_INPUT_WIDTH >> shift) ||
            strides[plane] > PTRDIFF_MAX / (R22_LAYOUT_INPUT_HEIGHT >> shift))
            return -EINVAL;
    }

    const size_t left = R22_LAYOUT_DEST_X;
    const size_t width = R22_LAYOUT_CONTENT_WIDTH;
    const uint8_t *luma = planes[0] + R22_LAYOUT_SOURCE_Y * strides[0] + R22_LAYOUT_SOURCE_X;
    const size_t top = R22_LAYOUT_DEST_Y;
    const size_t bottom = R22_LAYOUT_OUTPUT_HEIGHT - top - R22_LAYOUT_CONTENT_HEIGHT;
    memset(destination, R22_LAYOUT_BLACK_Y, stride * top);
    destination += stride * top;
    for (size_t row = 0; row < R22_LAYOUT_CONTENT_HEIGHT; ++row) {
        memset(destination, R22_LAYOUT_BLACK_Y, left);
        memcpy(destination + left, luma, width);
        memset(destination + left + width, R22_LAYOUT_BLACK_Y,
               R22_LAYOUT_OUTPUT_WIDTH - left - width);
        memset(destination + R22_LAYOUT_OUTPUT_WIDTH, destination[R22_LAYOUT_OUTPUT_WIDTH - 1],
               stride - R22_LAYOUT_OUTPUT_WIDTH);
        luma += strides[0];
        destination += stride;
    }
    memset(destination, R22_LAYOUT_BLACK_Y, stride * bottom);
    destination += stride * bottom;

    const uint8_t *u = planes[1] + (R22_LAYOUT_SOURCE_Y / 2u) * strides[1] + R22_LAYOUT_SOURCE_X / 2u;
    const uint8_t *v = planes[2] + (R22_LAYOUT_SOURCE_Y / 2u) * strides[2] + R22_LAYOUT_SOURCE_X / 2u;
    memset(destination, R22_LAYOUT_BLACK_UV, stride * (top / 2u));
    destination += stride * (top / 2u);
    for (size_t row = 0; row < R22_LAYOUT_CONTENT_HEIGHT / 2u; ++row) {
        memset(destination, R22_LAYOUT_BLACK_UV, left);
        uint8_t *uv = destination + left;
        if (R22_LAYOUT_SOURCE_Y & 1u) {
            const uint8_t *next_u = u + strides[1], *next_v = v + strides[2];
            for (size_t col = 0; col < width / 2u; ++col) {
                uv[2u * col] = (uint8_t)(((unsigned)u[col] + next_u[col] + 1u) >> 1);
                uv[2u * col + 1] = (uint8_t)(((unsigned)v[col] + next_v[col] + 1u) >> 1);
            }
        } else {
            for (size_t col = 0; col < width / 2u; ++col) {
                uv[2u * col] = u[col];
                uv[2u * col + 1] = v[col];
            }
        }
        memset(uv + width, R22_LAYOUT_BLACK_UV, R22_LAYOUT_OUTPUT_WIDTH - left - width);
        const uint8_t last_u = destination[R22_LAYOUT_OUTPUT_WIDTH - 2];
        const uint8_t last_v = destination[R22_LAYOUT_OUTPUT_WIDTH - 1];
        for (size_t col = R22_LAYOUT_OUTPUT_WIDTH; col < stride; col += 2u) {
            destination[col] = last_u;
            destination[col + 1] = last_v;
        }
        u += strides[1];
        v += strides[2];
        destination += stride;
    }
    memset(destination, R22_LAYOUT_BLACK_UV, stride * (bottom / 2u));
    return 0;
}

#endif
