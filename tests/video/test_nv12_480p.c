#define _POSIX_C_SOURCE 200809L
#include "r18_nv12.h"
#include "speed_sign.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

_Static_assert(AID10_INPUT_480P && !AID_VIDEO_800X480, "select AID10 with 480p input");
_Static_assert(R22_LAYOUT_INPUT_WIDTH == 800 && R22_LAYOUT_INPUT_HEIGHT == 480, "input raster");
_Static_assert(R22_LAYOUT_SOURCE_X == 0 && R22_LAYOUT_SOURCE_Y == 91 &&
               R22_LAYOUT_CONTENT_WIDTH == 800 && R22_LAYOUT_CONTENT_HEIGHT == 298, "input viewport");
_Static_assert(R22_LAYOUT_DEST_X == 106 && R22_LAYOUT_DEST_Y == 38 &&
               R22_LAYOUT_DEST_CONTENT_WIDTH == 800 && R22_LAYOUT_DEST_CONTENT_HEIGHT == 298,
               "output map bounds");
_Static_assert(R22_LAYOUT_OUTPUT_WIDTH == 1010 && R22_LAYOUT_OUTPUT_HEIGHT == 376 &&
               R22_LAYOUT_CODED_WIDTH == 1024 && R22_LAYOUT_CODED_HEIGHT == 384 &&
               R22_LAYOUT_PAD_BOTTOM == 40, "output raster and padding");
_Static_assert(R22_LAYOUT_UI_SIDE_INSET == 270 &&
               R22_LAYOUT_UI_TOP_INSET == 0 && R22_LAYOUT_UI_BOTTOM_INSET == 0, "input UI insets");

enum { MAX_STRIDE = 1056, GUARD = 17, OUTPUT_BYTES = MAX_STRIDE * 376 * 3 / 2 };
static uint8_t input_y[1 + 819 * 480], input_u[1 + 413 * 240], input_v[1 + 421 * 240];
static uint8_t *const input[] = {input_y + 1, input_u + 1, input_v + 1};
static const uint8_t *const planes[] = {input_y + 1, input_u + 1, input_v + 1};
static const size_t strides[] = {819, 413, 421};
static uint8_t guarded[GUARD + OUTPUT_BYTES + GUARD], frame_without_sign[OUTPUT_BYTES];
static uint8_t *const frame = guarded + GUARD;

enum pattern { FLAT, STEPS, CHECKER };
static void fill_source(enum pattern pattern)
{
    const uint8_t low[] = {20, 33, 75}, high[] = {235, 222, 209};
    /* Bright padding exposes any read outside the needed source rows. */
    memset(input_y, 251, sizeof(input_y));
    memset(input_u, 1, sizeof(input_u));
    memset(input_v, 250, sizeof(input_v));
    for (unsigned plane = 0; plane < 3; ++plane) {
        const unsigned f = plane ? 2 : 1;
        uint8_t *crop = input[plane] + (91 / f) * strides[plane];
        for (unsigned y = 0; y < 298 / f + (plane != 0); ++y) {
            for (unsigned x = 0; x < 800 / f; ++x) {
                unsigned mix = 0;
                if (pattern == STEPS)
                    mix = (x > 323 / f) ^ (y > 103 / f);
                else if (pattern == CHECKER)
                    mix = (x + (plane == 1 ? y : y / 2)) & 1;
                crop[x] = mix ? high[plane] : low[plane];
            }
            crop += strides[plane];
        }
    }
}

static uint64_t input_signature(void)
{
    uint64_t signature = 0;
    for (unsigned plane = 0; plane < 3; ++plane) {
        const unsigned height = plane ? 240 : 480;
        for (size_t i = 0; i < strides[plane] * height; ++i)
            signature = (signature ^ input[plane][i]) * UINT64_C(1099511628211);
    }
    return signature;
}

/* Reference in absolute frame coordinates. Luma should be a byte copy.
 * The output chroma center is at (0.5, 1.0) within the first 2x2 cell. */
static unsigned reference(unsigned plane, unsigned x, unsigned y,
                          unsigned chroma_x, unsigned chroma_y)
{
    if (!plane)
        return input[0][(91 + y) * strides[0] + x];

    const double source_x = (2 * x + 0.5 - chroma_x / 2.0) / 2.0;
    const double source_y = (91 + 2 * y + 1.0 - chroma_y / 2.0) / 2.0;
    const double sx = source_x < 0 ? 0 : source_x;
    const unsigned x0 = (unsigned)sx, y0 = (unsigned)source_y;
    const unsigned x1 = x0 + (x0 + 1 < 400);
    const uint8_t *a = input[plane] + y0 * strides[plane];
    const uint8_t *b = a + strides[plane];
    const double top = a[x0] + (sx - x0) * (a[x1] - a[x0]);
    const double bottom = b[x0] + (sx - x0) * (b[x1] - b[x0]);
    return (unsigned)(top + (source_y - y0) * (bottom - top) + 0.5);
}

static void assert_value(unsigned actual, unsigned expected,
                         size_t stride, unsigned plane, unsigned x, unsigned y)
{
    if (actual == expected)
        return;
    fprintf(stderr, "stride=%zu plane=%u x=%u y=%u actual=%u expected=%u\n",
            stride, plane, x, y, actual, expected);
    abort();
}

static void check_frame(size_t stride, unsigned chroma_x, unsigned chroma_y)
{
    const size_t bytes = stride * 376 * 3 / 2;
    memset(guarded, 0xa5, sizeof(guarded));
    assert(r18_prepare_nv12_480p(frame, stride, planes, strides, chroma_x, chroma_y, 1) == 0);
    for (unsigned plane = 0; plane < 3; ++plane) {
        const unsigned f = plane ? 2 : 1;
        const unsigned first_row = 38 / f, end_row = 336 / f;
        const unsigned first_column = 106 / f, end_column = 906 / f;
        const size_t offset = plane ? stride * 376 + (plane - 1) : 0;
        for (unsigned y = 0; y < 376 / f; ++y) {
            for (unsigned x = 0; x < stride / f; ++x) {
                unsigned expected = plane ? 128 : 16;
                if (y >= first_row && y < end_row && x >= first_column && x < end_column)
                    expected = reference(plane, x - first_column, y - first_row, chroma_x, chroma_y);
                const uint8_t *row = frame + offset + y * stride;
                assert_value(row[x * f], expected, stride, plane, x, y);
            }
        }
    }
    for (unsigned i = 0; i < GUARD; ++i)
        assert(guarded[i] == 0xa5);
    for (size_t i = GUARD + bytes; i < sizeof(guarded); ++i)
        assert(guarded[i] == 0xa5);
}

static void check_speed_sign(void)
{
    const size_t stride = 1024, y_bytes = stride * 376;
    struct speed_sign sign = {0};
    assert(r18_prepare_nv12_480p(frame, stride, planes, strides, 1, 2, 1) == 0);
    memcpy(frame_without_sign, frame, y_bytes * 3 / 2);
    const struct speed_sign_surface surface = {
        .width = 1010, .height = 376, .pixels = {frame, frame + y_bytes, frame + y_bytes + 1},
        .stride = {stride, stride, stride}, .interleaved_chroma = 1,
    };
    speed_sign_bake(&sign, &surface, 60);
    unsigned changed_y = 0, changed_uv = 0;
    for (size_t i = 0; i < y_bytes * 3 / 2; ++i) {
        if (frame[i] == frame_without_sign[i])
            continue;
        const unsigned x = i % stride;
        if (i < y_bytes) {
            const unsigned y = i / stride;
            assert(x >= 626 && x < 666 && y >= 286 && y < 326);
            ++changed_y;
        } else {
            const unsigned y = (i - y_bytes) / stride;
            assert(x >= 626 && x < 666 && y >= 143 && y < 163);
            ++changed_uv;
        }
    }
    assert(changed_y > 500 && changed_uv > 200);
}

static void check_invalid_layouts(void)
{
    const uint8_t *const missing[] = {input[0], NULL, input[2]};
    const size_t short_u[] = {819, 399, 421};
    const size_t huge_v[] = {819, 413, SIZE_MAX};
    static const unsigned bad_strides[] = {1008, 1011};
    for (size_t i = 0; i < sizeof(bad_strides) / sizeof(*bad_strides); ++i)
        assert(r18_prepare_nv12_480p(frame, bad_strides[i], planes, strides, 1, 2, 1) == -EINVAL);
    assert(r18_prepare_nv12_480p(NULL, 1024, planes, strides, 1, 2, 1) == -EINVAL);
    assert(r18_prepare_nv12_480p(frame, 1024, missing, strides, 1, 2, 1) == -EINVAL);
    assert(r18_prepare_nv12_480p(frame, 1024, planes, short_u, 1, 2, 1) == -EINVAL);
    assert(r18_prepare_nv12_480p(frame, 1024, planes, huge_v, 1, 2, 1) == -EINVAL);
    assert(r18_prepare_nv12_480p(frame, SIZE_MAX - 1u, planes, strides, 1, 2, 1) == -EINVAL);
    assert(r18_prepare_nv12_480p(frame, 1024, planes, strides, 0, 2, 1) == -EINVAL);
    assert(r18_prepare_nv12_480p(frame, 1024, planes, strides, 1, 4, 1) == -EINVAL);
}

int main(void)
{
    const unsigned output_strides[] = {1010, 1024, MAX_STRIDE};
    unsigned calls = 0;
    for (enum pattern p = FLAT; p <= CHECKER; ++p) {
        fill_source(p);
        const uint64_t signature = input_signature();
        for (size_t s = 0; s < sizeof(output_strides) / sizeof(*output_strides); ++s) {
            for (unsigned x = 1; x <= 2; ++x) {
                for (unsigned y = 1; y <= 3; ++y) {
                    check_frame(output_strides[s], x, y);
                    ++calls;
                }
            }
        }
        assert(input_signature() == signature);
    }
    check_speed_sign();
    check_invalid_layouts();
    printf("NV12 480p PASS: %u full frames, pixel-exact luma, reference UV (6 phases), black fields, "
           "guards, speed sign, invalid strides\n", calls);
    return 0;
}
