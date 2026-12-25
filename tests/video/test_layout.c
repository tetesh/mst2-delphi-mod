/* Host fixture for the real compositor and encoded geometry check. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>

#if AID10_SPEED_LIMIT
#define clock_gettime fixture_clock_gettime
#endif
#include "../../src/video/codec/r18_transcode.c"
#if AID10_SPEED_LIMIT
#undef clock_gettime
#endif
#include "discovery.h"
#include "layout_profile.h"
#include "waiting_slate.h"
#include "worker_protocol.h"

#if AID_VIDEO_800X480
enum {
    INPUT_W = 800, INPUT_H = 480,
    VISIBLE_W = 800, VISIBLE_H = 480, CODED_W = 800, CODED_H = 480,
    SOURCE_X = 0, SOURCE_Y = 0, CONTENT_W = 800, CONTENT_H = 480,
    DEST_X = 0, DEST_Y = 0, UI_SIDE_INSET = 127
};
#else
enum {
    INPUT_W = 1280, INPUT_H = 720,
    VISIBLE_W = 1010, VISIBLE_H = 376, CODED_W = 1024, CODED_H = 384,
    SOURCE_X = 136, SOURCE_Y = 211, CONTENT_W = 1008, CONTENT_H = 298,
    DEST_X = 2, DEST_Y = 38, UI_SIDE_INSET = 374
};
#endif

static void check_offer(void *video, int resolution, int fps, int margin_width,
                        int margin_height, int dpi, int decoder_depth, int timeout)
{
    assert(video == NULL && resolution == (AID_VIDEO_800X480 ? 1 : 2) && fps == 2);
    assert(margin_width == 2 * SOURCE_X && margin_height == 2 * SOURCE_Y);
    assert(dpi == 134 && decoder_depth == 3 && timeout == 10000);
}

static void check_discovery(void)
{
#if AID_VIDEO_800X480
    #define CONFIG_BYTES 0x08, 1, 0x10, 2, 0x18, 0, 0x20, 0, 0x28, 0x86, 1
    static const uint8_t expected_ui[] = {
        0x5a, 22, 0x0a, 0,
        0x12, 8, 0x08, 52, 0x10, 82, 0x18, 127, 0x20, 127,
        0x1a, 8, 0x08, 52, 0x10, 82, 0x18, 127, 0x20, 127,
        0x30, 3,
    };
#else
    #define CONFIG_BYTES 0x08, 2, 0x10, 2, 0x18, 0x90, 2, 0x20, 0xa6, 3, 0x28, 0x86, 1
    static const uint8_t expected_ui[] = {
        0x5a, 30, 0x0a, 12, 0x08, 0xd3, 1, 0x10, 0xd3, 1, 0x18, 0x88, 1, 0x20, 0x88, 1,
        0x12, 6, 0x18, 0xf6, 2, 0x20, 0xf6, 2,
        0x1a, 6, 0x18, 0xf6, 2, 0x20, 0xf6, 2,
        0x30, 3,
    };
#endif
    enum { CONFIG_LEN = sizeof((const uint8_t[]){CONFIG_BYTES}) };
    static const uint8_t ids[] = {1, 2, 3, 4};
    static const uint8_t request[] = {
        0, 6,
        0x0a, CONFIG_LEN + 8, 0x08, 1, 0x1a, CONFIG_LEN + 4, 0x08, 3, 0x22, CONFIG_LEN, CONFIG_BYTES,
        0x0a, CONFIG_LEN + 8, 0x08, 2, 0x1a, CONFIG_LEN + 4, 0x08, 3, 0x22, CONFIG_LEN, CONFIG_BYTES,
        0x0a, 4, 0x08, 3, 0x22, 0,
        0x0a, 4, 0x08, 4, 0x22, 0,
    };
    static const uint8_t config[] = {CONFIG_BYTES};
#undef CONFIG_BYTES
    uint8_t response[sizeof(request) + AA_CLUSTER_UI_GROWTH];
    bool applied;
    const struct aa_cluster_layout defaults = aa_cluster_layout_defaults();
    size_t size = aa_cluster_discovery_ui(request, sizeof(request), response,
                                          sizeof(response), ids, &defaults, false, &applied);
    assert(applied && size == sizeof(request) + sizeof(expected_ui) + 6);
    assert(!memcmp(response, request, 12 + CONFIG_LEN)); /* Message prefix and complete main video service. */
    struct aa_cluster_ui_receipt ui = aa_cluster_ui_observe(response, size, ids[1], &defaults);
    assert(ui.config_length == sizeof(config) + sizeof(expected_ui));
    assert(!memcmp(ui.config, config, sizeof(config)));
    assert(!memcmp(ui.config + sizeof(config), expected_ui, sizeof(expected_ui)));
}

static uint8_t sample(unsigned plane, unsigned x, unsigned y)
{
    return (uint8_t)(plane * 71 + x * 3 + y * 17);
}

static void fill_picture(AVFrame *input)
{
    input->format = AV_PIX_FMT_YUV420P;
    input->width = INPUT_W;
    input->height = INPUT_H;
    assert(av_frame_get_buffer(input, 32) == 0);

    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        for (unsigned y = 0; y < ((unsigned)INPUT_H >> shift); ++y)
            for (unsigned x = 0; x < ((unsigned)INPUT_W >> shift); ++x)
                input->data[plane][y * input->linesize[plane] + x] = sample(plane, x, y);
    }
}

static void check_picture_unchanged(const AVFrame *picture)
{
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        const uint8_t *row = picture->data[plane];
        for (unsigned y = 0; y < ((unsigned)INPUT_H >> shift); ++y, row += picture->linesize[plane])
            for (unsigned x = 0; x < ((unsigned)INPUT_W >> shift); ++x)
                assert(row[x] == sample(plane, x, y));
    }
}

static uint8_t expected_pixel(unsigned plane, unsigned x, unsigned y)
{
    unsigned shift = plane != 0;
    unsigned left = DEST_X >> shift, top = DEST_Y >> shift;
    unsigned cols = CONTENT_W >> shift, rows = CONTENT_H >> shift;
    if (x < left || x >= left + cols || y < top || y >= top + rows)
        return plane ? 128 : 16;
    unsigned sx = (SOURCE_X >> shift) + x - left;
    unsigned sy = (SOURCE_Y >> shift) + y - top;
    uint8_t value = sample(plane, sx, sy);
    if (shift && SOURCE_Y % 2)
        value = (uint8_t)((value + sample(plane, sx, sy + 1) + 1u) / 2);
    return value;
}

/* Use the checked-in slate as the reply from a substituted hardware API.
 * The live codec still builds the real encoder config and validates the AU. */
struct hwve {
    struct hwve_geometry geometry;
    unsigned frames;
};

static struct hwve fixture;

static unsigned expected_speed;
#if AID10_SPEED_LIMIT
static unsigned expected_red;
#endif
enum { VE_INPUT_BYTES = CODED_W * VISIBLE_H * 3 / 2, VE_GUARD_BYTES = 16 };
static uint8_t ve_buffer[VE_GUARD_BYTES + VE_INPUT_BYTES + VE_GUARD_BYTES];
static uint8_t *const ve_input = ve_buffer + VE_GUARD_BYTES;
static uint8_t expected_y[VISIBLE_W * VISIBLE_H];
static uint8_t expected_u[VISIBLE_W * VISIBLE_H / 4], expected_v[VISIBLE_W * VISIBLE_H / 4];

static void check_nv12(unsigned speed)
{
    uint8_t *const planes[] = {expected_y, expected_u, expected_v};
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned width = VISIBLE_W >> (plane != 0);
        for (unsigned y = 0; y < (VISIBLE_H >> (plane != 0)); ++y)
            for (unsigned x = 0; x < width; ++x)
                planes[plane][y * width + x] = expected_pixel(plane, x, y);
    }
#if AID10_SPEED_LIMIT
    const struct speed_sign_surface planar = {
        .width = VISIBLE_W, .height = VISIBLE_H,
        .pixels = {expected_y, expected_u, expected_v},
        .stride = {VISIBLE_W, VISIBLE_W / 2, VISIBLE_W / 2},
    };
    struct speed_sign sign = {0};
    speed_sign_apply_state(&sign, &planar, speed, expected_red);
#else
    assert(!speed);
#endif
    const uint8_t *row = ve_input;
    for (unsigned y = 0; y < VISIBLE_H; ++y, row += CODED_W) {
        assert(!memcmp(row, expected_y + y * VISIBLE_W, VISIBLE_W));
        for (unsigned x = VISIBLE_W; x < CODED_W; ++x)
            assert(row[x] == row[VISIBLE_W - 1]);
    }
    for (unsigned y = 0; y < VISIBLE_H / 2; ++y, row += CODED_W) {
        for (unsigned x = 0; x < CODED_W / 2; ++x) {
            unsigned sx = x < VISIBLE_W / 2 ? x : VISIBLE_W / 2 - 1;
            assert(row[2 * x] == expected_u[y * VISIBLE_W / 2 + sx]);
            assert(row[2 * x + 1] == expected_v[y * VISIBLE_W / 2 + sx]);
        }
    }
    for (unsigned i = 0; i < VE_GUARD_BYTES; ++i) {
        assert(ve_buffer[i] == 0x5a);
        assert(ve_input[VE_INPUT_BYTES + i] == 0x5a);
    }
}

uint8_t *hwve_input(struct hwve *encoder, size_t *stride)
{
    assert(encoder == &fixture);
    *stride = CODED_W;
    return ve_input;
}

int hwve_encode(struct hwve *encoder, int force_idr, struct hwve_packet *packet)
{
    assert(encoder == &fixture && !force_idr);
    check_nv12(expected_speed);
    *packet = (struct hwve_packet){r16_slate_au, sizeof(r16_slate_au), fixture.frames++};
    return 0;
}
#if AID10_SPEED_LIMIT
static uint64_t fixture_time_ms = 10000;

int fixture_clock_gettime(clockid_t clock, struct timespec *stamp)
{
    assert(clock == CLOCK_MONOTONIC);
    stamp->tv_sec = (time_t)(fixture_time_ms / 1000);
    stamp->tv_nsec = (long)(fixture_time_ms % 1000) * 1000000;
    return 0;
}

#endif

int hwve_create(struct hwve **encoder, const struct hwve_config *config)
{
    assert(config->image_width == VISIBLE_W && config->image_height == VISIBLE_H);
    assert(config->fps_milli == (AID_VIDEO_800X480 ? 25000 : 20000));
    assert(config->bitrate == (AID_VIDEO_800X480 ? 5000000 : 6000000));
    assert(hwve_geometry_init(&fixture.geometry, config->image_width, config->image_height) == 0);
    assert(fixture.geometry.stride == CODED_W);
    assert(fixture.geometry.input_bytes == (size_t)CODED_W * VISIBLE_H * 3 / 2);
    assert(fixture.geometry.input_bytes <= HWVE_INPUT_POOL);
    *encoder = &fixture;
    return 0;
}

int hwve_close(struct hwve *encoder)
{
    assert(encoder == &fixture);
    return 0;
}

int hwve_close_retryable(struct hwve **encoder)
{
    int rc = hwve_close(*encoder);
    *encoder = NULL;
    return rc;
}

int main(void)
{
    struct r18_transcode *worker = calloc(1, sizeof(*worker));
    assert(worker != NULL && pthread_mutex_init(&worker->lock, NULL) == 0);
    AVFrame *picture = av_frame_alloc();
    assert(picture);

    assert((unsigned)OUTPUT_CODED_W == CODED_W && (unsigned)OUTPUT_CODED_H == CODED_H);
    assert((int)WIDE_W == INPUT_W && (int)WIDE_H == INPUT_H);
    assert(R22_LAYOUT_UI_SIDE_INSET == UI_SIDE_INSET);
    assert(CONTENT_W - 2 * UI_SIDE_INSET == (AID_VIDEO_800X480 ? 546 : 260));
    fill_picture(picture);
    memset(ve_buffer, 0x5a, sizeof(ve_buffer));

    const char *stage = NULL;
    enum failure_scope scope;
    struct frame_timing timing = {0};
#if AID10_SPEED_LIMIT
    _Alignas(64) uint8_t ring_bytes[256];
    size_t ring_size = aa_ring_size(2, 8);
    assert(ring_size <= sizeof(ring_bytes));
    assert(aa_ring_init(ring_bytes, ring_size, 1, 23, 2, 8, (uint32_t)fixture_time_ms) == AA_RING_OK);
    struct aa_ring *speed_source = (struct aa_ring *)ring_bytes;
    const uint32_t source_generation = 7;
    assert(aa_ring_begin(speed_source, source_generation, (uint32_t)fixture_time_ms) == AA_RING_OK);
    expected_speed = 80;
    aa_ring_speed_limit_publish(speed_source, source_generation, fixture_time_ms, expected_speed);
    worker->generation = worker->epoch.phone_generation = source_generation;
    r18_transcode_set_speed_limit_source(worker, speed_source);
#endif
    assert(encode_picture(worker, worker->epoch, picture, &stage, &scope, &timing, 0) == 1);
    assert(worker->codec.au.idr);
#if AID10_SPEED_LIMIT
    /* A palette change carries a new coherent sample even when the limit
     * stays the same. Exercise the ring-to-NV12 production consumer. */
    fixture_time_ms += 500;
    expected_red = 1;
    aa_ring_speed_sign_publish(speed_source, source_generation, fixture_time_ms,
                                expected_speed, expected_red);
    assert(encode_picture(worker, worker->epoch, picture, &stage, &scope, &timing, 0) == 1);
    fixture_time_ms += 500;
    assert(encode_picture(worker, worker->epoch, picture, &stage, &scope, &timing, 0) == 1);
    fixture_time_ms += 500;
    expected_red = 0;
    aa_ring_speed_sign_publish(speed_source, source_generation, fixture_time_ms,
                                expected_speed, expected_red);
    assert(encode_picture(worker, worker->epoch, picture, &stage, &scope, &timing, 0) == 1);
    /* Preserve the original timestamp and clear at the two-second expiry. */
    fixture_time_ms += 1999;
    assert(encode_picture(worker, worker->epoch, picture, &stage, &scope, &timing, 0) == 1);
    fixture_time_ms += 1;
    expected_speed = 0;
    assert(encode_picture(worker, worker->epoch, picture, &stage, &scope, &timing, 0) == 1);
#endif
    check_picture_unchanged(picture);
    const struct aa_cluster_layout defaults = aa_cluster_layout_defaults();
    aa_r22_offer_secondary_layout(NULL, check_offer, &defaults);
    check_discovery();
    assert(encoder_close(&worker->codec) == 0);
    av_frame_free(&picture);
    assert(pthread_mutex_destroy(&worker->lock) == 0);
    free(worker);
    return 0;
}
