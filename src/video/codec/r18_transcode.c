#define _POSIX_C_SOURCE 200809L
#include "r18_transcode.h"

#include "h264_annexb_r22.h"
#include "hwve.h"
#include "r22_layout.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavutil/log.h>

enum {
    OUTPUT_W = R22_LAYOUT_OUTPUT_WIDTH, OUTPUT_H = R22_LAYOUT_OUTPUT_HEIGHT, OUTPUT_FPS = 25,
    OUTPUT_CODED_W = 1024, OUTPUT_CODED_H = 384,
    WIDE_W = R22_LAYOUT_INPUT_WIDTH, WIDE_H = R22_LAYOUT_INPUT_HEIGHT,
    FRAME_NS = 1000000000 / OUTPUT_FPS,
    CONFIG_MAX = 16384, OUTPUT_SLOTS = 4,
    VE_BITRATE = 5000000, VE_TIMEOUT_MS = 500, VE_LOG_SESSIONS = 4
};

#define HWVE_LIBRARY "/extbin/apps/lib/libScreenStream.so"
#define HWVE_LEASE "/dev/shmem/iva-hd-encoder.lease"

struct input_frame {
    uint32_t ticket;
    int allow_encode;
    uint64_t captured_ns;
    size_t size;
    uint8_t data[R18_TRANSCODE_INPUT_MAX];
};

struct pipeline {
    AVCodecContext *decoder;
    AVFrame *decoded, *canvas;
    struct hwve *encoder;
    struct aa_h264_headers headers;
    struct aa_h264_au au;
    uint64_t first_capture, last_capture, last_decoded, next_tick;
    unsigned decoded_any, encoded;
};

struct transcode_epoch {
    uint64_t input, output;
    uint32_t phone_generation;
};

enum failure_scope { FAIL_INPUT, FAIL_OUTPUT, FAIL_UNSAFE };
enum frame_state { FRAME_IDLE, FRAME_QUEUED, FRAME_RUNNING, FRAME_COMPLETE };

struct r18_transcode {
    pthread_mutex_t lock;
    pthread_cond_t wake;
    pthread_t thread;
    char *worker_path;

    struct transcode_epoch epoch;
    uint32_t generation, quarantine_reported_generation;
    struct aa_h264_snapshot h264;
    int stopping, submitted;
    const char *failure_stage, *quarantine_stage;
    int failure_error, quarantine_error;

    uint8_t config[CONFIG_MAX];
    size_t config_size;
    struct input_frame input;
    enum frame_state frame_state;
    struct r18_transcode_completion completion;
    struct r18_transcode_au output[OUTPUT_SLOTS];
    unsigned output_head, output_count;

    /* Worker-only state. One extra prefix allows config to be prepended to a
     * full-size phone AU without truncating it or relying on input padding. */
    struct pipeline codec;
    unsigned logged_sessions;
    uint8_t packet[R18_TRANSCODE_INPUT_MAX + CONFIG_MAX + AV_INPUT_BUFFER_PADDING_SIZE];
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

static void fence_output(struct r18_transcode *worker)
{
    ++worker->epoch.output;
    worker->output_head = worker->output_count = 0;
    pthread_cond_signal(&worker->wake);
}

static void fence_input(struct r18_transcode *worker)
{
    ++worker->epoch.input;
    worker->submitted = 0;
    fence_output(worker);
}

static void discontinue(struct r18_transcode *worker, const char *stage, int error,
                         enum failure_scope scope)
{
    if (scope == FAIL_OUTPUT)
        fence_output(worker);
    else
        fence_input(worker);
    if (!worker->failure_stage) {
        worker->failure_stage = stage;
        worker->failure_error = error;
    }
}

static int codec_open(struct pipeline *codec)
{
    const AVCodec *decoder = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!decoder)
        return AVERROR(ENOENT);
    codec->decoder = avcodec_alloc_context3(decoder);
    codec->decoded = av_frame_alloc();
    codec->canvas = av_frame_alloc();
    if (!codec->decoder || !codec->decoded || !codec->canvas)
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

    codec->canvas->format = AV_PIX_FMT_YUV420P;
    codec->canvas->width = OUTPUT_W;
    codec->canvas->height = OUTPUT_H;
    return av_frame_get_buffer(codec->canvas, 32);
}

static int encoder_close(struct pipeline *codec)
{
    int rc = codec->encoder ? hwve_close(codec->encoder) : 0;
    codec->encoder = NULL;
    memset(&codec->headers, 0, sizeof(codec->headers));
    codec->encoded = 0;
    codec->next_tick = 0;
    return rc;
}

static int codec_close(struct pipeline *codec)
{
    int rc = encoder_close(codec);
    av_frame_free(&codec->decoded);
    av_frame_free(&codec->canvas);
    avcodec_free_context(&codec->decoder);
    memset(codec, 0, sizeof(*codec));
    return rc;
}

/* Copy all source luma at its original scale. With an odd crop origin, each
 * output chroma sample lies halfway between two source samples vertically. */
static int make_picture(struct pipeline *codec)
{
    AVFrame *input = codec->decoded, *output = codec->canvas;
    int rc = av_frame_make_writable(output);
    if (rc < 0)
        return rc;
    for (int plane = 0; plane < 3; ++plane) {
        unsigned shift = plane != 0;
        unsigned width = OUTPUT_W >> shift, height = OUTPUT_H >> shift;
        unsigned cols = R22_LAYOUT_CONTENT_WIDTH >> shift, rows = R22_LAYOUT_CONTENT_HEIGHT >> shift;
        unsigned half_chroma_phase = shift && (R22_LAYOUT_SOURCE_Y & 1u);
        unsigned dst_x = R22_LAYOUT_DEST_X >> shift, dst_y = R22_LAYOUT_DEST_Y >> shift;
        int black = plane ? R22_LAYOUT_BLACK_UV : R22_LAYOUT_BLACK_Y;
        if (!input->data[plane] || !output->data[plane] ||
            input->linesize[plane] < input->width >> shift ||
            output->linesize[plane] < (int)width)
            return AVERROR_INVALIDDATA;
        unsigned src_stride = (unsigned)input->linesize[plane];
        unsigned dst_stride = (unsigned)output->linesize[plane];
        const uint8_t *src = input->data[plane] + (R22_LAYOUT_SOURCE_Y >> shift) * src_stride +
                             (R22_LAYOUT_SOURCE_X >> shift);
        uint8_t *dst = output->data[plane];
        for (unsigned row = 0; row < height; ++row, dst += dst_stride) {
            if (row < dst_y || row >= dst_y + rows) {
                memset(dst, black, width);
                continue;
            }
            memset(dst, black, dst_x);
            uint8_t *pixels = dst + dst_x;
            if (half_chroma_phase) {
                const uint8_t *next = src + src_stride;
                for (unsigned x = 0; x < cols; ++x)
                    pixels[x] = (uint8_t)(((unsigned)src[x] + next[x] + 1u) >> 1);
            } else {
                memcpy(pixels, src, cols);
            }
            memset(dst + dst_x + cols, black, width - dst_x - cols);
            src += src_stride;
        }
    }
    return 0;
}

static int eligible(struct r18_transcode *worker, struct transcode_epoch epoch)
{
    pthread_mutex_lock(&worker->lock);
    int eligible = same_epoch(worker->epoch, epoch) && worker->output_count < OUTPUT_SLOTS;
    pthread_mutex_unlock(&worker->lock);
    return eligible;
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

static int encode_picture(struct r18_transcode *worker, struct transcode_epoch epoch,
                          const char **stage, enum failure_scope *scope)
{
    struct pipeline *codec = &worker->codec;
    AVFrame *picture = codec->canvas;
    struct hwve_packet packet = {0};
    *scope = FAIL_OUTPUT;
    if (!codec->encoder) {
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
            .log = log
        };
        *stage = "ve_create";
        int rc = hwve_create(&codec->encoder, &config);
        if (rc) {
            if (!access(HWVE_LEASE, F_OK) || errno != ENOENT)
                *scope = FAIL_UNSAFE;
            return rc;
        }
    }
    /* A generation may be fenced during the hardware open. */
    if (!eligible(worker, epoch))
        return 0;
    *stage = "ve_encode";
    int rc = hwve_encode(codec->encoder, picture->data[0], (size_t)picture->linesize[0],
                         picture->data[1], (size_t)picture->linesize[1],
                         picture->data[2], (size_t)picture->linesize[2], &packet);
    if (rc)
        return rc;
    *stage = "ve_frame_order";
    if (packet.frame != codec->encoded++)
        return AVERROR_INVALIDDATA;
    *stage = "ve_annexb_contract";
    struct aa_h264_headers pending = codec->headers;
    if (aa_h264_normalize(&pending, OUTPUT_W, OUTPUT_H, packet.data, packet.bytes, &codec->au)) {
        record_h264_rejection(worker, epoch, &packet, &codec->au);
        return AVERROR_INVALIDDATA;
    }
    if (codec->au.idr) {
        memcpy(worker->inspect, codec->au.data, codec->au.size);
        memset(worker->inspect + codec->au.size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        *stage = "ve_coded_geometry";
        rc = check_coded_geometry(worker);
        if (rc)
            return rc;
    }
    if (codec->au.compatible_update) {
        *stage = "ve_annexb_contract";
        rc = check_update_picture(worker);
        if (rc) {
            record_h264_rejection(worker, epoch, &packet, &codec->au);
            return rc;
        }
    }
    codec->headers = pending;
    return 1;
}

static void publish(struct r18_transcode *worker, struct transcode_epoch epoch, uint64_t captured_ns)
{
    const struct aa_h264_au *result = &worker->codec.au;
    pthread_mutex_lock(&worker->lock);
    if (same_epoch(worker->epoch, epoch)) {
        if (result->size > worker->h264.max_output_au_bytes)
            worker->h264.max_output_au_bytes = (uint32_t)result->size;
        if (result->compatible_update)
            ++worker->h264.compatible_updates;
        /* The sole encoder reserved room before work. Only poll can lower
         * this count until the next encode. */
        unsigned index = (worker->output_head + worker->output_count) % OUTPUT_SLOTS;
        struct r18_transcode_au *out = &worker->output[index];
        out->generation = worker->generation;
        out->captured_ns = captured_ns;
        out->size = result->size;
        out->idr = result->idr;
        memcpy(out->data, result->data, result->size);
        ++worker->output_count;
    }
    pthread_mutex_unlock(&worker->lock);
}

static int consume_picture(struct r18_transcode *worker, struct transcode_epoch epoch,
                           int allow_encode, const char **stage, enum failure_scope *scope)
{
    struct pipeline *codec = &worker->codec;
    *scope = FAIL_INPUT;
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
    *stage = "decoded_corrupt";
    if ((input->flags & AV_FRAME_FLAG_CORRUPT) || input->decode_error_flags)
        return AVERROR_INVALIDDATA;
    codec->decoded_any = 1;
    codec->last_decoded = (uint64_t)pts;
    uint64_t tick = (uint64_t)pts / FRAME_NS;
    if (!allow_encode || tick < codec->next_tick || !eligible(worker, epoch))
        return 0;

    *stage = "make_picture";
    int rc = make_picture(codec);
    if (rc < 0)
        return rc;
    rc = encode_picture(worker, epoch, stage, scope);
    if (rc > 0) {
        codec->next_tick = tick + 1;
        publish(worker, epoch, codec->first_capture + (uint64_t)pts);
        return 0;
    }
    return rc;
}

static int decode(struct r18_transcode *worker, struct transcode_epoch epoch, uint64_t captured_ns,
                  size_t size, size_t config_size, int allow_encode,
                  const char **stage, enum failure_scope *scope)
{
    struct pipeline *codec = &worker->codec;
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
        int rc = codec_open(codec);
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
    int rc = avcodec_send_packet(codec->decoder, &packet);
    if (rc < 0)
        return rc;
    const char *output_failure = NULL;
    int output_error = 0;
    for (;;) {
        *scope = FAIL_INPUT;
        *stage = "avcodec_receive_frame";
        rc = avcodec_receive_frame(codec->decoder, codec->decoded);
        if (rc == AVERROR(EAGAIN)) {
            if (output_failure) {
                *scope = FAIL_OUTPUT;
                *stage = output_failure;
            }
            return output_error;
        }
        if (rc < 0)
            return rc;
        rc = consume_picture(worker, epoch, allow_encode && !output_failure, stage, scope);
        av_frame_unref(codec->decoded);
        if (rc && *scope != FAIL_OUTPUT)
            return rc;
        if (rc) {
            output_failure = *stage;
            output_error = rc;
        }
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

static void *run(void *opaque)
{
    struct r18_transcode *worker = opaque;
    struct transcode_epoch epoch = {0};
    pthread_mutex_lock(&worker->lock);
    while (!worker->stopping) {
        if (!same_epoch(worker->epoch, epoch)) {
            int input_changed = worker->epoch.input != epoch.input;
            epoch = worker->epoch;
            pthread_mutex_unlock(&worker->lock);
            int rc = input_changed ? codec_close(&worker->codec) : encoder_close(&worker->codec);
            pthread_mutex_lock(&worker->lock);
            if (rc)
                quarantine(worker, "ve_close", rc);
            continue;
        }
        if (worker->frame_state != FRAME_QUEUED) {
            pthread_cond_wait(&worker->wake, &worker->lock);
            continue;
        }
        worker->frame_state = FRAME_RUNNING;
        epoch.phone_generation = worker->generation;
        const struct input_frame *input = &worker->input;
        uint64_t captured_ns = input->captured_ns;
        size_t size = input->size;
        int allow_encode = input->allow_encode;
        size_t config_size = worker->codec.first_capture ? 0 : worker->config_size;
        if (config_size)
            memcpy(worker->packet, worker->config, config_size);
        memcpy(worker->packet + config_size, input->data, size);
        pthread_mutex_unlock(&worker->lock);

        const char *stage = "decode";
        enum failure_scope scope = FAIL_INPUT;
        int rc = decode(worker, epoch, captured_ns, size, config_size, allow_encode, &stage, &scope);
        pthread_mutex_lock(&worker->lock);
        if (rc && scope == FAIL_UNSAFE) {
            quarantine(worker, stage, rc);
        } else if (worker->epoch.input == epoch.input) {
            int rejected = rc && scope == FAIL_INPUT;
            if (rejected)
                fence_input(worker);
            else if (rc && worker->epoch.output == epoch.output)
                discontinue(worker, stage, rc, scope);
            complete_frame(worker, rejected ? stage : NULL, rejected ? rc : 0);
        }
    }
    pthread_mutex_unlock(&worker->lock);
    int rc = codec_close(&worker->codec);
    if (rc)
        fprintf(stderr, "AA_CODEC_R18_CLOSE_ERROR rc=%d\n", rc);
    return NULL;
}

int r18_transcode_create(struct r18_transcode **out, const char *worker_path)
{
    if (!out)
        return -1;
    *out = NULL;
    if (!worker_path || worker_path[0] != '/')
        return -1;
    struct r18_transcode *worker = calloc(1, sizeof(*worker));
    if (!worker)
        return -1;
    worker->worker_path = strdup(worker_path);
    if (!worker->worker_path || pthread_mutex_init(&worker->lock, NULL))
        goto free_worker;
    if (pthread_cond_init(&worker->wake, NULL))
        goto destroy_lock;
    if (pthread_create(&worker->thread, NULL, run, worker))
        goto destroy_wake;
    *out = worker;
    return 0;

destroy_wake:
    pthread_cond_destroy(&worker->wake);
destroy_lock:
    pthread_mutex_destroy(&worker->lock);
free_worker:
    free(worker->worker_path);
    free(worker);
    return -1;
}

void r18_transcode_reset(struct r18_transcode *worker, uint32_t generation)
{
    if (!worker)
        return;
    pthread_mutex_lock(&worker->lock);
    if (generation != worker->generation)
        worker->config_size = 0;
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
    fence_output(worker);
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

int r18_transcode_poll(struct r18_transcode *worker, struct r18_transcode_au *out)
{
    if (!worker || !out)
        return -1;
    pthread_mutex_lock(&worker->lock);
    int rc = R18_TRANSCODE_EMPTY;
    if (worker->failure_stage) {
        out->generation = worker->generation;
        out->captured_ns = 0;
        out->size = 0;
        out->idr = 0;
        out->failure_stage = worker->failure_stage;
        out->error = worker->failure_error;
        if (worker->quarantine_stage)
            worker->quarantine_reported_generation = worker->generation;
        worker->failure_stage = NULL;
        rc = R18_TRANSCODE_DISCONTINUITY;
    } else if (worker->output_count) {
        const struct r18_transcode_au *result = &worker->output[worker->output_head];
        out->generation = result->generation;
        out->captured_ns = result->captured_ns;
        out->size = result->size;
        out->idr = result->idr;
        out->failure_stage = NULL;
        out->error = 0;
        memcpy(out->data, result->data, result->size);
        worker->output_head = (worker->output_head + 1) % OUTPUT_SLOTS;
        --worker->output_count;
        rc = R18_TRANSCODE_AU;
    }
    pthread_mutex_unlock(&worker->lock);
    return rc;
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

void r18_transcode_close_h264_snapshot(struct r18_transcode *worker, struct aa_h264_snapshot *out)
{
    if (!worker)
        return;
    pthread_mutex_lock(&worker->lock);
    worker->stopping = 1;
    fence_input(worker);
    pthread_mutex_unlock(&worker->lock);
    pthread_join(worker->thread, NULL);
    if (out)
        r18_transcode_h264_snapshot(worker, out);
    pthread_cond_destroy(&worker->wake);
    pthread_mutex_destroy(&worker->lock);
    free(worker->worker_path);
    free(worker);
}

void r18_transcode_close(struct r18_transcode *worker)
{
    r18_transcode_close_h264_snapshot(worker, NULL);
}
