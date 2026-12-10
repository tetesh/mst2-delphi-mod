#define _POSIX_C_SOURCE 200809L

#include "hwve.h"
#include "r18_transcode.h"
#include "r16_slate.h"
#if AID10_SPEED_LIMIT
#include "bounded_ring.h"
#endif

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MS UINT64_C(1000000)

static unsigned created, encoded, forced, closed;

#if AID10_SPEED_LIMIT
static unsigned speed_reads;

unsigned aa_ring_speed_limit_read(const struct aa_ring *ring, uint32_t generation,
                                  uint64_t now_ms, struct aa_ring_speed_cache *cache)
{
    assert(ring == (const struct aa_ring *)&speed_reads && generation == 7 && now_ms && cache);
    ++speed_reads;
    return speed_reads == 2 ? 80 : 0;
}
#endif

int hwve_create(struct hwve **encoder, const struct hwve_config *config)
{
    assert(config->image_width == 1010 && config->image_height == 376);
    assert(config->fps_milli == 20000 && config->bitrate == 6000000);
    ++created;
    *encoder = (struct hwve *)&created;
    return 0;
}

enum { ENCODER_STRIDE = 1024, OUTPUT_HEIGHT = 376 };
static uint8_t input_nv12[ENCODER_STRIDE * OUTPUT_HEIGHT * 3 / 2];
static unsigned prepared;

uint8_t *hwve_input(struct hwve *encoder, size_t *stride)
{
    assert(encoder == (struct hwve *)&created && !prepared);
    *stride = ENCODER_STRIDE;
    memset(input_nv12, 0xA5, sizeof input_nv12);
    prepared = 1;
    return input_nv12;
}

int hwve_encode(struct hwve *encoder, int force_idr, struct hwve_packet *packet)
{
    assert(encoder == (struct hwve *)&created && prepared);
    prepared = 0;
    assert(input_nv12[1023] == 16);
    assert(input_nv12[sizeof input_nv12 - 1] == 128);
#if AID10_SPEED_LIMIT
    const uint8_t *y = input_nv12, *uv = y + ENCODER_STRIDE * OUTPUT_HEIGHT;
    if (encoded == 1) {
        assert(y[291 * ENCODER_STRIDE + 646] > 220);
        assert(uv[143 * ENCODER_STRIDE + 647] > 185);
    } else {
        assert(y[291 * ENCODER_STRIDE + 646] < 25);
        assert(uv[143 * ENCODER_STRIDE + 647] == 128);
    }
    assert(y[291 * ENCODER_STRIDE + 625] < 25 && y[291 * ENCODER_STRIDE + 666] < 25);
#endif
    forced += force_idr != 0;
    *packet = (struct hwve_packet){.data = r16_slate_au, .bytes = sizeof(r16_slate_au),
                                 .frame = encoded++};
    return 0;
}

int hwve_close(struct hwve *encoder)
{
    assert(encoder == (struct hwve *)&created);
    ++closed;
    return 0;
}

static size_t read_fixture(const char *path, uint8_t *data, size_t capacity)
{
    FILE *source = fopen(path, "rb");
    assert(source != NULL);
    size_t size = fread(data, 1, capacity, source);
    assert(size && feof(source) && !ferror(source) && fclose(source) == 0);
    return size;
}

static void submit(struct r18_transcode *worker, uint32_t ticket, uint64_t captured_ns,
                   const char *path, int expected, unsigned recovery)
{
    uint8_t input[65536];
    size_t size = read_fixture(path, input, sizeof(input));
    assert(r18_transcode_submit(worker, 7, ticket, input, size, captured_ns, 1) ==
           R18_TRANSCODE_SUBMITTED);
    struct r18_transcode_completion done;
    int rc = R18_TRANSCODE_PENDING;
    const struct timespec pause = {.tv_nsec = MS};
    for (unsigned i = 0; i < 4000 && rc == R18_TRANSCODE_PENDING; ++i) {
        rc = r18_transcode_completion(worker, &done);
        if (rc == R18_TRANSCODE_PENDING)
            nanosleep(&pause, NULL);
    }
    if (rc != R18_TRANSCODE_PROCESSED && rc != R18_TRANSCODE_PENDING)
        fprintf(stderr, "ticket %u failed at %s (%d)\n", ticket, done.failure_stage, done.error);
    assert(rc == R18_TRANSCODE_PROCESSED && done.generation == 7 && done.ticket == ticket);
    struct r18_transcode_au au;
    for (unsigned i = 0; i < 4000; ++i) {
        rc = r18_transcode_poll(worker, &au);
        if (rc != R18_TRANSCODE_EMPTY || expected == R18_TRANSCODE_EMPTY)
            break;
        nanosleep(&pause, NULL);
    }
    if (rc != expected)
        fprintf(stderr, "ticket %u expected event %d, received %d stage=%s\n", ticket, expected, rc,
                rc == R18_TRANSCODE_DISCONTINUITY ? au.failure_stage : "none");
    assert(rc == expected);
    if (expected == R18_TRANSCODE_AU) {
        assert(au.generation == 7 && au.captured_ns == captured_ns && au.idr);
        assert(au.recovery == recovery);
    }
}

int main(int argc, char **argv)
{
    assert(argc == 5);
    struct r18_transcode *worker = NULL;
    assert(r18_transcode_create(&worker, "/unused") == R18_TRANSCODE_START_OK);
#if AID10_SPEED_LIMIT
    r18_transcode_set_speed_limit_source(worker, (const struct aa_ring *)&speed_reads);
#endif
    r18_transcode_reset(worker, 7);
    submit(worker, 1, 1000 * MS, argv[1], R18_TRANSCODE_AU, 0);
    r18_transcode_request_idr(worker, 1070 * MS);
    submit(worker, 2, 1040 * MS, argv[2], R18_TRANSCODE_EMPTY, 0);
    submit(worker, 3, 1080 * MS, argv[3], R18_TRANSCODE_AU, 1);
    submit(worker, 4, 1120 * MS, argv[4], R18_TRANSCODE_AU, 0);
    r18_transcode_close(worker);
    assert(created == 1 && encoded == 3 && forced == 1 && closed == 1);
#if AID10_SPEED_LIMIT
    assert(speed_reads == 3);
    puts("PASS current speed badge reaches the live AA encoder, clears again, and preserves the surrounding canvas");
#endif
    puts("PASS IDR request kept the decoder and VE session, consumed a stale P without encoding it, and marked only the fresh IDR");
    return 0;
}
