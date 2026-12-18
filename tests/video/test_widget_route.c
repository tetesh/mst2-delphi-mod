#define _POSIX_C_SOURCE 200809L
#include "widget_route.h"
#include "companion_guidance.h"
#include "guidance_transport.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define OPEN COMPANION_GUIDANCE_OPEN_MODERN
#define STATUS COMPANION_GUIDANCE_STATUS
#define NAV COMPANION_GUIDANCE_NAVIGATION
#define POS COMPANION_GUIDANCE_POSITION
#define OLD_DIST COMPANION_GUIDANCE_DISTANCE
#define CLOSE COMPANION_GUIDANCE_CLOSE
#define GAP COMPANION_GUIDANCE_GAP
#define BODY(value) value, sizeof value

static uint64_t boot = UINT64_C(0xa6a00b0101234567);
static const uint8_t active[] = {8, 1}, stopped[] = {8, 2};
static const uint8_t positive[] = {10, 5, 10, 3, 8, 250, 1};
static const uint8_t legacy_distance[] = {8, 250, 1};
static const uint8_t legacy_turn[] = {10, 1, 'A', 16, 1, 24, 4};
static const uint8_t no_distance[] = {10, 2, 16, 20};

struct fixture {
    const char *dir;
    char ring[256], anchor[256], live[256], status[256];
    uint64_t generation, opened, serial;
    struct aid_widget_route_reader reader;
    struct aid_widget_route output;
};

static void big_endian(uint8_t *dst, uint64_t value, size_t count)
{
    while (count) {
        dst[--count] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t crc32(const uint8_t *p, size_t size)
{
    uint32_t crc = UINT32_MAX;
    for (; size; --size, ++p) {
        crc ^= *p;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc & 1 ? UINT32_C(0xedb88320) : 0) ^ (crc >> 1);
    }
    return ~crc;
}

static void put(const char *path, off_t capacity, off_t offset, const void *bytes, size_t count)
{
    int fd = open(path, O_WRONLY | O_CREAT, 0600);
    assert(fd >= 0);
    assert(ftruncate(fd, capacity) == 0);
    assert(pwrite(fd, bytes, count, offset) == (ssize_t)count);
    assert(close(fd) == 0);
}

static void paths(struct fixture *f, const char *root)
{
    ++boot;
    f->dir = root;
    const char *format = "%s/aa-companion-guidance-%016llx.%s";
    assert(snprintf(f->ring, sizeof f->ring, format, f->dir, (unsigned long long)boot, "bin") <
           (int)sizeof f->ring);
    assert(snprintf(f->anchor, sizeof f->anchor, format, f->dir, (unsigned long long)boot, "anchor") <
           (int)sizeof f->anchor);
    assert(snprintf(f->live, sizeof f->live, format, f->dir, (unsigned long long)boot, "live") <
           (int)sizeof f->live);
    assert(snprintf(f->status, sizeof f->status, format, f->dir, (unsigned long long)boot, "route-status") <
           (int)sizeof f->status);
}

static void cleanup(const struct fixture *f)
{
    assert(unlink(f->ring) == 0);
    assert(unlink(f->anchor) == 0);
    assert(unlink(f->status) == 0);
    (void)unlink(f->live);
}

static void emit(struct fixture *f, unsigned kind, uint64_t at, const uint8_t *body, size_t size)
{
    uint8_t packet[CG_TRANSPORT_STRIDE] = "AGD2";
    assert(size <= CG_TRANSPORT_BODY);
    big_endian(packet + 4, boot, 8);
    big_endian(packet + 12, f->generation, 8);
    big_endian(packet + 20, ++f->serial, 8);
    big_endian(packet + 28, at, 8);
    packet[37] = 17;
    big_endian(packet + 38, kind, 2);
    big_endian(packet + 40, size, 4);
    if (size) memcpy(packet + CG_TRANSPORT_HEADER, body, size);
    size += CG_TRANSPORT_HEADER;
    big_endian(packet + size, crc32(packet, size), 4);
    size += 4;
    put(f->ring, CG_TRANSPORT_SLOTS * CG_TRANSPORT_STRIDE,
        (off_t)((f->serial - 1) % CG_TRANSPORT_SLOTS) * CG_TRANSPORT_STRIDE, packet, size);
    if (kind == STATUS)
        put(f->status, CG_TRANSPORT_STRIDE, 0, packet, size);
    if (kind < STATUS) {
        const uint8_t empty[4] = {0};
        put(f->status, CG_TRANSPORT_STRIDE, 0, empty, sizeof empty);
        if (kind != GAP)
            put(f->anchor, CG_TRANSPORT_HEADER + 4, 0, packet, size);
    }
}

static void open_route(struct fixture *f, unsigned kind, uint64_t at)
{
    ++f->generation;
    f->opened = at;
    emit(f, kind, at, NULL, 0);
}

static void live_record(const struct fixture *f, int opened, uint64_t token, uint64_t generation,
                        uint64_t opened_at, uint64_t at, int corrupt)
{
    uint8_t b[40] = "AAL1";
    if (!opened) b[3] = '0';
    big_endian(b + 4, token, 8);
    big_endian(b + 12, generation, 8);
    big_endian(b + 20, opened_at, 8);
    big_endian(b + 28, at, 8);
    big_endian(b + 36, crc32(b, 36) ^ (unsigned)corrupt, 4);
    put(f->live, sizeof b, 0, b, sizeof b);
}

static void beat(const struct fixture *f, uint64_t at)
{
    live_record(f, 1, boot, f->generation, f->opened, at, 0);
}

static void expect_route(struct fixture *f, uint64_t now, int visible, int distance, int changed)
{
    int update = aid_widget_route_poll(&f->reader, &f->output, f->dir, boot, now);
    if (f->output.active != visible || f->output.distance_m != distance ||
        (changed >= 0 && update != changed)) {
        fprintf(stderr, "serial=%llu now=%llu visible=%d/%d meters=%d/%d update=%d/%d\n",
                (unsigned long long)f->serial, (unsigned long long)now,
                f->output.active, visible, f->output.distance_m, distance, update, changed);
        abort();
    }
}

static void navigation(struct fixture *f, uint64_t at, int type, int angle, const char *road,
                       const char *instruction, const char *destination)
{
    uint8_t state[255] = {10, 0, 10, 4, 8, (uint8_t)type, 24, (uint8_t)angle};
    size_t n = 8;
    size_t length = strlen(road);
    assert(length <= 100);
    state[n++] = 34;
    state[n++] = (uint8_t)(length + 2);
    state[n++] = 10;
    state[n++] = (uint8_t)length;
    memcpy(state + n, road, length);
    n += length;
    if (instruction) {
        length = strlen(instruction);
        assert(length <= 10);
        state[n++] = 18;
        state[n++] = (uint8_t)(length + 2);
        state[n++] = 10;
        state[n++] = (uint8_t)length;
        memcpy(state + n, instruction, length);
        n += length;
    }
    state[1] = (uint8_t)(n - 2);
    if (destination) {
        length = strlen(destination);
        assert(length <= 10);
        state[n++] = 18;
        state[n++] = (uint8_t)(length + 2);
        state[n++] = 10;
        state[n++] = (uint8_t)length;
        memcpy(state + n, destination, length);
        n += length;
    }
    emit(f, NAV, at, state, n);
}

static void modern_active(struct fixture *f, uint64_t at)
{
    emit(f, STATUS, at, BODY(active));
    navigation(f, at + 1, 7, 0, "Main", "Left", "Home");
    emit(f, POS, at + 2, BODY(positive));
}

static void continuity(const char *root)
{
    struct fixture f = {0};
    paths(&f, root);
    open_route(&f, OPEN, 1000);
    beat(&f, 1000);
    emit(&f, POS, 1001, BODY(positive));
    expect_route(&f, 1001, 0, -1, -1);
    modern_active(&f, 1002);
    expect_route(&f, 1004, 1, 250, 1);
    for (uint64_t t = 2000; t <= 902000; t += 1000) {
        beat(&f, t);
        expect_route(&f, t, 1, 250, 0);
    }
    /* A future publication and torn CRC cannot extend prior proof. */
    beat(&f, 904000);
    expect_route(&f, 903999, 1, 250, 0);
    live_record(&f, 1, boot, f.generation, f.opened, 905000, 1);
    expect_route(&f, 904999, 1, 250, 0);
    expect_route(&f, 905000, 0, -1, 1);
    emit(&f, STATUS, 905100, BODY(active));
    navigation(&f, 905150, 7, 0, "Main", "Left", "Home");
    beat(&f, 905200);
    expect_route(&f, 905200, 0, -1, 0);
    emit(&f, POS, 905250, BODY(positive));
    expect_route(&f, 905250, 0, -1, 0);
    modern_active(&f, 905300);
    expect_route(&f, 905302, 1, 250, 1);
    /* Skip the expiry poll. A >=3 s inter-heartbeat gap still breaks the latch. */
    emit(&f, STATUS, 907000, BODY(active));
    beat(&f, 908200);
    expect_route(&f, 908200, 0, -1, 1);
    modern_active(&f, 908200);
    expect_route(&f, 908202, 1, 250, 1);
    emit(&f, STATUS, 910000, BODY(active));
    for (unsigned i = 0; i < CG_TRANSPORT_SLOTS + 1; ++i)
        navigation(&f, 911600 + i, 7, 0, "Main", "Left", "Home");
    beat(&f, 911200);
    expect_route(&f, 911700, 0, -1, 1); /* old ACTIVE checkpoint cannot restore authority */
    modern_active(&f, 911800);
    expect_route(&f, 911802, 1, 250, 1);
    emit(&f, GAP, 911900, NULL, 0);
    expect_route(&f, 911900, 0, -1, 1);
    navigation(&f, 912000, 7, 0, "Main", "Left", "Home");
    emit(&f, POS, 912001, BODY(positive));
    expect_route(&f, 912001, 0, -1, 0);
    modern_active(&f, 912100);
    expect_route(&f, 912102, 1, 250, 1);
    live_record(&f, 0, boot, f.generation, f.opened, 912200, 0);
    expect_route(&f, 912200, 0, -1, 1);
    beat(&f, 912300);
    modern_active(&f, 912310);
    expect_route(&f, 912312, 0, -1, 0);
    open_route(&f, OPEN, 912400);
    beat(&f, 912400);
    expect_route(&f, 912400, 0, -1, 0);
    modern_active(&f, 912500);
    expect_route(&f, 912502, 1, 250, 1);
    open_route(&f, OPEN, 912600);
    beat(&f, 912600);
    expect_route(&f, 912600, 0, -1, 1);
    modern_active(&f, 912700);
    expect_route(&f, 912702, 1, 250, 1);
    emit(&f, CLOSE, 912800, NULL, 0);
    expect_route(&f, 912800, 0, -1, 1);
    cleanup(&f);
}

static void distance_and_step(const char *root)
{
    struct fixture f = {0};
    paths(&f, root);
    open_route(&f, OPEN, 1000);
    beat(&f, 1000);
    modern_active(&f, 1100);
    expect_route(&f, 1102, 1, 250, 1);
    emit(&f, POS, 1200, NULL, 0);
    emit(&f, POS, 1201, BODY(no_distance));
    navigation(&f, 1202, 7, 0, "Main", NULL, "Home");
    expect_route(&f, 1202, 1, 250, 0);
    navigation(&f, 1203, 7, 0, "Main", "Right", "Home");
    expect_route(&f, 1203, 1, -1, 1);

    const uint8_t empty_distance[] = {10, 2, 10, 0};
    const uint8_t zero[] = {10, 4, 10, 2, 8, 0};
    const uint8_t malformed[] = {10, 3, 10, 1, 8};
    const uint8_t duplicate[] = {10, 6, 10, 4, 8, 1, 8, 2};
    const uint8_t out_of_range[] = {10, 8, 10, 6, 8, 128, 128, 128, 128, 8};
    const uint8_t newer[] = {10, 4, 10, 2, 8, 90};
    const struct { const uint8_t *data; size_t length; } invalid[] = {
        {BODY(empty_distance)}, {BODY(zero)}, {BODY(malformed)}, {BODY(duplicate)}, {BODY(out_of_range)},
    };
    uint64_t now = 1300;
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        emit(&f, POS, ++now, BODY(positive));
        expect_route(&f, now, 1, 250, 1);
        emit(&f, POS, ++now, invalid[i].data, invalid[i].length);
        expect_route(&f, now, 1, -1, 1);
    }
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    emit(&f, POS, ++now, BODY(newer));
    expect_route(&f, now, 1, 90, 1);
    navigation(&f, ++now, 7, 0, "Main", "Right", "Work");
    expect_route(&f, now, 1, -1, 1);
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    navigation(&f, ++now, 5, 0, "Main", NULL, "Work");
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    /* Types 5, 13 and 21 all render the same arrow. */
    navigation(&f, ++now, 13, 0, "Main", NULL, "Work");
    expect_route(&f, now, 1, -1, 1);
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    navigation(&f, ++now, 21, 0, "Main", NULL, "Work");
    expect_route(&f, now, 1, -1, 1);
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    navigation(&f, ++now, 21, 20, "Main", NULL, "Work");
    expect_route(&f, now, 1, -1, 1);

    char road[82];
    memset(road, 'M', sizeof road - 1);
    road[sizeof road - 1] = 0;
    navigation(&f, ++now, 21, 20, road, NULL, "Work");
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    char shown[sizeof f.output.road];
    strcpy(shown, f.output.road);
    road[80] = 'X';
    navigation(&f, ++now, 21, 20, road, NULL, "Work");
    expect_route(&f, now, 1, -1, 1);
    assert(strcmp(shown, f.output.road) == 0);

    navigation(&f, ++now, 21, 20, "", "Left", "Work");
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    navigation(&f, ++now, 21, 20, "", NULL, "Work");
    expect_route(&f, now, 1, -1, 1);
    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    navigation(&f, ++now, 21, 20, "", "Left", "Work");
    expect_route(&f, now, 1, -1, 1);

    emit(&f, POS, ++now, BODY(positive));
    expect_route(&f, now, 1, 250, 1);
    emit(&f, STATUS, ++now, BODY(stopped));
    expect_route(&f, now, 0, -1, 1);
    beat(&f, 2500);
    expect_route(&f, 2500, 0, -1, 0);
    cleanup(&f);
}

static void invalid_live(const char *root)
{
    unsigned variants = geteuid() == 0 ? 10 : 9;
    for (unsigned variant = 0; variant < variants; ++variant) {
        struct fixture f = {0};
        paths(&f, root);
        open_route(&f, OPEN, 1000);
        modern_active(&f, 1002);
        uint64_t token = variant == 0 ? boot + 1 : boot;
        uint64_t generation = f.generation + (variant == 1);
        uint64_t opened = f.opened + (variant == 2);
        uint64_t at = variant == 3 ? 1004 : 4000;
        live_record(&f, 1, token, generation, opened, at, variant == 4);
        if (variant == 5) assert(chmod(f.live, 0644) == 0);
        if (variant == 6) assert(truncate(f.live, 41) == 0);
        char target[256];
        if (variant == 7) {
            assert(snprintf(target, sizeof target, "%s/route-live.%016llx",
                            root, (unsigned long long)boot) < (int)sizeof target);
            struct fixture alternate = f;
            strcpy(alternate.live, target);
            live_record(&alternate, 1, token, generation, opened, at, 0);
            assert(unlink(f.live) == 0);
            if (symlink(target, f.live)) {
                /* The QNX shared-memory filesystem can reject symlink creation. */
                int error = errno;
                assert(error == ENOSYS || error == ENOTSUP || error == EOPNOTSUPP);
                printf("WIDGET_ROUTE_SYMLINK_UNSUPPORTED errno=%d\n", error);
                assert(unlink(target) == 0);
                cleanup(&f);
                continue;
            }
        }
        if (variant == 8) assert(truncate(f.live, 39) == 0);
        if (variant == 9) {
            assert(chown(f.live, 1, (gid_t)-1) == 0);
            puts("WIDGET_ROUTE_WRONG_OWNER_FIXTURE");
        }
        expect_route(&f, 1003, 0, -1, -1);
        if (variant == 3) {
            expect_route(&f, 1004, 1, 250, 1); /* future proof was retried */
            expect_route(&f, 4004, 0, -1, 1);
        } else {
            expect_route(&f, 4000, 0, -1, 0);
            expect_route(&f, 5000, 0, -1, 0);
        }
        if (variant == 7) assert(unlink(target) == 0);
        cleanup(&f);
    }
}

static void legacy_and_pending(const char *root)
{
    struct fixture f = {0};
    paths(&f, root);
    open_route(&f, COMPANION_GUIDANCE_OPEN, 1000);
    emit(&f, STATUS, 1001, BODY(active));
    emit(&f, COMPANION_GUIDANCE_TURN, 1002, BODY(legacy_turn));
    emit(&f, OLD_DIST, 1003, BODY(legacy_distance));
    expect_route(&f, 1003, 1, 250, 1);
    emit(&f, OLD_DIST, 1004, NULL, 0);
    expect_route(&f, 1004, 1, -1, 1);
    emit(&f, OLD_DIST, 1005, BODY(legacy_distance));
    expect_route(&f, 13004, 1, 250, 1);
    expect_route(&f, 13005, 0, -1, 1);
    cleanup(&f);

    f = (struct fixture){0};
    paths(&f, root);
    open_route(&f, OPEN, 1000);
    beat(&f, 1000);
    navigation(&f, 1001, 7, 0, "Main", "Left", NULL);
    emit(&f, POS, 1002, BODY(positive));
    expect_route(&f, 1002, 0, -1, -1);
    beat(&f, 3002);
    expect_route(&f, 3002, 0, -1, 0);
    emit(&f, STATUS, 3003, BODY(active));
    expect_route(&f, 3003, 0, -1, 0);
    cleanup(&f);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    assert(strlen(argv[1]) < 200);
    umask(077);
    continuity(argv[1]);
    distance_and_step(argv[1]);
    invalid_live(argv[1]);
    legacy_and_pending(argv[1]);
    puts("PASS widget route lease, packet order, step identity, distance and legacy fallback");
    return 0;
}
