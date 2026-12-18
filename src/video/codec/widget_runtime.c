#define _POSIX_C_SOURCE 200809L
#include "widget_runtime.h"

#include "aa_debug_timing.h"
#include "r22_layout.h"
#include "widget_data.h"
#include "widget_media.h"
#include "widget_render.h"
#include "widget_route.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct aid_widget_page {
    struct aid_widget_panels panel;
    uint32_t generation;
};

struct widget_edge {
    uint8_t solid;
    uint8_t count;
    uint8_t opacity[4];
};

struct widget_outline {
    struct widget_edge outer;
    struct widget_edge inner;
};

struct aid_widget_runtime {
    /* Only the encoder pins a page. The producer owns all page writes. */
    unsigned published;
    unsigned pinned;
    unsigned stop;
    uint32_t generation;
    uint64_t boot;
    pthread_t thread;
    int running, media_ready;

    struct widget_outline luma[AID_WIDGET_PANEL_HEIGHT];
    struct widget_outline chroma[AID_WIDGET_PANEL_HEIGHT / 2];
    struct aid_widget_page pages[2];
    struct aid_widget_panels neutral;

    struct aid_widget_media_reader media_reader;
    struct aid_widget_route_reader route_reader;
    struct aid_widget_media media;
    struct aid_widget_route route;
};

_Static_assert(AID_WIDGET_PANEL_HEIGHT == R22_LAYOUT_DEST_CONTENT_HEIGHT, "widget height");
_Static_assert(2 * AID_WIDGET_PANEL_WIDTH < R22_LAYOUT_OUTPUT_WIDTH, "widget width");

enum { PIXEL = 256, OPAQUE = 16, INNER_END = AID_WIDGET_PANEL_WIDTH - 2 };

static unsigned ease(unsigned y, unsigned start, unsigned end)
{
    if (y <= start) return 0;
    if (y >= end) return PIXEL;
    unsigned t = (y - start) * PIXEL / (end - start);
    return (t * t * (3 * PIXEL - 2 * t) + PIXEL * PIXEL / 2) / (PIXEL * PIXEL);
}

static int outer_position(unsigned y)
{
    if (y < 54) {
        unsigned t = (54 - y) * PIXEL / 54;
        return (int)(44 * t * t * t / (PIXEL * PIXEL)) - PIXEL;
    }
    return -PIXEL;
}

/* Coverage for a two-pixel feather. Evaluate in luma coordinates and box
 * filter each 2x2 group for NV12 chroma, independent of edge parity. */
static int coverage(int edge, unsigned x)
{
    int amount = (edge - (int)x * PIXEL + PIXEL) / 2;
    return amount < 0 ? 0 : amount > PIXEL ? PIXEL : amount;
}

static struct widget_edge make_edge(unsigned y, unsigned step, int outer)
{
    struct widget_edge result = {0};
    const unsigned start = R22_LAYOUT_DEST_X;
    int position[2];
    for (unsigned r = 0; r < step; ++r)
        position[r] = outer ? outer_position(y + r) :
            (int)(start * PIXEL + (INNER_END - start) * ease(y + r, 78, 162));

    unsigned divisor = step * step * PIXEL;
    for (unsigned x = 0; x < AID_WIDGET_PANEL_WIDTH; x += step) {
        unsigned sum = 0;
        for (unsigned r = 0; r < step; ++r)
            for (unsigned i = 0; i < step; ++i)
                sum += (unsigned)coverage(position[r], x + i);
        unsigned opacity = (sum * OPAQUE + divisor / 2) / divisor;
        if (opacity == 0) break;
        if (opacity == OPAQUE) ++result.solid;
        else result.opacity[result.count++] = (uint8_t)opacity;
    }
    return result;
}

static uint8_t blend(uint8_t underneath, uint8_t above, unsigned opacity)
{
    return (uint8_t)((underneath * (OPAQUE - opacity) + above * opacity + OPAQUE / 2) / OPAQUE);
}

static size_t side_offset(size_t width, size_t count, size_t step, unsigned side)
{
    return side ? width - count - step : count;
}

/* Bake the rounded upper corner into the cached widget page. Only the
 * map-side seam needs blending when a new video frame is composed. */
static void darken_outside(uint8_t *row, const struct widget_edge *edge,
                            size_t step, unsigned side, uint8_t black)
{
    const size_t width = AID_WIDGET_PANEL_WIDTH;
    const size_t solid = edge->solid * step;
    memset(row + (side ? width - solid : 0), black, solid);
    for (unsigned i = 0; i < edge->count; ++i) {
        size_t x = side_offset(width, solid + i * step, step, side);
        for (unsigned j = 0; j < step; ++j)
            row[x + j] = blend(row[x + j], black, edge->opacity[i]);
    }
}

static void finish_panel(const struct aid_widget_runtime *w, struct aid_widget_panels *panels,
                         unsigned side)
{
    for (unsigned y = 0; y < AID_WIDGET_PANEL_HEIGHT; ++y)
        darken_outside(panels->y[side][y], &w->luma[y].outer, 1, side, 16);
    for (unsigned y = 0; y < AID_WIDGET_PANEL_HEIGHT / 2; ++y)
        darken_outside(panels->uv[side][y], &w->chroma[y].outer, 2, side, 128);
}

static void *poll_widgets(void *opaque)
{
    struct aid_widget_runtime *w = opaque;
    uint32_t generation = 0;
    enum { ROUTE_DIRTY = 1, MEDIA_DIRTY = 2, BOTH_DIRTY = 3 };
    unsigned dirty = BOTH_DIRTY;
    int have_cover = 0;
    struct aid_widget_media_stamp artwork = {0};
    struct aid_widget_tint tint = {0};
    const struct timespec interval = {.tv_nsec = 80000000};
    while (!__atomic_load_n(&w->stop, __ATOMIC_ACQUIRE)) {
        uint32_t next = __atomic_load_n(&w->generation, __ATOMIC_ACQUIRE);
        if (next != generation) {
            /* The video generation is not the independent AA media or
             * guidance generation. It prevents installing a stale rendered
             * page during video replacement. The readers verify their own
             * upstream identity and lifecycle. */
            generation = next;
            dirty = BOTH_DIRTY;
        }
        if (generation) {
            uint64_t now = aa_debug_timing_now_ns() / 1000000u;
            if (now && aid_widget_route_poll(&w->route_reader, &w->route, NULL, w->boot, now))
                dirty |= ROUTE_DIRTY;
            if (w->media_ready && aid_widget_media_poll(&w->media_reader, &w->media)) {
                dirty |= MEDIA_DIRTY;
                int has_cover = w->media.track_present && w->media.has_cover;
                if (have_cover != has_cover ||
                    (has_cover && memcmp(&artwork, &w->media_reader.art, sizeof(artwork)) != 0)) {
                    tint = aid_widget_cover_tint(&w->media);
                    artwork = w->media_reader.art;
                    have_cover = has_cover;
                    dirty = BOTH_DIRTY;
                }
            }
            unsigned front = __atomic_load_n(&w->published, __ATOMIC_SEQ_CST);
            unsigned spare = 1u - front;
            if (dirty && __atomic_load_n(&w->pinned, __ATOMIC_SEQ_CST) != spare + 1u) {
                struct aid_widget_page *page = &w->pages[spare];
                const struct aid_widget_panels *before = &w->pages[front].panel;
                if (dirty & ROUTE_DIRTY) {
                    aid_widget_render_route(&page->panel, &w->route, tint);
                    finish_panel(w, &page->panel, 0);
                } else {
                    memcpy(page->panel.y[0], before->y[0], sizeof(before->y[0]));
                    memcpy(page->panel.uv[0], before->uv[0], sizeof(before->uv[0]));
                }
                if (dirty & MEDIA_DIRTY) {
                    aid_widget_render_media(&page->panel, &w->media, tint);
                    finish_panel(w, &page->panel, 1);
                } else {
                    memcpy(page->panel.y[1], before->y[1], sizeof(before->y[1]));
                    memcpy(page->panel.uv[1], before->uv[1], sizeof(before->uv[1]));
                }
                page->generation = generation;
                if (__atomic_load_n(&w->generation, __ATOMIC_ACQUIRE) == generation)
                    __atomic_store_n(&w->published, spare, __ATOMIC_SEQ_CST);
                dirty = 0;
            }
        }
        (void)nanosleep(&interval, NULL);
    }
    return NULL;
}

struct aid_widget_runtime *aid_widget_runtime_create(uint64_t boot)
{
    struct aid_widget_runtime *w = calloc(1, sizeof(*w));
    if (!w)
        return NULL;
    w->boot = boot;
    for (unsigned y = 0; y < AID_WIDGET_PANEL_HEIGHT; ++y)
        w->luma[y] = (struct widget_outline){make_edge(y, 1, 1), make_edge(y, 1, 0)};
    for (unsigned y = 0; y < AID_WIDGET_PANEL_HEIGHT / 2; ++y)
        w->chroma[y] = (struct widget_outline){make_edge(2 * y, 2, 1), make_edge(2 * y, 2, 0)};
    aid_widget_render(&w->neutral, &w->route, &w->media);
    finish_panel(w, &w->neutral, 0);
    finish_panel(w, &w->neutral, 1);
    w->media_ready = aid_widget_media_init(&w->media_reader, NULL);
    if (pthread_create(&w->thread, NULL, poll_widgets, w) == 0)
        w->running = 1;
    return w;
}

void aid_widget_runtime_destroy(struct aid_widget_runtime *w)
{
    if (!w)
        return;
    if (w->running) {
        __atomic_store_n(&w->stop, 1, __ATOMIC_RELEASE);
        (void)pthread_join(w->thread, NULL);
    }
    if (w->media_ready)
        aid_widget_media_close(&w->media_reader);
    free(w);
}

void aid_widget_runtime_generation(struct aid_widget_runtime *w, uint32_t generation)
{
    if (w)
        __atomic_store_n(&w->generation, generation, __ATOMIC_RELEASE);
}

static void blit_side(uint8_t *canvas, const uint8_t *panel, const struct widget_edge *edge,
                      size_t step, unsigned side)
{
    const size_t width = R22_LAYOUT_OUTPUT_WIDTH;
    const size_t panel_width = AID_WIDGET_PANEL_WIDTH;
    const size_t solid = edge->solid * step;
    memcpy(canvas + (side ? width - solid : 0), panel + (side ? panel_width - solid : 0), solid);
    for (unsigned i = 0; i < edge->count; ++i) {
        size_t offset = solid + i * step;
        uint8_t *dst = canvas + side_offset(width, offset, step, side);
        const uint8_t *src = panel + side_offset(panel_width, offset, step, side);
        for (unsigned j = 0; j < step; ++j)
            dst[j] = blend(dst[j], src[j], edge->opacity[i]);
    }
}

static void blit_panels(const struct aid_widget_runtime *w, const struct aid_widget_panels *panels,
                        uint8_t *buffer, size_t stride)
{
    const size_t width = R22_LAYOUT_OUTPUT_WIDTH;
    uint8_t *y = buffer + R22_LAYOUT_DEST_Y * stride;
    uint8_t *uv = buffer + R22_LAYOUT_OUTPUT_HEIGHT * stride + R22_LAYOUT_DEST_Y / 2 * stride;
    for (unsigned r = 0; r < AID_WIDGET_PANEL_HEIGHT; ++r, y += stride) {
        blit_side(y, panels->y[0][r], &w->luma[r].inner, 1, 0);
        blit_side(y, panels->y[1][r], &w->luma[r].inner, 1, 1);
        memset(y + width, y[width - 1], stride - width);
    }
    for (unsigned r = 0; r < AID_WIDGET_PANEL_HEIGHT / 2; ++r, uv += stride) {
        blit_side(uv, panels->uv[0][r], &w->chroma[r].inner, 2, 0);
        blit_side(uv, panels->uv[1][r], &w->chroma[r].inner, 2, 1);
        uint8_t u = uv[width - 2], v = uv[width - 1];
        for (size_t x = width; x < stride; x += 2) {
            uv[x] = u;
            uv[x + 1] = v;
        }
    }
}

void aid_widget_runtime_blit(struct aid_widget_runtime *w, uint8_t *nv12, size_t stride,
                             uint32_t generation)
{
    if (!w)
        return;
    /* Pin then verify. If the producer exchanged pages before the pin,
     * it may already be filling the old page, so read only after validation. */
    unsigned page;
    do {
        page = __atomic_load_n(&w->published, __ATOMIC_SEQ_CST);
        __atomic_store_n(&w->pinned, page + 1u, __ATOMIC_SEQ_CST);
    } while (__atomic_load_n(&w->published, __ATOMIC_SEQ_CST) != page);
    const struct aid_widget_panels *panels = &w->neutral;
    if (w->pages[page].generation == generation && generation)
        panels = &w->pages[page].panel;
    blit_panels(w, panels, nv12, stride);
    __atomic_store_n(&w->pinned, 0, __ATOMIC_SEQ_CST);
}
