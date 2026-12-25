#include "speed_sign.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 1010, HEIGHT = 376, STRIDE = 1024, CHROMA_STRIDE = STRIDE / 2 };

static uint8_t y[STRIDE * HEIGHT];
static uint8_t u[CHROMA_STRIDE * HEIGHT / 2];
static uint8_t v[CHROMA_STRIDE * HEIGHT / 2];

static void check_plane(const uint8_t *pixels, unsigned stride, unsigned height,
                        unsigned shift, uint8_t original, int shown)
{
    unsigned ink = 0;
    for (unsigned row = 0; row < height; ++row) {
        for (unsigned x = 0; x < stride; ++x) {
            if (pixels[row * stride + x] == original)
                continue;
            ++ink;
            assert(x >= (626u >> shift) && x < (666u >> shift));
            assert(row >= (286u >> shift) && row < (326u >> shift));
        }
    }
    assert((ink > 0) == shown);
}

static void check_picture(int shown)
{
    check_plane(y, STRIDE, HEIGHT, 0, 100, shown);
    check_plane(u, CHROMA_STRIDE, HEIGHT / 2, 1, 115, shown);
    check_plane(v, CHROMA_STRIDE, HEIGHT / 2, 1, 155, shown);
}

static void check_round_sign(void)
{
    assert(y[286 * STRIDE + 626] == 100);
    assert(y[291 * STRIDE + 646] > 220);
    assert(y[288 * STRIDE + 646] < 110 && y[288 * STRIDE + 646] != 100);
    assert(u[143 * CHROMA_STRIDE + 323] < 115);
    assert(v[143 * CHROMA_STRIDE + 323] > 185);

    unsigned smooth_rim = 0;
    for (unsigned x = 626; x < 666; ++x) {
        uint8_t sample = y[286 * STRIDE + x];
        /* Blend the current rim Y=102 against the fixture background Y=100. */
        smooth_rim += sample > 100 && sample < 102;
    }
    assert(smooth_rim > 0);

    unsigned glyph_core = 0, glyph_edge = 0;
    for (unsigned row = 297; row < 315; ++row) {
        for (unsigned x = 634; x < 658; ++x) {
            uint8_t sample = y[row * STRIDE + x];
            glyph_core += sample == 24;
            glyph_edge += sample > 24 && sample < 235;
        }
    }
    assert(glyph_core > 10 && glyph_edge > 10);
}

static void check_both_digits(void)
{
    unsigned ink[2] = {0, 0};
    for (unsigned row = 297; row < 315; ++row)
        for (unsigned x = 634; x < 658; ++x)
            ink[x >= 646] += y[row * STRIDE + x] == 24;
    assert(ink[0] > 10 && ink[1] > 10);
}

static void reset_picture(void)
{
    memset(y, 100, sizeof y);
    memset(u, 115, sizeof u);
    memset(v, 155, sizeof v);
}

static void check_warning_face(void)
{
    assert(y[291 * STRIDE + 646] == 102);
    unsigned white = 0, neutral = 0, edge = 0;
    for (unsigned row = 295; row < 316; ++row) {
        for (unsigned x = 632; x < 660; ++x) {
            uint8_t sample = y[row * STRIDE + x];
            white += sample == 235;
            edge += sample > 102 && sample < 235;
            unsigned at = row / 2 * CHROMA_STRIDE + x / 2;
            if (sample == 235) neutral += u[at] >= 120 && v[at] <= 160;
        }
    }
    assert(white > 5 && edge > 5 && neutral > 5);
}

static void test_warning_states(void)
{
    struct speed_sign sign = {0};
    const struct speed_sign_surface surface = {
        .width = WIDTH, .height = HEIGHT,
        .pixels = {y, u, v}, .stride = {STRIDE, CHROMA_STRIDE, CHROMA_STRIDE},
    };
    static const unsigned values[] = {5, 40, 80, 110, 160};
    for (unsigned i = 0; i < sizeof values / sizeof values[0]; ++i) {
        for (unsigned step = 0; step < 4; ++step) {
            unsigned red = step == 1 || step == 2;
            reset_picture();
            speed_sign_apply_state(&sign, &surface, values[i], red);
            check_picture(1);
            if (red) check_warning_face();
            else check_round_sign();
            speed_sign_restore(&sign);
            check_picture(0);
        }
    }
    speed_sign_apply_state(&sign, &surface, 80, 2);
    check_picture(0);
    speed_sign_bake_state(&sign, &surface, 80, 1);
    check_warning_face();
    assert(!sign.applied);
    reset_picture();
    speed_sign_apply(&sign, &surface, 80);
    check_round_sign();
    speed_sign_restore(&sign);
    check_picture(0);
}

static void test_warning_nv12(void)
{
    static uint8_t expected_y[sizeof y], expected_u[sizeof u], expected_v[sizeof v];
    static uint8_t uv[STRIDE * HEIGHT / 2];
    struct speed_sign sign = {0};
    const struct speed_sign_surface i420 = {
        .width = WIDTH, .height = HEIGHT,
        .pixels = {y, u, v}, .stride = {STRIDE, CHROMA_STRIDE, CHROMA_STRIDE},
    };
    const struct speed_sign_surface nv12 = {
        .width = WIDTH, .height = HEIGHT,
        .pixels = {y, uv, uv + 1}, .stride = {STRIDE, STRIDE, STRIDE},
        .interleaved_chroma = 1,
    };
    for (unsigned red = 0; red <= 1; ++red) {
        reset_picture();
        speed_sign_apply_state(&sign, &i420, 80, red);
        memcpy(expected_y, y, sizeof y);
        memcpy(expected_u, u, sizeof u);
        memcpy(expected_v, v, sizeof v);
        speed_sign_restore(&sign);
        for (unsigned at = 0; at < sizeof uv; at += 2) {
            uv[at] = 115;
            uv[at + 1] = 155;
        }
        speed_sign_apply_state(&sign, &nv12, 80, red);
        assert(!memcmp(y, expected_y, sizeof y));
        for (unsigned row = 0; row < HEIGHT / 2; ++row) {
            for (unsigned x = 0; x < CHROMA_STRIDE; ++x) {
                assert(uv[row * STRIDE + 2 * x] == expected_u[row * CHROMA_STRIDE + x]);
                assert(uv[row * STRIDE + 2 * x + 1] == expected_v[row * CHROMA_STRIDE + x]);
            }
        }
        speed_sign_restore(&sign);
        check_picture(0);
        for (unsigned at = 0; at < sizeof uv; at += 2)
            assert(uv[at] == 115 && uv[at + 1] == 155);
    }
}

int main(void)
{
    struct speed_sign sign = {0};
    struct speed_sign_surface surface = {
        .width = WIDTH, .height = HEIGHT,
        .pixels = {y, u, v}, .stride = {STRIDE, CHROMA_STRIDE, CHROMA_STRIDE},
    };
    memset(y, 100, sizeof(y));
    memset(u, 115, sizeof(u));
    memset(v, 155, sizeof(v));

    speed_sign_apply(&sign, &surface, 80);
    check_picture(1);
    check_round_sign();
    check_both_digits();
    uint8_t digits[26 * 16];
    for (unsigned row = 0; row < 16; ++row)
        memcpy(digits + 26 * row, y + (298 + row) * STRIDE + 633, 26);
    speed_sign_restore(&sign);
    check_picture(0);

    speed_sign_apply(&sign, &surface, 160);
    check_picture(1);
    check_round_sign();
    unsigned differences = 0;
    for (unsigned row = 0; row < 16; ++row)
        differences += memcmp(digits + 26 * row, y + (298 + row) * STRIDE + 633, 26) != 0;
    assert(differences > 0);
    speed_sign_restore(&sign);
    check_picture(0);

    speed_sign_apply(&sign, &surface, 0);
    check_picture(0);
    surface.width = 800;
    surface.height = 480;
    speed_sign_apply(&sign, &surface, 80);
    check_picture(0);
    surface.width = WIDTH;
    surface.height = HEIGHT;
    surface.stride[2] = 100;
    speed_sign_apply(&sign, &surface, 80);
    speed_sign_restore(&sign);
    check_picture(0);

    test_warning_states();
    test_warning_nv12();
    puts("AID10 speed sign bounds, changes, and clean canvas verified");
    return 0;
}
