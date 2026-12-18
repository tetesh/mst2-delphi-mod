#include "widget_render.h"

#include <stdio.h>
#include <string.h>

enum {
    PANEL_WIDTH = AID_WIDGET_PANEL_WIDTH, PANEL_HEIGHT = AID_WIDGET_PANEL_HEIGHT,
    LEFT_TEXT = 88, RIGHT_TEXT = PANEL_WIDTH - LEFT_TEXT, TEXT_WIDTH = 128,
    LEFT_ICON = 108, RIGHT_ICON = PANEL_WIDTH - LEFT_ICON, ICON_Y = 194,
    MAX_LINES = 3, TEXT_CENTER_Y = 53, LABEL_GAP = 6,
    WHITE = 228, LABEL = 204, MUTED = 178
};

struct widget_glyph {
    uint16_t code, offset;
    uint8_t width, height, advance;
    int8_t left, top;
};

struct widget_font {
    const struct widget_glyph *glyphs;
    const uint8_t *bitmap;
    unsigned count, line_height;
};

#include "widget_font.inc"

struct panel {
    uint8_t (*y)[PANEL_WIDTH];
    uint8_t (*uv)[PANEL_WIDTH];
};
struct rgb { int r, g, b; };
struct yuv { uint8_t y, u, v; };

static struct yuv convert(struct rgb pixel)
{
    /* BT.601 limited-range NV12, matching the encoder canvas. */
    return (struct yuv){
        16 + (66 * pixel.r + 129 * pixel.g + 25 * pixel.b + 128) / 256,
        (32768 - 38 * pixel.r - 74 * pixel.g + 112 * pixel.b + 128) / 256,
        (32768 + 112 * pixel.r - 94 * pixel.g - 18 * pixel.b + 128) / 256
    };
}

static void background(struct panel out, struct aid_widget_tint tint)
{
    for (unsigned y = 0; y < PANEL_HEIGHT; ++y) {
        const int fade = (int)(PANEL_HEIGHT - 1 - y);
        const struct yuv color = convert((struct rgb){
            24 + (24 + tint.red) * fade / (PANEL_HEIGHT - 1),
            23 + (19 + tint.green) * fade / (PANEL_HEIGHT - 1),
            30 + (19 + tint.blue) * fade / (PANEL_HEIGHT - 1)
        });
        memset(out.y[y], color.y, PANEL_WIDTH);
        if (y & 1u)
            continue;
        for (unsigned x = 0; x < PANEL_WIDTH; x += 2) {
            out.uv[y / 2][x] = color.u;
            out.uv[y / 2][x + 1] = color.v;
        }
    }
}

static int constrain(int delta)
{
    return delta < -4 ? -4 : delta > 4 ? 4 : delta;
}

struct aid_widget_tint aid_widget_cover_tint(const struct aid_widget_media *media)
{
    if (!media || !media->track_present || !media->has_cover)
        return (struct aid_widget_tint){0};

    enum { STEP = 8, COUNT = AID_WIDGET_COVER / STEP * (AID_WIDGET_COVER / STEP) };
    _Static_assert(AID_WIDGET_COVER % STEP == 0, "palette sample count");
    unsigned red = 0, green = 0, blue = 0;
    for (unsigned y = STEP / 2; y < AID_WIDGET_COVER; y += STEP) {
        for (unsigned x = STEP / 2; x < AID_WIDGET_COVER; x += STEP) {
            const uint8_t *pixel = media->cover + 3 * (y * AID_WIDGET_COVER + x);
            red += pixel[0];
            green += pixel[1];
            blue += pixel[2];
        }
    }

    /* Only chroma nudges the bounded, dark background. Bright white album
     * artwork must never brighten the panels or lower text contrast. */
    int gray = (int)((red + green + blue) / (3u * COUNT));
    return (struct aid_widget_tint){
        constrain(((int)(red / COUNT) - gray) / 12),
        constrain(((int)(green / COUNT) - gray) / 12),
        constrain(((int)(blue / COUNT) - gray) / 12)
    };
}

static void paint(struct panel out, int x, int y, unsigned value, unsigned alpha)
{
    if ((unsigned)x >= PANEL_WIDTH || (unsigned)y >= PANEL_HEIGHT)
        return;
    unsigned base = out.y[y][x];
    out.y[y][x] = (uint8_t)((base * (16u - alpha) + value * alpha + 8u) / 16u);
}

static uint16_t next_codepoint(const uint8_t **at, const uint8_t *end)
{
    uint8_t byte = *(*at)++;
    if (byte < 0x80)
        return byte;

    unsigned length, value, minimum;
    if (byte >= 0xc2 && byte <= 0xdf) {
        length = 1; value = byte & 31u; minimum = 0x80;
    } else if (byte >= 0xe0 && byte <= 0xef) {
        length = 2; value = byte & 15u; minimum = 0x800;
    } else if (byte >= 0xf0 && byte <= 0xf4) {
        length = 3; value = byte & 7u; minimum = 0x10000;
    } else {
        return 0xfffd;
    }

    for (unsigned i = 0; i < length; ++i) {
        if (*at == end || (**at & 0xc0u) != 0x80u)
            return 0xfffd;
        value = (value << 6) | (*(*at)++ & 63u);
    }
    if (value < minimum || value > 0xffffu || (value >= 0xd800u && value <= 0xdfffu))
        return 0xfffd;
    return (uint16_t)value;
}

static int space(uint16_t code)
{
    return code <= 0x20 || code == 0x7f || code == 0xa0 ||
           (code >= 0x2000 && code <= 0x200b) || code == 0x2028 || code == 0x2029;
}

static const struct widget_glyph *lookup(const struct widget_font *font, uint16_t code)
{
    unsigned first = 0, last = font->count;
    while (first < last) {
        unsigned mid = first + (last - first) / 2u;
        uint16_t value = font->glyphs[mid].code;
        if (value == code)
            return &font->glyphs[mid];
        if (value < code)
            first = mid + 1;
        else
            last = mid;
    }
    return &font->glyphs[font->count - 1];
}

struct text {
    const struct widget_glyph **glyph;
    unsigned count, capacity;
};

static void text_input(struct text *out, const struct widget_font *font, const char *input)
{
    out->count = 0;
    size_t bytes = 0;
    while (bytes < AID_WIDGET_TEXT_MAX && input[bytes])
        ++bytes;
    const uint8_t *p = (const uint8_t *)input, *end = p + bytes;
    const struct widget_glyph *gap = lookup(font, ' ');
    while (p < end && out->count < out->capacity) {
        uint16_t code = next_codepoint(&p, end);
        if (space(code)) {
            if (out->count && out->glyph[out->count - 1] != gap)
                out->glyph[out->count++] = gap;
        } else {
            out->glyph[out->count++] = lookup(font, code);
        }
    }
    if (out->count && out->glyph[out->count - 1] == gap)
        --out->count;
}

struct line { unsigned start, end, advance; };

static unsigned layout(const struct text *text, struct line lines[MAX_LINES],
                       unsigned max_lines, unsigned width)
{
    unsigned first = 0, count = 0;
    while (first < text->count) {
        if (count == max_lines)
            return max_lines + 1;
        unsigned end = first, last_space = first;
        unsigned advance = 0, advance_before_space = 0;
        while (end < text->count) {
            const struct widget_glyph *glyph = text->glyph[end];
            if (glyph->code == ' ') {
                last_space = end;
                advance_before_space = advance;
            }
            unsigned next = advance + glyph->advance;
            if (next > width && end > first)
                break;
            advance = next;
            ++end;
        }
        if (count + 1 < max_lines && end < text->count && last_space > first) {
            end = last_space;
            advance = advance_before_space;
        }
        lines[count++] = (struct line){first, end, advance};
        first = end;
        while (first < text->count && text->glyph[first]->code == ' ')
            ++first;
    }
    return count;
}

static void draw_glyph(struct panel out, const struct widget_font *font,
                       const struct widget_glyph *glyph, int pen, int baseline,
                       unsigned color)
{
    const int left = pen + glyph->left;
    const int top = baseline - glyph->top;
    const uint8_t *data = font->bitmap + glyph->offset;
    for (unsigned y = 0; y < glyph->height; ++y) {
        for (unsigned x = 0; x < glyph->width; ++x) {
            unsigned offset = y * glyph->width + x;
            unsigned alpha = (data[offset / 2] >> ((offset & 1u) * 4u)) & 15u;
            if (alpha)
                paint(out, left + (int)x, top + (int)y, color, alpha + 1u);
        }
    }
}

static void draw_line(struct panel out, const struct widget_font *font, const struct text *text,
                      struct line line, int x, int baseline, unsigned color)
{
    int pen = x - (int)line.advance / 2;
    for (unsigned i = line.start; i < line.end; ++i) {
        const struct widget_glyph *glyph = text->glyph[i];
        draw_glyph(out, font, glyph, pen, baseline, color);
        pen += glyph->advance;
    }
}

struct ink_bounds { int top, bottom; };

static void include_line_ink(struct ink_bounds *bounds, const struct text *text,
                             struct line line, int baseline)
{
    for (unsigned i = line.start; i < line.end; ++i) {
        const struct widget_glyph *glyph = text->glyph[i];
        if (!glyph->height)
            continue;
        int top = baseline - glyph->top;
        int bottom = top + glyph->height;
        if (top < bounds->top)
            bounds->top = top;
        if (bottom > bounds->bottom)
            bounds->bottom = bottom;
    }
}

static int centered_baseline(struct ink_bounds bounds, int center)
{
    return center - (bounds.top + bounds.bottom) / 2;
}

static int text_block(struct panel out, const struct widget_font *font, const char *input,
                      int x, int anchor, int center, unsigned max_lines, unsigned color)
{
    const struct widget_glyph *glyphs[AID_WIDGET_TEXT_MAX];
    struct text text = {.glyph = glyphs, .capacity = AID_WIDGET_TEXT_MAX};
    struct line lines[MAX_LINES];
    text_input(&text, font, input);
    unsigned count = layout(&text, lines, max_lines, TEXT_WIDTH);
    if (!count)
        return 0;
    if (count > max_lines) {
        /* Retain the atlas size. Ellipsize only when the last line is full. */
        const struct widget_glyph *ellipsis = lookup(font, 0x2026);
        struct line *last = &lines[max_lines - 1];
        while (last->end > last->start &&
               (last->advance + ellipsis->advance > TEXT_WIDTH || text.glyph[last->end - 1]->code == ' '))
            last->advance -= text.glyph[--last->end]->advance;
        text.glyph[last->end++] = ellipsis;
        last->advance += ellipsis->advance;
        count = max_lines;
    }
    struct ink_bounds bounds = {PANEL_HEIGHT, -PANEL_HEIGHT};
    int line_height = (int)font->line_height;
    for (unsigned i = 0; i < count; ++i)
        include_line_ink(&bounds, &text, lines[i], (int)i * line_height);

    /* Place neighbouring blocks by the drawn glyphs, including descenders. */
    int baseline = center ? centered_baseline(bounds, anchor) : anchor - bounds.top;
    for (unsigned i = 0; i < count; ++i)
        draw_line(out, font, &text, lines[i], x, baseline + (int)i * line_height, color);
    return baseline + bounds.bottom;
}

static int route_distance(struct panel out, int meters)
{
    char distance[24], unit[8];
    if (meters < 1000)
        meters = meters < 10 ? 10 : (meters + 5) / 10 * 10;
    if (meters >= 1000 && meters < 10000) {
        int tenths = (meters + 50) / 100;
        snprintf(distance, sizeof(distance), "%d,%d", tenths / 10, tenths % 10);
        memcpy(unit, "км", sizeof("км"));
    } else if (meters >= 10000) {
        snprintf(distance, sizeof(distance), "%d", meters / 1000);
        memcpy(unit, "км", sizeof("км"));
    } else {
        snprintf(distance, sizeof(distance), "%d", meters);
        memcpy(unit, "м", sizeof("м"));
    }

    const struct widget_glyph *digits[24], *letters[8];
    struct text number = {.glyph = digits, .capacity = sizeof(digits) / sizeof(*digits)};
    struct text suffix = {.glyph = letters, .capacity = sizeof(letters) / sizeof(*letters)};
    text_input(&suffix, &widget_medium, unit);
    struct line lines[MAX_LINES];
    (void)layout(&suffix, lines, 1, TEXT_WIDTH);
    const struct line suffix_line = lines[0];
    static const struct widget_font *const sizes[] = {
        &widget_large_digits, &widget_medium_digits, &widget_small_digits, &widget_tiny_digits
    };
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(*sizes); ++i) {
        const struct widget_font *font = sizes[i];
        text_input(&number, font, distance);
        if (layout(&number, lines, 1, TEXT_WIDTH) != 1)
            continue;
        const struct line number_line = lines[0];
        const int number_width = (int)number_line.advance;
        const int total = number_width + (int)suffix_line.advance + 6;
        if (total > TEXT_WIDTH)
            continue;
        const int start = LEFT_TEXT - total / 2;
        struct ink_bounds bounds = {PANEL_HEIGHT, -PANEL_HEIGHT};
        include_line_ink(&bounds, &number, number_line, 0);
        include_line_ink(&bounds, &suffix, suffix_line, 0);
        const int baseline = centered_baseline(bounds, TEXT_CENTER_Y);
        draw_line(out, font, &number, number_line, start + number_width / 2, baseline, WHITE);
        draw_line(out, &widget_medium, &suffix, suffix_line,
                  start + number_width + 6 + (int)suffix_line.advance / 2, baseline, LABEL);
        return baseline + bounds.bottom;
    }
    return 0;
}

struct point { int x, y; };

static const struct point turn[] = {
    {9, 86}, {9, 43}, {10, 36}, {13, 30}, {17, 25}, {22, 21}, {28, 18},
    {35, 17}, {63, 17}, {63, 7}, {64, 7}, {88, 26}, {64, 46}, {63, 46},
    {63, 35}, {35, 35}, {31, 36}, {28, 39}, {27, 43}, {27, 86}
};
static const struct point slight[] = {
    {12, 86}, {12, 56}, {13, 50}, {16, 45}, {20, 41}, {55, 17}, {49, 8},
    {50, 7}, {84, 7}, {85, 8}, {73, 42}, {72, 42}, {65, 33}, {32, 55},
    {29, 59}, {28, 63}, {28, 86}
};
static const struct point sharp[] = {
    {10, 86}, {10, 35}, {11, 29}, {14, 24}, {18, 20}, {23, 18}, {28, 17},
    {34, 18}, {39, 20}, {67, 39}, {73, 30}, {74, 30}, {89, 64}, {88, 65},
    {52, 65}, {51, 64}, {58, 54}, {34, 37}, {30, 35}, {28, 35}, {26, 39}, {26, 86}
};
static const struct point uturn[] = {
    {10, 84}, {10, 36}, {13, 23}, {20, 13}, {30, 8}, {56, 8}, {67, 12},
    {75, 20}, {79, 33}, {79, 57}, {89, 57}, {70, 81}, {50, 57}, {61, 57}, {61, 34},
    {58, 28}, {53, 25}, {33, 25}, {28, 28}, {26, 34}, {26, 84}
};
static const struct point straight[] = {
    {40, 84}, {40, 38}, {24, 38}, {48, 10}, {72, 38}, {56, 38}, {56, 84}
};
/* Three counterclockwise arcs with integrated arrowheads, in the same
 * 96-pixel grid as the other maneuvers. */
static const struct point roundabout_arrows[][21] = {
    {{80, 22}, {73, 16}, {65, 11}, {57, 8}, {48, 7}, {39, 8}, {31, 11},
     {23, 15}, {20, 11}, {16, 26}, {31, 26}, {28, 22}, {34, 18}, {41, 16},
     {48, 15}, {55, 16}, {62, 18}, {68, 22}, {73, 27}, {76, 28}, {80, 25}},
    {{9, 34}, {7, 42}, {7, 52}, {9, 60}, {12, 69}, {17, 76}, {24, 82},
     {32, 86}, {30, 91}, {45, 87}, {37, 73}, {35, 78}, {29, 75}, {24, 70},
     {20, 64}, {17, 58}, {15, 51}, {16, 43}, {17, 37}, {17, 33}, {12, 31}},
    {{55, 89}, {63, 86}, {72, 82}, {78, 76}, {84, 69}, {87, 61}, {89, 52},
     {89, 43}, {94, 42}, {83, 32}, {75, 45}, {81, 44}, {81, 51}, {79, 58},
     {76, 64}, {72, 70}, {67, 75}, {60, 78}, {54, 80}, {51, 82}, {52, 88}}
};
static const struct point destination_pin[] = {
    {48, 9}, {58, 11}, {67, 17}, {73, 25}, {75, 35}, {74, 44}, {69, 54},
    {48, 84}, {27, 54}, {22, 44}, {21, 35}, {23, 25}, {29, 17}, {38, 11}
};

enum { ICON_SIZE = 96, ICON_EDGE_MAX = 24, SUBPIXEL = 16, ARROW_SAMPLES = 4 };

static unsigned scan_intersections(const struct point *points, unsigned count,
                                   int y, int intersections[ICON_EDGE_MAX])
{
    unsigned used = 0;
    for (unsigned i = 0, j = count - 1; i < count; j = i++) {
        const int yi = points[i].y * SUBPIXEL, yj = points[j].y * SUBPIXEL;
        if ((yi > y) == (yj > y))
            continue;
        const int xi = points[i].x * SUBPIXEL, xj = points[j].x * SUBPIXEL;
        const int hit = xi + (xj - xi) * (y - yi) / (yj - yi);
        unsigned at = used++;
        while (at && intersections[at - 1] > hit) {
            intersections[at] = intersections[at - 1];
            --at;
        }
        intersections[at] = hit;
    }
    return used;
}

static void polygon(struct panel out, const struct point *points, unsigned count,
                    int flip, unsigned color)
{
    if (count < 3 || count > ICON_EDGE_MAX)
        return;

    const int left = LEFT_ICON - ICON_SIZE / 2, top = ICON_Y - ICON_SIZE / 2;
    for (int y = 0; y < ICON_SIZE; ++y) {
        uint8_t coverage[ICON_SIZE] = {0};
        const int stride = SUBPIXEL / ARROW_SAMPLES;
        for (int dy = stride / 2; dy < SUBPIXEL; dy += stride) {
            int intersections[ICON_EDGE_MAX];
            unsigned hits = scan_intersections(points, count, y * SUBPIXEL + dy, intersections);
            for (unsigned i = 1; i < hits; i += 2) {
                int begin = intersections[i - 1], end = intersections[i];
                int x = begin / SUBPIXEL;
                for (; x < ICON_SIZE && x * SUBPIXEL < end; ++x) {
                    for (int dx = stride / 2; dx < SUBPIXEL; dx += stride) {
                        int sample = x * SUBPIXEL + dx;
                        coverage[x] += sample >= begin && sample < end;
                    }
                }
            }
        }
        for (int x = 0; x < ICON_SIZE; ++x)
            if (coverage[x])
                paint(out, left + (flip ? ICON_SIZE - 1 - x : x), top + y, color, coverage[x]);
    }
}

static int squared(int value) { return value * value; }

static void disc_mark(struct panel out, int x, int y, int radius, int stroke,
                      unsigned color, int grooves)
{
    int inner = radius - stroke;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            unsigned hits = 0;
            for (int sy = -1; sy <= 1; sy += 2)
                for (int sx = -1; sx <= 1; sx += 2) {
                    int px = dx * 4 + sx, py = dy * 4 + sy;
                    int d = squared(px) + squared(py);
                    int sweep = (px < 0 && py <= -8) || (px > 8 && py >= 0);
                    hits += d <= squared(radius * 4) && (inner <= 0 || d >= squared(inner * 4)) &&
                            (!grooves || sweep);
                }
            if (hits)
                paint(out, x + dx, y + dy, color, hits * 4);
        }
    }
}

static void ring(struct panel out, int x, int y, int radius, int stroke, unsigned color)
{
    disc_mark(out, x, y, radius, stroke, color, 0);
}

static void route_icon(struct panel out, const struct aid_widget_route *route)
{
    const struct point *path = NULL;
    unsigned count = 0;
    int flip = route->side == 1;
    switch (route->event) {
    case 1: case 2: case 14: case 16: case 17:
        path = straight; count = sizeof(straight) / sizeof(*straight); break;
    case 3: case 7: case 8: case 9: case 10:
        path = slight; count = sizeof(slight) / sizeof(*slight); break;
    case 4:
        path = turn; count = sizeof(turn) / sizeof(*turn); break;
    case 5:
        path = sharp; count = sizeof(sharp) / sizeof(*sharp); break;
    case 6:
        path = uturn; count = sizeof(uturn) / sizeof(*uturn); break;
    case 11: case 12: case 13:
        for (size_t i = 0; i < sizeof(roundabout_arrows) / sizeof(roundabout_arrows[0]); ++i)
            polygon(out, roundabout_arrows[i], sizeof(roundabout_arrows[i]) / sizeof(struct point), 0, WHITE);
        if (route->number >= 1 && route->number <= 99) {
            char number[4];
            snprintf(number, sizeof(number), "%d", route->number);
            const struct widget_font *font = route->number < 10 ? &widget_large_digits : &widget_medium_digits;
            text_block(out, font, number, LEFT_ICON, ICON_Y, 1, 1, WHITE);
        }
        return;
    case 19:
        polygon(out, destination_pin, sizeof(destination_pin) / sizeof(*destination_pin), 0, WHITE);
        ring(out, LEFT_ICON, ICON_Y - 13, 9, 9, 49);
        return;
    default:
        return;
    }
    if (path == straight || route->side == 1 || route->side == 2)
        polygon(out, path, count, flip, WHITE);
}

enum { COVER_RADIUS = 12 };

static int rounded(unsigned x, unsigned y)
{
    const int edge = AID_WIDGET_COVER - COVER_RADIUS - 1;
    const int dx = x < COVER_RADIUS ? COVER_RADIUS - (int)x : (int)x > edge ? (int)x - edge : 0;
    const int dy = y < COVER_RADIUS ? COVER_RADIUS - (int)y : (int)y > edge ? (int)y - edge : 0;
    return squared(dx) + squared(dy) <= squared(COVER_RADIUS);
}

static void cover(struct panel out, const struct aid_widget_media *media)
{
    const unsigned left = RIGHT_ICON - AID_WIDGET_COVER / 2;
    const unsigned top = ICON_Y - AID_WIDGET_COVER / 2;
    _Static_assert(RIGHT_ICON + AID_WIDGET_COVER / 2 <= PANEL_WIDTH &&
                   ICON_Y + AID_WIDGET_COVER / 2 <= PANEL_HEIGHT &&
                   ((RIGHT_ICON | ICON_Y | (AID_WIDGET_COVER / 2)) & 1) == 0,
                   "cover placement and chroma alignment");
    for (unsigned y = 0; y < AID_WIDGET_COVER; y += 2) {
        for (unsigned x = 0; x < AID_WIDGET_COVER; x += 2) {
            unsigned u = 0, v = 0, kept = 0;
            for (unsigned dy = 0; dy < 2; ++dy) {
                for (unsigned dx = 0; dx < 2; ++dx) {
                    if (!rounded(x + dx, y + dy))
                        continue;
                    const uint8_t *rgb = media->cover + 3 * ((y + dy) * AID_WIDGET_COVER + x + dx);
                    struct yuv color = convert((struct rgb){rgb[0], rgb[1], rgb[2]});
                    out.y[top + y + dy][left + x + dx] = color.y;
                    u += color.u;
                    v += color.v;
                    ++kept;
                }
            }
            uint8_t *uv = &out.uv[(top + y) / 2][left + x];
            uv[0] = (uint8_t)((u + uv[0] * (4u - kept) + 2u) / 4u);
            uv[1] = (uint8_t)((v + uv[1] * (4u - kept) + 2u) / 4u);
        }
    }
}

static void sleeve(struct panel out)
{
    const int left = RIGHT_ICON - AID_WIDGET_COVER / 2;
    const int top = ICON_Y - AID_WIDGET_COVER / 2;
    enum { RADIUS = COVER_RADIUS * 4, EDGE = AID_WIDGET_COVER * 4 - RADIUS };
    for (int y = 0; y < AID_WIDGET_COVER; ++y) {
        for (int x = 0; x < AID_WIDGET_COVER; ++x) {
            unsigned fill = 0, outline = 0;
            for (int sy = 1; sy <= 3; sy += 2) {
                for (int sx = 1; sx <= 3; sx += 2) {
                    int px = x * 4 + sx, py = y * 4 + sy;
                    int dx = px < RADIUS ? RADIUS - px : px > EDGE ? px - EDGE : 0;
                    int dy = py < RADIUS ? RADIUS - py : py > EDGE ? py - EDGE : 0;
                    int d = squared(dx) + squared(dy);
                    fill += d <= squared(RADIUS - 4);
                    outline += d > squared(RADIUS - 4) && d <= squared(RADIUS);
                }
            }
            if (fill)
                paint(out, left + x, top + y, 52, fill * 2);
            if (outline)
                paint(out, left + x, top + y, 88, outline * 3);
        }
    }
    ring(out, RIGHT_ICON, ICON_Y, 31, 1, 135);
    disc_mark(out, RIGHT_ICON, ICON_Y, 21, 1, 116, 1);
    ring(out, RIGHT_ICON, ICON_Y, 10, 1, 135);
    ring(out, RIGHT_ICON, ICON_Y, 2, 2, 135);
}

void aid_widget_render_route(struct aid_widget_panels *panels,
                             const struct aid_widget_route *route,
                             struct aid_widget_tint tint)
{
    struct panel out = {panels->y[0], panels->uv[0]};
    background(out, tint);
    if (!route || !route->active) {
        int bottom = text_block(out, &widget_status, "Route guidance", LEFT_TEXT,
                                TEXT_CENTER_Y, 1, 1, LABEL);
        text_block(out, &widget_medium, "not active", LEFT_TEXT, bottom + LABEL_GAP, 0, 1, MUTED);
        return;
    }
    int bottom = route->distance_m >= 0 ? route_distance(out, route->distance_m) : 0;
    if (route->road[0]) {
        int anchor = bottom ? bottom + LABEL_GAP : TEXT_CENTER_Y;
        text_block(out, &widget_medium, route->road, LEFT_TEXT, anchor, !bottom, 2, LABEL);
    }
    route_icon(out, route);
}

void aid_widget_render_media(struct aid_widget_panels *panels,
                             const struct aid_widget_media *media,
                             struct aid_widget_tint tint)
{
    struct panel out = {panels->y[1], panels->uv[1]};
    background(out, tint);
    if (media && media->track_present) {
        int bottom = text_block(out, &widget_bold, media->title, RIGHT_TEXT,
                                TEXT_CENTER_Y, 1, 3, WHITE);
        if (media->artist[0]) {
            int has_title = bottom != 0;
            int anchor = has_title ? bottom + LABEL_GAP : TEXT_CENTER_Y;
            text_block(out, &widget_artist, media->artist, RIGHT_TEXT, anchor, !has_title, 2, LABEL);
        }
        if (media->has_cover) {
            cover(out, media);
            return;
        }
    } else {
        int bottom = text_block(out, &widget_status, "No music", RIGHT_TEXT,
                                TEXT_CENTER_Y, 1, 1, LABEL);
        text_block(out, &widget_medium, "playing", RIGHT_TEXT, bottom + LABEL_GAP, 0, 1, MUTED);
    }
    sleeve(out);
}

void aid_widget_render(struct aid_widget_panels *panels,
                       const struct aid_widget_route *route,
                       const struct aid_widget_media *media)
{
    const struct aid_widget_tint tint = aid_widget_cover_tint(media);
    aid_widget_render_route(panels, route, tint);
    aid_widget_render_media(panels, media, tint);
}
