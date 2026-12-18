#define _POSIX_C_SOURCE 200809L
#include "r18_nv12.h"
#include "widget_media.h"
#include "widget_route.h"
#include "widget_runtime.h"

#include <assert.h>
#include <stdio.h>
#include <time.h>

enum { WIDTH = 800, HEIGHT = 480, STRIDE = 1024, GENERATION = 17 };
static uint8_t input_y[WIDTH * HEIGHT], input_uv[WIDTH / 2 * HEIGHT / 2];
static uint8_t output[STRIDE * R22_LAYOUT_OUTPUT_HEIGHT * 3 / 2];
enum fixture_flags { ROUTE_ACTIVE = 1, TRACK_PRESENT = 2, PAUSED = 4, COVER_REVOKED = 8 };
static unsigned fixture_state;

int aid_widget_media_init(struct aid_widget_media_reader *reader, const char *root)
{
    (void)reader;
    assert(root == NULL);
    return 1;
}

void aid_widget_media_close(struct aid_widget_media_reader *reader)
{
    (void)reader;
}

int aid_widget_route_poll(struct aid_widget_route_reader *reader, struct aid_widget_route *state,
                          const char *directory, uint64_t boot, uint64_t now_ms)
{
    (void)reader;
    assert(!directory && boot == 1 && now_ms);
    const int active = (__atomic_load_n(&fixture_state, __ATOMIC_ACQUIRE) & ROUTE_ACTIVE) != 0;
    if (active == state->active)
        return 0;
    *state = (struct aid_widget_route){
        .active = active, .event = 4, .side = 2, .distance_m = 90, .road = "ул. Комарова",
    };
    return 1;
}

int aid_widget_media_poll(struct aid_widget_media_reader *reader, struct aid_widget_media *state)
{
    const unsigned flags = __atomic_load_n(&fixture_state, __ATOMIC_ACQUIRE);
    const int track_present = (flags & TRACK_PRESENT) != 0;
    const int playing = track_present && !(flags & PAUSED);
    const int has_cover = track_present && !(flags & COVER_REVOKED);
    if (track_present == state->track_present && playing == state->playing && has_cover == state->has_cover)
        return 0;
    *state = (struct aid_widget_media){
        .track_present = track_present, .playing = playing, .has_cover = has_cover,
        .title = "Turn the Lights Off and Let the Night In", .artist = "H:dn",
    };
    reader->art = (struct aid_widget_media_stamp){.epoch = 1, .occurrence = 1, .crc = 8323};
    for (size_t i = 0; i < sizeof(state->cover); i += 3) {
        state->cover[i] = 170;
        state->cover[i + 1] = 70;
        state->cover[i + 2] = 105;
    }
    return 1;
}

struct checksums { uint32_t left, right; };

static struct checksums frame(struct aid_widget_runtime *widgets, uint32_t generation)
{
    const uint8_t *const planes[] = {input_y, input_uv, input_uv};
    const size_t strides[] = {WIDTH, WIDTH / 2, WIDTH / 2};
    memset(output, 0xa5, sizeof(output));
    assert(r18_prepare_nv12_480p(output, STRIDE, planes, strides, 1, 2, 0) == 0);
    uint8_t *top = output + STRIDE * 38;
    uint8_t *lower = top + STRIDE * 220;
    assert(top[0] == 0xa5 && top[175] == 100 && lower[1009] == 0xa5);
    aid_widget_runtime_blit(widgets, output, STRIDE, generation);
    assert(output[37 * STRIDE + 92] == 16 && output[336 * STRIDE + 92] == 16);
    assert(top[0] == 16 && top[52] > 16 && top[153] < top[154] && top[154] < 100);
    assert(top[154] == top[855] && top[155] == 100 && top[854] == 100);
    const uint8_t *shoulder = top + STRIDE * 110;
    assert(shoulder[163] < 100 && shoulder[173] == 100);
    assert(lower[0] > 16 && lower[0] == lower[30] && lower[0] == lower[57]);
    assert(lower[1009] > 16 && lower[1009] == lower[979] && lower[1009] == lower[952]);
    assert(lower[189] < lower[190] && lower[190] < 100 && lower[191] == 100);
    assert(lower[190] == lower[819] && lower[818] == 100);
    assert(lower[1010] == lower[1009] && lower[1023] == lower[1009]);
    const uint8_t *uv = output + STRIDE * (376 + 19);
    assert(uv[0] == 128 && uv[1] == 128);
    assert(uv[154] < 192 && uv[155] < 192 && uv[156] == 192 && uv[157] == 192);
    assert(uv[154] == uv[854] && uv[155] == uv[855]);
    assert(uv[1010] == uv[1008] && uv[1011] == uv[1009]);
    struct checksums sum = {0};
    for (unsigned r = 0; r < 298; ++r) {
        for (unsigned x = 0; x < 150; ++x) {
            sum.left = sum.left * 33u + top[r * STRIDE + x];
            sum.right = sum.right * 33u + top[r * STRIDE + 1010 - 150 + x];
        }
    }
    return sum;
}

static struct checksums wait_for_change(struct aid_widget_runtime *widgets, unsigned state,
                                        struct checksums previous)
{
    __atomic_store_n(&fixture_state, state, __ATOMIC_RELEASE);
    const struct timespec rest = {.tv_nsec = 10000000};
    for (unsigned attempt = 0; attempt < 200; ++attempt) {
        struct checksums current = frame(widgets, GENERATION);
        if (current.left != previous.left || current.right != previous.right)
            return current;
        nanosleep(&rest, NULL);
    }
    assert(!"widget update not observed");
    return previous;
}

int main(void)
{
    memset(input_y, 100, sizeof input_y);
    memset(input_uv, 192, sizeof input_uv);
    struct aid_widget_runtime *widgets = aid_widget_runtime_create(1);
    assert(widgets);
    struct checksums neutral = frame(widgets, 0);
    aid_widget_runtime_generation(widgets, GENERATION);
    struct checksums route = wait_for_change(widgets, ROUTE_ACTIVE, neutral);
    assert(route.left != neutral.left && route.right == neutral.right);
    struct checksums both = wait_for_change(widgets, ROUTE_ACTIVE | TRACK_PRESENT | PAUSED, route);
    assert(both.left != route.left && both.right != route.right);
    struct checksums revoked = wait_for_change(widgets, ROUTE_ACTIVE | TRACK_PRESENT | PAUSED | COVER_REVOKED,
                                               both);
    assert(revoked.left == route.left && revoked.right != route.right && revoked.right != both.right);
    struct checksums restored = wait_for_change(widgets, ROUTE_ACTIVE | TRACK_PRESENT | PAUSED, revoked);
    assert(restored.left == both.left && restored.right == both.right);
    struct checksums media = wait_for_change(widgets, TRACK_PRESENT, restored);
    assert(media.left != restored.left && media.right == restored.right);
    struct checksums empty = wait_for_change(widgets, 0, media);
    assert(empty.left == neutral.left && empty.right == neutral.right);
    aid_widget_runtime_generation(widgets, 0);
    struct checksums stopped = frame(widgets, 0);
    assert(stopped.left == neutral.left && stopped.right == neutral.right);
    aid_widget_runtime_destroy(widgets);
    puts("PASS native NV12 viewport and step, independent widget updates, warm palette and neutral fallback");
    return 0;
}
