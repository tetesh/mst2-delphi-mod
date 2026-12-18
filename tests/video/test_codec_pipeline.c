#define _POSIX_C_SOURCE 200809L

#include "bootstrap_data.h"
#include "hwve.h"
#include "r16_engine.h"
#include "waiting_slate.h"
#include "stream_protocol.h"

#include <libavcodec/avcodec.h>
#undef avcodec_receive_frame
int avcodec_receive_frame(AVCodecContext *decoder, AVFrame *frame);

#include <assert.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MS UINT64_C(1000000)

enum {
    STRIDE = R22_LAYOUT_CODED_WIDTH, HEIGHT = R22_LAYOUT_OUTPUT_HEIGHT,
    OUTPUT_FPS = AID_VIDEO_800X480 ? 25 : 20,
    OUTPUT_BITRATE = AID_VIDEO_800X480 ? 5000000 : 6000000,
    PHONE_FRAMES = 16, VE_FRAMES = 8
};
static uint8_t nv12[STRIDE * HEIGHT * 3 / 2];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static unsigned calls, released, encoded, fixture_frame, opened, closed;
static unsigned failed_call;
static struct r18_transcode *resync_on_picture;
static int active, call_forced;
static uint32_t phone_signature[PHONE_FRAMES], call_signature;
static uint8_t ve[VE_FRAMES][8192];
static size_t ve_size[VE_FRAMES];
static const struct timespec poll_interval = {.tv_nsec = MS};
static const struct timespec pending_expiry = {.tv_nsec = 75 * MS};

#if !AID_VIDEO_800X480
static uint64_t observed_slot, call_started[64];

static uint64_t monotonic_ns(void)
{
    struct timespec now;
    assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    return (uint64_t)now.tv_sec * 1000 * MS + (uint64_t)now.tv_nsec;
}

static void wait_until(uint64_t deadline)
{
    uint64_t now;
    while ((now = monotonic_ns()) < deadline) {
        uint64_t remaining = deadline - now;
        struct timespec pause = {.tv_sec = remaining / (1000 * MS),
                                 .tv_nsec = remaining % (1000 * MS)};
        nanosleep(&pause, NULL);
    }
}
#endif

static uint64_t mock_cpu;
uint64_t decode_cpu_ns(void) { return mock_cpu += 1000000; }

int pipeline_receive_frame(AVCodecContext *decoder, AVFrame *frame)
{
    int rc = avcodec_receive_frame(decoder, frame);
    if (!rc) {
        pthread_mutex_lock(&lock);
        struct r18_transcode *worker = resync_on_picture;
        resync_on_picture = NULL;
        pthread_mutex_unlock(&lock);
        if (worker)
            r18_transcode_resync_output(worker);
    }
    return rc;
}

static uint32_t nv12_signature(void)
{
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < sizeof(nv12); ++i) {
        a = (a + nv12[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

int hwve_create(struct hwve **encoder, const struct hwve_config *config)
{
    assert(config->image_width == R22_LAYOUT_OUTPUT_WIDTH && config->image_height == HEIGHT);
    assert(config->fps_milli == OUTPUT_FPS * 1000 && config->bitrate == OUTPUT_BITRATE);
    assert(!active);
    active = 1;
    ++opened;
    encoded = fixture_frame = 0;
    *encoder = (struct hwve *)&nv12;
    return 0;
}

uint8_t *hwve_input(struct hwve *encoder, size_t *stride)
{
    assert(encoder == (struct hwve *)&nv12 && active);
    *stride = STRIDE;
    memset(nv12, 0xa5, sizeof(nv12));
    return nv12;
}

int hwve_encode(struct hwve *encoder, int force_idr, struct hwve_packet *packet)
{
    assert(encoder == (struct hwve *)&nv12 && active);
    if (force_idr)
        fixture_frame = 0;
    assert(fixture_frame < VE_FRAMES);
    pthread_mutex_lock(&lock);
    call_signature = nv12_signature();
    call_forced = force_idr;
    ++calls;
#if !AID_VIDEO_800X480
    assert(calls < sizeof(call_started) / sizeof(*call_started));
    call_started[calls] = monotonic_ns();
#endif
    pthread_cond_broadcast(&wake);
    while (released < calls)
        pthread_cond_wait(&wake, &lock);
    assert(call_signature == nv12_signature());
    int fail = failed_call == calls;
    pthread_mutex_unlock(&lock);
    if (fail)
        return -1;
    *packet = (struct hwve_packet){.data = ve[fixture_frame], .bytes = ve_size[fixture_frame],
                                   .frame = encoded++};
    ++fixture_frame;
    return 0;
}

#if HWVE_WORKER_DIAGNOSTICS
int hwve_encode_timed(struct hwve *encoder, int force_idr, struct hwve_packet *packet,
                      struct hwve_frame_timing *timing)
{
    int rc = hwve_encode(encoder, force_idr, packet);
    if (!rc && timing) {
        *timing = (struct hwve_frame_timing){.queue_ns = 2000, .service_ns = 15000,
            .return_ns = 4000, .easylink_wait_ns = 8000, .codec_wake_ns = 2000,
            .priority_policy = 2, .priority_before = 10, .priority_after = 11,
            .valid = 1, .detail_valid = 1};
        if (packet->frame == 0)
            timing->service_ns += 1000;
    }
    return rc;
}
#endif

#if R18_DECODER_TARGET_PRIORITY
int r18_test_getsched(pthread_t thread, int *policy, struct sched_param *params);
int r18_test_setsched(pthread_t thread, int policy, const struct sched_param *params);
static _Thread_local int test_priority = 10;

int r18_test_getsched(pthread_t thread, int *policy, struct sched_param *params)
{
    assert(pthread_equal(thread, pthread_self()));
    *policy = SCHED_RR;
    *params = (struct sched_param){.sched_priority = test_priority};
    return 0;
}

int r18_test_setsched(pthread_t thread, int policy, const struct sched_param *params)
{
    assert(pthread_equal(thread, pthread_self()));
    assert(policy == SCHED_RR && test_priority == 10 && params->sched_priority == 11);
    test_priority = params->sched_priority;
    return 0;
}
#endif

int hwve_close(struct hwve *encoder)
{
    assert(encoder == (struct hwve *)&nv12 && active);
    active = 0;
    pthread_mutex_lock(&lock);
    ++closed;
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&lock);
    return 0;
}

int hwve_close_retryable(struct hwve **encoder)
{
    int rc = hwve_close(*encoder);
    *encoder = NULL;
    return rc;
}

static void wait_job(unsigned count, unsigned source_frame, int forced)
{
    struct timespec deadline;
    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    deadline.tv_sec += 4;
    pthread_mutex_lock(&lock);
    while (calls < count) {
        int rc = pthread_cond_timedwait(&wake, &lock, &deadline);
        if (rc)
            fprintf(stderr, "waiting for VE call %u, saw %u (wait error %d)\n", count, calls, rc);
        assert(!rc);
    }
    assert(calls == count);
    if (call_signature != phone_signature[source_frame])
        fprintf(stderr, "call %u rendered %08" PRIx32 " instead of %08" PRIx32 " (input %u)\n",
                count, call_signature, phone_signature[source_frame], source_frame);
    assert(call_signature == phone_signature[source_frame]);
    assert(call_forced == forced);
    pthread_mutex_unlock(&lock);
}

static void wait_call(unsigned count, unsigned source_frame)
{
    wait_job(count, source_frame, 0);
}

static void release_call(unsigned count)
{
    pthread_mutex_lock(&lock);
    assert(count <= calls);
    released = count;
    pthread_cond_broadcast(&wake);
    pthread_mutex_unlock(&lock);
}

static size_t read_fixture(const char *dir, const char *name, uint8_t *data, size_t capacity)
{
    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/%s", dir, name);
    assert(length > 0 && (size_t)length < sizeof(path));
    FILE *file = fopen(path, "rb");
    assert(file);
    size_t bytes = fread(data, 1, capacity, file);
    assert(bytes && feof(file) && !ferror(file) && fclose(file) == 0);
    return bytes;
}

static size_t read_phone(const char *dir, unsigned frame, uint8_t *data, size_t capacity)
{
    assert(frame < PHONE_FRAMES);
    char name[32];
    snprintf(name, sizeof(name), "phone-%u.h264", frame);
    return read_fixture(dir, name, data, capacity);
}

static void submit(struct r18_transcode *worker, unsigned generation, unsigned ticket,
                   unsigned frame, uint64_t captured_ms, const char *dir)
{
    uint8_t input[R18_TRANSCODE_INPUT_MAX];
    size_t bytes = read_phone(dir, frame, input, sizeof(input));
    assert(r18_transcode_submit(worker, generation, ticket, input, bytes, captured_ms * MS, 1) ==
           R18_TRANSCODE_SUBMITTED);
}

static void processed(struct r18_transcode *worker, unsigned generation, unsigned ticket)
{
    struct r18_transcode_completion completion;
    for (unsigned i = 0; i < 1500; ++i) {
        int rc = r18_transcode_completion(worker, &completion);
        if (rc != R18_TRANSCODE_PENDING) {
            if (rc != R18_TRANSCODE_PROCESSED)
                fprintf(stderr, "ticket %u rejected: %s (%d)\n", ticket,
                        completion.failure_stage, completion.error);
            assert(rc == R18_TRANSCODE_PROCESSED);
            assert(completion.generation == generation && completion.ticket == ticket);
            return;
        }
        nanosleep(&poll_interval, NULL);
    }
    fprintf(stderr, "ticket %u did not complete with VE still gated\n", ticket);
    assert(0);
}

static void feed(struct r18_transcode *w, unsigned gen, unsigned frame, uint64_t ms, const char *dir)
{
    submit(w, gen, frame, frame, ms, dir);
    processed(w, gen, frame);
}

static uint64_t expect_au_flags(struct r18_transcode *w, unsigned gen, uint64_t ms,
                                unsigned idr, unsigned recovery)
{
    struct r18_transcode_au au;
    for (unsigned i = 0; i < 1500; ++i) {
        int rc = r18_transcode_poll(w, &au);
        if (rc != R18_TRANSCODE_EMPTY) {
            if (rc == R18_TRANSCODE_DISCONTINUITY)
                fprintf(stderr, "unexpected VE failure: %s (%d)\n", au.failure_stage, au.error);
            assert(rc == R18_TRANSCODE_AU && au.generation == gen && au.captured_ns == ms * MS);
            assert(au.idr == idr && au.recovery == recovery && au.size);
            assert(r18_transcode_lock_output(w, au.output_epoch));
            r18_transcode_unlock_output(w);
#if !AID_VIDEO_800X480
            observed_slot = au.scheduled_ns;
#endif
            return au.output_epoch;
        }
        nanosleep(&poll_interval, NULL);
    }
    assert(!"missing VE result");
    return 0;
}

static uint64_t expect_au(struct r18_transcode *w, unsigned gen, uint64_t ms, unsigned idr)
{
    return expect_au_flags(w, gen, ms, idr, 0);
}

static void check_pipeline(const char *dir)
{
    struct r18_transcode *worker = NULL;
    assert(r18_transcode_create(&worker, "/unused") == R18_TRANSCODE_START_OK);
    r18_transcode_reset(worker, 7);
    r18_transcode_timing_select(worker, 9);
    submit(worker, 7, 10, 0, 1000, dir);
    wait_call(1, 0);
    processed(worker, 7, 10);
    /* Remain in the first encoder interval for this geometry. */
    feed(worker, 7, 1, 1000 + 1000 / OUTPUT_FPS - 1, dir);
    for (unsigned i = 2; i <= 4; ++i) {
        if (!AID_VIDEO_800X480 && i == 4)
            nanosleep(&pending_expiry, NULL);
        feed(worker, 7, i, 950 + i * 50, dir);
    }
    struct r18_codec_timing timing;
    assert(r18_transcode_timing_snapshot(worker, &timing));
    assert(timing.generation == 7 && timing.selection == 9 && timing.replaced == 2);
    assert(timing.stages[R18_TIMING_DECODE].count == 5 && !timing.stages[R18_TIMING_VE_CALL].count);
    assert(timing.decode_cpu.count == timing.stages[R18_TIMING_DECODE].count && timing.decode_cpu.total_us > 0);
    release_call(1);
    expect_au(worker, 7, 1000, 1);
    wait_call(2, 4);
    release_call(2);
    expect_au(worker, 7, 1150, 0);

    /* Fill the original four-slot encoded FIFO. Overload replaces only the
     * waiting raw picture, never the P frames already encoded. */
    for (unsigned i = 5; i <= 8; ++i) {
        feed(worker, 7, i, 950 + i * 50, dir);
        wait_call(i - 2, i);
        release_call(i - 2);
    }
    for (unsigned i = 0; i < 1500; ++i) {
        assert(r18_transcode_timing_snapshot(worker, &timing));
        if (timing.stages[R18_TIMING_VE_CALL].count == 6)
            break;
        nanosleep(&poll_interval, NULL);
    }
    assert(timing.stages[R18_TIMING_VE_CALL].count == 6);
    assert(timing.stages[R18_TIMING_VE_WAIT].count == 6);
    assert(timing.ready_interval.count == 5 && timing.ready_last_ns);
    assert(timing.ready_worst.ticket && timing.ready_worst.end_ns > 0);

#if R18_DECODER_TARGET_PRIORITY
    assert(timing.decoder_priority.policy == SCHED_RR && timing.decoder_priority.before == 10 &&
           timing.decoder_priority.after == 11 && timing.decoder_priority.error == 0);
    assert(timing.caller_priority.policy == SCHED_RR && timing.caller_priority.before == 10 &&
           timing.caller_priority.after == (R18_VE_CALLER_TARGET_PRIORITY ? 11 : 10) &&
           timing.caller_priority.error == 0);
#endif
#if HWVE_WORKER_DIAGNOSTICS
    assert(timing.stages[R18_TIMING_HWVE_QUEUE].count == 6);
    assert(timing.stages[R18_TIMING_HWVE_SERVICE].total_us == 91);
    assert(timing.stages[R18_TIMING_HWVE_RETURN].max_us == 4);
    assert(timing.stages[R18_TIMING_HWVE_EASYLINK].total_us == 48);
    assert(timing.stages[R18_TIMING_HWVE_CODEC_WAKE].total_us == 12);
    assert(timing.ve_worst.detail_valid && timing.ve_worst.easylink_wait_ns == 8000 &&
           timing.ve_worst.codec_wake_ns == 2000);
    assert(timing.ve_priority_policy == 2 && timing.ve_priority_before == 10 &&
           timing.ve_priority_after == 11 && timing.ve_priority_error == 0);
    assert(timing.ve_worst.ticket == 10 && timing.ve_worst.idr == 1 &&
           timing.ve_worst.bytes == ve_size[0] && timing.ve_worst.service_ns == 16000);
#endif
    for (unsigned i = 9; i <= 11; ++i) {
        if (!AID_VIDEO_800X480 && i == 11)
            nanosleep(&pending_expiry, NULL);
        feed(worker, 7, i, 950 + i * 50, dir);
    }
    assert(r18_transcode_timing_snapshot(worker, &timing) &&
           timing.replaced == (AID_VIDEO_800X480 ? 4u : 3u));
    pthread_mutex_lock(&lock);
    assert(calls == 6);
    pthread_mutex_unlock(&lock);
    expect_au(worker, 7, 1200, 0);
    wait_call(7, 11);
    for (unsigned i = 6; i <= 8; ++i)
        expect_au(worker, 7, 950 + i * 50, 0);
    release_call(7);
    uint64_t old_epoch = expect_au(worker, 7, 1500, 0);

    /* Resync while both picture slots are occupied; decode later P frames
     * using the same input chain, but start a new encoded IDR chain. */
    feed(worker, 7, 12, 1550, dir);
    wait_call(8, 12);
    feed(worker, 7, 13, 1600, dir);
    r18_transcode_resync_output(worker);
    assert(!r18_transcode_lock_output(worker, old_epoch));
    feed(worker, 7, 14, 1650, dir);
    release_call(8);
    wait_call(9, 14);
    release_call(9);
    expect_au(worker, 7, 1650, 1);

    feed(worker, 7, 15, 1700, dir);
    wait_call(10, 15);
    r18_transcode_reset(worker, 8);
    feed(worker, 8, 0, 2000, dir);
    if (!AID_VIDEO_800X480)
        nanosleep(&pending_expiry, NULL);
    feed(worker, 8, 1, 2050, dir);
    release_call(10);
    wait_call(11, 1);
    release_call(11);
    expect_au(worker, 8, 2050, 1);
    assert(r18_transcode_timing_snapshot(worker, &timing));
    assert(timing.generation == 8 && timing.replaced == (AID_VIDEO_800X480 ? 1u : 0u));

    /* Keep the current VE and phone references, but suppress the old P
     * and force one IDR at/after the recovery timestamp. */
    feed(worker, 8, 2, 2100, dir);
    wait_call(12, 2);
    r18_transcode_request_idr(worker, 2170 * MS);
    feed(worker, 8, 3, 2150, dir);
    feed(worker, 8, 4, 2200, dir);
    release_call(12);
    wait_job(13, 4, 1);
    release_call(13);
    r18_transcode_request_idr(worker, 2170 * MS);
    expect_au_flags(worker, 8, 2200, 1, 1);
    feed(worker, 8, 5, 2250, dir);
    wait_call(14, 5);
    release_call(14);
    expect_au(worker, 8, 2250, 0);

    r18_transcode_request_idr(worker, 2300 * MS);
    feed(worker, 8, 6, 2300, dir);
    wait_job(15, 6, 1);
    pthread_mutex_lock(&lock);
    failed_call = 15;
    pthread_mutex_unlock(&lock);
    release_call(15);
    /* Wait until the failed VE has been closed, without consuming its error. */
    struct timespec deadline;
    assert(!clock_gettime(CLOCK_REALTIME, &deadline));
    deadline.tv_sec += 4;
    pthread_mutex_lock(&lock);
    while (closed < 3)
        assert(!pthread_cond_timedwait(&wake, &lock, &deadline));
    pthread_mutex_unlock(&lock);
    feed(worker, 8, 7, 2350, dir);
    wait_call(16, 7);
    struct r18_transcode_au error;
    assert(r18_transcode_poll(worker, &error) == R18_TRANSCODE_DISCONTINUITY);
    r18_transcode_request_idr(worker, 2300 * MS);
    release_call(16);
    expect_au_flags(worker, 8, 2350, 1, 1);
    pthread_mutex_lock(&lock);
    resync_on_picture = worker;
    pthread_mutex_unlock(&lock);
    feed(worker, 8, 8, 2400, dir);
    unsigned fresh = 8;
    if (!AID_VIDEO_800X480) {
        fresh = 9;
        feed(worker, 8, fresh, 2450, dir);
    }
    wait_call(17, fresh);
    release_call(17);
    expect_au(worker, 8, 2400 + 50 * (fresh - 8), 1);
    r18_transcode_close(worker);
    assert(!active && opened == 5 && closed == opened);
    printf("PASS input credits precede VE; %d fps, immutable NV12, freshest pending frame, four ordered outputs\n",
           OUTPUT_FPS);
    puts("PASS output resync and generation change discard stale work; local IDR keeps the VE session");
}

static const uint64_t boot = 1;

static struct aa_ring *ring_new(unsigned slots, unsigned bytes)
{
    size_t size = aa_ring_size(slots, bytes);
    void *ring = NULL;
    assert(!posix_memalign(&ring, 64, size));
    assert(aa_ring_init(ring, size, boot, 1, slots, bytes, 3000) == AA_RING_OK);
    return ring;
}

static unsigned wire(struct aa_ring *ring, unsigned gen, unsigned type, uint64_t ms,
                     const uint8_t *data, size_t size)
{
    uint8_t header[INPUT_HEADER_BYTES] = {0};
    memcpy(header, "AAS2", 4);
    put_le32(header + 4, aa_ring_boot_tag(boot));
    put_le32(header + 8, gen);
    put_le32(header + 12, type);
    put_le32(header + 16, type == INPUT_RUN);
    put_le32(header + 20, (uint32_t)size);
    put_le64(header + 24, ms * 1000u);
    put_le64(header + 32, ms * MS);
    uint32_t ticket;
    assert(aa_ring_publish_parts_ticket(ring, AA_RING_DATA, gen, header, sizeof(header),
                                        data, (uint32_t)size, &ticket) == AA_RING_OK);
    return ticket;
}

static void drive_receipt(struct r16_engine *s, unsigned gen, unsigned ticket, uint64_t ms)
{
    struct aa_ring_completion completion;
    for (unsigned i = 0; i < 1500; ++i) {
        int rc = r16_engine_step(s, ms * MS);
        assert(rc >= 0);
        if (aa_ring_completion_find(s->input, gen, ticket, &completion) == AA_RING_OK) {
            assert(completion.status == AA_RING_PROCESSED);
            return;
        }
        if (!rc)
            nanosleep(&poll_interval, NULL);
    }
    assert(!"missing real codec receipt");
}

static uint64_t expect_engine_output(struct r16_engine *s, unsigned type, unsigned gen,
                                    uint64_t captured, uint64_t now, unsigned flags)
{
    for (unsigned i = 0; i < 1500; ++i) {
        assert(r16_engine_step(s, now * MS) >= 0);
        struct aa_ring_record record;
        if (aa_ring_peek(s->output, &record) == AA_RING_OK) {
            assert(record.kind == AA_RING_DATA && record.size > R16_PES_HEADER);
            assert(!memcmp(record.data, "R16P", 4) && r16_u32(record.data + 4) == type);
            assert(r16_u32(record.data + 8) == gen && r16_u64(record.data + 16) == captured * MS);
            assert(r16_u32(record.data + 32) == record.size - R16_PES_HEADER);
            assert(r16_u32(record.data + 36) == flags);
            uint64_t pts = r16_u64(record.data + 24);
            assert(aa_ring_consume(s->output, &record) == AA_RING_OK);
            return pts;
        }
        nanosleep(&poll_interval, NULL);
    }
    assert(!"missing output-ring record");
    return 0;
}

static void drive_output(struct r16_engine *s, unsigned type, unsigned gen, uint64_t captured,
                         uint64_t now)
{
    (void)expect_engine_output(s, type, gen, captured, now, R16_FLAG_IDR);
}

static void check_engine(const char *dir)
{
    const unsigned call_base = calls;
    const unsigned open_base = opened;
    struct aa_ring *in = ring_new(8, AA_RING_INPUT_PAYLOAD);
    struct aa_ring *out = ring_new(16, AA_RING_OUTPUT_PAYLOAD);
    struct r16_engine *s = calloc(1, sizeof(*s));
    assert(s && !r16_engine_init(s, in, out, boot, 1, r14_tables,
                                 r16_slate_au, sizeof(r16_slate_au), 3000 * MS));
    assert(r18_transcode_create(&s->transcoder, "/unused") == R18_TRANSCODE_START_OK);
    drive_output(s, R16_SOURCE_SLATE, 0, 0, 3000);

    uint8_t config[512], idr[R18_TRANSCODE_INPUT_MAX], p[R18_TRANSCODE_INPUT_MAX];
    size_t config_size = read_fixture(dir, "phone-config.h264", config, sizeof(config) - 5);
    size_t idr_size = read_fixture(dir, "phone-idr.h264", idr, sizeof(idr));
    size_t p_size = read_phone(dir, 1, p, sizeof(p));
    assert(aa_ring_begin(in, 1, 3000) == AA_RING_OK);
    wire(in, 1, INPUT_START, 0, NULL, 0);
    wire(in, 1, INPUT_RUN, 0, NULL, 0);
    wire(in, 1, INPUT_DATA, 0, config, config_size);
    unsigned first = wire(in, 1, INPUT_DATA, 3000, idr, idr_size);
    unsigned second = wire(in, 1, INPUT_DATA, 3050, p, p_size);
    drive_receipt(s, 1, first, 3050);
    wait_call(call_base + 1, 0);
    drive_receipt(s, 1, second, 3050);

    /* A different CONFIG fences both pictures without waiting for VE. The
     * fresh IDR has no SPS/PPS, so this also exercises the new config. */
    static const uint8_t aud[] = {0, 0, 1, 9, 0xf0};
    memcpy(config + config_size, aud, sizeof(aud));
    wire(in, 1, INPUT_DATA, 0, config, config_size + sizeof(aud));
    drive_receipt(s, 1, wire(in, 1, INPUT_DATA, 3100, idr, idr_size), 3100);
    assert(s->first_fail_stage && !strcmp(s->first_fail_stage, "config_changed"));
    release_call(call_base + 1);
    wait_call(call_base + 2, 0);
    assert(s->published_phone == 0);
    release_call(call_base + 2);
    drive_output(s, R16_SOURCE_AA, 1, 3100, 3100);

    drive_receipt(s, 1, wire(in, 1, INPUT_DATA, 3150, p, p_size), 3150);
    wait_call(call_base + 3, 1);
    assert(aa_ring_publish(in, AA_RING_STOP, 1, NULL, 0) == AA_RING_OK);
    drive_output(s, R16_SOURCE_SLATE, 0, 0, 3150);
    assert(!s->live && s->published_phone == 1);
    assert(aa_ring_revoke(in, 1, AA_RING_REASON_STOP, 3150) == AA_RING_OK);
    assert(aa_ring_begin(in, 2, 3200) == AA_RING_OK);
    wire(in, 2, INPUT_START, 0, NULL, 0);
    wire(in, 2, INPUT_RUN, 0, NULL, 0);
    wire(in, 2, INPUT_DATA, 0, config, config_size);
    drive_receipt(s, 2, wire(in, 2, INPUT_DATA, 3200, idr, idr_size), 3200);
    release_call(call_base + 3);
    wait_call(call_base + 4, 0);
    release_call(call_base + 4);
    drive_output(s, R16_SOURCE_AA, 2, 3200, 3200);
    assert(s->published_phone == 2);

    /* The last pre-encode credit belongs to the picture already in VE.
     * The newer decoded picture stays replaceable until MOST makes room. */
    const unsigned window = AID_VIDEO_800X480 ? 16u : 3u;
    for (unsigned i = 0; i < window - 1u; ++i) {
        assert(aa_ring_publish(out, AA_RING_DATA, R16_ENGINE_GENERATION, "x", 1) == AA_RING_OK);
        /* Under aid-10 model 17 known blocks plus one in-flight unknown. */
        s->output_blocks[s->next_output_ticket++ % R16_OUTPUT_MAX_AUS] = i ? 9 : 8;
    }
    drive_receipt(s, 2, wire(in, 2, INPUT_DATA, 3250, p, p_size), 3250);
    wait_call(call_base + 5, 1);
    p_size = read_phone(dir, 2, p, sizeof(p));
    drive_receipt(s, 2, wire(in, 2, INPUT_DATA, 3300, p, p_size), 3300);
    release_call(call_base + 5);
    struct aa_ring_snapshot depth;
    for (unsigned i = 0; i < 1500; ++i) {
        assert(r16_engine_step(s, 3300 * MS) >= 0);
        assert(aa_ring_snapshot(out, &depth) == AA_RING_OK);
        if (depth.available == window)
            break;
        nanosleep(&poll_interval, NULL);
    }
    assert(aa_ring_snapshot(out, &depth) == AA_RING_OK && depth.available == window);
    pthread_mutex_lock(&lock);
    assert(calls == call_base + 5);
    pthread_mutex_unlock(&lock);
    struct aa_ring_record head;
    assert(aa_ring_peek(out, &head) == AA_RING_OK && aa_ring_consume(out, &head) == AA_RING_OK);
    assert(r16_engine_step(s, 3300 * MS) >= 0);
    wait_call(call_base + 6, 2);
    release_call(call_base + 6);
    assert(!r16_engine_stop(s, AA_RING_REASON_SHUTDOWN, 3300 * MS));
    r18_transcode_close(s->transcoder);
    assert(!active && opened == open_base + 3 && closed == opened);
    free(s);
    free(in);
    free(out);
    puts("PASS real input receipts, changed CONFIG, STOP-to-slate, next generation and R16P boundaries");
}

#if !AID_VIDEO_800X480
static void check_cadence_queue(const char *dir)
{
    const unsigned base = calls;
    struct r18_transcode *worker;
    assert(r18_transcode_create(&worker, "/unused") == R18_TRANSCODE_START_OK);
    r18_transcode_reset(worker, 7);
    feed(worker, 7, 0, 1000, dir);
    wait_call(base + 1, 0);
    release_call(base + 1);
    expect_au(worker, 7, 1000, 1);
    const uint64_t first_slot = observed_slot;

    /* Stage two completed pictures before the next dispatch with output
     * room closed. Both are still within the one-frame-plus-jitter budget
     * at their respective turns, so VE receives them in order. */
    r18_transcode_set_output_room(worker, 0);
    wait_until(first_slot + 40 * MS);
    feed(worker, 7, 1, 1040, dir);
    feed(worker, 7, 2, 1045, dir);
    pthread_mutex_lock(&lock);
    assert(calls == base + 1);
    pthread_mutex_unlock(&lock);
    r18_transcode_set_output_room(worker, 4);
    wait_call(base + 2, 1);
    release_call(base + 2);
    expect_au(worker, 7, 1040, 0);
    assert(observed_slot == first_slot + 50 * MS);
    wait_call(base + 3, 2);

    /* Overrun a turn. A queued picture expires while VE is held. A
     * later picture remains eligible, followed by another regular turn. */
    feed(worker, 7, 3, 1100, dir);
    nanosleep(&pending_expiry, NULL);
    feed(worker, 7, 4, 1175, dir);
    release_call(base + 3);
    expect_au(worker, 7, 1045, 0);
    assert(observed_slot == first_slot + 100 * MS);
    wait_call(base + 4, 4);
    feed(worker, 7, 5, 1210, dir);
    release_call(base + 4);
    expect_au(worker, 7, 1175, 0);
    const uint64_t resumed_slot = observed_slot;
    assert(resumed_slot >= first_slot + 200 * MS);
    wait_call(base + 5, 5);
    assert(call_started[base + 5] - call_started[base + 4] >= 34 * MS);
    /* Close admission while the last encoded reference is in flight.
     * Polling its result must leave the pre-encode window closed. */
    r18_transcode_set_output_room(worker, 0);
    release_call(base + 5);
    expect_au(worker, 7, 1210, 0);
    assert(observed_slot == resumed_slot + 50 * MS);

    /* Reopening credits alone cannot send a picture that aged out. */
    feed(worker, 7, 6, 1250, dir);
    nanosleep(&pending_expiry, NULL);
    r18_transcode_set_output_room(worker, 4);
    nanosleep(&pending_expiry, NULL);
    pthread_mutex_lock(&lock);
    assert(calls == base + 5);
    pthread_mutex_unlock(&lock);
    struct r18_transcode_au au;
    assert(r18_transcode_poll(worker, &au) == R18_TRANSCODE_EMPTY);
    r18_transcode_close(worker);
    puts("PASS two fresh pending pictures, expired pictures skipped, no catch-up after VE overrun");
}

static void check_cadence(const char *dir)
{
    const unsigned call_base = calls;
    struct aa_ring *in = ring_new(8, AA_RING_INPUT_PAYLOAD);
    struct aa_ring *out = ring_new(16, AA_RING_OUTPUT_PAYLOAD);
    struct r16_engine *s = calloc(1, sizeof(*s));
    assert(s && !r16_engine_init(s, in, out, boot, 1, r14_tables,
                                 r16_slate_au, sizeof(r16_slate_au), 4000 * MS));
    assert(r18_transcode_create(&s->transcoder, "/unused") == R18_TRANSCODE_START_OK);
    drive_output(s, R16_SOURCE_SLATE, 0, 0, 4000);
    assert(aa_ring_begin(in, 1, 4000) == AA_RING_OK);
    wire(in, 1, INPUT_START, 0, NULL, 0);
    wire(in, 1, INPUT_RUN, 0, NULL, 0);

    uint64_t pts = 0;
    /* Jitter upstream of the decoder groups three capture times in one
     * old 50 ms interval, but independent presentation slots admit all. */
    for (unsigned i = 0; i < 3; ++i) {
        uint8_t input[R18_TRANSCODE_INPUT_MAX];
        size_t bytes = read_phone(dir, i, input, sizeof(input));
        uint64_t capture = 4000 + 20 * i;
        unsigned ticket = wire(in, 1, INPUT_DATA, capture, input, bytes);
        drive_receipt(s, 1, ticket, capture);
        wait_call(call_base + i + 1, i);
        release_call(call_base + i + 1);
        uint64_t next = expect_engine_output(s, R16_SOURCE_AA, 1, capture, capture,
                                             i ? 0 : R16_FLAG_IDR);
        if (i)
            assert(next - pts == 4500);
        pts = next;
    }

    uint8_t input[R18_TRANSCODE_INPUT_MAX];
    size_t bytes = read_phone(dir, 3, input, sizeof(input));
    drive_receipt(s, 1, wire(in, 1, INPUT_DATA, 4040, input, bytes), 4040);
    const struct timespec pause = {.tv_sec = 1, .tv_nsec = 100 * MS};
    nanosleep(&pause, NULL);
    assert(!r16_engine_step(s, 5150 * MS) && s->live && s->published_slate == 1);
    pthread_mutex_lock(&lock);
    assert(calls == call_base + 3);
    pthread_mutex_unlock(&lock);
    bytes = read_phone(dir, 4, input, sizeof(input));
    drive_receipt(s, 1, wire(in, 1, INPUT_DATA, 5150, input, bytes), 5150);
    wait_call(call_base + 4, 4);
    release_call(call_base + 4);
    uint64_t next = expect_engine_output(s, R16_SOURCE_AA, 1, 5150, 5150, 0);
    assert(next > pts + 90000 && (next - pts) % 4500 == 0);
    assert(!s->first_fail_stage && s->published_phone == 4);
    assert(!r16_engine_stop(s, AA_RING_REASON_SHUTDOWN, 5150 * MS));
    r18_transcode_close(s->transcoder);
    free(s);
    free(in);
    free(out);
    puts("PASS aid-10 same-bin input, independent 4500-tick PTS, idle pause and P continuation");
}
#endif

int main(int argc, char **argv)
{
    assert(argc == 2);
    for (unsigned i = 0; i < VE_FRAMES; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "ve-%u.h264", i);
        ve_size[i] = read_fixture(argv[1], name, ve[i], sizeof(ve[i]));
    }
    char path[4096];
    int length = snprintf(path, sizeof(path), "%s/nv12.txt", argv[1]);
    assert(length > 0 && (size_t)length < sizeof(path));
    FILE *signatures = fopen(path, "r");
    assert(signatures);
    for (unsigned i = 0; i < PHONE_FRAMES; ++i)
        assert(fscanf(signatures, "%" SCNx32, &phone_signature[i]) == 1);
    assert(fclose(signatures) == 0);
    check_pipeline(argv[1]);
    check_engine(argv[1]);
#if !AID_VIDEO_800X480
    check_cadence(argv[1]);
    check_cadence_queue(argv[1]);
#endif
    return 0;
}
