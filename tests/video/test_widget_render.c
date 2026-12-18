#include "widget_render.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
    uint8_t before[16];
    struct aid_widget_panels panel;
    uint8_t after[16];
} guarded;
static struct aid_widget_panels idle, recorded, route_only, music_only;

static unsigned changed(const uint8_t *a, const uint8_t *b, size_t count)
{
    unsigned result = 0;
    for (size_t i = 0; i < count; ++i)
        result += a[i] != b[i];
    return result;
}

static unsigned changed_rows(const struct aid_widget_panels *a, const struct aid_widget_panels *b,
                             unsigned side, unsigned top, unsigned bottom)
{
    unsigned result = 0;
    for (unsigned y = top; y < bottom; ++y)
        result += changed(a->y[side][y], b->y[side][y], AID_WIDGET_PANEL_WIDTH);
    return result;
}

static unsigned ink_width(const struct aid_widget_panels *panels, unsigned side,
                          unsigned top, unsigned bottom)
{
    unsigned left = AID_WIDGET_PANEL_WIDTH, right = 0;
    for (unsigned y = top; y < bottom; ++y) {
        for (unsigned x = 0; x < AID_WIDGET_PANEL_WIDTH; ++x) {
            if (panels->y[side][y][x] < 160)
                continue;
            if (x < left)
                left = x;
            if (x > right)
                right = x;
        }
    }
    return left <= right ? right - left + 1 : 0;
}

struct ink_rows { int top, bottom; };

static struct ink_rows text_rows(const struct aid_widget_panels *panels,
                                  unsigned side, unsigned top, unsigned bottom)
{
    struct ink_rows rows = {(int)bottom, (int)top};
    for (unsigned y = top; y < bottom; ++y) {
        if (ink_width(panels, side, y, y + 1)) {
            if ((int)y < rows.top)
                rows.top = (int)y;
            rows.bottom = (int)y + 1;
        }
    }
    return rows;
}

static struct ink_rows following_text(const struct aid_widget_panels *full,
                                       const struct aid_widget_panels *heading, unsigned side)
{
    struct ink_rows rows = {146, 0};
    for (int y = 0; y < 146; ++y) {
        if (changed(full->y[side][y], heading->y[side][y], AID_WIDGET_PANEL_WIDTH)) {
            if (y < rows.top)
                rows.top = y;
            rows.bottom = y + 1;
        }
    }
    return rows;
}

static void guards(void)
{
    for (unsigned i = 0; i < 16; ++i)
        assert(guarded.before[i] == 0x5a && guarded.after[i] == 0xa5);
}

static void state_matrix(void)
{
    const struct aid_widget_route route = {
        .active = 1, .event = 4, .side = 2, .distance_m = 90, .road = "ул. Комарова"
    };
    struct aid_widget_media media = {
        .track_present = 1, .playing = 1, .title = "Шоссе ночью · Turn the Lights Off and Let the Night In",
        .artist = "Тёплый свет"
    };

    aid_widget_render(&idle, NULL, NULL);
    aid_widget_render(&route_only, &route, NULL);
    aid_widget_render(&music_only, NULL, &media);
    aid_widget_render(&guarded.panel, &route, &media);
    assert(memcmp(route_only.y[1], idle.y[1], sizeof(idle.y[1])) == 0);
    assert(memcmp(music_only.y[0], idle.y[0], sizeof(idle.y[0])) == 0);
    assert(memcmp(guarded.panel.y[0], route_only.y[0], sizeof(idle.y[0])) == 0);
    assert(memcmp(guarded.panel.y[1], music_only.y[1], sizeof(idle.y[1])) == 0);

    const unsigned row = 182;
    assert(changed(idle.y[0][row], route_only.y[0][row], AID_WIDGET_PANEL_WIDTH) > 5);
    assert(changed(idle.y[1][row], music_only.y[1][row], AID_WIDGET_PANEL_WIDTH) == 0);
    assert(changed(idle.y[1][56], music_only.y[1][56], AID_WIDGET_PANEL_WIDTH) > 10);

    for (unsigned i = 0; i < sizeof(media.cover); i += 3) {
        media.cover[i] = 192;
        media.cover[i + 1] = 80;
        media.cover[i + 2] = 112;
    }
    media.has_cover = 1;
    struct aid_widget_tint tint = aid_widget_cover_tint(&media);
    assert(tint.red > 0 && tint.red <= 4 && tint.green < 0 && tint.green >= -4);
    assert(tint.blue < tint.red);
    aid_widget_render(&recorded, &route, &media);
    assert(recorded.y[1][186][82] != music_only.y[1][186][82]);
    assert(recorded.uv[1][93][83] > 137);
    media.playing = 0;
    struct aid_widget_tint paused_tint = aid_widget_cover_tint(&media);
    assert(paused_tint.red == tint.red && paused_tint.green == tint.green && paused_tint.blue == tint.blue);
    aid_widget_render(&guarded.panel, &route, &media);
    assert(memcmp(&guarded.panel, &recorded, sizeof(recorded)) == 0);

    media.has_cover = 0;
    aid_widget_render(&guarded.panel, &route, &media);
    assert(memcmp(guarded.panel.y[1], music_only.y[1], sizeof(music_only.y[1])) == 0);
    media.track_present = 0;
    aid_widget_render(&guarded.panel, &route, &media);
    assert(memcmp(&guarded.panel, &route_only, sizeof(route_only)) == 0);

    aid_widget_render_route(&guarded.panel, NULL, (struct aid_widget_tint){0});
    assert(memcmp(guarded.panel.y[0], idle.y[0], sizeof(idle.y[0])) == 0);
    assert(memcmp(guarded.panel.y[1], route_only.y[1], sizeof(idle.y[1])) == 0);
    aid_widget_render_media(&guarded.panel, &media, (struct aid_widget_tint){0});
    assert(memcmp(&guarded.panel, &idle, sizeof(idle)) == 0);
    guards();
}

static void text_and_symbols(void)
{
    struct aid_widget_route route = {.active = 1, .event = 4, .side = 1, .distance_m = INT_MAX};
    aid_widget_render(&recorded, &route, NULL);
    assert(ink_width(&recorded, 0, 24, 66) > 90);
    route.side = 2;
    aid_widget_render(&guarded.panel, &route, NULL);
    assert(changed_rows(&recorded, &guarded.panel, 0, 0, 146) == 0);
    assert(changed_rows(&recorded, &guarded.panel, 0, 146, 242) > 500);
    for (unsigned y = 146; y < 242; ++y)
        for (unsigned x = 60; x < 156; ++x)
            assert(recorded.y[0][y][x] == guarded.panel.y[0][y][215 - x]);

    /* A maneuver without a distance still has its arrow and no heading. */
    route.distance_m = -1;
    aid_widget_render(&guarded.panel, &route, NULL);
    for (unsigned y = 0; y < 146; ++y)
        for (unsigned x = 1; x < AID_WIDGET_PANEL_WIDTH; ++x)
            assert(guarded.panel.y[0][y][x] == guarded.panel.y[0][y][0]);
    assert(ink_width(&guarded.panel, 0, 146, 242) > 60);

    /* Cyrillic wraps in two lines and keeps the arrow independent of the text. */
    memcpy(route.road, "улица Марселя Салимжанова", sizeof("улица Марселя Салимжанова"));
    aid_widget_render(&recorded, &route, NULL);
    assert(ink_width(&recorded, 0, 36, 54) > 85);
    assert(ink_width(&recorded, 0, 54, 72) > 75);
    assert(changed_rows(&recorded, &guarded.panel, 0, 74, AID_WIDGET_PANEL_HEIGHT) == 0);

    route.distance_m = 2800;
    route.road[0] = 0;
    struct aid_widget_media media = {
        .track_present = 1, .playing = 1, .title = "Turn the Lights Off and Let the Night In"
    };
    aid_widget_render(&recorded, &route, &media);
    const struct ink_rows left = text_rows(&recorded, 0, 0, 146);
    const struct ink_rows right = text_rows(&recorded, 1, 0, 146);
    assert(abs(left.top + left.bottom - right.top - right.bottom) <= 2);
    memcpy(route.road, "ул. Вишневского", sizeof("ул. Вишневского"));
    memcpy(media.artist, "H:dn", sizeof("H:dn"));
    aid_widget_render(&guarded.panel, &route, &media);
    const struct ink_rows street = following_text(&guarded.panel, &recorded, 0);
    const struct ink_rows artist = following_text(&guarded.panel, &recorded, 1);
    assert(street.top < street.bottom && artist.top < artist.bottom);
    assert(abs(street.top - left.bottom - (artist.top - right.bottom)) <= 2);
    assert(street.top - left.bottom >= 5 && artist.top - right.bottom >= 5);
    assert(changed_rows(&recorded, &idle, 1, 146, AID_WIDGET_PANEL_HEIGHT) == 0);

    route.distance_m = 7;
    aid_widget_render(&recorded, &route, NULL);
    route.distance_m = 10;
    aid_widget_render(&guarded.panel, &route, NULL);
    assert(memcmp(&recorded, &guarded.panel, sizeof(recorded)) == 0);
    route.distance_m = 247;
    aid_widget_render(&recorded, &route, NULL);
    route.distance_m = 250;
    aid_widget_render(&guarded.panel, &route, NULL);
    assert(memcmp(&recorded, &guarded.panel, sizeof(recorded)) == 0);
    aid_widget_render(&recorded, NULL, &media);
    const unsigned center = AID_WIDGET_PANEL_WIDTH - 108;
    assert(recorded.y[1][194][center] > recorded.y[1][194][center + 5]);
    assert(recorded.y[1][194][center - 48] > recorded.y[1][194][center - 47]);
    assert(recorded.y[1][194][center - 30] > recorded.y[1][194][center - 24]);
    assert(recorded.y[1][179][center - 14] > recorded.y[1][179][center + 14]);

    media.has_cover = 1;
    memset(media.cover, 160, sizeof(media.cover));
    aid_widget_render(&recorded, NULL, &media);
    memset(media.title, 'X', sizeof(media.title));
    for (unsigned i = 0; i < AID_WIDGET_TEXT_MAX; i += 2) {
        media.title[i] = (char)0xd0;
        media.title[i + 1] = (char)0x96;
    }
    memset(media.artist, 0xff, sizeof(media.artist));
    media.artist[AID_WIDGET_TEXT_MAX] = (char)0xe0;
    aid_widget_render(&guarded.panel, NULL, &media);
    assert(ink_width(&guarded.panel, 1, 85, 125) > 75);
    assert(changed_rows(&recorded, &guarded.panel, 1, 146, AID_WIDGET_PANEL_HEIGHT) == 0);
    memset(route.road, (char)0xc1, sizeof(route.road));
    for (route.event = -1; route.event <= 32; ++route.event) {
        route.number = route.event;
        route.side = route.event % 3;
        aid_widget_render(&guarded.panel, &route, &media);
        guards();
    }
}

static void roundabout_ring(void)
{
    struct aid_widget_route route = {.active = 1, .event = 13, .side = 2, .distance_m = 280};
    aid_widget_render(&recorded, &route, NULL);
    assert(recorded.y[0][170][80] > 160);
    assert(recorded.y[0][232][99] > 160);
    assert(recorded.y[0][187][149] > 160);
    assert(recorded.y[0][194][108] < 160);
    const int numbers[] = {1, 12, 99};
    for (unsigned i = 0; i < sizeof(numbers) / sizeof(*numbers); ++i) {
        route.number = numbers[i];
        aid_widget_render(&guarded.panel, &route, NULL);
        unsigned digit_ink = 0;
        for (unsigned y = 0; y < AID_WIDGET_PANEL_HEIGHT; ++y) {
            for (unsigned x = 0; x < AID_WIDGET_PANEL_WIDTH; ++x) {
                if (guarded.panel.y[0][y][x] == recorded.y[0][y][x])
                    continue;
                assert(x >= 88 && x < 128 && y >= 180 && y <= 208);
                ++digit_ink;
            }
        }
        assert(digit_ink > 100);
        guards();
    }
}

int main(void)
{
    memset(guarded.before, 0x5a, sizeof(guarded.before));
    memset(guarded.after, 0xa5, sizeof(guarded.after));
    state_matrix();
    text_and_symbols();
    roundabout_ring();
    puts("PASS route/media states, artwork, UTF-8, bounded raster and numbered roundabout");
    return 0;
}
