#ifndef AA_R18_NV12_H
#define AA_R18_NV12_H

#include "r22_layout.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline int r18_validate_nv12(uint8_t *destination, size_t stride,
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
    return 0;
}

#if AID10_INPUT_480P
enum { R18_CHROMA_LEFT = 1, R18_CHROMA_CENTER = 2 };
#endif

/* Form the visible crop and fill the encoder stride in the same pass.
 * The decoder's input planes remain read-only. */
#if AID10_INPUT_480P
static inline int r18_prepare_nv12_480p(uint8_t *destination, size_t stride,
                                        const uint8_t *const planes[3], const size_t strides[3],
                                        int chroma_phase_x, int chroma_phase_y,
                                        int fill_side_fields)
#else
static inline int r18_prepare_nv12(uint8_t *destination, size_t stride,
                                  const uint8_t *const planes[3], const size_t strides[3])
#endif
{
#if AID10_INPUT_480P
    if (chroma_phase_x < R18_CHROMA_LEFT || chroma_phase_x > R18_CHROMA_CENTER ||
        chroma_phase_y < R18_CHROMA_LEFT || chroma_phase_y > R18_CHROMA_CENTER + 1)
        return -EINVAL;

    /* Adjust only chroma siting. The centered crop starts at luma row 91,
     * half a chroma row after the first source sample. The encoder uses
     * left/vertically centered H.264 chroma. Weights are in quarters. */
    const unsigned prev_weight = chroma_phase_x - R18_CHROMA_LEFT;
    const unsigned next_row_weight = 2 * R18_CHROMA_CENTER - chroma_phase_y;
#else
    const int fill_side_fields = 1;
#endif
    if (r18_validate_nv12(destination, stride, planes, strides) < 0)
        return -EINVAL;

    const size_t left = R22_LAYOUT_DEST_X;
    const size_t width = R22_LAYOUT_CONTENT_WIDTH;
    const uint8_t *luma = planes[0] + R22_LAYOUT_SOURCE_Y * strides[0] + R22_LAYOUT_SOURCE_X;
    const size_t top = R22_LAYOUT_DEST_Y;
    const size_t bottom = R22_LAYOUT_OUTPUT_HEIGHT - top - R22_LAYOUT_CONTENT_HEIGHT;
    memset(destination, R22_LAYOUT_BLACK_Y, stride * top);
    destination += stride * top;
    for (size_t row = 0; row < R22_LAYOUT_CONTENT_HEIGHT; ++row) {
        memcpy(destination + left, luma, width);
        if (fill_side_fields) {
            memset(destination, R22_LAYOUT_BLACK_Y, left);
            memset(destination + left + width, R22_LAYOUT_BLACK_Y,
                   R22_LAYOUT_OUTPUT_WIDTH - left - width);
            memset(destination + R22_LAYOUT_OUTPUT_WIDTH, destination[R22_LAYOUT_OUTPUT_WIDTH - 1],
                   stride - R22_LAYOUT_OUTPUT_WIDTH);
        }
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
        uint8_t *uv = destination + left;
#if AID10_INPUT_480P
        const uint8_t *next_u = u + strides[1], *next_v = v + strides[2];
        for (size_t col = 0; col < width / 2u; ++col) {
            const size_t prev = col - (col != 0u);
            const unsigned upper_u = (4u - prev_weight) * u[col] + prev_weight * u[prev];
            const unsigned lower_u = (4u - prev_weight) * next_u[col] + prev_weight * next_u[prev];
            const unsigned upper_v = (4u - prev_weight) * v[col] + prev_weight * v[prev];
            const unsigned lower_v = (4u - prev_weight) * next_v[col] + prev_weight * next_v[prev];
            uv[2u * col] = ((4u - next_row_weight) * upper_u + next_row_weight * lower_u + 8u) >> 4;
            uv[2u * col + 1] = ((4u - next_row_weight) * upper_v + next_row_weight * lower_v + 8u) >> 4;
        }
#else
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
#endif
        if (fill_side_fields) {
            memset(destination, R22_LAYOUT_BLACK_UV, left);
            memset(uv + width, R22_LAYOUT_BLACK_UV, R22_LAYOUT_OUTPUT_WIDTH - left - width);
            const uint8_t last_u = destination[R22_LAYOUT_OUTPUT_WIDTH - 2];
            const uint8_t last_v = destination[R22_LAYOUT_OUTPUT_WIDTH - 1];
            for (size_t col = R22_LAYOUT_OUTPUT_WIDTH; col < stride; col += 2u) {
                destination[col] = last_u;
                destination[col + 1] = last_v;
            }
        }
        u += strides[1];
        v += strides[2];
        destination += stride;
    }
    memset(destination, R22_LAYOUT_BLACK_UV, stride * (bottom / 2u));
    return 0;
}

#endif
