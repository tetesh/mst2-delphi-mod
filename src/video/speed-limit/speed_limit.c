#include "speed_limit.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum {
    /* At 28 px, 4:2:0 and thresholding can erase a counter of an 8. */
    MIN_DIAMETER = 32,
    MAX_DIAMETER = 90,
    MAX_WIDTH = 4096,
    MAX_HEIGHT = 2160,
    SAMPLE_INTERVAL_MS = 1000,
    MAX_SAMPLE_AGE_MS = 1000,
    POINTS = 24,
    GLYPH_WIDTH = 70,
    GLYPH_HEIGHT = 48,
    MASK_WIDTH = 7,
    MASK_HEIGHT = 11,
};

struct bounds {
    int left;
    int top;
    int right;
    int bottom;
};

struct circle {
    double x;
    double y;
    double radius;
};

struct rgb {
    int r;
    int g;
    int b;
};

struct digit_template {
    unsigned digit;
    int aspect;
    unsigned holes;
    int hole_y[2];
    char mask[MASK_HEIGHT][MASK_WIDTH + 1];
};

/* Numeric silhouettes with width and enclosed-counter positions as safeguards. */
static const struct digit_template digit_templates[] = {
    {0, 68, 1, {50}, {"..###..", ".#####.", "##...##", "##...##", "##...##",
        "##...##", "##...##", "##...##", "##...##", ".#####.", "..###.."}},
    {1, 50, 0, {0}, {"...####", ".######", "###.###", "....###", "....###",
        "....###", "....###", "....###", "....###", "....###", "....###"}},
    {1, 42, 0, {0}, {"..#####", "#######", "#######", "..#####", "..#####",
        "..#####", "..#####", "..#####", "..#####", "..#####", "..#####"}},
    {1, 55, 0, {0}, {"..###..", ".####..", "#####..", "..###..", "..###..",
        "..###..", "..###..", "..###..", "..###..", "..###..", "#######"}},
    {2, 67, 0, {0}, {"..###..", ".#####.", "##...##", ".....##", "....##.",
        "...##..", "..##...", ".##....", "##.....", "#######", "#######"}},
    {3, 67, 0, {0}, {".####..", "######.", ".....##", ".....##", "...###.",
        "...###.", ".....##", ".....##", "#....##", "######.", ".####.."}},
    {4, 70, 1, {49}, {"...###.", "...###.", "..####.", "..#.##.", ".##.##.",
        ".#..##.", "##..##.", "#######", "#######", "....##.", "....##."}},
    {4, 70, 0, {0}, {"..##...", "..##...", ".##....", ".##.##.", "##..##.",
        "##..##.", "##..##.", "#######", "#######", "....##.", "....##."}},
    {5, 65, 0, {0}, {"#######", "#######", "##.....", "##.....", "######.",
        "######.", ".....##", ".....##", "##...##", ".#####.", "..###.."}},
    {6, 66, 1, {69}, {"..####.", ".#####.", "###....", "##.....", "######.",
        "#######", "##...##", "##...##", "##...##", ".#####.", "..###.."}},
    {7, 67, 0, {0}, {"#######", "#######", ".....##", "....##.", "....##.",
        "...##..", "...##..", "..##...", "..##...", ".##....", ".##...."}},
    {8, 67, 2, {23, 72}, {"..###..", ".#####.", "##...##", "##...##", ".#####.",
        "..###..", ".#####.", "##...##", "##...##", ".#####.", "..###.."}},
    {8, 72, 2, {25, 74}, {"..###..", ".#####.", "###.###", "###.###", ".#####.",
        "..###..", ".#####.", "###.###", "###.###", ".#####.", "..###.."}},
    {9, 66, 1, {26}, {"..###..", ".#####.", "##...##", "##...##", "##...##",
        ".######", "..#####", ".....##", "....###", ".#####.", ".####.."}},
};

static bool fits(size_t size, size_t stride, unsigned width, unsigned rows)
{
    return stride >= width && size >= width && (size - width) / stride >= rows - 1;
}

static bool valid_frame(const struct speed_limit_nv12 *f)
{
    return f && f->y && f->uv && f->width >= MIN_DIAMETER &&
           f->height >= MIN_DIAMETER && f->width <= MAX_WIDTH &&
           f->height <= MAX_HEIGHT && !(f->width & 1u) && !(f->height & 1u) &&
           (f->color == SPEED_LIMIT_BT601_LIMITED || f->color == SPEED_LIMIT_BT709_LIMITED) &&
           fits(f->y_size, f->y_stride, f->width, f->height) &&
           fits(f->uv_size, f->uv_stride, f->width, f->height / 2);
}

static int clamp_color(int value)
{
    return value < 0 ? 0 : (value > 255 ? 255 : value);
}

static struct rgb from_nv12(enum speed_limit_color color, uint8_t y, uint8_t u, uint8_t v)
{
    int luma = 298 * ((int)y - 16);
    int cb = (int)u - 128;
    int cr = (int)v - 128;
    int red = 409 * cr;
    int green = -100 * cb - 208 * cr;
    int blue = 516 * cb;
    if (color == SPEED_LIMIT_BT709_LIMITED) {
        red = 459 * cr;
        green = -55 * cb - 136 * cr;
        blue = 541 * cb;
    }
    return (struct rgb){
        clamp_color((luma + red + 128) / 256),
        clamp_color((luma + green + 128) / 256),
        clamp_color((luma + blue + 128) / 256),
    };
}

static struct rgb pixel(const struct speed_limit_nv12 *f, int x, int y)
{
    const uint8_t *uv = f->uv + (size_t)(y / 2) * f->uv_stride + (x & ~1);
    return from_nv12(f->color, f->y[(size_t)y * f->y_stride + x], uv[0], uv[1]);
}

static int lowest(struct rgb c)
{
    int low = c.r < c.g ? c.r : c.g;
    return low < c.b ? low : c.b;
}

static int highest(struct rgb c)
{
    int high = c.r > c.g ? c.r : c.g;
    return high > c.b ? high : c.b;
}

static bool is_red(struct rgb c)
{
    return c.r >= 140 && c.r - c.g >= 44 && c.r - c.b >= 39 && abs(c.g - c.b) <= 68;
}

static bool is_light(struct rgb c)
{
    return lowest(c) >= 174 && highest(c) - lowest(c) <= 48;
}

static bool is_dark(struct rgb c)
{
    return highest(c) <= 59 && highest(c) - lowest(c) <= 28;
}

static void red_mask(const struct speed_limit_nv12 *f, uint8_t *mask)
{
    for (unsigned y = 0; y < f->height; y += 2) {
        const uint8_t *uv = f->uv + (size_t)(y / 2) * f->uv_stride;
        const uint8_t *line = f->y + (size_t)y * f->y_stride;
        for (unsigned x = 0; x < f->width; x += 2) {
            bool red = uv[x + 1] >= 144 &&
                (is_red(from_nv12(f->color, line[x], uv[x], uv[x + 1])) ||
                 is_red(from_nv12(f->color, line[x + 1], uv[x], uv[x + 1])) ||
                 is_red(from_nv12(f->color, line[f->y_stride + x], uv[x], uv[x + 1])) ||
                 is_red(from_nv12(f->color, line[f->y_stride + x + 1], uv[x], uv[x + 1])));
            *mask++ = red;
        }
    }
}

static void visit(uint8_t *mask, uint32_t *queue, unsigned *tail, unsigned at)
{
    if (mask[at]) {
        mask[at] = 0;
        queue[(*tail)++] = at;
    }
}

static unsigned component(uint8_t *mask, uint32_t *queue, int width, int height,
                          unsigned first, struct bounds *b)
{
    int x0 = (int)(first % (unsigned)width);
    int y0 = (int)(first / (unsigned)width);
    *b = (struct bounds){x0, y0, x0, y0};
    unsigned tail = 0;
    visit(mask, queue, &tail, first);
    for (unsigned head = 0; head < tail; ++head) {
        unsigned at = queue[head];
        int x = (int)(at % (unsigned)width);
        int y = (int)(at / (unsigned)width);
        if (x < b->left)
            b->left = x;
        if (x > b->right)
            b->right = x;
        if (y < b->top)
            b->top = y;
        if (y > b->bottom)
            b->bottom = y;

        if (x > 0)
            visit(mask, queue, &tail, at - 1);
        if (x + 1 < width)
            visit(mask, queue, &tail, at + 1);
        if (y > 0)
            visit(mask, queue, &tail, at - (unsigned)width);
        if (y + 1 < height)
            visit(mask, queue, &tail, at + (unsigned)width);
    }
    return tail;
}

static int round_coordinate(double value)
{
    return (int)(value >= 0 ? value + 0.5 : value - 0.5);
}

static struct rgb ring_pixel(const struct speed_limit_nv12 *f,
                             struct circle c, double scale, int point)
{
    static const int cosine[POINTS] = {
        1024, 989, 887, 724, 512, 265, 0, -265, -512, -724, -887, -989,
        -1024, -989, -887, -724, -512, -265, 0, 265, 512, 724, 887, 989,
    };
    double scale_radius = scale * c.radius / 1024.0;
    int x = round_coordinate(c.x + cosine[point] * scale_radius);
    int y = round_coordinate(c.y + cosine[(point + 18) % POINTS] * scale_radius);
    return pixel(f, x, y);
}

/* Measure the vertical position of enclosed counters in the original glyph. */
static unsigned glyph_holes(const uint8_t *ink, int width, int height, int holes[2])
{
    uint8_t seen[GLYPH_WIDTH * GLYPH_HEIGHT] = {0};
    uint16_t queue[GLYPH_WIDTH * GLYPH_HEIGHT];
    unsigned count = 0;
    int size = width * height;
    for (int i = 0; i < size; ++i)
        seen[i] = ink[(i / width) * GLYPH_WIDTH + i % width];

    for (int i = 0; i < size; ++i) {
        if (seen[i])
            continue;
        unsigned tail = 1;
        unsigned sum_y = 0;
        bool enclosed = true;
        seen[i] = 1;
        queue[0] = (uint16_t)i;
        for (unsigned head = 0; head < tail; ++head) {
            int at = queue[head];
            int x = at % width;
            int y = at / width;
            if (x == 0 || y == 0 || x + 1 == width || y + 1 == height)
                enclosed = false;
            sum_y += (unsigned)y;

            const int neighbors[4] = {
                x > 0 ? at - 1 : at,
                x + 1 < width ? at + 1 : at,
                y > 0 ? at - width : at,
                y + 1 < height ? at + width : at,
            };
            for (unsigned j = 0; j < 4; ++j) {
                int next = neighbors[j];
                if (!seen[next]) {
                    seen[next] = 1;
                    queue[tail++] = (uint16_t)next;
                }
            }
        }
        if (enclosed && tail >= 2 && tail * 60 >= (unsigned)size) {
            if (count == 2)
                return 3;
            holes[count++] = (int)(sum_y * 100 / (tail * (unsigned)height));
        }
    }
    if (count == 2 && holes[0] > holes[1]) {
        int swap = holes[0];
        holes[0] = holes[1];
        holes[1] = swap;
    }
    return count;
}

static int classify_digit(const uint8_t *ink, int width, int height, int max_error)
{
    int holes[2] = {0, 0};
    unsigned hole_count = glyph_holes(ink, width, height, holes);
    if (hole_count > 2)
        return -1;

    uint8_t mask[MASK_HEIGHT][MASK_WIDTH];
    for (int y = 0; y < MASK_HEIGHT; ++y) {
        for (int x = 0; x < MASK_WIDTH; ++x) {
            int src_x = (2 * x + 1) * width / (2 * MASK_WIDTH);
            int src_y = (2 * y + 1) * height / (2 * MASK_HEIGHT);
            mask[y][x] = ink[src_y * GLYPH_WIDTH + src_x];
        }
    }

    int errors[10];
    for (int i = 0; i < 10; ++i)
        errors[i] = INT_MAX;
    int aspect = width * 100 / height;
    for (unsigned i = 0; i < sizeof(digit_templates) / sizeof(digit_templates[0]); ++i) {
        const struct digit_template *t = &digit_templates[i];
        if (t->holes != hole_count)
            continue;
        int mismatch = 0;
        for (int y = 0; y < MASK_HEIGHT; ++y) {
            for (int x = 0; x < MASK_WIDTH; ++x)
                mismatch += mask[y][x] != (t->mask[y][x] == '#');
        }
        int error = mismatch * 1000 / (MASK_WIDTH * MASK_HEIGHT) + abs(t->aspect - aspect) * 4;
        for (unsigned hole = 0; hole < hole_count; ++hole)
            error += abs(t->hole_y[hole] - holes[hole]) * 4;
        if (error < errors[t->digit])
            errors[t->digit] = error;
    }

    int best = -1;
    int first_error = INT_MAX;
    int second_error = INT_MAX;
    for (int i = 0; i < 10; ++i) {
        if (errors[i] < first_error) {
            second_error = first_error;
            first_error = errors[i];
            best = i;
        } else if (errors[i] < second_error) {
            second_error = errors[i];
        }
    }
    return best >= 0 && first_error <= max_error && second_error - first_error >= 50
           ? best : -1;
}

static int read_number(const struct speed_limit_nv12 *f, struct circle c, bool dark_ink,
                       int min_value, int max_value, int max_error)
{
    int left = (int)(c.x - 0.77 * c.radius) + 1;
    int top = (int)(c.y - 0.52 * c.radius) + 1;
    int width = (int)(c.x + 0.77 * c.radius) - left + 1;
    int height = (int)(c.y + 0.52 * c.radius) - top + 1;
    uint8_t ink[GLYPH_HEIGHT * GLYPH_WIDTH];
    bool occupied[GLYPH_WIDTH] = {false};

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double dx = (left + x - c.x) / c.radius;
            double dy = (top + y - c.y) / c.radius;
            bool drawn = false;
            if (dx * dx + dy * dy < 0.77 * 0.77) {
                struct rgb shade = pixel(f, left + x, top + y);
                drawn = dark_ink ? highest(shade) <= 140 : lowest(shade) >= 153;
            }
            ink[y * GLYPH_WIDTH + x] = drawn;
            occupied[x] |= drawn;
        }
    }
    if (occupied[0] || occupied[width - 1])
        return -1;

    int number = 0;
    int count = 0;
    int min_top = height;
    int min_bottom = height;
    int max_top = -1;
    int max_bottom = -1;
    for (int x = 1; x < width - 1;) {
        if (!occupied[x]) {
            ++x;
            continue;
        }
        int start = x;
        while (occupied[x])
            ++x;
        int first = height;
        int last = -1;
        for (int y = 0; y < height; ++y) {
            for (int col = start; col < x; ++col) {
                if (ink[y * GLYPH_WIDTH + col]) {
                    if (y < first)
                        first = y;
                    last = y;
                    break;
                }
            }
        }
        if (++count > 3 || first <= 0 || last >= height - 1 ||
            last - first + 1 < c.radius * 0.45)
            return -1;
        int digit = classify_digit(&ink[first * GLYPH_WIDTH + start], x - start,
                                   last - first + 1, max_error);
        if (digit < 0 || (count > 1 && number == 0))
            return -1;
        number = 10 * number + digit;
        if (first < min_top)
            min_top = first;
        if (first > max_top)
            max_top = first;
        if (last < min_bottom)
            min_bottom = last;
        if (last > max_bottom)
            max_bottom = last;
    }
    if (count == 0 || max_top - min_top > c.radius * 0.19 ||
        max_bottom - min_bottom > c.radius * 0.19 || number < min_value || number > max_value)
        return -1;
    return number;
}

static bool has_speed_widget(const struct speed_limit_nv12 *f, struct circle sign, bool *warning)
{
    int red = 0;
    int center_light = 0;
    int center_red = 0;
    int outside_glyph_red = 0;
    int red_run_gap = 0;
    for (int i = 0; i < POINTS; ++i) {
        bool red_here = is_red(ring_pixel(f, sign, 0.74, i)) ||
            is_red(ring_pixel(f, sign, 0.87, i)) ||
            is_red(ring_pixel(f, sign, 0.96, i));
        red += red_here;
        if (!red_here)
            red_run_gap |= 1 << i;
        struct rgb center = ring_pixel(f, sign, 0.63, i);
        center_light += is_light(center);
        center_red += is_red(center);
        /* These ten upper/lower sectors are at |dy| >= .545R, outside
         * the number's .52R reading box. They distinguish red fill when
         * wide white digits intersect the remaining palette samples. */
        if ((i >= 4 && i <= 8) || (i >= 16 && i <= 20))
            outside_glyph_red += is_red(center);
    }
    /* Reject two adjacent missing sectors, including across angle zero. */
    int next_gap = (red_run_gap >> 1) | ((red_run_gap & 1) << (POINTS - 1));
    bool normal_face = center_light >= 16;
    bool warning_face = center_red >= 16 ||
        (center_red >= 12 && outside_glyph_red >= 9);
    if (red < 21 || normal_face == warning_face || (red_run_gap & next_gap))
        return false;

    static const double offsets[] = {1.73, 1.90, 2.08};
    for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        struct circle sibling = sign;
        sibling.x -= sibling.radius * offsets[i];
        if (sibling.x - sibling.radius < 0)
            continue;
        int light = 0;
        int dark = 0;
        for (int point = 0; point < POINTS; ++point) {
            struct rgb shade = ring_pixel(f, sibling, 0.67, point);
            light += is_light(shade);
            dark += is_dark(shade);
        }
        if ((light >= 19 || dark >= 19) &&
            read_number(f, sibling, light > dark, 0, 299, 320) >= 0) {
            *warning = warning_face;
            return true;
        }
    }
    return false;
}

bool speed_limit_detect_sign(const struct speed_limit_nv12 *f, int *kmh, bool *red)
{
    if (!kmh || !red || !valid_frame(f))
        return false;

    int width = (int)(f->width / 2);
    int height = (int)(f->height / 2);
    unsigned cells = (unsigned)(width * height);
    uint8_t *mask = malloc(cells);
    uint32_t *queue = malloc((size_t)cells * sizeof(*queue));
    bool paired = false;
    bool reading_red = false;
    int reading = -1;
    if (!mask || !queue)
        goto exit;

    red_mask(f, mask);
    for (unsigned at = 0; at < cells; ++at) {
        if (!mask[at])
            continue;
        struct bounds b;
        unsigned count = component(mask, queue, width, height, at, &b);
        int w = b.right - b.left + 1;
        int h = b.bottom - b.top + 1;
        int shorter = w < h ? w : h;
        int longer = w > h ? w : h;
        if (2 * shorter < MIN_DIAMETER || 2 * longer > MAX_DIAMETER ||
            shorter * 100 < longer * 81 || count * 9 < (unsigned)(w * h) ||
            b.left <= 0 || b.top <= 0 || b.right + 1 >= width || b.bottom + 1 >= height)
            continue;

        struct circle c = {b.left + b.right + 0.5, b.top + b.bottom + 0.5, shorter};
        bool warning;
        if (!has_speed_widget(f, c, &warning))
            continue;
        if (paired) {
            reading = -1;
            break;
        }
        paired = true;
        reading = read_number(f, c, !warning, 5, 160, 280);
        reading_red = warning;
    }

exit:
    free(queue);
    free(mask);
    if (reading < 0)
        return false;
    *kmh = reading;
    *red = reading_red;
    return true;
}

bool speed_limit_detect(const struct speed_limit_nv12 *f, int *kmh)
{
    bool red;
    return speed_limit_detect_sign(f, kmh, &red);
}

static void publish(struct speed_limit_reader *reader, int kmh)
{
    if (reader->displayed_kmh == kmh)
        return;
    reader->displayed_kmh = kmh;
    if (reader->sink)
        reader->sink(reader->context, kmh);
}

void speed_limit_reader_init(struct speed_limit_reader *reader,
                             speed_limit_sink sink, void *context)
{
    *reader = (struct speed_limit_reader){.sink = sink, .context = context};
}

static bool fresh_sample(struct speed_limit_reader *reader,
                         uint64_t now_ms, const struct speed_limit_sample *sample)
{
    if (!sample || sample->captured_ms > now_ms ||
        now_ms - sample->captured_ms >= MAX_SAMPLE_AGE_MS ||
        (reader->has_frame && (sample->frame_id <= reader->last_frame_id ||
                               sample->captured_ms <= reader->last_capture_ms)))
        return false;
    reader->last_frame_id = sample->frame_id;
    reader->last_capture_ms = sample->captured_ms;
    reader->has_frame = true;
    return true;
}

void speed_limit_reader_step(struct speed_limit_reader *reader,
                             enum speed_limit_source source, uint64_t session_id,
                             uint64_t now_ms, const struct speed_limit_sample *sample)
{
    if (reader->has_context && now_ms < reader->last_step_ms) {
        publish(reader, 0);
        return;
    }
    if (!reader->has_context || reader->source != source || reader->session_id != session_id) {
        reader->source = source;
        reader->session_id = session_id;
        reader->has_context = true;
        reader->has_frame = false;
        reader->has_scan = false;
        reader->misses = 0;
        publish(reader, 0);
    }
    reader->last_step_ms = now_ms;

    if (source != SPEED_LIMIT_SOURCE_PRIMARY_AA_KMH ||
        (reader->has_scan && now_ms - reader->last_scan_ms < SAMPLE_INTERVAL_MS))
        return;
    reader->last_scan_ms = now_ms;
    reader->has_scan = true;

    int kmh;
    if (fresh_sample(reader, now_ms, sample) && speed_limit_detect(&sample->frame, &kmh)) {
        reader->misses = 0;
        publish(reader, kmh);
    } else if (reader->misses < 2 && ++reader->misses == 2) {
        publish(reader, 0);
    }
}
