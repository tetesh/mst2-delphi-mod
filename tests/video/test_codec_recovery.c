#define _POSIX_C_SOURCE 200809L

#include "hwve.h"
#include "r18_transcode.h"
#include "r16_slate.h"
#include "r22_layout.h"
#if AID10_SPEED_LIMIT
#include "bounded_ring.h"
#endif

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MS UINT64_C(1000000)

static unsigned created, encoded, forced, closed;
static int reject_stop;
static struct hwve_fault *failure;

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
    assert(config->fps_milli == 20000 &&
           config->bitrate == 6000000);
#if AID10_WIDGETS
    assert(config->tuned_intra == HWVE_TUNE_INTRA10 && config->intra_result);
    *config->intra_result = (struct hwve_intra_result){.effective = 10};
#else
    assert(config->tuned_intra == HWVE_TUNE_DEFAULT);
#endif
    failure = config->fault;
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
    if (reject_stop) {
        *failure = (struct hwve_fault){.op = 3, .sequence = 5, .stop_sent = 1,
                                       .stop_result = (uint32_t)-3};
        return -3;
    }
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

static void decode(struct r18_transcode *worker, uint32_t ticket, uint64_t captured_ns,
                   const char *path)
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
}

static uint64_t expect_output(struct r18_transcode *worker, uint64_t captured_ns,
                              int expected, unsigned recovery)
{
    struct r18_transcode_au au;
    const struct timespec pause = {.tv_nsec = MS};
    int rc = R18_TRANSCODE_EMPTY;
    for (unsigned i = 0; i < 4000; ++i) {
        rc = r18_transcode_poll(worker, &au);
        if (rc != R18_TRANSCODE_EMPTY || expected == R18_TRANSCODE_EMPTY)
            break;
        nanosleep(&pause, NULL);
    }
    if (rc != expected)
        fprintf(stderr, "expected event %d, received %d stage=%s\n", expected, rc,
                rc == R18_TRANSCODE_DISCONTINUITY ? au.failure_stage : "none");
    assert(rc == expected);
    if (expected == R18_TRANSCODE_AU) {
        assert(au.generation == 7 && au.captured_ns == captured_ns && au.idr);
        assert(au.recovery == recovery);
        return au.scheduled_ns;
    }
    return 0;
}

static void submit(struct r18_transcode *worker, uint32_t ticket, uint64_t captured_ns,
                   const char *path, int expected, unsigned recovery)
{
    decode(worker, ticket, captured_ns, path);
    expect_output(worker, captured_ns, expected, recovery);
}

#if AID10_INPUT_480P
static uint64_t monotonic_ns(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (uint64_t)now.tv_sec * 1000 * MS + now.tv_nsec;
}

static void wait_until(uint64_t deadline_ns)
{
    for (uint64_t now = monotonic_ns(); now < deadline_ns; now = monotonic_ns()) {
        uint64_t left = deadline_ns - now;
        const struct timespec pause = {.tv_sec = left / (1000 * MS), .tv_nsec = left % (1000 * MS)};
        nanosleep(&pause, NULL);
    }
}

static void check_cadence(struct r18_transcode *worker, char **frames)
{
    const uint64_t period = 50 * MS;
    uint64_t capture = monotonic_ns();
    decode(worker, 1, capture, frames[0]);
    uint64_t first_slot = expect_output(worker, capture, R18_TRANSCODE_AU, 0);
    assert(first_slot >= capture);
#if AID10_WIDGETS
    struct hwve_fault first, last;
    unsigned blocked;
    struct hwve_intra_result intra;
    r18_transcode_hw_snapshot(worker, &first, &last, &blocked, &intra);
    assert(!blocked && intra.effective == 10 && intra.fallback_status == 0);
    puts("PASS selected AID codec requests intra 10 and publishes accepted interval");
#endif

    r18_transcode_set_output_room(worker, 0);
    /* A fresh frame arrives 25 ms beyond the old slot. Scheduler pauses on
     * the test host may make it later, so verify phase rather than latency. */
    wait_until(first_slot + 75 * MS);
    capture = monotonic_ns();
    decode(worker, 2, capture, frames[1]);
    uint64_t reopened = monotonic_ns();
    r18_transcode_set_output_room(worker, 4);
    uint64_t late_slot = expect_output(worker, capture, R18_TRANSCODE_AU, 0);
    assert(late_slot >= reopened && (late_slot - first_slot) % period != 0);
    puts("PASS late fresh picture dispatches off the previous 50 ms phase");

    r18_transcode_set_output_room(worker, 0);
    uint64_t held_capture = monotonic_ns();
    decode(worker, 3, held_capture, frames[2]);
    wait_until(monotonic_ns() + 85 * MS);
    capture = monotonic_ns();
    decode(worker, 4, capture, frames[3]);
    reopened = monotonic_ns();
    r18_transcode_set_output_room(worker, 4);
    uint64_t held_slot = expect_output(worker, held_capture, R18_TRANSCODE_AU, 0);
    uint64_t next_slot = expect_output(worker, capture, R18_TRANSCODE_AU, 0);
    assert(held_slot >= reopened && next_slot >= held_slot + period);
    puts("PASS picture held beyond 62.5 ms is published in order with at least 50 ms spacing");

    r18_transcode_set_output_room(worker, 0);
    capture = monotonic_ns();
    decode(worker, 5, capture, frames[4]);
    wait_until(capture + 1850 * MS);
    r18_transcode_set_output_room(worker, 4);
    wait_until(monotonic_ns() + 75 * MS);
    expect_output(worker, capture, R18_TRANSCODE_EMPTY, 0);
    capture = monotonic_ns();
    decode(worker, 6, capture, frames[5]);
    assert(expect_output(worker, capture, R18_TRANSCODE_AU, 0) > next_slot);
    puts("PASS capture older than 1.8 s is skipped and a fresh picture resumes");
}
#endif

static struct r18_transcode *create_worker(void)
{
    struct r18_transcode *worker = NULL;
    assert(r18_transcode_create(&worker, "/unused") == R18_TRANSCODE_START_OK);
#if AID10_SPEED_LIMIT
    r18_transcode_set_speed_limit_source(worker, (const struct aa_ring *)&speed_reads);
#endif
    r18_transcode_reset(worker, 7);
    return worker;
}

int main(int argc, char **argv)
{
#if AID10_INPUT_480P
    if (argc == 8 && strcmp(argv[1], "cadence") == 0) {
        struct r18_transcode *worker = create_worker();
        check_cadence(worker, argv + 2);
        r18_transcode_close(worker);
        assert(created == 1 && encoded == 5 && forced == 0 && closed == 1);
        return 0;
    }
#endif
    assert(argc == 5 || argc == 6);
    reject_stop = argc == 6;
    struct r18_transcode *worker = create_worker();
#if AID10_INPUT_480P
    uint64_t base = monotonic_ns();
#else
    uint64_t base = 1000 * MS;
#endif
    submit(worker, 1, base, argv[1], R18_TRANSCODE_AU, 0);
    r18_transcode_request_idr(worker, base + 70 * MS);
    submit(worker, 2, base + 40 * MS, argv[2], R18_TRANSCODE_EMPTY, 0);
    submit(worker, 3, base + 80 * MS, argv[3], R18_TRANSCODE_AU, 1);
    submit(worker, 4, base + 120 * MS, argv[4], R18_TRANSCODE_AU, 0);
    struct hwve_fault first = {0}, last = {0};
    assert(r18_transcode_close_snapshot(worker, NULL, &first, &last) == reject_stop);
    if (reject_stop) {
        assert(first.op == 3 && first.stop_sent && first.stop_result == (uint32_t)-3 &&
               !first.lease_released && last.sequence == first.sequence);
        puts("PASS failed final STOP is visible only after join, and forbids clean shutdown");
    } else {
        assert(!first.op && !last.op);
    }
    assert(created == 1 && encoded == 3 && forced == 1 && closed == 1);
#if AID10_SPEED_LIMIT
    assert(speed_reads == 3);
    puts("PASS current speed badge reaches the live AA encoder, clears again, and preserves the surrounding canvas");
#endif
    puts("PASS IDR request kept the decoder and VE session, consumed a stale P without encoding it, and marked only the fresh IDR");
    return 0;
}
