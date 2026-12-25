#include "speed_sign.h"

#include <string.h>

enum {
    FRAME_WIDTH = 1010, FRAME_HEIGHT = 376,
    CENTER_X = 646, CENTER_Y = 306,
    LEFT = CENTER_X - SPEED_SIGN_SIZE / 2,
    TOP = CENTER_Y - SPEED_SIGN_SIZE / 2,
    LUMA_TILE = SPEED_SIGN_SIZE * SPEED_SIGN_SIZE,
    FACE_DIAMETER = SPEED_SIGN_SIZE - 8,
    SAMPLE_GRID = 4, SAMPLES = SAMPLE_GRID * SAMPLE_GRID,
    PIXEL_UNITS = 2 * SAMPLE_GRID,
    GLYPH_WIDTH = 60, GLYPH_HEIGHT = 100,
    MAX_STROKES = 24,
};

_Static_assert(LEFT >= 0 && LEFT + SPEED_SIGN_SIZE <= FRAME_WIDTH &&
               TOP >= 0 && TOP + SPEED_SIGN_SIZE <= FRAME_HEIGHT &&
               (LEFT | TOP | SPEED_SIGN_SIZE) % 2 == 0, "I420 tile bounds and alignment");

struct point { int x, y; };
struct path { const struct point *points; unsigned count; };

/* Original numeral strokes, in a 60×100 design box. Rendering with round caps
 * and joins keeps the small numerals legible without a font dependency. */
static const struct point zero[] = {
    {30, 0}, {18, 3}, {9, 12}, {4, 25}, {2, 43}, {2, 57}, {4, 75}, {9, 88},
    {18, 97}, {30, 100}, {42, 97}, {51, 88}, {56, 75}, {58, 57}, {58, 43},
    {56, 25}, {51, 12}, {42, 3}, {30, 0},
};
static const struct point one[] = {{10, 20}, {31, 0}, {31, 100}};
static const struct point one_base[] = {{10, 100}, {52, 100}};
static const struct point two[] = {
    {4, 20}, {12, 7}, {24, 1}, {37, 0}, {49, 6}, {56, 18}, {56, 31},
    {50, 44}, {39, 57}, {3, 100}, {58, 100},
};
static const struct point three[] = {
    {7, 9}, {19, 2}, {32, 0}, {46, 4}, {54, 15}, {55, 27}, {50, 39},
    {39, 47}, {24, 49}, {39, 49}, {51, 56}, {57, 68}, {57, 80}, {51, 91},
    {39, 98}, {25, 100}, {12, 97}, {3, 91},
};
static const struct point four[] = {{43, 0}, {3, 66}, {58, 66}};
static const struct point four_stem[] = {{45, 0}, {45, 100}};
static const struct point five[] = {
    {54, 0}, {11, 0}, {5, 44}, {18, 39}, {31, 38}, {44, 42}, {54, 52},
    {58, 65}, {57, 79}, {51, 90}, {39, 97}, {25, 100}, {11, 97}, {3, 91},
};
static const struct point six[] = {
    {51, 7}, {41, 1}, {28, 0}, {17, 5}, {9, 15}, {4, 29}, {2, 49}, {2, 67},
    {6, 82}, {15, 94}, {28, 100}, {40, 98}, {51, 90}, {57, 78}, {58, 64},
    {51, 52}, {40, 44}, {26, 43}, {13, 48}, {3, 59},
};
static const struct point seven[] = {{3, 0}, {57, 0}, {18, 100}};
static const struct point eight_top[] = {
    {30, 47}, {17, 44}, {8, 34}, {7, 20}, {12, 8}, {23, 1}, {37, 1},
    {48, 8}, {53, 20}, {52, 34}, {43, 44}, {30, 47},
};
static const struct point eight_bottom[] = {
    {30, 47}, {15, 50}, {5, 60}, {2, 75}, {7, 89}, {17, 97}, {30, 100},
    {43, 97}, {53, 89}, {58, 75}, {55, 60}, {45, 50}, {30, 47},
};
static const struct point nine[] = {
    {8, 93}, {19, 99}, {31, 100}, {43, 95}, {51, 85}, {56, 71}, {58, 51},
    {58, 33}, {54, 18}, {45, 6}, {32, 0}, {20, 2}, {9, 10}, {3, 22}, {2, 36},
    {8, 48}, {20, 56}, {34, 57}, {47, 52}, {57, 41},
};

#define PATH(points) {points, sizeof(points) / sizeof(*points)}
static const struct path numerals[10][2] = {
    {PATH(zero), {0}}, {PATH(one), PATH(one_base)}, {PATH(two), {0}}, {PATH(three), {0}},
    {PATH(four), PATH(four_stem)}, {PATH(five), {0}}, {PATH(six), {0}}, {PATH(seven), {0}},
    {PATH(eight_top), PATH(eight_bottom)}, {PATH(nine), {0}},
};
#undef PATH

struct stroke { int x, y, dx, dy, length_squared; };

static int square(int value)
{
    return value * value;
}

static int inside_stroke(const struct stroke *s, int x, int y, int radius_squared)
{
    int sx = x - s->x, sy = y - s->y;
    int dot = sx * s->dx + sy * s->dy;
    if (dot <= 0)
        return square(sx) + square(sy) <= radius_squared;
    if (dot >= s->length_squared)
        return square(sx - s->dx) + square(sy - s->dy) <= radius_squared;
    return square(sx * s->dy - sy * s->dx) <= radius_squared * s->length_squared;
}

static struct point scale_point(struct point p, unsigned width, unsigned height)
{
    return (struct point){p.x * (int)width * PIXEL_UNITS / GLYPH_WIDTH,
                          p.y * (int)height * PIXEL_UNITS / GLYPH_HEIGHT};
}

static void paint_digit(uint8_t *tile, uint8_t *glyph, unsigned luma,
                        unsigned value, unsigned left, unsigned top,
                        unsigned width, unsigned height, int radius)
{
    struct stroke strokes[MAX_STROKES];
    unsigned count = 0;
    for (unsigned contour = 0; contour < 2; ++contour) {
        struct path path = numerals[value][contour];
        for (unsigned i = 1; i < path.count; ++i) {
            if (count == MAX_STROKES)
                return;
            struct point a = scale_point(path.points[i - 1], width, height);
            struct point b = scale_point(path.points[i], width, height);
            int dx = b.x - a.x, dy = b.y - a.y;
            strokes[count++] = (struct stroke){a.x, a.y, dx, dy, square(dx) + square(dy)};
        }
    }

    int margin = (radius + PIXEL_UNITS - 1) / PIXEL_UNITS;
    int radius_squared = square(radius);
    for (int row = -margin; row < (int)height + margin; ++row) {
        for (int col = -margin; col < (int)width + margin; ++col) {
            unsigned ink = 0;
            for (int sy = 1; sy < PIXEL_UNITS; sy += 2) {
                for (int sx = 1; sx < PIXEL_UNITS; sx += 2) {
                    int x = col * PIXEL_UNITS + sx, y = row * PIXEL_UNITS + sy;
                    for (unsigned s = 0; s < count; ++s) {
                        if (inside_stroke(&strokes[s], x, y, radius_squared)) {
                            ++ink;
                            break;
                        }
                    }
                }
            }
            unsigned at = ((int)top + row) * SPEED_SIGN_SIZE + (int)left + col;
            uint8_t *pixel = tile + at;
            *pixel = (uint8_t)((luma * ink + *pixel * (SAMPLES - ink) + SAMPLES / 2) / SAMPLES);
            if (glyph && ink > glyph[at]) glyph[at] = (uint8_t)ink;
        }
    }
}

static size_t tile_offset(unsigned plane)
{
    return plane ? LUMA_TILE + (plane - 1) * (LUMA_TILE / 4) : 0;
}

static void paint_digits(uint8_t *tile, uint8_t *glyph, unsigned kmh, unsigned red)
{
    unsigned digits = kmh >= 100 ? 3 : kmh >= 10 ? 2 : 1;
    /* The two-digit number occupies about half the sign width and a third
     * of its height. Compact three-digit limits keep room inside the ring. */
    unsigned width = digits == 3 ? 7 : 8;
    unsigned height = 11;
    unsigned advance = width + (digits == 3 ? 2 : 3);
    unsigned left = (SPEED_SIGN_SIZE - (digits - 1) * advance - width) / 2;
    unsigned top = (SPEED_SIGN_SIZE - height) / 2;
    int radius = digits == 3 ? 7 : 10;
    for (unsigned index = digits; index; --index, kmh /= 10) {
        unsigned x = left + (index - 1) * advance;
        paint_digit(tile, glyph, red ? 235u : 24u, kmh % 10, x, top, width, height, radius);
    }
}

static void make_tile(struct speed_sign *sign, unsigned kmh, unsigned red)
{
    /* Limited-range YUV. U/V are neutral on the white face and dark digits. */
    static const uint8_t rim[] = {102, 108, 210};
    static const uint8_t face[] = {235, 128, 128};
    uint8_t glyph[LUMA_TILE] = {0};
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        unsigned size = SPEED_SIGN_SIZE >> shift;
        uint8_t *tile = sign->tile + tile_offset(plane);
        uint8_t *coverage = sign->coverage + tile_offset(plane);
        int outer = SPEED_SIGN_SIZE * SAMPLE_GRID, inner = FACE_DIAMETER * SAMPLE_GRID;
        for (unsigned row = 0; row < size; ++row) {
            struct speed_sign_span span = {0};
            for (unsigned col = 0; col < size; ++col) {
                unsigned opaque = 0, white = 0;
                for (unsigned sy = 1; sy < PIXEL_UNITS; sy += 2) {
                    int dy = (int)((row * PIXEL_UNITS + sy) << shift) - outer;
                    for (unsigned sx = 1; sx < PIXEL_UNITS; sx += 2) {
                        int dx = (int)((col * PIXEL_UNITS + sx) << shift) - outer;
                        int distance = square(dx) + square(dy);
                        opaque += distance < square(outer);
                        white += distance < square(inner);
                    }
                }
                unsigned i = row * size + col;
                coverage[i] = (uint8_t)opaque;
                tile[i] = 0;
                if (!opaque)
                    continue;
                if (!span.width)
                    span.left = (uint8_t)col;
                ++span.width;
                tile[i] = (uint8_t)(((red ? rim[plane] : face[plane]) * white +
                                     rim[plane] * (opaque - white) +
                                     opaque / 2) / opaque);
            }
            sign->spans[shift][row] = span;
        }
    }
    paint_digits(sign->tile, red ? glyph : NULL, kmh, red);
    if (red) {
        /* White glyphs need neutral chroma, not just brighter Y on a red
         * background. Average their coverage over each 4:2:0 sample. */
        for (unsigned row = 0; row < SPEED_SIGN_SIZE / 2; ++row) {
            for (unsigned col = 0; col < SPEED_SIGN_SIZE / 2; ++col) {
                unsigned at = 2 * row * SPEED_SIGN_SIZE + 2 * col;
                unsigned ink = glyph[at] + glyph[at + 1] +
                    glyph[at + SPEED_SIGN_SIZE] + glyph[at + SPEED_SIGN_SIZE + 1];
                for (unsigned plane = 1; plane < 3; ++plane) {
                    uint8_t *pixel = sign->tile + tile_offset(plane) +
                        row * (SPEED_SIGN_SIZE / 2) + col;
                    *pixel = (uint8_t)((128u * ink + *pixel * (4 * SAMPLES - ink) +
                                        2 * SAMPLES) / (4 * SAMPLES));
                }
            }
        }
    }
    sign->cached_kmh = kmh;
    sign->cached_red = red;
}

static uint8_t blend_edge(uint8_t sign, uint8_t map, uint8_t coverage)
{
    return (uint8_t)((sign * coverage + map * (SAMPLES - coverage) + SAMPLES / 2) / SAMPLES);
}

static void copy_tile(struct speed_sign *sign, int restore)
{
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        unsigned size = SPEED_SIGN_SIZE >> shift;
        size_t pitch = sign->surface.stride[plane];
        unsigned step = shift && sign->surface.interleaved_chroma ? 2 : 1;
        uint8_t *row = sign->surface.pixels[plane] + (TOP >> shift) * pitch + (LEFT >> shift) * step;
        size_t offset = tile_offset(plane);
        for (unsigned y = 0; y < size; ++y, row += pitch, offset += size) {
            struct speed_sign_span span = sign->spans[shift][y];
            uint8_t *pixels = row + span.left * step;
            uint8_t *saved = sign->saved + offset + span.left;
            if (step == 2) {
                const uint8_t *tile = sign->tile + offset + span.left;
                const uint8_t *coverage = sign->coverage + offset + span.left;
                for (unsigned x = 0; x < span.width; ++x) {
                    if (restore) {
                        pixels[2 * x] = saved[x];
                    } else {
                        saved[x] = pixels[2 * x];
                        pixels[2 * x] = blend_edge(tile[x], saved[x], coverage[x]);
                    }
                }
            } else if (restore) {
                memcpy(pixels, saved, span.width);
            } else {
                memcpy(saved, pixels, span.width);
                const uint8_t *tile = sign->tile + offset + span.left;
                const uint8_t *coverage = sign->coverage + offset + span.left;
                unsigned left = 0, right = span.width;
                while (left < right && coverage[left] < SAMPLES) {
                    pixels[left] = blend_edge(tile[left], saved[left], coverage[left]);
                    ++left;
                }
                while (left < right && coverage[right - 1] < SAMPLES) {
                    --right;
                    pixels[right] = blend_edge(tile[right], saved[right], coverage[right]);
                }
                memcpy(pixels + left, tile + left, right - left);
            }
        }
    }
}

void speed_sign_apply(struct speed_sign *sign, const struct speed_sign_surface *surface,
                      unsigned kmh)
{
    speed_sign_apply_state(sign, surface, kmh, 0);
}

void speed_sign_apply_state(struct speed_sign *sign, const struct speed_sign_surface *surface,
                            unsigned kmh, unsigned red)
{
    if (sign->applied || red > 1 || kmh < 5 || kmh > 160 ||
        surface->width != FRAME_WIDTH || surface->height != FRAME_HEIGHT)
        return;
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        size_t width = (unsigned)FRAME_WIDTH >> shift;
        size_t height = (unsigned)FRAME_HEIGHT >> shift;
        if (shift && surface->interleaved_chroma)
            width *= 2;
        if (!surface->pixels[plane] || surface->stride[plane] < width ||
            surface->stride[plane] > SIZE_MAX / height)
            return;
    }
    if (sign->cached_kmh != kmh || sign->cached_red != red)
        make_tile(sign, kmh, red);
    sign->surface = *surface;
    copy_tile(sign, 0);
    sign->applied = 1;
}

void speed_sign_restore(struct speed_sign *sign)
{
    if (!sign->applied)
        return;
    copy_tile(sign, 1);
    sign->applied = 0;
}

void speed_sign_bake(struct speed_sign *sign, const struct speed_sign_surface *surface,
                     unsigned kmh)
{
    speed_sign_bake_state(sign, surface, kmh, 0);
}

void speed_sign_bake_state(struct speed_sign *sign, const struct speed_sign_surface *surface,
                           unsigned kmh, unsigned red)
{
    if (sign->applied)
        return;
    speed_sign_apply_state(sign, surface, kmh, red);
    sign->applied = 0;
}
