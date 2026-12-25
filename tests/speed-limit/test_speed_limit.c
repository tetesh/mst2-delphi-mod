#include "speed_limit.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 420, HEIGHT = 260, STRIDE = 432, RADIUS = 30 };

struct fixture {
    uint8_t y[STRIDE * HEIGHT];
    uint8_t uv[STRIDE * HEIGHT / 2];
};

struct events {
    int values[12];
    unsigned count;
};

/* Deliberately pixelated test lettering rendered independently of OCR. */
static const char *const mock_digits[10][7] = {
    {".###.", "##.##", "##.##", "##.##", "##.##", "##.##", ".###."},
    {".##", "###", ".##", ".##", ".##", ".##", ".##"},
    {".###.", "##.##", "...##", "..##.", ".##..", "##...", "#####"},
    {"####.", "...##", "...##", ".###.", "...##", "...##", "####."},
    {"..###", ".####", ".#.##", "##.##", "#####", "...##", "...##"},
    {"#####", "##...", "##...", "####.", "...##", "##.##", ".###."},
    {"..###", ".##..", "##...", "####.", "##.##", "##.##", ".###."},
    {"#####", "...##", "...##", "..##.", "..##.", ".##..", ".##.."},
    {".###.", "##.##", "##.##", ".###.", "##.##", "##.##", ".###."},
    {".###.", "##.##", "##.##", ".####", "...##", "..##.", "###.."},
};

static void reset_fixture(struct fixture *f)
{
    memset(f->y, 84, sizeof(f->y));
    memset(f->uv, 128, sizeof(f->uv));
}

static struct speed_limit_nv12 frame(const struct fixture *f)
{
    return (struct speed_limit_nv12){
        f->y, f->uv, sizeof(f->y), sizeof(f->uv), STRIDE, STRIDE, WIDTH, HEIGHT,
        SPEED_LIMIT_BT601_LIMITED
    };
}

static void disc(struct fixture *f, int cx, int cy, int r, int red_border, int shade)
{
    for (int dy = -r; dy <= r; ++dy) {
        for (int dx = -r; dx <= r; ++dx) {
            int distance = dx * dx + dy * dy;
            if (distance > r * r)
                continue;
            int x = cx + dx;
            int y = cy + dy;
            if (red_border && distance >= (r - 5) * (r - 5)) {
                f->y[y * STRIDE + x] = 82;
                f->uv[y / 2 * STRIDE + (x & ~1)] = 90;
                f->uv[y / 2 * STRIDE + (x & ~1) + 1] = 240;
            } else {
                f->y[y * STRIDE + x] = (uint8_t)shade;
            }
        }
    }
}

static void number(struct fixture *f, int cx, int cy, int value, uint8_t ink)
{
    char digits[4];
    unsigned count = (unsigned)snprintf(digits, sizeof(digits), "%d", value);
    int width = 0;
    for (unsigned i = 0; i < count; ++i)
        width += (int)strlen(mock_digits[digits[i] - '0'][0]) * 3;
    width += ((int)count - 1) * 2;
    int x0 = cx - width / 2;
    int y0 = cy - 10;

    for (unsigned i = 0; i < count; ++i) {
        const char *const *glyph = mock_digits[digits[i] - '0'];
        for (int y = 0; y < 21; ++y) {
            for (int x = 0; glyph[y / 3][x / 3]; ++x) {
                if (glyph[y / 3][x / 3] == '#')
                    f->y[(y0 + y) * STRIDE + x0 + x] = ink;
            }
        }
        x0 += (int)strlen(glyph[0]) * 3 + 2;
    }
}

static void widget(struct fixture *f, int x, int y, int current, int limit, bool day)
{
    int sibling = x - 58;
    disc(f, sibling, y, RADIUS, 0, day ? 232 : 29);
    number(f, sibling, y, current, day ? 24 : 231);
    disc(f, x, y, RADIUS, 1, 232);
    number(f, x, y, limit, 24);
}

static void warning_disc(struct fixture *f, int x, int y, int limit)
{
    disc(f, x, y, RADIUS, 0, 82);
    if (limit >= 0)
        number(f, x, y, limit, 231);

    /* Average red and neutral chroma over each NV12 cell, including glyph edges. */
    for (int cy = (y - RADIUS) & ~1; cy <= y + RADIUS; cy += 2) {
        for (int cx = (x - RADIUS) & ~1; cx <= x + RADIUS; cx += 2) {
            unsigned red = 0;
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    int sx = cx + dx - x;
                    int sy = cy + dy - y;
                    if (sx * sx + sy * sy <= RADIUS * RADIUS &&
                        f->y[(cy + dy) * STRIDE + cx + dx] == 82)
                        ++red;
                }
            }
            f->uv[cy / 2 * STRIDE + cx] = (uint8_t)((90 * red + 128 * (4 - red)) / 4);
            f->uv[cy / 2 * STRIDE + cx + 1] = (uint8_t)((240 * red + 128 * (4 - red)) / 4);
        }
    }
}

static void warning_widget(struct fixture *f, int x, int y, int current, int limit, bool day)
{
    int sibling = x - 58;
    disc(f, sibling, y, RADIUS, 0, day ? 232 : 29);
    number(f, sibling, y, current, day ? 24 : 231);
    warning_disc(f, x, y, limit);
}

static void expect_read(const struct fixture *f, int expected)
{
    struct speed_limit_nv12 input = frame(f);
    int reading = -1;
    if (expected) {
        assert(speed_limit_detect(&input, &reading));
        assert(reading == expected);
    } else {
        assert(!speed_limit_detect(&input, &reading));
    }
}

static void test_recognition(void)
{
    struct fixture f;

    reset_fixture(&f);
    warning_widget(&f, 282, 91, 83, 80, false);
    expect_read(&f, 80);

    reset_fixture(&f);
    widget(&f, 104, 35, 11, 80, false);
    expect_read(&f, 80);

    reset_fixture(&f);
    widget(&f, 360, 221, 35, 60, true);
    expect_read(&f, 60);
    widget(&f, 105, 37, 11, 80, false);
    expect_read(&f, 0);

    reset_fixture(&f);
    widget(&f, 215, 136, 8, 110, false);
    disc(&f, 369, 38, RADIUS, 1, 232);
    number(&f, 369, 38, 40, 24);
    expect_read(&f, 110);

    reset_fixture(&f);
    disc(&f, 131, 167, RADIUS, 1, 232);
    number(&f, 131, 167, 80, 24);
    expect_read(&f, 0);

    reset_fixture(&f);
    widget(&f, 282, 91, 11, 80, false);
    for (int y = 0; y < HEIGHT / 2; ++y)
        memset(&f.uv[y * STRIDE], 128, STRIDE);
    expect_read(&f, 0);

    reset_fixture(&f);
    widget(&f, 282, 91, 11, 80, false);
    for (int y = 30; y <= 36; ++y)
        memset(&f.uv[y * STRIDE + 270], 128, 24);
    expect_read(&f, 0);

    struct speed_limit_nv12 input = frame(&f);
    int value;
    input.uv_size = 1;
    assert(!speed_limit_detect(&input, &value));
    input = frame(&f);
    input.width -= 1;
    assert(!speed_limit_detect(&input, &value));
}

static void expect_sign(const struct fixture *f, int expected, bool expected_red)
{
    struct speed_limit_nv12 input = frame(f);
    int reading = -1;
    bool red = !expected_red;
    expect_read(f, expected);
    if (expected) {
        assert(speed_limit_detect_sign(&input, &reading, &red));
        assert(reading == expected && red == expected_red);
    } else {
        assert(!speed_limit_detect_sign(&input, &reading, &red));
        assert(reading == -1 && red == !expected_red);
    }
}

static void test_warning(void)
{
    struct fixture f;

    /* Color follows the app's sign even when the adjacent number suggests
     * otherwise. Exercise all three states for the same limit and location. */
    reset_fixture(&f);
    widget(&f, 282, 91, 83, 80, false);
    expect_sign(&f, 80, false);
    reset_fixture(&f);
    warning_widget(&f, 282, 91, 73, 80, false);
    expect_sign(&f, 80, true);
    reset_fixture(&f);
    widget(&f, 282, 91, 84, 80, false);
    expect_sign(&f, 80, false);

    reset_fixture(&f);
    warning_widget(&f, 360, 221, 35, 60, true);
    expect_sign(&f, 60, true);
    reset_fixture(&f);
    warning_widget(&f, 215, 136, 8, 110, false);
    expect_sign(&f, 110, true);

    /* A three-digit glyph can cross the palette sample circle. NV12
     * chroma and circle-center parity must not turn it into a missing sign. */
    static const int wide_limits[] = {100, 120, 130, 150, 160};
    for (unsigned i = 0; i < sizeof(wide_limits) / sizeof(*wide_limits); ++i) {
        for (int y = 90; y <= 91; ++y) {
            for (int day = 0; day <= 1; ++day) {
                reset_fixture(&f);
                warning_widget(&f, 283, y, 11, wide_limits[i], day != 0);
                expect_sign(&f, wide_limits[i], true);
            }
        }
    }

    /* A red disc without the adjacent current-speed widget is irrelevant. */
    reset_fixture(&f);
    warning_disc(&f, 282, 91, 80);
    expect_sign(&f, 0, false);

    /* A paired red disc still needs legible white digits in range. */
    reset_fixture(&f);
    warning_widget(&f, 282, 91, 11, -1, false);
    expect_sign(&f, 0, false);
    number(&f, 282, 91, 80, 24);
    expect_sign(&f, 0, false);
    reset_fixture(&f);
    warning_widget(&f, 282, 91, 11, 170, false);
    expect_sign(&f, 0, false);

    /* Two paired widgets are ambiguous even if both show the same number. */
    reset_fixture(&f);
    warning_widget(&f, 360, 221, 35, 80, true);
    widget(&f, 105, 37, 11, 80, false);
    expect_sign(&f, 0, false);

    /* Preserve the red-sector continuity check for the filled face. */
    reset_fixture(&f);
    warning_widget(&f, 282, 91, 11, 80, false);
    for (int y = 30; y <= 36; ++y)
        memset(&f.uv[y * STRIDE + 270], 128, 24);
    expect_sign(&f, 0, false);
}

static void record(void *context, int kmh)
{
    struct events *events = context;
    assert(events->count < sizeof(events->values) / sizeof(events->values[0]));
    events->values[events->count++] = kmh;
}

static void step(struct speed_limit_reader *reader, uint64_t session_id, uint64_t now_ms,
                 const struct speed_limit_sample *sample)
{
    speed_limit_reader_step(reader, SPEED_LIMIT_SOURCE_PRIMARY_AA_KMH,
                            session_id, now_ms, sample);
}

static void test_reader(void)
{
    struct fixture f;
    struct speed_limit_reader reader;
    struct events events = {0};
    reset_fixture(&f);
    struct speed_limit_sample sample = {frame(&f), 1, 0};
    speed_limit_reader_init(&reader, record, &events);

    widget(&f, 313, 184, 11, 80, false);
    speed_limit_reader_step(&reader, SPEED_LIMIT_SOURCE_UNKNOWN, 10, 0, &sample);
    assert(events.count == 0);

    /* A red sign alone is insufficient even on the main AA stream. */
    reset_fixture(&f);
    disc(&f, 313, 184, RADIUS, 1, 232);
    number(&f, 313, 184, 80, 24);
    step(&reader, 10, 0, &sample);
    assert(events.count == 0);

    widget(&f, 313, 184, 11, 80, false);
    sample.frame_id = 2;
    sample.captured_ms = 1000;
    step(&reader, 10, 1000, &sample);
    assert(events.count == 1 && events.values[0] == 80);

    reset_fixture(&f);
    sample.frame_id = 3;
    sample.captured_ms = 2000;
    step(&reader, 10, 1500, NULL);
    step(&reader, 10, 2000, &sample);
    assert(events.count == 1);
    sample.frame_id = 4;
    sample.captured_ms = 3000;
    step(&reader, 10, 3000, &sample);
    assert(events.count == 2 && events.values[1] == 0);

    widget(&f, 150, 69, 35, 60, true);
    sample.frame_id = 5;
    sample.captured_ms = 4000;
    step(&reader, 10, 4000, &sample);
    assert(events.count == 3 && events.values[2] == 60);

    reset_fixture(&f);
    widget(&f, 320, 175, 11, 80, false);
    sample.frame_id = 6;
    sample.captured_ms = 5000;
    step(&reader, 10, 5000, &sample);
    assert(events.count == 4 && events.values[3] == 80);

    step(&reader, 10, 6000, NULL);
    assert(events.count == 4);
    sample.captured_ms = 7000;
    step(&reader, 10, 7000, &sample);
    assert(events.count == 5 && events.values[4] == 0);

    sample.frame_id = 7;
    sample.captured_ms = 6999;
    step(&reader, 10, 8000, &sample);
    assert(events.count == 5);
    sample.captured_ms = 9000;
    step(&reader, 10, 9000, &sample);
    assert(events.count == 6 && events.values[5] == 80);

    step(&reader, 11, 9100, NULL);
    assert(events.count == 7 && events.values[6] == 0);
    sample.frame_id = 1;
    sample.captured_ms = 9200;
    step(&reader, 11, 9200, &sample);
    assert(events.count == 7);
    sample.captured_ms = 10100;
    step(&reader, 11, 10100, &sample);
    assert(events.count == 8 && events.values[7] == 80);
    speed_limit_reader_step(&reader, SPEED_LIMIT_SOURCE_UNKNOWN, 11, 10200, &sample);
    assert(events.count == 9 && events.values[8] == 0);
}

static void test_raw_frame(const char *arg_width, const char *arg_height,
                           const char *path, const char *expected)
{
    unsigned width = (unsigned)strtoul(arg_width, NULL, 10);
    unsigned height = (unsigned)strtoul(arg_height, NULL, 10);
    assert(width > 0 && width <= 4096 && height > 0 && height <= 2160);
    size_t y_size = (size_t)width * height;
    size_t uv_size = y_size / 2;
    uint8_t *pixels = malloc(y_size + uv_size);
    FILE *fd = fopen(path, "rb");
    assert(pixels && fd);
    assert(fread(pixels, 1, y_size + uv_size, fd) == y_size + uv_size);
    assert(fgetc(fd) == EOF && !ferror(fd));
    fclose(fd);

    struct speed_limit_nv12 input = {
        pixels, pixels + y_size, y_size, uv_size, width, width, width, height,
        SPEED_LIMIT_BT601_LIMITED
    };
    int expected_kmh = atoi(expected);
    int reading = 0;
    if (speed_limit_detect(&input, &reading))
        assert(reading > 0);
    printf("%s: %d km/h\n", path, reading);
    assert(reading == expected_kmh);

    struct speed_limit_reader reader;
    struct events events = {0};
    struct speed_limit_sample sample = {input, 1, 0};
    speed_limit_reader_init(&reader, record, &events);
    step(&reader, 1, 0, &sample);
    if (expected_kmh) {
        assert(events.count == 1 && events.values[0] == expected_kmh);
        /* Remove the whole widget while continuing to supply fresh frames. */
        memset(pixels, 84, y_size);
        memset(pixels + y_size, 128, uv_size);
        sample.frame_id = 2;
        sample.captured_ms = 1000;
        step(&reader, 1, 1000, &sample);
        assert(events.count == 1);
        sample.frame_id = 3;
        sample.captured_ms = 2000;
        step(&reader, 1, 2000, &sample);
        assert(events.count == 2 && events.values[1] == 0);
    } else {
        assert(events.count == 0);
    }
    free(pixels);
}

int main(int argc, char **argv)
{
    test_recognition();
    test_warning();
    test_reader();
    assert((argc - 1) % 4 == 0);
    for (int i = 1; i < argc; i += 4)
        test_raw_frame(argv[i], argv[i + 1], argv[i + 2], argv[i + 3]);
    puts("speed limit tests passed");
    return 0;
}
