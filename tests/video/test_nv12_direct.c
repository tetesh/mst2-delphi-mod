#define _POSIX_C_SOURCE 200809L
#include "r18_nv12.h"
#include "speed_sign.h"

#include <assert.h>
#include <stdbool.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    WIDTH = R22_LAYOUT_OUTPUT_WIDTH,
    HEIGHT = R22_LAYOUT_OUTPUT_HEIGHT,
    CODED_STRIDE = (WIDTH + 31) & ~31,
    CANVAS_CHROMA_STRIDE = ((WIDTH / 2) + 31) & ~31,
    MAX_STRIDE = CODED_STRIDE + 32,
    MAX_BYTES = MAX_STRIDE * HEIGHT * 3 / 2,
    SOURCE_Y = R22_LAYOUT_INPUT_WIDTH * R22_LAYOUT_INPUT_HEIGHT,
    SOURCE_BYTES = SOURCE_Y * 3 / 2,
    PADDED_Y_STRIDE = R22_LAYOUT_INPUT_WIDTH + 32,
    PADDED_U_STRIDE = R22_LAYOUT_INPUT_WIDTH / 2 + 3,
    PADDED_V_STRIDE = R22_LAYOUT_INPUT_WIDTH / 2 + 7,
    SAMPLE_COUNT = 1024,
    WARMUP = 16,
};

static uint8_t expected[MAX_BYTES], actual[MAX_BYTES];
static _Alignas(32) uint8_t ref_y[CODED_STRIDE * HEIGHT];
static _Alignas(32) uint8_t ref_u[CANVAS_CHROMA_STRIDE * HEIGHT / 2];
static _Alignas(32) uint8_t ref_v[CANVAS_CHROMA_STRIDE * HEIGHT / 2];
static _Alignas(32) uint8_t padded_y[PADDED_Y_STRIDE * R22_LAYOUT_INPUT_HEIGHT + 1];
static _Alignas(32) uint8_t padded_u[PADDED_U_STRIDE * R22_LAYOUT_INPUT_HEIGHT / 2 + 1];
static _Alignas(32) uint8_t padded_v[PADDED_V_STRIDE * R22_LAYOUT_INPUT_HEIGHT / 2 + 1];
static uint8_t raw[SOURCE_BYTES];
static struct speed_sign reference_badge, direct_badge;

/* The materialization loop from the staging-buffer approach, with a preallocated
 * writable planar frame in place of av_frame_make_writable(). */
static void reference_canvas(const uint8_t *const planes[3], const size_t strides[3])
{
    uint8_t *const output[] = {ref_y, ref_u, ref_v};
    const size_t output_strides[] = {CODED_STRIDE, CANVAS_CHROMA_STRIDE, CANVAS_CHROMA_STRIDE};
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        unsigned width = WIDTH >> shift, height = HEIGHT >> shift;
        unsigned cols = R22_LAYOUT_CONTENT_WIDTH >> shift, rows = R22_LAYOUT_CONTENT_HEIGHT >> shift;
        unsigned half_chroma_phase = shift && (R22_LAYOUT_SOURCE_Y & 1u);
        unsigned dst_x = R22_LAYOUT_DEST_X >> shift, dst_y = R22_LAYOUT_DEST_Y >> shift;
        int black = plane ? R22_LAYOUT_BLACK_UV : R22_LAYOUT_BLACK_Y;
        size_t src_stride = strides[plane], dst_stride = output_strides[plane];
        const uint8_t *src = planes[plane] + (R22_LAYOUT_SOURCE_Y >> shift) * src_stride +
                             (R22_LAYOUT_SOURCE_X >> shift);
        uint8_t *dst = output[plane];
        for (unsigned row = 0; row < height; ++row, dst += dst_stride) {
            if (row < dst_y || row >= dst_y + rows) {
                memset(dst, black, width);
                continue;
            }
            memset(dst, black, dst_x);
            uint8_t *pixels = dst + dst_x;
            if (half_chroma_phase) {
                const uint8_t *next = src + src_stride;
                for (unsigned x = 0; x < cols; ++x)
                    pixels[x] = (uint8_t)(((unsigned)src[x] + next[x] + 1u) >> 1);
            } else {
                memcpy(pixels, src, cols);
            }
            memset(dst + dst_x + cols, black, width - dst_x - cols);
            src += src_stride;
        }
    }
}

/* The staging-buffer pack_nv12() uses the last visible sample for stride
 * padding rather than filling it with black. Check those bytes too. */
static void reference_pack(uint8_t *dst, size_t stride)
{
    for (size_t r = 0; r < HEIGHT; ++r) {
        const uint8_t *src = ref_y + r * CODED_STRIDE;
        memcpy(dst, src, WIDTH);
        memset(dst + WIDTH, src[WIDTH - 1], stride - WIDTH);
        dst += stride;
    }
    const size_t half = WIDTH / 2;
    for (size_t r = 0; r < HEIGHT / 2; ++r) {
        const uint8_t *cb = ref_u + r * CANVAS_CHROMA_STRIDE;
        const uint8_t *cr = ref_v + r * CANVAS_CHROMA_STRIDE;
        for (size_t c = 0; c < half; ++c) {
            dst[2 * c] = cb[c];
            dst[2 * c + 1] = cr[c];
        }
        for (size_t c = WIDTH; c < stride; c += 2) {
            dst[c] = cb[half - 1];
            dst[c + 1] = cr[half - 1];
        }
        dst += stride;
    }
}

static void reference_frame(const uint8_t *const planes[3], const size_t strides[3],
                            size_t stride, unsigned speed)
{
    reference_canvas(planes, strides);
    const struct speed_sign_surface canvas = {
        WIDTH, HEIGHT, {ref_y, ref_u, ref_v},
        {CODED_STRIDE, CANVAS_CHROMA_STRIDE, CANVAS_CHROMA_STRIDE}, 0
    };
    speed_sign_apply(&reference_badge, &canvas, speed);
    reference_pack(expected, stride);
    speed_sign_restore(&reference_badge);
}

static void direct_frame(const uint8_t *const planes[3], const size_t strides[3],
                         size_t stride, unsigned speed)
{
    assert(r18_prepare_nv12(actual, stride, planes, strides) == 0);
    uint8_t *uv = actual + stride * HEIGHT;
    const struct speed_sign_surface canvas = {
        WIDTH, HEIGHT, {actual, uv, uv + 1}, {stride, stride, stride}, 1
    };
    speed_sign_bake(&direct_badge, &canvas, speed);
}

static size_t frame_bytes(size_t stride)
{
    return stride * HEIGHT * 3 / 2;
}

static void fill(uint8_t *bytes, size_t count, uint32_t seed)
{
    for (size_t i = 0; i < count; ++i) {
        seed = 1664525u * seed + 1013904223u;
        bytes[i] = (uint8_t)(seed >> 24);
    }
}

static void check_equal(size_t stride, unsigned speed)
{
    if (memcmp(expected, actual, frame_bytes(stride)) == 0)
        return;
    for (size_t i = 0; i < frame_bytes(stride); ++i) {
        if (expected[i] != actual[i]) {
            fprintf(stderr, "NV12 difference stride=%zu speed=%u byte=%zu old=%u new=%u\n",
                    stride, speed, i, expected[i], actual[i]);
            break;
        }
    }
    exit(EXIT_FAILURE);
}

static void check_cases(const uint8_t *const planes[3], const size_t strides[3])
{
    const unsigned speeds[] = {0, 20, 20, 60, 130, 0, 5, 160, 0};
    const unsigned widths[] = {WIDTH, CODED_STRIDE, MAX_STRIDE};
    for (size_t s = 0; s < sizeof(widths) / sizeof(*widths); ++s) {
        for (size_t i = 0; i < sizeof(speeds) / sizeof(*speeds); ++i) {
            size_t stride = widths[s], bytes = frame_bytes(stride);
            memset(actual, 0x31, sizeof(actual));
            memset(expected, 0x92, sizeof(expected));
            reference_frame(planes, strides, stride, speeds[i]);
            direct_frame(planes, strides, stride, speeds[i]);
            check_equal(stride, speeds[i]);
            for (size_t t = bytes; t < sizeof(actual); ++t)
                assert(actual[t] == 0x31);
        }
    }
}

static uint64_t nanoseconds(void)
{
    struct timespec time;
    assert(clock_gettime(CLOCK_MONOTONIC, &time) == 0);
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (unsigned long)time.tv_nsec;
}

static int sort_times(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void print_stats(const char *label, uint64_t *samples, size_t count)
{
    qsort(samples, count, sizeof(*samples), sort_times);
    printf("%s calls=%zu p50_ns=%" PRIu64 " p95_ns=%" PRIu64 " p99_ns=%" PRIu64 "\n",
           label, count, samples[(count * 50 - 1) / 100],
           samples[(count * 95 - 1) / 100], samples[(count * 99 - 1) / 100]);
}

static void prepare(bool direct, const uint8_t *const planes[3], const size_t strides[3],
                    unsigned speed, unsigned repetitions)
{
    while (repetitions--) {
        if (direct) direct_frame(planes, strides, CODED_STRIDE, speed);
        else reference_frame(planes, strides, CODED_STRIDE, speed);
    }
}

static size_t benchmark(FILE *source)
{
    static uint64_t old_time[SAMPLE_COUNT], new_time[SAMPLE_COUNT];
    const uint8_t *const planes[] = {raw, raw + SOURCE_Y, raw + SOURCE_Y * 5 / 4};
    const size_t strides[] = {R22_LAYOUT_INPUT_WIDTH, R22_LAYOUT_INPUT_WIDTH / 2, R22_LAYOUT_INPUT_WIDTH / 2};
    const unsigned speed = 60;
    size_t i = 0;
#ifdef __QNXNTO__
    /* This QNX stand has a 1 ms clock tick. Compare averages of short,
     * equally sized batches rather than counting sub-tick samples as zero. */
    const unsigned repetitions = 16, samples = 128;
#else
    const unsigned repetitions = 1, samples = SAMPLE_COUNT;
#endif
    printf("timing measurements=%s repetitions_per_sample=%u\n",
           repetitions == 1 ? "per-frame" : "burst averages", repetitions);

    /* Prime the renderer's cache so a one-time raster generation does not
     * measure as crop/pack work. Alternate which path gets warm input. */
    reference_frame(planes, strides, CODED_STRIDE, speed);
    direct_frame(planes, strides, CODED_STRIDE, speed);
    for (; i < samples + WARMUP; ++i) {
        if (source) {
            size_t count = fread(raw, 1, sizeof(raw), source);
            if (!count && feof(source))
                break;
            assert(count == sizeof(raw));
        }
        const uint64_t start = nanoseconds();
        prepare((i & 1) != 0, planes, strides, speed, repetitions);
        const uint64_t middle = nanoseconds();
        prepare((i & 1) == 0, planes, strides, speed, repetitions);
        const uint64_t stop = nanoseconds();
        check_equal(CODED_STRIDE, speed);
        if (i >= WARMUP) {
            old_time[i - WARMUP] = ((i & 1) ? stop - middle : middle - start) / repetitions;
            new_time[i - WARMUP] = ((i & 1) ? middle - start : stop - middle) / repetitions;
        }
    }
    if (i > WARMUP) {
        print_stats("Staged I420 -> NV12", old_time, i - WARMUP);
        print_stats("direct NV12", new_time, i - WARMUP);
    }
    return i;
}

int main(int argc, char **argv)
{
    const uint8_t *const planes[] = {padded_y + 1, padded_u + 1, padded_v + 1};
    const size_t strides[] = {PADDED_Y_STRIDE, PADDED_U_STRIDE, PADDED_V_STRIDE};

    fill(padded_y, sizeof(padded_y), 13);
    fill(padded_u, sizeof(padded_u), 23);
    fill(padded_v, sizeof(padded_v), 31);
    fill(raw, sizeof(raw), 61);
    check_cases(planes, strides);

    if (argc == 1) {
        puts("NV12 PARITY PASS: three strides, misaligned source, changing/no sign, untouched guard");
        return 0;
    }
    assert(argc == 2);
    FILE *source = strcmp(argv[1], "--synthetic") == 0 ? NULL : fopen(argv[1], "rb");
    assert(source || strcmp(argv[1], "--synthetic") == 0);
    const char *input = source ? "recorded decoded I420" : "synthetic";
    size_t frames = benchmark(source);
    if (source) assert(fclose(source) == 0);
    assert(frames > WARMUP);
    printf("NV12 PARITY PASS: frames=%zu bytes_per_frame=%zu, source=%s\n",
           frames, frame_bytes(CODED_STRIDE), input);
    return 0;
}
