#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include "r18_transcode.h"

#include "h264_annexb_r22.h"
#include "hwve.h"
#include "r18_nv12.h"
#if AID10_WIDGETS
#include "widget_runtime.h"
#endif
#if AID10_SPEED_LIMIT
#include "bounded_ring.h"
#include "speed_sign.h"
#endif

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
#if AID10_INPUT_480P
#include <libavutil/pixdesc.h>
#endif

enum {
    OUTPUT_W = R22_LAYOUT_OUTPUT_WIDTH, OUTPUT_H = R22_LAYOUT_OUTPUT_HEIGHT,
    OUTPUT_CODED_W = R22_LAYOUT_CODED_WIDTH, OUTPUT_CODED_H = R22_LAYOUT_CODED_HEIGHT,
    OUTPUT_FPS = AID_VIDEO_800X480 ? 25 : 20,
    WIDE_W = R22_LAYOUT_INPUT_WIDTH, WIDE_H = R22_LAYOUT_INPUT_HEIGHT,
    FRAME_NS = 1000000000 / OUTPUT_FPS,
    PENDING_PICTURES = AID_VIDEO_800X480 ? 1 : 2,
#if !AID10_INPUT_480P
    DISPATCH_TOLERANCE_NS = FRAME_NS / 4,
    PENDING_MAX_NS = FRAME_NS + DISPATCH_TOLERANCE_NS,
#endif
    CONFIG_MAX = 16384, OUTPUT_SLOTS = 4,
    VE_BITRATE = AID_VIDEO_800X480 ? 5000000 : 6000000,
    VE_TIMEOUT_MS = 500, VE_LOG_SESSIONS = 4,
    WORKER_START_TIMEOUT_SECONDS = 5
};

#define HWVE_LIBRARY "/extbin/apps/lib/libScreenStream.so"
#define HWVE_LEASE "/dev/shmem/iva-hd-encoder.lease"

#ifndef R18_VE_CALLER_TARGET_PRIORITY
#define R18_VE_CALLER_TARGET_PRIORITY 0
#endif

struct input_frame {
    uint32_t ticket;
    int allow_encode;
    uint64_t captured_ns;
    size_t size;
    uint8_t data[R18_TRANSCODE_INPUT_MAX];
};

struct decoder_state {
    AVCodecContext *decoder;
    AVFrame *decoded, *candidate;
    uint64_t first_capture, last_capture, last_decoded, next_tick, recovery_ns;
    uint64_t last_queued_capture_ns;
    unsigned decoded_any;
};

struct encoder_state {
    struct hwve *encoder, *pending_cleanup;
    struct hwve_fault fault;
    struct hwve_intra_result intra;
    uint64_t retry_ns;
    unsigned frame_failures;
    struct aa_h264_headers headers;
    struct aa_h264_au au;
#if AID10_SPEED_LIMIT
    struct speed_sign speed_sign;
    struct aa_ring_speed_cache speed_cache;
#endif
    unsigned encoded;
};

struct transcode_epoch {
    uint64_t input, output, encoder_reset, recovery_ns;
    uint32_t phone_generation;
};

struct frame_timing {
    uint32_t selection;
    unsigned stages;
    uint64_t elapsed_ns[R18_TIMING_STAGES];
    uint64_t cpu_started, cpu_decode_ns;
    unsigned replaced;
#if HWVE_WORKER_DIAGNOSTICS
    struct hwve_frame_timing ve;
    uint32_t ve_bytes;
    unsigned ve_idr;
#endif
};

struct encode_frame {
    AVFrame *picture;
    uint64_t captured_ns, queued_ns;
    uint32_t ticket, timing_selection;
    int ready, canceled;
};

/* The target FFmpeg build has no pthread support. Serialize the codec and
 * parser calls (not VE calls) that can reach shared FFmpeg state. */
static pthread_mutex_t ffmpeg_lock = PTHREAD_MUTEX_INITIALIZER;

enum failure_scope { FAIL_INPUT, FAIL_OUTPUT, FAIL_UNSAFE };
enum frame_state { FRAME_IDLE, FRAME_QUEUED, FRAME_RUNNING, FRAME_COMPLETE };

struct r18_transcode {
    pthread_mutex_t lock;
    pthread_cond_t wake;
    pthread_t thread;
    pthread_cond_t encode_wake;
    pthread_t encode_thread;
    char *worker_path;

    struct transcode_epoch epoch;
    uint32_t generation, quarantine_reported_generation;
    struct aa_h264_snapshot h264;
    uint32_t timing_selection; /* Accessed atomically. */
    struct r18_codec_timing timing;
#if R18_DECODER_TARGET_PRIORITY
    struct r18_thread_priority decoder_priority, caller_priority;
#endif
#if AID10_SPEED_LIMIT
    const struct aa_ring *speed_limit_source;
#endif
#if AID10_WIDGETS
    struct aid_widget_runtime *widgets;
#endif
    int ready, stopping, destroy_on_exit, submitted;
    const char *failure_stage, *quarantine_stage;
    int failure_error, quarantine_error;
    struct hwve_fault first_fault, last_fault;
    struct hwve_intra_result reported_intra;
    unsigned first_fault_final;

    uint8_t config[CONFIG_MAX];
    size_t config_size;
    struct input_frame input;
    enum frame_state frame_state;
    struct r18_transcode_completion completion;
    struct r18_transcode_au output[OUTPUT_SLOTS];
    unsigned output_head, output_count, output_room;
    uint64_t completed_recovery_ns;

    /* The VE thread borrows one immutable frame and returns it here. It
     * cannot take another until the decoder has released that reference. */
    struct encode_frame pending_encode[PENDING_PICTURES]; /* Newest first. */
    AVFrame *returned_picture;

    /* Decoder-only; the prefix allows config before a full-size phone AU. */
    struct decoder_state decoder;
    uint8_t packet[R18_TRANSCODE_INPUT_MAX + CONFIG_MAX + AV_INPUT_BUFFER_PADDING_SIZE];

    /* VE-only: one hardware input, one Annex B chain, same output FIFO. */
    struct encoder_state codec;
    unsigned logged_sessions;
    uint8_t inspect[R18_TRANSCODE_AU_MAX + AV_INPUT_BUFFER_PADDING_SIZE];
};

_Static_assert(sizeof(struct r18_transcode) <= 2200u * 1024u, "worker storage bound");

struct nals {
    unsigned idr, vcl, parameter_sets;
    int bad;
};

static struct nals scan_nals(const uint8_t *data, size_t size)
{
    struct nals result = {0};
    for (size_t i = 0; i + 3 < size; ++i) {
        if (data[i] || data[i + 1] || data[i + 2] != 1)
            continue;
        size_t body = i + 3;
        unsigned type = data[body] & 31;
        if ((data[body] & 128) || !type)
            result.bad = 1;
        if (type == 7)
            result.parameter_sets |= 1;
        if (type == 8)
            result.parameter_sets |= 2;
        if (type >= 1 && type <= 5)
            ++result.vcl;
        if (type == 5)
            ++result.idr;
        i = body;
    }
    return result;
}

static int same_epoch(struct transcode_epoch a, struct transcode_epoch b)
{
    return a.input == b.input && a.output == b.output;
}

/* Thread CPU time, to separate "decoder working" from "decoder waiting for
 * the single core". Returns 0 where the platform lacks a thread CPU clock. */
uint64_t __attribute__((weak, noinline)) decode_cpu_ns(void)
{
#if defined(CLOCK_THREAD_CPUTIME_ID)
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0 && ts.tv_nsec < 1000000000L)
        return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
#endif
    return 0;
}

static uint64_t timing_start(const struct frame_timing *timing)
{
    return timing->selection ? aa_debug_timing_now_ns() : 0;
}

static void timing_end(struct frame_timing *timing, enum r18_timing_stage stage,
                       uint64_t started)
{
    if (!started)
        return;
    uint64_t now = aa_debug_timing_now_ns();
    if (now < started)
        return;
    timing->elapsed_ns[stage] += now - started;
    timing->stages |= 1u << stage;
    if (stage == R18_TIMING_DECODE && timing->cpu_started) {
        uint64_t cpu = decode_cpu_ns();
        if (cpu >= timing->cpu_started)
            timing->cpu_decode_ns += cpu - timing->cpu_started;
        timing->cpu_started = 0;
    }
}

static void timing_cpu_start(struct frame_timing *timing)
{
    timing->cpu_started = decode_cpu_ns();
}

#if HWVE_WORKER_DIAGNOSTICS
static void record_ve_timing(struct r18_codec_timing *timing, uint32_t ticket,
                             const struct frame_timing *sample)
{
    const struct hwve_frame_timing *ve = &sample->ve;
    timing->ve_priority_policy = ve->priority_policy;
    timing->ve_priority_before = ve->priority_before;
    timing->ve_priority_after = ve->priority_after;
    timing->ve_priority_error = ve->priority_error;
    if (ve->queue_ns + ve->service_ns + ve->return_ns <=
        timing->ve_worst.queue_ns + timing->ve_worst.service_ns + timing->ve_worst.return_ns)
        return;
    timing->ve_worst.ticket = ticket;
    timing->ve_worst.idr = sample->ve_idr;
    timing->ve_worst.bytes = sample->ve_bytes;
    timing->ve_worst.queue_ns = ve->queue_ns;
    timing->ve_worst.service_ns = ve->service_ns;
    timing->ve_worst.return_ns = ve->return_ns;
    timing->ve_worst.detail_valid = ve->detail_valid;
    timing->ve_worst.easylink_wait_ns = ve->easylink_wait_ns;
    timing->ve_worst.codec_wake_ns = ve->codec_wake_ns;
}
#endif

/* Caller holds the worker mutex. Reset across collector and phone epochs. */
static struct r18_codec_timing *current_timing(struct r18_transcode *worker,
                                               struct transcode_epoch epoch, uint32_t selection)
{
    if (!selection || !same_epoch(worker->epoch, epoch) ||
        selection != __atomic_load_n(&worker->timing_selection, __ATOMIC_ACQUIRE))
        return NULL;
    struct r18_codec_timing *timing = &worker->timing;
    if (timing->selection != selection || timing->generation != epoch.phone_generation)
        *timing = (struct r18_codec_timing){
            .selection = selection, .generation = epoch.phone_generation
        };
    return timing;
}

/* Both workers merge into the same bounded report under the mutex. The
 * last-stage mask describes whichever ticket reported most recently. */
static void record_frame_timing(struct r18_transcode *worker, struct transcode_epoch epoch,
                                uint32_t ticket, const struct frame_timing *sample)
{
    if (!sample->stages && !sample->replaced)
        return;
    struct r18_codec_timing *timing = current_timing(worker, epoch, sample->selection);
    if (!timing)
        return;
    if (!timing->last_stages || timing->ticket != ticket) {
        timing->ticket = ticket;
        timing->last_stages = 0;
        memset(timing->last_ns, 0, sizeof(timing->last_ns));
    }
    timing->last_stages |= sample->stages;
    if ((sample->stages & (1u << R18_TIMING_DECODE)) && sample->cpu_decode_ns)
        aa_debug_timing_add(&timing->decode_cpu, sample->cpu_decode_ns);
    for (unsigned i = 0; i < R18_TIMING_STAGES; ++i) {
        if (sample->stages & (1u << i)) {
            timing->last_ns[i] = sample->elapsed_ns[i];
            aa_debug_timing_add(&timing->stages[i], sample->elapsed_ns[i]);
        }
    }
#if HWVE_WORKER_DIAGNOSTICS
    if (sample->ve.valid)
        record_ve_timing(timing, ticket, sample);
#endif
    timing->replaced = sample->replaced > UINT32_MAX - timing->replaced ?
        UINT32_MAX : timing->replaced + sample->replaced;
}

static void record_ready(struct r18_transcode *worker, struct transcode_epoch epoch,
                         uint32_t ticket, const struct frame_timing *sample)
{
    struct r18_codec_timing *timing = current_timing(worker, epoch, sample->selection);
    if (!timing)
        return;
    uint64_t now = aa_debug_timing_now_ns();
    if (!now)
        return;
    if (timing->ready_output_epoch == epoch.output &&
        timing->ready_last_ns && now >= timing->ready_last_ns) {
        uint64_t gap = now - timing->ready_last_ns;
        uint32_t count = timing->ready_interval.count;
        uint32_t prior_max = timing->ready_interval.max_us;
        aa_debug_timing_add(&timing->ready_interval, gap);
        if (timing->ready_interval.count != count &&
            (!count || timing->ready_interval.max_us > prior_max)) {
            timing->ready_worst.ticket = ticket;
            timing->ready_worst.end_ns = now;
            timing->ready_worst.handoff_ns = sample->elapsed_ns[R18_TIMING_VE_WAIT];
            timing->ready_worst.call_ns = sample->elapsed_ns[R18_TIMING_VE_CALL];
#if HWVE_WORKER_DIAGNOSTICS
            timing->ready_worst.ve_detail = sample->ve.valid && sample->ve.detail_valid;
            timing->ready_worst.easy_ns = timing->ready_worst.ve_detail ? sample->ve.easylink_wait_ns : 0;
            timing->ready_worst.wake_ns = timing->ready_worst.ve_detail ? sample->ve.codec_wake_ns : 0;
#endif
        }
    }
    timing->ready_output_epoch = epoch.output;
    timing->ready_last_ns = now;
}

static void fence_output(struct r18_transcode *worker, uint64_t recovery_ns, int reset_encoder)
{
    ++worker->epoch.output;
    if (reset_encoder)
        ++worker->epoch.encoder_reset;
    worker->epoch.recovery_ns = recovery_ns;
    worker->completed_recovery_ns = 0;
    worker->output_head = worker->output_count = 0;
    for (unsigned i = 0; i < PENDING_PICTURES; ++i) {
        struct encode_frame *pending = &worker->pending_encode[i];
        if (pending->picture) {
            pending->ready = 0;
            pending->canceled = 1;
        }
    }
    pthread_cond_signal(&worker->encode_wake);
    pthread_cond_signal(&worker->wake);
}

static void fence_input(struct r18_transcode *worker)
{
    ++worker->epoch.input;
    worker->submitted = 0;
    fence_output(worker, 0, 1);
}

static void discontinue(struct r18_transcode *worker, const char *stage, int error,
                         enum failure_scope scope)
{
    if (scope == FAIL_OUTPUT)
        fence_output(worker, worker->epoch.recovery_ns, 1);
    else
        fence_input(worker);
    if (!worker->failure_stage) {
        worker->failure_stage = stage;
        worker->failure_error = error;
    }
}

static int decoder_open(struct decoder_state *codec)
{
    const AVCodec *decoder = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!decoder)
        return AVERROR(ENOENT);
    codec->decoder = avcodec_alloc_context3(decoder);
    codec->decoded = av_frame_alloc();
    codec->candidate = av_frame_alloc();
    if (!codec->decoder || !codec->decoded || !codec->candidate)
        return AVERROR(ENOMEM);

    /* Faults reach the engine via poll. Keep repeated malformed AUs from
     * filling stderr while the permanent process waits for another IDR. */
    codec->decoder->log_level_offset = AV_LOG_MAX_OFFSET;
    codec->decoder->thread_count = 1;
    codec->decoder->max_pixels = (WIDE_W + 128) * (WIDE_H + 32);
    codec->decoder->flags |= AV_CODEC_FLAG_LOW_DELAY;
    codec->decoder->err_recognition = AV_EF_EXPLODE;
    codec->decoder->pkt_timebase = (AVRational){1, 1000000000};
    int rc = avcodec_open2(codec->decoder, decoder, NULL);
    if (rc < 0)
        return rc;

    return 0;
}

/* Encoder owns codec.fault and codec.intra across blocking calls. Copy under the lock
 * only when a call has returned. Keep the matching teardown on the first
 * report even if the engine has already advanced to a new phone. */
static void record_hw_state(struct r18_transcode *worker, int finished)
{
    worker->reported_intra = worker->codec.intra;
    if (!worker->codec.fault.op)
        return;
    worker->last_fault = worker->codec.fault;
    if (!worker->first_fault_final) {
        worker->first_fault = worker->last_fault;
        worker->first_fault_final = finished != 0;
    }
}

static int encoder_close(struct encoder_state *codec)
{
    int rc = codec->encoder ? hwve_close_retryable(&codec->encoder) : 0;
    if (rc == HWVE_CLOSE_PENDING) {
        codec->pending_cleanup = codec->encoder;
        codec->encoder = NULL;
    }
    codec->intra = (struct hwve_intra_result){0};
    memset(&codec->headers, 0, sizeof(codec->headers));
    codec->encoded = 0;
    return rc;
}

static void decoder_close(struct decoder_state *codec)
{
    pthread_mutex_lock(&ffmpeg_lock);
    av_frame_free(&codec->decoded);
    av_frame_free(&codec->candidate);
    avcodec_free_context(&codec->decoder);
    pthread_mutex_unlock(&ffmpeg_lock);
    memset(codec, 0, sizeof(*codec));
}

static int output_current(struct r18_transcode *worker, struct transcode_epoch epoch)
{
    pthread_mutex_lock(&worker->lock);
    int current = same_epoch(worker->epoch, epoch);
    pthread_mutex_unlock(&worker->lock);
    return current;
}

/* R13 normalization checks visible geometry. A second check on every IDR
 * prevents a larger coded raster from masquerading behind the same crop. */
static int check_coded_geometry(struct r18_transcode *worker)
{
    const struct aa_h264_au *au = &worker->codec.au;
    AVCodecParserContext *parser = av_parser_init(AV_CODEC_ID_H264);
    AVCodecContext *context = avcodec_alloc_context3(NULL);
    int rc = AVERROR(ENOMEM);
    if (parser && context) {
        parser->flags |= PARSER_FLAG_COMPLETE_FRAMES;
        context->codec_id = AV_CODEC_ID_H264;
        context->log_level_offset = AV_LOG_MAX_OFFSET;
        uint8_t *parsed = NULL;
        int parsed_size = 0;
        int used = av_parser_parse2(parser, context, &parsed, &parsed_size, worker->inspect,
                                    (int)au->size, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        rc = used == (int)au->size && parsed_size == used && parser->key_frame == 1 &&
             parser->coded_width == OUTPUT_CODED_W && parser->coded_height == OUTPUT_CODED_H &&
             parser->width == OUTPUT_W && parser->height == OUTPUT_H ? 0 : AVERROR_INVALIDDATA;
    }
    av_parser_close(parser);
    avcodec_free_context(&context);
    return rc;
}

/* Validate the replacement IDR in isolation. The parsed headers establish
 * the raster, but only the decoder checks the picture and its slice data. */
static int check_update_picture(struct r18_transcode *worker)
{
    struct aa_h264_au *au = &worker->codec.au;
    const AVCodec *decoder = avcodec_find_decoder(AV_CODEC_ID_H264);
    AVCodecContext *context = decoder ? avcodec_alloc_context3(decoder) : NULL;
    AVFrame *frame = av_frame_alloc();
    enum aa_h264_reject reject = AA_H264_UPDATE_DECODER_INIT;
    int rc = decoder ? AVERROR(ENOMEM) : AVERROR(ENOENT);
    if (!context || !frame)
        goto done;

    context->log_level_offset = AV_LOG_MAX_OFFSET;
    context->thread_count = 1;
    context->max_pixels = (OUTPUT_CODED_W + 128) * (OUTPUT_CODED_H + 32);
    context->err_recognition = AV_EF_EXPLODE | AV_EF_BITSTREAM | AV_EF_BUFFER;
    rc = avcodec_open2(context, decoder, NULL);
    if (rc < 0)
        goto done;

    reject = AA_H264_UPDATE_DECODE_ERROR;
    AVPacket packet = {.data = worker->inspect, .size = (int)au->size};
    rc = avcodec_send_packet(context, &packet);
    if (rc < 0)
        goto done;
    rc = avcodec_receive_frame(context, frame);
    if (rc == AVERROR(EAGAIN)) {
        rc = avcodec_send_packet(context, NULL);
        if (rc < 0 && rc != AVERROR_EOF)
            goto done;
        rc = avcodec_receive_frame(context, frame);
    }
    if (rc == AVERROR_EOF || rc == AVERROR(EAGAIN)) {
        reject = AA_H264_UPDATE_NO_FRAME;
        rc = AVERROR_INVALIDDATA;
    }
    if (rc < 0)
        goto done;
    if ((frame->flags & AV_FRAME_FLAG_CORRUPT) || frame->decode_error_flags) {
        reject = AA_H264_UPDATE_CORRUPT_FRAME;
        rc = AVERROR_INVALIDDATA;
    } else if (frame->width != OUTPUT_W || frame->height != OUTPUT_H ||
               frame->format != AV_PIX_FMT_YUV420P) {
        reject = AA_H264_UPDATE_FRAME_FORMAT;
        rc = AVERROR_INVALIDDATA;
    }

done:
    if (rc < 0) {
        au->reject = reject;
        /* The decoding failure applies to the whole AU. */
        au->detail = (struct aa_h264_detail){
            .first_mb = UINT32_MAX, .slice_type = UINT32_MAX,
            .slice_pps_id = UINT32_MAX, .previous_first_mb = UINT32_MAX,
            .active_id = UINT32_MAX, .seen_id = UINT32_MAX
        };
    }
    av_frame_free(&frame);
    avcodec_free_context(&context);
    return rc;
}

static void record_h264_rejection(struct r18_transcode *worker, struct transcode_epoch epoch,
                                  const struct hwve_packet *packet, const struct aa_h264_au *au)
{
    const unsigned recent_slots = AA_H264_DIAGNOSTIC_RECORDS - 1;
    struct timespec ts;
    uint64_t now = clock_gettime(CLOCK_MONOTONIC, &ts) == 0 ?
        (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec : 0;
    struct aa_h264_rejection row = {
        .monotonic_ns = now, .input_epoch = epoch.input, .output_epoch = epoch.output,
        .phone_generation = epoch.phone_generation, .frame = packet->frame,
        .packet_bytes = (uint32_t)packet->bytes, .au_bytes = (uint32_t)au->size,
        .reject = au->reject, .nal = au->reject_nal, .detail = au->detail
    };
    if (packet->data && (!row.nal || row.reject == AA_H264_NAL_HEADER)) {
        size_t count = packet->bytes < sizeof(row.detail.prefix) ?
            packet->bytes : sizeof(row.detail.prefix);
        memcpy(row.detail.prefix, packet->data, count);
        row.detail.prefix_bytes = (unsigned)count;
    }
    pthread_mutex_lock(&worker->lock);
    row.sequence = ++worker->h264.rejects;
    size_t slot = row.sequence == 1 ? 0 : 1 + (row.sequence - 2) % recent_slots;
    worker->h264.rejection[slot] = row;
    if (row.reject == AA_H264_PES_LIMIT)
        worker->h264.last_oversize_attempt_bytes =
            row.au_bytes + (uint32_t)row.detail.insertion_bytes;
    pthread_mutex_unlock(&worker->lock);
}

#if AID10_SPEED_LIMIT
static void apply_speed_sign(struct r18_transcode *worker, uint32_t generation,
                             uint8_t *nv12, size_t stride)
{
    const struct aa_ring *source = __atomic_load_n(&worker->speed_limit_source, __ATOMIC_ACQUIRE);
    struct timespec time;
    if (!source || !generation || clock_gettime(CLOCK_MONOTONIC, &time) != 0)
        return;
    uint64_t now_ms = (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
    unsigned red = 0;
    unsigned kmh = aa_ring_speed_sign_read(source, generation, now_ms,
                                           &worker->codec.speed_cache, &red);
    if (!kmh)
        return;
    const struct speed_sign_surface surface = {
        .width = OUTPUT_W, .height = OUTPUT_H,
        .pixels = {nv12, nv12 + stride * OUTPUT_H, nv12 + stride * OUTPUT_H + 1},
        .stride = {stride, stride, stride},
        .interleaved_chroma = 1,
    };
    speed_sign_bake_state(&worker->codec.speed_sign, &surface, kmh, red);
}

void r18_transcode_set_speed_limit_source(struct r18_transcode *worker, const struct aa_ring *source)
{
    __atomic_store_n(&worker->speed_limit_source, source, __ATOMIC_RELEASE);
}
#endif

static int encode_picture(struct r18_transcode *worker, struct transcode_epoch epoch,
                          const AVFrame *picture,
                          const char **stage, enum failure_scope *scope,
                          struct frame_timing *timing, int recovery)
{
    struct encoder_state *codec = &worker->codec;
    struct hwve_packet packet = {0};
    *scope = FAIL_OUTPUT;
    if (!codec->encoder) {
        if (codec->retry_ns) {
            uint64_t now = aa_debug_timing_now_ns();
            if (!now || now < codec->retry_ns)
                return 0; /* Decode continues, this picture is still replaceable. */
            codec->retry_ns = 0;
        }
        codec->fault = (struct hwve_fault){0};
        FILE *log = NULL;
        if (worker->logged_sessions < VE_LOG_SESSIONS) {
            ++worker->logged_sessions;
            log = stderr;
        }
        const struct hwve_config config = {
            .image_width = OUTPUT_W, .image_height = OUTPUT_H,
            .fps_milli = OUTPUT_FPS * 1000, .bitrate = VE_BITRATE,
            .library_path = HWVE_LIBRARY, .worker_path = worker->worker_path,
            .lease_path = HWVE_LEASE, .call_timeout_ms = VE_TIMEOUT_MS,
#if AID10_WIDGETS
            .tuned_intra = HWVE_TUNE_INTRA10,
#endif
            .log = log, .fault = &codec->fault, .intra_result = &codec->intra,
            .pending_cleanup = &codec->pending_cleanup
        };
        *stage = "ve_create";
        uint64_t started = timing_start(timing);
        int rc = hwve_create(&codec->encoder, &config);
        timing_end(timing, R18_TIMING_VE_OPEN, started);
        if (rc) {
            /* EEXIST before claim did not touch hardware. Leave this
             * lease alone and try O_EXCL again after a bounded pause.
             * An unresolved exchange never enters this retry path. */
            if (codec->pending_cleanup)
                return rc;
            if (!codec->fault.lease_busy && ((codec->fault.op && !codec->fault.lease_released) ||
                !access(HWVE_LEASE, F_OK) || errno != ENOENT))
                *scope = FAIL_UNSAFE;
            else
                codec->retry_ns = aa_debug_timing_now_ns() + UINT64_C(1000000000);
            return rc;
        }
    }
    *stage = "ve_input";
    size_t stride;
    uint8_t *nv12 = hwve_input(codec->encoder, &stride);
    if (!nv12)
        return AVERROR(EIO);
    const uint8_t *const planes[] = {picture->data[0], picture->data[1], picture->data[2]};
    const size_t strides[] = {(size_t)picture->linesize[0], (size_t)picture->linesize[1],
                              (size_t)picture->linesize[2]};
    *stage = "make_picture";
    uint64_t started = timing_start(timing);
#if AID10_INPUT_480P
    int chroma_x, chroma_y;
    if (av_chroma_location_enum_to_pos(&chroma_x, &chroma_y, picture->chroma_location) < 0) {
        chroma_x = 0;
        chroma_y = 128;
    }
    /* FFmpeg reports offsets from the first luma sample in 1/256 luma
     * units. The composer uses quarter-chroma units from the source edge. */
    int fill_side_fields = 1;
#if AID10_WIDGETS
    struct aid_widget_runtime *widgets = __atomic_load_n(&worker->widgets, __ATOMIC_ACQUIRE);
    fill_side_fields = widgets == NULL;
#endif
    int rc = r18_prepare_nv12_480p(nv12, stride, planes, strides,
                                  R18_CHROMA_LEFT + chroma_x / 128,
                                  R18_CHROMA_LEFT + chroma_y / 128, fill_side_fields);
#else
    int rc = r18_prepare_nv12(nv12, stride, planes, strides);
#endif
#if AID10_WIDGETS
    if (rc == 0)
        aid_widget_runtime_blit(widgets, nv12, stride, epoch.phone_generation);
#endif
    timing_end(timing, R18_TIMING_CANVAS, started);
    if (rc < 0)
        return rc;
    /* A generation may be fenced during the hardware open or frame preparation. */
    if (!output_current(worker, epoch))
        return 0;
    *stage = "ve_encode";
    *scope = FAIL_OUTPUT;
    started = timing_start(timing);
#if AID10_SPEED_LIMIT
    apply_speed_sign(worker, epoch.phone_generation, nv12, stride);
#endif
#if HWVE_WORKER_DIAGNOSTICS
    rc = hwve_encode_timed(codec->encoder, recovery && codec->encoded != 0, &packet,
                           timing->selection ? &timing->ve : NULL);
    if (timing->ve.valid) {
        timing->elapsed_ns[R18_TIMING_HWVE_QUEUE] = timing->ve.queue_ns;
        timing->elapsed_ns[R18_TIMING_HWVE_SERVICE] = timing->ve.service_ns;
        timing->elapsed_ns[R18_TIMING_HWVE_RETURN] = timing->ve.return_ns;
        timing->stages |= (1u << R18_TIMING_HWVE_QUEUE) | (1u << R18_TIMING_HWVE_SERVICE) |
                          (1u << R18_TIMING_HWVE_RETURN);
        if (timing->ve.detail_valid) {
            timing->elapsed_ns[R18_TIMING_HWVE_EASYLINK] = timing->ve.easylink_wait_ns;
            timing->elapsed_ns[R18_TIMING_HWVE_CODEC_WAKE] = timing->ve.codec_wake_ns;
            timing->stages |= (1u << R18_TIMING_HWVE_EASYLINK) |
                              (1u << R18_TIMING_HWVE_CODEC_WAKE);
        }
    }
#else
    rc = hwve_encode(codec->encoder, recovery && codec->encoded != 0, &packet);
#endif
    timing_end(timing, R18_TIMING_VE_CALL, started);
    if (rc) {
        /* One-off failures reopen as soon as cleanup succeeds. Repeated
         * rejections without any current AU get 0.5/1/2 s cooldown, even
         * across phone resets. Never use time as proof of hardware release. */
        if (codec->frame_failures < 4)
            ++codec->frame_failures;
        if (codec->frame_failures > 1)
            codec->retry_ns = aa_debug_timing_now_ns() +
                (UINT64_C(500000000) << (codec->frame_failures - 2));
        return rc;
    }
    *stage = "ve_frame_order";
    if (packet.frame != codec->encoded++)
        return AVERROR_INVALIDDATA;
    *stage = "ve_annexb_contract";
    struct aa_h264_headers pending = codec->headers;
    if (aa_h264_normalize(&pending, OUTPUT_W, OUTPUT_H, packet.data, packet.bytes, &codec->au)) {
        record_h264_rejection(worker, epoch, &packet, &codec->au);
        return AVERROR_INVALIDDATA;
    }
#if HWVE_WORKER_DIAGNOSTICS
    if (timing->ve.valid) {
        timing->ve_idr = codec->au.idr;
        timing->ve_bytes = (uint32_t)packet.bytes;
    }
#endif
    if (recovery && !codec->au.idr)
        return AVERROR_INVALIDDATA;
    if (codec->au.idr) {
        memcpy(worker->inspect, codec->au.data, codec->au.size);
        memset(worker->inspect + codec->au.size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        *stage = "ve_coded_geometry";
        pthread_mutex_lock(&ffmpeg_lock);
        rc = check_coded_geometry(worker);
        pthread_mutex_unlock(&ffmpeg_lock);
        if (rc)
            return rc;
    }
    if (codec->au.compatible_update) {
        *stage = "ve_annexb_contract";
        pthread_mutex_lock(&ffmpeg_lock);
        rc = check_update_picture(worker);
        pthread_mutex_unlock(&ffmpeg_lock);
        if (rc) {
            record_h264_rejection(worker, epoch, &packet, &codec->au);
            return rc;
        }
    }
    codec->headers = pending;
    return 1;
}

/* Called under the mutex with a current epoch and a reserved FIFO slot. */
static void publish(struct r18_transcode *worker, struct transcode_epoch epoch,
                    uint64_t captured_ns, uint64_t scheduled_ns, int recovery)
{
    const struct aa_h264_au *result = &worker->codec.au;
    if (result->size > worker->h264.max_output_au_bytes)
        worker->h264.max_output_au_bytes = (uint32_t)result->size;
    if (result->compatible_update)
        ++worker->h264.compatible_updates;
    unsigned index = (worker->output_head + worker->output_count) % OUTPUT_SLOTS;
    struct r18_transcode_au *out = &worker->output[index];
    out->generation = worker->generation;
    out->output_epoch = epoch.output;
    out->captured_ns = captured_ns;
    out->scheduled_ns = scheduled_ns;
    out->size = result->size;
    out->idr = result->idr;
    out->recovery = recovery;
    if (recovery) {
        worker->completed_recovery_ns = epoch.recovery_ns;
        worker->epoch.recovery_ns = 0;
    }
    memcpy(out->data, result->data, result->size);
    ++worker->output_count;
}

/* Prepare the selected picture and its credit while holding the worker lock,
 * so an output fence cannot split selection from the handoff. */
static int stage_picture(struct r18_transcode *worker, uint32_t ticket, struct frame_timing *timing)
{
    struct decoder_state *codec = &worker->decoder;
    if (!codec->candidate || !codec->candidate->buf[0])
        return 0;
    uint64_t captured_ns = codec->first_capture + codec->last_decoded;
    uint64_t tick = codec->last_decoded / FRAME_NS;
    if (codec->recovery_ns && captured_ns < codec->recovery_ns)
        return 0;
    if (AID_VIDEO_800X480 ? !codec->recovery_ns && tick < codec->next_tick :
                           codec->last_queued_capture_ns &&
                               captured_ns / 1000 <= codec->last_queued_capture_ns / 1000)
        return 0;
    uint64_t queued_ns = AID_VIDEO_800X480 ? timing_start(timing) : aa_debug_timing_now_ns();
    if (!AID_VIDEO_800X480 && !queued_ns)
        return AVERROR(EIO);
    AVFrame *picture = av_frame_alloc();
    if (!picture)
        return AVERROR(ENOMEM);
    av_frame_move_ref(picture, codec->candidate);
    struct encode_frame *pending = &worker->pending_encode[PENDING_PICTURES - 1];
    if (pending->picture) {
        if (pending->ready && timing->selection)
            ++timing->replaced;
        av_frame_free(&pending->picture);
    }
    for (unsigned i = PENDING_PICTURES - 1; i > 0; --i)
        worker->pending_encode[i] = worker->pending_encode[i - 1];
    worker->pending_encode[0] = (struct encode_frame){
        .picture = picture, .captured_ns = captured_ns, .ticket = ticket,
        .timing_selection = timing->selection, .queued_ns = queued_ns, .ready = 1
    };
    codec->last_queued_capture_ns = captured_ns;
    codec->next_tick = tick + 1;
    codec->recovery_ns = 0;
    pthread_cond_signal(&worker->encode_wake);
    return 0;
}

static int consume_picture(struct decoder_state *codec, int allow_encode, const char **stage)
{
    int64_t pts = codec->decoded->pts;
    if (pts == AV_NOPTS_VALUE)
        pts = codec->decoded->best_effort_timestamp;
    *stage = "decoded_clock";
    if (pts < 0 || (uint64_t)pts > codec->last_capture - codec->first_capture ||
        (!codec->decoded_any && pts != 0) ||
        (codec->decoded_any && (uint64_t)pts < codec->last_decoded))
        return AVERROR_INVALIDDATA;
    *stage = "input_geometry_or_format";
    AVFrame *input = codec->decoded;
    if (input->width != WIDE_W || input->height != WIDE_H || input->format != AV_PIX_FMT_YUV420P)
        return AVERROR_INVALIDDATA;
    for (unsigned plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        if (!input->data[plane] || input->linesize[plane] < (WIDE_W >> shift) ||
            (size_t)input->linesize[plane] > (size_t)PTRDIFF_MAX / (WIDE_H >> shift))
            return AVERROR_INVALIDDATA;
    }
    *stage = "decoded_corrupt";
    if ((input->flags & AV_FRAME_FLAG_CORRUPT) || input->decode_error_flags || !input->buf[0])
        return AVERROR_INVALIDDATA;
    codec->decoded_any = 1;
    codec->last_decoded = (uint64_t)pts;
    if (allow_encode) {
        av_frame_unref(codec->candidate);
        av_frame_move_ref(codec->candidate, input);
    }
    return 0;
}

static int decode(struct r18_transcode *worker, uint64_t captured_ns,
                  size_t size, size_t config_size, int allow_encode,
                  const char **stage, struct frame_timing *timing)
{
    struct decoder_state *codec = &worker->decoder;
    uint8_t *data = worker->packet + config_size;
    struct nals nals = scan_nals(data, size);
    *stage = "frame_annexb";
    if (nals.bad || !nals.vcl)
        return AVERROR_INVALIDDATA;
    if (!codec->first_capture) {
        *stage = "missing_initial_idr";
        if (!nals.idr)
            return AVERROR_INVALIDDATA;
        *stage = "missing_initial_config";
        if (nals.parameter_sets != 3 && !config_size)
            return AVERROR_INVALIDDATA;
        if (nals.parameter_sets != 3) {
            data = worker->packet;
            size += config_size;
        }
        *stage = "codec_open";
        pthread_mutex_lock(&ffmpeg_lock);
        int rc = decoder_open(codec);
        pthread_mutex_unlock(&ffmpeg_lock);
        if (rc < 0)
            return rc;
        codec->first_capture = captured_ns;
    }

    *stage = "capture_clock";
    if (captured_ns < codec->last_capture || captured_ns - codec->first_capture > INT64_MAX)
        return AVERROR_INVALIDDATA;
    codec->last_capture = captured_ns;
    uint64_t relative_ns = captured_ns - codec->first_capture;
    memset(data + size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    AVPacket packet = {0};
    packet.data = data;
    packet.size = (int)size;
    packet.pts = packet.dts = (int64_t)relative_ns;

    *stage = "avcodec_send_packet";
    pthread_mutex_lock(&ffmpeg_lock);
    uint64_t started = timing_start(timing);
    timing_cpu_start(timing);
    int rc = avcodec_send_packet(codec->decoder, &packet);
    timing_end(timing, R18_TIMING_DECODE, started);
    pthread_mutex_unlock(&ffmpeg_lock);
    if (rc < 0)
        return rc;
    for (;;) {
        *stage = "avcodec_receive_frame";
        pthread_mutex_lock(&ffmpeg_lock);
        started = timing_start(timing);
        timing_cpu_start(timing);
        rc = avcodec_receive_frame(codec->decoder, codec->decoded);
        timing_end(timing, R18_TIMING_DECODE, started);
        pthread_mutex_unlock(&ffmpeg_lock);
        if (rc == AVERROR(EAGAIN))
            return 0;
        if (rc < 0)
            return rc;
        rc = consume_picture(codec, allow_encode, stage);
        av_frame_unref(codec->decoded);
        if (rc)
            return rc;
    }
}

static void report_quarantine(struct r18_transcode *worker)
{
    if (worker->generation && worker->generation != worker->quarantine_reported_generation) {
        worker->failure_stage = worker->quarantine_stage;
        worker->failure_error = worker->quarantine_error;
    }
}

static void complete_frame(struct r18_transcode *worker, const char *stage, int rc)
{
    worker->completion = (struct r18_transcode_completion){
        worker->generation, worker->input.ticket, stage, rc
    };
    worker->frame_state = FRAME_COMPLETE;
}

static void quarantine(struct r18_transcode *worker, const char *stage, int rc)
{
    worker->quarantine_stage = stage;
    worker->quarantine_error = rc;
    if (worker->frame_state == FRAME_QUEUED || worker->frame_state == FRAME_RUNNING)
        complete_frame(worker, stage, rc);
    fence_input(worker);
    report_quarantine(worker);
}

/* Decoder only. VE never releases a reference into the decoder's FFmpeg
 * pools (the target build also has no AVBufferPool mutexes). */
static void release_decode_references(struct r18_transcode *worker)
{
    for (unsigned i = 0; i < PENDING_PICTURES; ++i) {
        struct encode_frame *pending = &worker->pending_encode[i];
        if (pending->canceled) {
            av_frame_free(&pending->picture);
            *pending = (struct encode_frame){0};
        }
    }
    if (worker->returned_picture) {
        av_frame_free(&worker->returned_picture);
        pthread_cond_signal(&worker->encode_wake);
    }
}

#if R18_DECODER_TARGET_PRIORITY
static struct r18_thread_priority thread_priority(int target)
{
    struct r18_thread_priority result = {.policy = -1, .before = -1, .after = -1};
    pthread_t self = pthread_self();
    struct sched_param params;
    result.error = pthread_getschedparam(self, &result.policy, &params);
    if (result.error)
        return result;
    result.before = result.after = params.sched_priority;
    if (target <= result.before)
        return result;
    params.sched_priority = target;
    result.error = pthread_setschedparam(self, result.policy, &params);
    if (!result.error) {
        result.error = pthread_getschedparam(self, &result.policy, &params);
        result.after = result.error ? -1 : params.sched_priority;
    }
    return result;
}
#endif

/* The encoder can invalidate a job, but the decoder releases its AVFrame. */
static struct encode_frame *oldest_pending(struct r18_transcode *worker, uint64_t now)
{
    for (unsigned i = PENDING_PICTURES; i > 0; --i) {
        struct encode_frame *pending = &worker->pending_encode[i - 1];
        if (!pending->ready)
            continue;
#if AID10_INPUT_480P
        /* The two-picture queue coalesces bursts. Skip only a capture the
         * transport already considers stale, including after a long pause. */
        if (pending->captured_ns >= now ||
            now - pending->captured_ns <= R18_VIDEO_MAX_CAPTURE_AGE_NS)
            return pending;
#else
        if (AID_VIDEO_800X480 || now - pending->queued_ns <= PENDING_MAX_NS)
            return pending;
#endif
        pending->ready = 0;
        pending->canceled = 1;
        pthread_cond_signal(&worker->wake);
    }
    return NULL;
}

static int wait_for_slot(struct r18_transcode *worker, uint64_t now, uint64_t slot)
{
#ifdef __APPLE__
    uint64_t deadline_ns = slot - now;
#else
    (void)now;
    uint64_t deadline_ns = slot;
#endif
    const struct timespec deadline = {
        .tv_sec = deadline_ns / 1000000000u, .tv_nsec = deadline_ns % 1000000000u
    };
#ifdef __APPLE__
    return pthread_cond_timedwait_relative_np(&worker->encode_wake, &worker->lock, &deadline);
#else
    return pthread_cond_timedwait(&worker->encode_wake, &worker->lock, &deadline);
#endif
}

static void *run_encoder(void *opaque)
{
    struct r18_transcode *worker = opaque;
    struct transcode_epoch epoch = {0};
    uint64_t cleanup_due = 0;
#if !AID_VIDEO_800X480
    uint64_t next_slot = 0;
#endif
    pthread_mutex_lock(&worker->lock);
#if R18_DECODER_TARGET_PRIORITY
    worker->caller_priority = thread_priority(R18_VE_CALLER_TARGET_PRIORITY);
#endif
    if (!worker->stopping) {
        worker->ready = 1;
        pthread_cond_broadcast(&worker->wake);
    }
    while (!worker->stopping) {
        if (!same_epoch(worker->epoch, epoch)) {
            int reset_encoder = worker->epoch.encoder_reset != epoch.encoder_reset;
#if AID10_SPEED_LIMIT
            int input_changed = worker->epoch.input != epoch.input;
#endif
            epoch = worker->epoch;
#if !AID_VIDEO_800X480
            next_slot = 0;
#endif
            if (reset_encoder) {
                pthread_mutex_unlock(&worker->lock);
                int rc = encoder_close(&worker->codec);
#if AID10_SPEED_LIMIT
                if (input_changed)
                    memset(&worker->codec.speed_sign, 0, sizeof(worker->codec.speed_sign));
#endif
                pthread_mutex_lock(&worker->lock);
                record_hw_state(worker, 1);
                if (rc < 0)
                    quarantine(worker, "ve_close", rc);
            }
            continue;
        }
        if (worker->codec.pending_cleanup) {
            /* The old session has proven safe. Keep decoding while the VE
             * owner retries only software cleanup, even with no phone data. */
            uint64_t now = aa_debug_timing_now_ns();
            if (now && !cleanup_due)
                cleanup_due = now + UINT64_C(1000000000);
            if (now && now < cleanup_due) {
                int wait = wait_for_slot(worker, now, cleanup_due);
                if (!wait || wait == ETIMEDOUT)
                    continue;
            }
            pthread_mutex_unlock(&worker->lock);
            if (!now || now < cleanup_due) {
                /* Clock or condvar error. Preserve the retry pause. */
                struct timespec pause = {1, 0};
                while (nanosleep(&pause, &pause) && errno == EINTR) {}
            }
            int rc = hwve_close_retryable(&worker->codec.pending_cleanup);
            pthread_mutex_lock(&worker->lock);
            cleanup_due = 0;
            record_hw_state(worker, 1);
            if (rc < 0)
                quarantine(worker, "ve_close", rc);
            continue;
        }
        int output_blocked = worker->output_count == OUTPUT_SLOTS ||
                             worker->output_count >= worker->output_room;
        if (!worker->pending_encode[0].ready || worker->returned_picture || output_blocked) {
            uint32_t selection = output_blocked && worker->pending_encode[0].ready &&
                                 !worker->returned_picture ?
                __atomic_load_n(&worker->timing_selection, __ATOMIC_ACQUIRE) : 0;
            uint64_t start = selection ? aa_debug_timing_now_ns() : 0;
            pthread_cond_wait(&worker->encode_wake, &worker->lock);
            if (start) {
                struct r18_codec_timing *timing = current_timing(worker, epoch, selection);
                uint64_t end = timing ? aa_debug_timing_now_ns() : 0;
                if (timing && end >= start)
                    aa_debug_timing_add(&timing->output_wait, end - start);
            }
            continue;
        }
        uint64_t now = 0, scheduled_ns = 0;
#if !AID_VIDEO_800X480
        now = aa_debug_timing_now_ns();
        if (!now) {
            discontinue(worker, "ve_clock", AVERROR(EIO), FAIL_OUTPUT);
            continue;
        }
#if !AID10_INPUT_480P
        /* Coalesce missed turns. A normal wake can be slightly late, but
         * a far-late launch would crowd the next turn. */
        if (next_slot && now > next_slot) {
            next_slot += (now - next_slot) / FRAME_NS * FRAME_NS;
            if (now - next_slot > DISPATCH_TOLERANCE_NS)
                next_slot += FRAME_NS;
        }
#endif
        if (now < next_slot) {
            int rc = wait_for_slot(worker, now, next_slot);
            if (rc && rc != ETIMEDOUT)
                discontinue(worker, "ve_wait", AVERROR(rc), FAIL_OUTPUT);
            continue;
        }
#endif
        struct encode_frame *pending = oldest_pending(worker, now);
        if (!pending)
            continue;
        struct encode_frame job = *pending;
        *pending = (struct encode_frame){0};
#if AID10_INPUT_480P
        /* A late wake can launch immediately. Start the next interval
         * here so a slow frame never causes a catch-up burst. The first
         * successful IDR still anchors the clock after hardware startup. */
        if (next_slot) {
            scheduled_ns = now;
            next_slot = now + FRAME_NS;
        }
#elif !AID_VIDEO_800X480
        scheduled_ns = next_slot;
        if (next_slot)
            next_slot += FRAME_NS;
#endif
        epoch.phone_generation = worker->generation;
        const int recovery = epoch.recovery_ns != 0;
        pthread_mutex_unlock(&worker->lock);

        struct frame_timing timing = {.selection = job.timing_selection};
        timing_end(&timing, R18_TIMING_VE_WAIT, job.timing_selection ? job.queued_ns : 0);
        const char *stage = "ve_encode";
        enum failure_scope scope = FAIL_OUTPUT;
        int rc = encode_picture(worker, epoch, job.picture, &stage, &scope, &timing, recovery);

        pthread_mutex_lock(&worker->lock);
        worker->returned_picture = job.picture;
        pthread_cond_signal(&worker->wake);
        record_hw_state(worker, worker->codec.encoder == NULL);
        record_frame_timing(worker, epoch, job.ticket, &timing);
        if (rc > 0 && same_epoch(worker->epoch, epoch)) {
#if !AID_VIDEO_800X480
            /* Hardware open and first IDR time must not skew the following phase. */
            if (!scheduled_ns) {
                scheduled_ns = aa_debug_timing_now_ns();
                if (!scheduled_ns) {
                    discontinue(worker, "ve_clock", AVERROR(EIO), FAIL_OUTPUT);
                    continue;
                }
                next_slot = scheduled_ns + FRAME_NS;
            }
#endif
            publish(worker, epoch, job.captured_ns, scheduled_ns, recovery);
            worker->codec.frame_failures = 0;
            record_ready(worker, epoch, job.ticket, &timing);
            epoch.recovery_ns = 0;
        } else if (rc < 0) {
            if (scope == FAIL_UNSAFE)
                quarantine(worker, stage, rc);
            else if (same_epoch(worker->epoch, epoch))
                discontinue(worker, stage, rc, scope);
            else if (worker->epoch.encoder_reset == epoch.encoder_reset)
                /* An IDR request alone fences output without closing VE.
                 * The superseded call failed, so close it before that IDR. */
                fence_output(worker, worker->epoch.recovery_ns, 1);
        }
    }
    pthread_mutex_unlock(&worker->lock);
    int rc = encoder_close(&worker->codec);
    if (worker->codec.pending_cleanup) {
        rc = hwve_close(worker->codec.pending_cleanup);
        worker->codec.pending_cleanup = NULL;
    }
    pthread_mutex_lock(&worker->lock);
    record_hw_state(worker, 1);
    if (rc && !worker->quarantine_stage) {
        worker->quarantine_stage = "ve_close";
        worker->quarantine_error = rc;
    }
    pthread_mutex_unlock(&worker->lock);
    if (rc)
        fprintf(stderr, "AA_CODEC_R18_CLOSE_ERROR rc=%d\n", rc);
    return NULL;
}

static void destroy_worker(struct r18_transcode *worker)
{
    pthread_cond_destroy(&worker->encode_wake);
    pthread_cond_destroy(&worker->wake);
    pthread_mutex_destroy(&worker->lock);
    free(worker->worker_path);
    free(worker);
}

static void *run_decoder(void *opaque)
{
    struct r18_transcode *worker = opaque;
    struct transcode_epoch epoch = {0};
    pthread_mutex_lock(&worker->lock);
    int encoder_started = !worker->stopping &&
        pthread_create(&worker->encode_thread, NULL, run_encoder, worker) == 0;
#if R18_DECODER_TARGET_PRIORITY
    /* The caller must inherit the original priority, not the decoder's. */
    if (encoder_started)
        worker->decoder_priority = thread_priority(R18_DECODER_TARGET_PRIORITY);
#endif
    if (!encoder_started && !worker->stopping) {
        worker->ready = -1;
        pthread_cond_broadcast(&worker->wake);
        while (!worker->stopping)
            pthread_cond_wait(&worker->wake, &worker->lock);
    }
    while (!worker->stopping) {
        release_decode_references(worker);
        if (!same_epoch(worker->epoch, epoch)) {
            int input_changed = worker->epoch.input != epoch.input;
            int reset_encoder = worker->epoch.encoder_reset != epoch.encoder_reset;
            epoch = worker->epoch;
            if (input_changed) {
                pthread_mutex_unlock(&worker->lock);
                decoder_close(&worker->decoder);
                pthread_mutex_lock(&worker->lock);
            } else if (reset_encoder) {
                worker->decoder.next_tick = 0;
            }
            worker->decoder.recovery_ns = epoch.recovery_ns;
            continue;
        }
        if (worker->frame_state != FRAME_QUEUED) {
            pthread_cond_wait(&worker->wake, &worker->lock);
            continue;
        }
        worker->frame_state = FRAME_RUNNING;
        epoch.phone_generation = worker->generation;
        const struct input_frame *input = &worker->input;
        uint32_t ticket = input->ticket;
        uint64_t captured_ns = input->captured_ns;
        size_t size = input->size;
        int allow_encode = input->allow_encode;
        size_t config_size = worker->decoder.first_capture ? 0 : worker->config_size;
        if (config_size)
            memcpy(worker->packet, worker->config, config_size);
        memcpy(worker->packet + config_size, input->data, size);
        pthread_mutex_unlock(&worker->lock);

        const char *stage = "decode";
        struct frame_timing timing = {
            .selection = __atomic_load_n(&worker->timing_selection, __ATOMIC_ACQUIRE)
        };
        int rc = decode(worker, captured_ns, size, config_size, allow_encode, &stage, &timing);
        pthread_mutex_lock(&worker->lock);
        if (worker->epoch.input == epoch.input) {
            if (!rc && (AID_VIDEO_800X480 || same_epoch(worker->epoch, epoch))) {
                if (!same_epoch(worker->epoch, epoch)) {
                    if (worker->epoch.encoder_reset != epoch.encoder_reset)
                        worker->decoder.next_tick = 0;
                    epoch = worker->epoch;
                    epoch.phone_generation = worker->generation;
                    worker->decoder.recovery_ns = epoch.recovery_ns;
                }
                stage = "ve_handoff";
                rc = stage_picture(worker, ticket, &timing);
            }
            record_frame_timing(worker, epoch, ticket, &timing);
            if (rc)
                fence_input(worker);
            complete_frame(worker, rc ? stage : NULL, rc);
        }
        if (worker->decoder.candidate)
            av_frame_unref(worker->decoder.candidate);
    }
    int destroy_on_exit = worker->destroy_on_exit;
    pthread_mutex_unlock(&worker->lock);
    if (encoder_started)
        pthread_join(worker->encode_thread, NULL);
    release_decode_references(worker);
    decoder_close(&worker->decoder);
    if (destroy_on_exit)
        destroy_worker(worker);
    return NULL;
}

static int init_wake(pthread_cond_t *wake)
{
#ifdef __APPLE__
    return pthread_cond_init(wake, NULL);
#else
    pthread_condattr_t attr;
    int error = pthread_condattr_init(&attr);
    if (error)
        return error;
    error = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (!error)
        error = pthread_cond_init(wake, &attr);
    pthread_condattr_destroy(&attr);
    return error;
#endif
}

static int wait_for_start(struct r18_transcode *worker, const struct timespec *deadline)
{
    while (!worker->ready) {
#ifdef __APPLE__
        struct timespec now, remaining;
        if (clock_gettime(CLOCK_MONOTONIC, &now))
            return errno;
        remaining.tv_sec = deadline->tv_sec - now.tv_sec;
        remaining.tv_nsec = deadline->tv_nsec - now.tv_nsec;
        if (remaining.tv_nsec < 0) {
            --remaining.tv_sec;
            remaining.tv_nsec += 1000000000L;
        }
        if (remaining.tv_sec < 0)
            return ETIMEDOUT;
        int error = pthread_cond_timedwait_relative_np(&worker->wake, &worker->lock, &remaining);
#else
        int error = pthread_cond_timedwait(&worker->wake, &worker->lock, deadline);
#endif
        if (error)
            return error;
    }
    return 0;
}

int r18_transcode_create(struct r18_transcode **out, const char *worker_path)
{
    if (!out)
        return R18_TRANSCODE_START_FAILED;
    *out = NULL;
    if (!worker_path || worker_path[0] != '/')
        return R18_TRANSCODE_START_FAILED;
    struct r18_transcode *worker = calloc(1, sizeof(*worker));
    if (!worker)
        return R18_TRANSCODE_START_FAILED;
    worker->output_room = UINT_MAX;
    worker->worker_path = strdup(worker_path);
    if (!worker->worker_path || pthread_mutex_init(&worker->lock, NULL))
        goto free_worker;
    if (init_wake(&worker->wake))
        goto destroy_lock;
    if (init_wake(&worker->encode_wake))
        goto destroy_wake;
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline) || pthread_mutex_lock(&worker->lock))
        goto destroy_encode_wake;
    deadline.tv_sec += WORKER_START_TIMEOUT_SECONDS;
    if (pthread_create(&worker->thread, NULL, run_decoder, worker)) {
        pthread_mutex_unlock(&worker->lock);
        goto destroy_encode_wake;
    }
    int error = wait_for_start(worker, &deadline);
    if (!error && worker->ready > 0) {
        pthread_mutex_unlock(&worker->lock);
        *out = worker;
        return R18_TRANSCODE_START_OK;
    }
    /* No work or ring has been handed to the thread. A late start owns
     * destruction, so returning failure does not depend on it running. */
    worker->stopping = 1;
    worker->destroy_on_exit = 1;
    pthread_cond_signal(&worker->encode_wake);
    pthread_cond_signal(&worker->wake);
    (void)pthread_detach(worker->thread);
    pthread_mutex_unlock(&worker->lock);
    return error == ETIMEDOUT ? R18_TRANSCODE_START_TIMEOUT : R18_TRANSCODE_START_FAILED;

destroy_encode_wake:
    pthread_cond_destroy(&worker->encode_wake);
destroy_wake:
    pthread_cond_destroy(&worker->wake);
destroy_lock:
    pthread_mutex_destroy(&worker->lock);
free_worker:
    free(worker->worker_path);
    free(worker);
    return R18_TRANSCODE_START_FAILED;
}

#if AID10_WIDGETS
void r18_transcode_set_widgets(struct r18_transcode *worker, struct aid_widget_runtime *widgets)
{
    __atomic_store_n(&worker->widgets, widgets, __ATOMIC_RELEASE);
}
#endif

void r18_transcode_reset(struct r18_transcode *worker, uint32_t generation)
{
    if (!worker)
        return;
    pthread_mutex_lock(&worker->lock);
    if (generation != worker->generation) {
        worker->config_size = 0;
        worker->timing.selection = 0;
#if AID10_WIDGETS
        struct aid_widget_runtime *widgets = __atomic_load_n(&worker->widgets, __ATOMIC_ACQUIRE);
        aid_widget_runtime_generation(widgets, generation);
#endif
    }
    worker->generation = generation;
    worker->frame_state = FRAME_IDLE;
    worker->failure_stage = NULL;
    if (worker->quarantine_stage)
        report_quarantine(worker);
    fence_input(worker);
    pthread_mutex_unlock(&worker->lock);
}

void r18_transcode_resync_output(struct r18_transcode *worker)
{
    if (!worker)
        return;
    pthread_mutex_lock(&worker->lock);
    fence_output(worker, worker->epoch.recovery_ns, 1);
    pthread_mutex_unlock(&worker->lock);
}

void r18_transcode_request_idr(struct r18_transcode *worker, uint64_t captured_at_or_after)
{
    if (!worker || !captured_at_or_after)
        return;
    pthread_mutex_lock(&worker->lock);
    /* The engine can observe a failure after its replacement IDR is
     * already in flight or ready. Repeating that request must keep it. */
    if (worker->generation && !worker->quarantine_stage &&
        captured_at_or_after != worker->epoch.recovery_ns &&
        captured_at_or_after != worker->completed_recovery_ns)
        fence_output(worker, captured_at_or_after, 0);
    pthread_mutex_unlock(&worker->lock);
}

static int set_config(struct r18_transcode *worker, const uint8_t *data, size_t size)
{
    struct nals nals = scan_nals(data, size);
    if (nals.bad || nals.vcl || nals.parameter_sets != 3) {
        worker->config_size = 0;
        discontinue(worker, "config_annexb", AVERROR_INVALIDDATA, FAIL_INPUT);
        return -1;
    }
    if (worker->config_size == size && !memcmp(worker->config, data, size))
        return 0;
    if (worker->submitted)
        discontinue(worker, "config_changed", 0, FAIL_INPUT);
    memcpy(worker->config, data, size);
    worker->config_size = size;
    return 0;
}

int r18_transcode_config(struct r18_transcode *worker, uint32_t generation,
                         const uint8_t *data, size_t size)
{
    if (!worker)
        return -1;
    pthread_mutex_lock(&worker->lock);
    int rc = -1;
    if (generation && generation == worker->generation && !worker->quarantine_stage &&
        worker->frame_state == FRAME_IDLE) {
        if (!data || !size || size > CONFIG_MAX) {
            worker->config_size = 0;
            discontinue(worker, "input_size", AVERROR_INVALIDDATA, FAIL_INPUT);
        } else {
            rc = set_config(worker, data, size);
        }
    }
    pthread_mutex_unlock(&worker->lock);
    return rc;
}

int r18_transcode_submit(struct r18_transcode *worker, uint32_t generation, uint32_t ticket,
                         const uint8_t *data, size_t size, uint64_t captured_ns,
                         int allow_encode)
{
    if (!worker || !captured_ns || !data || !size || size > R18_TRANSCODE_INPUT_MAX)
        return R18_TRANSCODE_REFUSED;
    pthread_mutex_lock(&worker->lock);
    int rc = R18_TRANSCODE_REFUSED;
    if (generation && generation == worker->generation && !worker->quarantine_stage) {
        rc = R18_TRANSCODE_BUSY;
        if (worker->frame_state == FRAME_IDLE) {
            struct input_frame *in = &worker->input;
            in->ticket = ticket;
            in->captured_ns = captured_ns;
            in->allow_encode = allow_encode;
            in->size = size;
            memcpy(in->data, data, size);
            worker->frame_state = FRAME_QUEUED;
            worker->submitted = 1;
            pthread_cond_signal(&worker->wake);
            rc = R18_TRANSCODE_SUBMITTED;
        }
    }
    pthread_mutex_unlock(&worker->lock);
    return rc;
}

int r18_transcode_completion(struct r18_transcode *worker, struct r18_transcode_completion *out)
{
    if (!worker || !out)
        return -1;
    pthread_mutex_lock(&worker->lock);
    int rc = R18_TRANSCODE_PENDING;
    if (worker->frame_state == FRAME_COMPLETE) {
        *out = worker->completion;
        worker->frame_state = FRAME_IDLE;
        rc = out->failure_stage ? R18_TRANSCODE_REJECTED : R18_TRANSCODE_PROCESSED;
    }
    pthread_mutex_unlock(&worker->lock);
    return rc;
}

void r18_transcode_set_output_room(struct r18_transcode *worker, unsigned room)
{
    pthread_mutex_lock(&worker->lock);
    if (worker->output_room != room) {
        worker->output_room = room;
        pthread_cond_signal(&worker->encode_wake);
    }
    pthread_mutex_unlock(&worker->lock);
}

int r18_transcode_poll(struct r18_transcode *worker, struct r18_transcode_au *out)
{
    if (!worker || !out)
        return -1;
    pthread_mutex_lock(&worker->lock);
    int rc = R18_TRANSCODE_EMPTY;
    if (worker->failure_stage) {
        out->generation = worker->generation;
        out->output_epoch = worker->epoch.output;
        out->captured_ns = 0;
        out->scheduled_ns = 0;
        out->size = 0;
        out->idr = 0;
        out->recovery = 0;
        out->failure_stage = worker->failure_stage;
        out->error = worker->failure_error;
        if (worker->quarantine_stage)
            worker->quarantine_reported_generation = worker->generation;
        worker->failure_stage = NULL;
        rc = R18_TRANSCODE_DISCONTINUITY;
    } else if (worker->output_count) {
        const struct r18_transcode_au *result = &worker->output[worker->output_head];
        out->generation = result->generation;
        out->output_epoch = result->output_epoch;
        out->captured_ns = result->captured_ns;
        out->scheduled_ns = result->scheduled_ns;
        out->size = result->size;
        out->idr = result->idr;
        out->recovery = result->recovery;
        out->failure_stage = NULL;
        out->error = 0;
        memcpy(out->data, result->data, result->size);
        worker->output_head = (worker->output_head + 1) % OUTPUT_SLOTS;
        --worker->output_count;
        /* The engine holds this AU and its slot until the next snapshot. */
        /* Room may have closed while this picture was encoding. Draining
         * the completed reference must not turn zero into unlimited room. */
        if (worker->output_room && worker->output_room != UINT_MAX)
            --worker->output_room;
        pthread_cond_signal(&worker->encode_wake);
        rc = R18_TRANSCODE_AU;
    }
    pthread_mutex_unlock(&worker->lock);
    return rc;
}

int r18_transcode_lock_output(struct r18_transcode *worker, uint64_t epoch)
{
    pthread_mutex_lock(&worker->lock);
    if (worker->epoch.output == epoch)
        return 1;
    pthread_mutex_unlock(&worker->lock);
    return 0;
}

void r18_transcode_unlock_output(struct r18_transcode *worker)
{
    pthread_mutex_unlock(&worker->lock);
}

void r18_transcode_h264_snapshot(struct r18_transcode *worker, struct aa_h264_snapshot *out)
{
    if (!out)
        return;
    if (!worker) {
        memset(out, 0, sizeof(*out));
        return;
    }

    const unsigned recent_slots = AA_H264_DIAGNOSTIC_RECORDS - 1;
    pthread_mutex_lock(&worker->lock);
    out->rejects = worker->h264.rejects;
    out->compatible_updates = worker->h264.compatible_updates;
    out->max_output_au_bytes = worker->h264.max_output_au_bytes;
    out->last_oversize_attempt_bytes = worker->h264.last_oversize_attempt_bytes;
    out->records = out->rejects < AA_H264_DIAGNOSTIC_RECORDS ?
        (unsigned)out->rejects : AA_H264_DIAGNOSTIC_RECORDS;
    if (out->records)
        out->rejection[0] = worker->h264.rejection[0];
    for (unsigned i = 1; i < out->records; ++i) {
        uint64_t sequence = out->rejects - out->records + i + 1;
        out->rejection[i] = worker->h264.rejection[1 + (sequence - 2) % recent_slots];
    }
    pthread_mutex_unlock(&worker->lock);
}

void r18_transcode_hw_snapshot(struct r18_transcode *worker, struct hwve_fault *first,
                               struct hwve_fault *last, unsigned *blocked,
                               struct hwve_intra_result *intra)
{
    pthread_mutex_lock(&worker->lock);
    *first = worker->first_fault;
    *last = worker->last_fault;
    *blocked = worker->quarantine_stage != NULL;
    *intra = worker->reported_intra;
    pthread_mutex_unlock(&worker->lock);
}

void r18_transcode_timing_select(struct r18_transcode *worker, uint32_t selection)
{
    __atomic_store_n(&worker->timing_selection, selection, __ATOMIC_RELEASE);
}

int r18_transcode_timing_snapshot(struct r18_transcode *worker, struct r18_codec_timing *out)
{
    uint32_t selection = __atomic_load_n(&worker->timing_selection, __ATOMIC_ACQUIRE);
    if (!selection)
        return 0;
    pthread_mutex_lock(&worker->lock);
    int current = worker->timing.selection == selection &&
                  worker->timing.generation == worker->generation;
    if (current) {
        *out = worker->timing;
#if R18_DECODER_TARGET_PRIORITY
        out->decoder_priority = worker->decoder_priority;
        out->caller_priority = worker->caller_priority;
#endif
    }
    pthread_mutex_unlock(&worker->lock);
    return current;
}

int r18_transcode_close_snapshot(struct r18_transcode *worker, struct aa_h264_snapshot *out,
                                  struct hwve_fault *first, struct hwve_fault *last)
{
    if (!worker)
        return 0;
    pthread_mutex_lock(&worker->lock);
    worker->stopping = 1;
    fence_input(worker);
    pthread_mutex_unlock(&worker->lock);
    pthread_join(worker->thread, NULL);
    if (out)
        r18_transcode_h264_snapshot(worker, out);
    if (first)
        *first = worker->first_fault;
    if (last)
        *last = worker->last_fault;
    int blocked = worker->quarantine_stage != NULL;
    destroy_worker(worker);
    return blocked;
}

void r18_transcode_close(struct r18_transcode *worker)
{
    (void)r18_transcode_close_snapshot(worker, NULL, NULL, NULL);
}
