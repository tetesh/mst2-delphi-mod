#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "bootstrap_data.h"
#include "waiting_slate.h"
#include "r16_ts.h"
#include "tx_keyframe.h"

#define Q_WRONLY O_WRONLY
#define Q_CREAT O_CREAT
#define Q_TRUNC O_TRUNC
#define Q_NONBLOCK O_NONBLOCK
#define FRAME_NS UINT64_C(1000000000)
#define BOOT UINT64_C(0x12345678abcde)
#define SOURCE_PTS 90000u
#define WIRE_PTS 45000u

static struct tx_keyframe g_tx_keyframe;
static struct aa_perm_stream stream;
static struct tx_job job;
static uint8_t au[R16_TS_MAX_AU_BYTES], ts[TX_KEYFRAME_TS_MAX];
static uint32_t leg = 1, epoch = 20, next_job, lease_epoch;
static const char g_perm_boot_hex[] = "00012345678abcde";
static const char *directory;
static char path[512];
static unsigned writes, short_write;
static uint64_t publish_ns;

static uint64_t permanent_tx_clock_ns(void)
{
    struct timespec time;
    assert(clock_gettime(CLOCK_MONOTONIC, &time) == 0);
    return (uint64_t)time.tv_sec * UINT64_C(1000000000) + (unsigned)time.tv_nsec;
}

uint32_t aa_perm_pes_timing_epoch(const char *boot, uint64_t now_ns)
{
    assert(!strcmp(boot, g_perm_boot_hex) && now_ns);
    return lease_epoch;
}

static const char *ppath(const char *name)
{
    int len = snprintf(path, sizeof(path), "%s/aa-permanent-native-%s", directory, name);
    assert(len > 0 && (size_t)len < sizeof(path));
    return path;
}

static ssize_t timed_write(int fd, const void *data, size_t size)
{
    ++writes;
    uint64_t start = permanent_tx_clock_ns();
    ssize_t result = write(fd, data, short_write ? size - 1 : size);
    publish_ns = permanent_tx_clock_ns() - start;
    return result;
}

#define write timed_write
#include "publish_keyframe.inc"
#undef write

static void make_pes(uint32_t type, uint32_t frames, size_t au_size)
{
    struct r16_ts_mux mux;
    size_t size;
    assert(au_size >= sizeof(r16_slate_au) + 10u);
    memcpy(au, r16_slate_au, sizeof(r16_slate_au));
    size_t at = sizeof(r16_slate_au);
    memcpy(au + at, "\x00\x00\x00\x01\x0c", 5);
    memset(au + at + 5, 0xff, au_size - at - 5);
    au[au_size - 1] = 0x80;
    assert(!r16_ts_init(&mux, r14_tables));
    assert(!r16_ts_packetize(&mux, au, au_size, SOURCE_PTS, ts, sizeof(ts), &size));
    stream = (struct aa_perm_stream){
        .record = {.ticket = next_job}, .generation = 3, .owner = 4, .media_epoch = 8,
        .aa_frames = frames, .carplay_frames = frames,
        .pes = {.ts = {.data = ts, .size = (uint32_t)size}, .phone_generation = 5,
                .type = type, .startup = 1, .startup_tables = 1,
                .au_bytes = (uint32_t)au_size, .captured_ns = FRAME_NS, .media_pts90 = SOURCE_PTS}
    };
}

static int complete_block(int result, int clock, uint32_t job_epoch)
{
    uint32_t offset = stream.offset;
    stream.prepared = (struct aa_perm_prepared){
        .active = 1, .first = !offset && !clock, .clock_only = clock, .pts = WIRE_PTS
    };
    uint64_t ns = FRAME_NS + UINT64_C(1000000) * ++next_job;
    uint64_t pcr = UINT64_C(3000000) + UINT64_C(27000) * next_job;
    if (clock) {
        r16_ts_clock_block(stream.block, pcr);
    } else {
        memcpy(stream.block, stream.pes.ts.data + offset, AA_PERM_BLOCK_BYTES);
        assert(!r16_ts_stamp_block(stream.block, pcr, !offset, WIRE_PTS));
    }
    job = (struct tx_job){
        .id = next_job, .generation = leg, .view_epoch = 15,
        .result = result, .size = AA_PERM_BLOCK_BYTES, .fd = stream.pes.type == R16_SOURCE_CARPLAY ? 4 : -1,
        .fence = {.boot = BOOT, .output_pid = stream.owner, .output_generation = stream.generation,
                  .output_ticket = stream.record.ticket, .media_epoch = stream.media_epoch},
        .timing = {.epoch = job_epoch, .returned_ns = ns}
    };
    int complete = tx_keyframe_collect(&g_tx_keyframe, &stream, &job, leg, epoch, 15);
    if (result == 1 && !clock) {
        stream.offset += AA_PERM_BLOCK_BYTES;
        if (g_tx_keyframe.used)
            assert(!memcmp(g_tx_keyframe.bytes + TX_KEYFRAME_HEADER + offset,
                           stream.block, AA_PERM_BLOCK_BYTES));
    }
    if (complete) {
        if (stream.pes.type == R16_SOURCE_AA)
            ++stream.aa_frames;
        else
            ++stream.carplay_frames;
        permanent_publish_keyframe(&stream);
    }
    return complete;
}

static void drain(int expect_record)
{
    while (stream.offset < stream.pes.ts.size) {
        int eof = stream.offset + AA_PERM_BLOCK_BYTES == stream.pes.ts.size;
        assert(complete_block(1, 0, epoch) == (eof && expect_record));
    }
}

static void verify_file(const char *name, uint32_t size)
{
    static uint8_t readback[sizeof(g_tx_keyframe.bytes)];
    FILE *file = fopen(ppath(name), "rb");
    assert(file);
    assert(fread(readback, 1, sizeof(readback), file) == size && fgetc(file) == EOF);
    assert(!fclose(file) && !memcmp(readback, g_tx_keyframe.bytes, size));
}

static void check_discard(void)
{
    /* A non-accepted block after a successful head invalidates the partial. */
    const int aborts[] = {-1, AA_PERM_TX_CANCELLED, AA_PERM_TX_EXPIRED};
    for (unsigned i = 0; i < sizeof(aborts) / sizeof(aborts[0]); ++i) {
        make_pes(R16_SOURCE_AA, 4, sizeof(au));
        assert(!complete_block(1, 0, epoch) && g_tx_keyframe.used == AA_PERM_BLOCK_BYTES);
        assert(!complete_block(aborts[i], 0, epoch) && !g_tx_keyframe.used);
        drain(0);
    }
    /* Every transfer identity is scalar and bound to the accepted head. */
    for (unsigned i = 0; i < 7; ++i) {
        make_pes(R16_SOURCE_AA, 0, sizeof(au));
        assert(!complete_block(1, 0, epoch) && g_tx_keyframe.used == AA_PERM_BLOCK_BYTES);
        switch (i) {
        case 0: ++stream.generation; break;
        case 1: ++stream.pes.phone_generation; break;
        case 2: ++stream.record.ticket; break;
        case 3: ++leg; break;
        case 4: ++epoch; break;
        case 5: ++stream.media_epoch; break;
        case 6: ++stream.owner; break;
        }
        drain(0);
    }
    make_pes(R16_SOURCE_AA, 0, sizeof(au));
    assert(!complete_block(1, 0, epoch - 1) && !g_tx_keyframe.used);
    drain(0);
    assert(!writes);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    directory = argv[1];
    lease_epoch = epoch;
    make_pes(R16_SOURCE_AA, 0, sizeof(au));
    epoch = 0;
    drain(0);
    assert(!g_tx_keyframe.used && !writes);
    epoch = 20;
    check_discard();
    lease_epoch = epoch;
    /* Source count distinguishes this first observed IDR from frame 0. */
    make_pes(R16_SOURCE_AA, 12, sizeof(au));
    assert(!complete_block(1, 1, epoch));
    assert(!complete_block(1, 0, epoch));
    uint32_t captured = g_tx_keyframe.used;
    assert(captured == AA_PERM_BLOCK_BYTES);
    assert(!complete_block(0, 0, epoch) && g_tx_keyframe.used == captured);
    assert(!complete_block(1, 1, epoch) && g_tx_keyframe.used == captured);
    drain(1);
    verify_file("tx-first-aa.bin", sizeof(g_tx_keyframe.bytes));
    printf("AA: %u bytes, write %llu ns\n", (unsigned)sizeof(g_tx_keyframe.bytes),
           (unsigned long long)publish_ns);

    make_pes(R16_SOURCE_AA, 13, sizeof(au));
    drain(0);
    /* Temporarily disabled, same lease resumes without a second publication. */
    uint32_t previous_epoch = epoch;
    epoch = 0;
    assert(!complete_block(1, 1, 0));
    epoch = previous_epoch;
    make_pes(R16_SOURCE_AA, 14, sizeof(au));
    drain(0);
    assert(writes == 1);

    make_pes(R16_SOURCE_CARPLAY, 0, sizeof(au));
    drain(1);
    verify_file("tx-first-carplay.bin", sizeof(g_tx_keyframe.bytes));
    printf("CarPlay: %u bytes, write %llu ns\n", (unsigned)sizeof(g_tx_keyframe.bytes),
           (unsigned long long)publish_ns);
    assert(writes == 2);

    ++leg;
    lease_epoch = epoch - 1;
    make_pes(R16_SOURCE_AA, 0, sizeof(au));
    drain(1);
    assert(writes == 2); /* Expired/stale cached lease cannot publish. */

    ++leg;
    lease_epoch = epoch;
    short_write = 1;
    make_pes(R16_SOURCE_CARPLAY, 0, sizeof(r16_slate_au) + 10);
    /* Keep successful captures in separate paths in the host artifacts. */
    assert(chdir(directory) == 0);
    if (strcmp(directory, "/dev/shmem"))
        assert(!rename("aa-permanent-native-tx-first-carplay.bin", "carplay-success.bin"));
    drain(1);
    assert(writes == 3 && access(ppath("tx-first-carplay.bin"), F_OK) == -1);
    short_write = 0;
    make_pes(R16_SOURCE_CARPLAY, 1, sizeof(au));
    drain(0); /* No failed-publication loop on this source and leg. */
    assert(writes == 3);
    if (strcmp(directory, "/dev/shmem"))
        assert(!rename("carplay-success.bin", "aa-permanent-native-tx-first-carplay.bin"));
    puts("PASS accepted bytes, busy, clock, cancel, expiry, generation, leg, debug epoch, write failure");
}
