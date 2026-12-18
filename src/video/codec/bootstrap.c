#define _POSIX_C_SOURCE 200809L

#include "bootstrap_data.h"
#include "../hardware/hwve.h"
#include "../../common/codec_bootstrap_exit.h"
#include "h264_annexb_r22.h"
#include "r16_engine.h"
#include "waiting_slate.h"
#include "ring_posix.h"
#include "r22_layout.h"
#if AID10_WIDGETS
#include "widget_runtime.h"
#endif

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef R14_BOOTSTRAP_INPUT
#define R14_BOOTSTRAP_INPUT AA_RING_INPUT_PATH
#endif
#ifndef R14_BOOTSTRAP_OUTPUT
#define R14_BOOTSTRAP_OUTPUT AA_RING_OUTPUT_PATH
#endif
#ifndef R14_BOOTSTRAP_STATUS
#define R14_BOOTSTRAP_STATUS "/dev/shmem/aa-permanent-native-codec.status"
#endif
#ifndef R22_H264_STATUS
#define R22_H264_STATUS "/dev/shmem/aa-permanent-native-h264.status"
#endif

#define NS_PER_MS UINT64_C(1000000)
#define REPORT_NS (500 * NS_PER_MS)
#define PARENT_CHECK_NS (500 * NS_PER_MS)
/* Each stage reports count/min/mean/max in microseconds. */
#define CODEC_TIMING_FMT "%" PRIu32 "/%" PRIu32 "/%" PRIu64 "/%" PRIu32
#define CODEC_TIMING_VALUES(stat) (stat).count, (stat).min_us, \
    ((stat).count ? (stat).total_us / (stat).count : UINT64_C(0)), (stat).max_us

static struct r16_engine engine;
static struct hwve_fault ve_first, ve_last;
static unsigned ve_blocked;
#define VE_FAULT_FMT "%u/%u/%u/%u/%u/%u/%u/%u/%u/%u/%u/%u"
#define VE_FAULT_VALUES(f) (unsigned)(f).op, (unsigned)(f).sequence, (unsigned)(f).stage, \
    (unsigned)(f).status, (unsigned)(f).result, (unsigned)(f).late, (unsigned)(f).safe_release, \
    (unsigned)(f).stop_sent, (unsigned)(f).stop_result, (unsigned)(f).stop_safe, \
    (unsigned)(f).lease_released, (unsigned)(f).lease_busy
/* operation/result/errno/expected dev/ino/observed dev/ino/mode */
#define VE_LEASE_FMT "%u/%u/%d/%" PRIx64 "/%" PRIx64 "/%" PRIx64 "/%" PRIx64 "/%o"
#define VE_LEASE_VALUES(f) (f).operation, (f).result, (f).error, (f).expected_dev, \
    (f).expected_ino, (f).observed_dev, (f).observed_ino, (f).observed_mode

static int valid_tables(const char *path)
{
    uint8_t bytes[R16_TS_TABLE_BYTES + 1];
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return 0;
    size_t used = 0;
    while (used < sizeof(bytes)) {
        ssize_t count = read(fd, bytes + used, sizeof(bytes) - used);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            int closed = close(fd) == 0;
            return count == 0 && closed && used == R16_TS_TABLE_BYTES &&
                   !memcmp(bytes, r14_tables, R16_TS_TABLE_BYTES);
        }
        used += (size_t)count;
    }
    close(fd);
    return 0;
}

static int disabled(const char *path)
{
    return access(path, F_OK) == 0 || errno != ENOENT;
}

static uint64_t now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) || (uint64_t)ts.tv_nsec >= UINT64_C(1000000000))
        return 0;
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static void status(const char *state, const char *boot, uint32_t generation, uint32_t reason,
                   const struct aa_h264_snapshot *snapshot, const struct r18_codec_timing *timing)
{
    int fd = open(R14_BOOTSTRAP_STATUS, O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK, 0600);
    if (fd < 0)
        return;
#if HWVE_WORKER_DIAGNOSTICS
    char line[3072];
#else
    char line[2048];
#endif
    struct hwve_intra_result intra = {0};
    if (engine.transcoder)
        r18_transcode_hw_snapshot(engine.transcoder, &ve_first, &ve_last, &ve_blocked, &intra);
    const char *failure = engine.first_fail_stage;
    if (!failure)
        failure = reason == AA_RING_REASON_CORRUPT ? "engine" : "none";
    int length = snprintf(line, sizeof(line),
                          "state=%s generation=%u phone=%u reason=%u boot=%s "
#if AID_VIDEO_800X480
                          "mode=r18-800x480 "
#else
                          "mode=r18-1024 "
#endif
                          "slate=%u aa=%u dropped=%u overflow=%u resync=%u "
                          "fail_stage=%s fail_gen=%u max_output_au_bytes=%" PRIu32
                          " last_oversize_attempt_bytes=%" PRIu32
                          " ve_blocked=%u ve_first=" VE_FAULT_FMT " ve_last=" VE_FAULT_FMT
                          " ve_first_clock=%d/%d ve_last_clock=%d/%d"
                          " ve_lease_pending=%u ve_lease_attempts=%u ve_lease_recovered=%u"
                          " ve_first_lease=" VE_LEASE_FMT " ve_last_lease_initial=" VE_LEASE_FMT
                          " ve_last_lease=" VE_LEASE_FMT
                          " aa_hwve_intra_effective=%" PRIu32 " aa_hwve_intra_fallback=%" PRIu32,
                          state, generation, engine.phone_generation, reason, boot,
                          engine.published_slate, engine.published_phone, engine.dropped,
                          engine.overflow, engine.resync, failure, engine.first_fail_generation,
                          snapshot->max_output_au_bytes, snapshot->last_oversize_attempt_bytes,
                          ve_blocked, VE_FAULT_VALUES(ve_first), VE_FAULT_VALUES(ve_last),
                          ve_first.clock_error, ve_first.stop_clock_error,
                          ve_last.clock_error, ve_last.stop_clock_error,
                          ve_last.lease_pending, ve_last.lease_attempts, ve_last.lease_recovered,
                          VE_LEASE_VALUES(ve_first.lease_first), VE_LEASE_VALUES(ve_last.lease_first),
                          VE_LEASE_VALUES(ve_last.lease_last),
                          intra.effective, intra.fallback_status);
    static const char tail[] = " complete=1\n";
    if (length > 0 && (size_t)length <= sizeof(line) - sizeof(tail)) {
        if (timing) {
            size_t available = sizeof(line) - (size_t)length - sizeof(tail) + 1u;
            int count = snprintf(line + length, available,
                                 " aa_timing_epoch=%" PRIu32 " aa_timing_gen=%" PRIu32
                                 " aa_codec_ticket=%" PRIu32 " aa_codec_last_stages=%u"
                                 " aa_codec_decode_us=" CODEC_TIMING_FMT
                                 " aa_codec_decode_cpu_us=" CODEC_TIMING_FMT
                                 " aa_codec_canvas_us=" CODEC_TIMING_FMT
                                 " aa_codec_ve_open_us=" CODEC_TIMING_FMT
                                  " aa_codec_ve_call_us=" CODEC_TIMING_FMT
                                  " aa_codec_ve_wait_us=" CODEC_TIMING_FMT
                                  " aa_codec_replaced=%" PRIu32
                                 " aa_codec_last_decode_us=%" PRIu64 " aa_codec_last_canvas_us=%" PRIu64
                                  " aa_codec_last_ve_open_us=%" PRIu64 " aa_codec_last_ve_call_us=%" PRIu64
                                  " aa_codec_last_ve_wait_us=%" PRIu64,
                                 timing->selection, timing->generation, timing->ticket, timing->last_stages,
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_DECODE]),
                                 CODEC_TIMING_VALUES(timing->decode_cpu),
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_CANVAS]),
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_VE_OPEN]),
                                  CODEC_TIMING_VALUES(timing->stages[R18_TIMING_VE_CALL]),
                                  CODEC_TIMING_VALUES(timing->stages[R18_TIMING_VE_WAIT]),
                                  timing->replaced,
                                 timing->last_ns[R18_TIMING_DECODE] / UINT64_C(1000),
                                 timing->last_ns[R18_TIMING_CANVAS] / UINT64_C(1000),
                                 timing->last_ns[R18_TIMING_VE_OPEN] / UINT64_C(1000),
                                  timing->last_ns[R18_TIMING_VE_CALL] / UINT64_C(1000),
                                  timing->last_ns[R18_TIMING_VE_WAIT] / UINT64_C(1000));
            if (count > 0 && (size_t)count < available)
                length += count;
#if HWVE_WORKER_DIAGNOSTICS
            if (timing->stages[R18_TIMING_HWVE_QUEUE].count) {
                available = sizeof(line) - (size_t)length - sizeof(tail) + 1u;
                count = snprintf(line + length, available,
                                 " aa_hwve_priority=%d/%d/%d/%d"
                                 " aa_hwve_queue_us=" CODEC_TIMING_FMT
                                 " aa_hwve_service_us=" CODEC_TIMING_FMT
                                 " aa_hwve_return_us=" CODEC_TIMING_FMT
                                 " aa_hwve_easylink_wait_us=" CODEC_TIMING_FMT
                                 " aa_hwve_codec_wake_us=" CODEC_TIMING_FMT
                                 " aa_hwve_worst=%" PRIu32 "/%u/%" PRIu32 "/%" PRIu64 "/%" PRIu64 "/%" PRIu64
                                 " aa_hwve_worst_detail=%u/%" PRIu64 "/%" PRIu64,
                                 timing->ve_priority_policy, timing->ve_priority_before,
                                 timing->ve_priority_after, timing->ve_priority_error,
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_HWVE_QUEUE]),
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_HWVE_SERVICE]),
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_HWVE_RETURN]),
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_HWVE_EASYLINK]),
                                 CODEC_TIMING_VALUES(timing->stages[R18_TIMING_HWVE_CODEC_WAKE]),
                                 timing->ve_worst.ticket, timing->ve_worst.idr, timing->ve_worst.bytes,
                                 timing->ve_worst.queue_ns / UINT64_C(1000),
                                 timing->ve_worst.service_ns / UINT64_C(1000),
                                 timing->ve_worst.return_ns / UINT64_C(1000),
                                 timing->ve_worst.detail_valid,
                                 timing->ve_worst.easylink_wait_ns / UINT64_C(1000),
                                 timing->ve_worst.codec_wake_ns / UINT64_C(1000));
                if (count > 0 && (size_t)count < available)
                    length += count;
            }
#endif
#if R18_DECODER_TARGET_PRIORITY
            const struct r18_thread_priority *d = &timing->decoder_priority, *c = &timing->caller_priority;
            available = sizeof(line) - (size_t)length - sizeof(tail) + 1u;
            count = snprintf(line + length, available,
                             " aa_decode_priority=%d/%d/%d/%d aa_ve_caller_priority=%d/%d/%d/%d",
                             d->policy, d->before, d->after, d->error,
                             c->policy, c->before, c->after, c->error);
            if (count > 0 && (size_t)count < available)
                length += count;
#endif
            available = sizeof(line) - (size_t)length - sizeof(tail) + 1u;
            count = snprintf(line + length, available,
                             " aa_codec_ready_gap_us=" CODEC_TIMING_FMT
                             " aa_codec_output_wait_us=" CODEC_TIMING_FMT
                             " aa_codec_output_wait_total_us=%" PRIu64
                             " aa_codec_ready_last_ms=%" PRIu64
                             " aa_codec_ready_worst=%" PRIu32 "/%" PRIu64 "/%" PRIu64 "/%" PRIu64
                             "/%u/%" PRIu64 "/%" PRIu64,
                             CODEC_TIMING_VALUES(timing->ready_interval),
                             CODEC_TIMING_VALUES(timing->output_wait), timing->output_wait.total_us,
                             timing->ready_last_ns / UINT64_C(1000000), timing->ready_worst.ticket,
                             timing->ready_worst.end_ns / UINT64_C(1000000),
                             timing->ready_worst.handoff_ns / UINT64_C(1000),
                             timing->ready_worst.call_ns / UINT64_C(1000),
                             timing->ready_worst.ve_detail,
                             timing->ready_worst.easy_ns / UINT64_C(1000),
                             timing->ready_worst.wake_ns / UINT64_C(1000));
            if (count > 0 && (size_t)count < available)
                length += count;
        }
        memcpy(line + length, tail, sizeof(tail) - 1u);
        (void)write(fd, line, (size_t)length + sizeof(tail) - 1u);
    }
    close(fd);
}

static int h264_status(const char *boot, const struct aa_h264_snapshot *snapshot)
{
    static const char hex_digits[] = "0123456789abcdef";
    char buffer[8192];
    int length = snprintf(buffer, sizeof(buffer),
                          "schema=r22-h264 boot=%s pid=%u rejects=%" PRIu64
                          " compatible_updates=%" PRIu64 " records=%u\n",
                          boot, (unsigned)getpid(), snapshot->rejects,
                          snapshot->compatible_updates, snapshot->records);
    if (length < 0 || (size_t)length >= sizeof(buffer))
        return -1;
    size_t used = (size_t)length;
    for (unsigned i = 0; i < snapshot->records; ++i) {
        const struct aa_h264_rejection *row = &snapshot->rejection[i];
        const struct aa_h264_detail *d = &row->detail;
        char prefix[2 * sizeof(d->prefix) + 1];
        for (unsigned j = 0; j < d->prefix_bytes; ++j) {
            prefix[2 * j] = hex_digits[d->prefix[j] >> 4];
            prefix[2 * j + 1] = hex_digits[d->prefix[j] & 15];
        }
        prefix[2 * d->prefix_bytes] = '\0';
        length = snprintf(buffer + used, sizeof(buffer) - used,
                          "seq=%" PRIu64 " ns=%" PRIu64 " phone=%" PRIu32
                          " input_epoch=%" PRIu64 " output_epoch=%" PRIu64
                          " frame=%" PRIu32 " reject=%u nal=%u packet_bytes=%" PRIu32
                          " nal_offset=%zu nal_bytes=%zu au_bytes=%" PRIu32 " insertion_bytes=%zu"
                          " active_id=%" PRIu32 " active_bytes=%" PRIu32 " active_hash=%08" PRIx32
                          " seen_id=%" PRIu32 " seen_bytes=%" PRIu32 " seen_hash=%08" PRIx32
                          " first_mb=%" PRIu32 " slice_type=%" PRIu32 " slice_pps=%" PRIu32
                          " previous_first_mb=%" PRIu32 " prefix=%s\n",
                          row->sequence, row->monotonic_ns, row->phone_generation,
                          row->input_epoch, row->output_epoch, row->frame, (unsigned)row->reject,
                          row->nal, row->packet_bytes, d->nal_offset, d->nal_bytes, row->au_bytes,
                          d->insertion_bytes, d->active_id, d->active_bytes, d->active_hash,
                          d->seen_id, d->seen_bytes, d->seen_hash,
                          d->first_mb, d->slice_type, d->slice_pps_id, d->previous_first_mb,
                          d->prefix_bytes ? prefix : "-");
        if (length < 0 || (size_t)length >= sizeof(buffer) - used)
            return -1;
        used += (size_t)length;
    }
    length = snprintf(buffer + used, sizeof(buffer) - used,
                      "rejects=%" PRIu64 " compatible_updates=%" PRIu64 " complete=1\n",
                      snapshot->rejects, snapshot->compatible_updates);
    if (length < 0 || (size_t)length >= sizeof(buffer) - used)
        return -1;
    used += (size_t)length;

    /* QNX shmem has no rename. Truncate first so a concurrent reader cannot
     * find an old completion marker after a partial publication. */
    int fd = open(R22_H264_STATUS, O_WRONLY | O_CREAT | O_TRUNC | O_NONBLOCK, 0600);
    if (fd < 0)
        return -1;
    ssize_t written;
    do {
        written = write(fd, buffer, used);
    } while (written < 0 && errno == EINTR);
    int closed = close(fd);
    return closed == 0 && written == (ssize_t)used ? 0 : -1;
}

static uint32_t run(const char *boot, const char *disable_path, uint32_t parent)
{
    const struct timespec idle = {0, 10000000};
    uint64_t next_report = 0, next_parent_check = 0;
    uint64_t last_rejects = UINT64_MAX, last_updates = UINT64_MAX;
    int last_live = -1;
    for (;;) {
        uint64_t now = now_ns();
        if (!now)
            return AA_RING_REASON_CORRUPT;
        if (disabled(disable_path))
            return AA_RING_REASON_SHUTDOWN;
        if ((uint32_t)getppid() != parent)
            return AA_RING_REASON_WRITER_LOST;
        if (now >= next_parent_check) {
            if (aa_ring_producer_alive(parent) != 1)
                return AA_RING_REASON_WRITER_LOST;
            next_parent_check = now + PARENT_CHECK_NS;
        }
        for (unsigned i = 0; i < R16_OUTPUT_MAX_AUS; ++i) {
            int progress = r16_engine_step(&engine, now);
            if (progress < 0)
                return AA_RING_REASON_CORRUPT;
            if (!progress)
                break;
            now = now_ns();
            if (!now)
                return AA_RING_REASON_CORRUPT;
        }
        if (now >= next_report || engine.live != last_live) {
            struct aa_h264_snapshot snapshot;
            struct r18_codec_timing timing;
            r18_transcode_timing_select(engine.transcoder, aa_debug_timing_epoch(boot, now));
            int timed = r18_transcode_timing_snapshot(engine.transcoder, &timing);
            r18_transcode_h264_snapshot(engine.transcoder, &snapshot);
            status(engine.live ? "aa" : "slate", boot, R16_ENGINE_GENERATION, 0,
                   &snapshot, timed ? &timing : NULL);
            if ((snapshot.rejects != last_rejects || snapshot.compatible_updates != last_updates) &&
                h264_status(boot, &snapshot) == 0) {
                last_rejects = snapshot.rejects;
                last_updates = snapshot.compatible_updates;
            }
            next_report = now + REPORT_NS;
            last_live = engine.live;
        }
        if (nanosleep(&idle, NULL) && errno != EINTR)
            return AA_RING_REASON_CORRUPT;
    }
}

int main(int argc, char **argv)
{
    uint64_t boot;
    uint32_t parent = (uint32_t)getppid();
    const char *disable_path = getenv("AA_PERMANENT_DISABLE");
    if (argc != 5 || strcmp(argv[1], "--permanent") || strcmp(argv[2], R14_BOOTSTRAP_INPUT) ||
        aa_ring_parse_boot_hex(argv[4], &boot) != AA_RING_OK || parent <= 1 ||
        !disable_path || !*disable_path || !valid_tables(argv[3]))
        return 2;
    if (disabled(disable_path))
        return 0;
    const struct aa_h264_snapshot empty_h264 = {0};
    (void)h264_status(argv[4], &empty_h264);

    struct aa_ring_mapping input = AA_RING_MAPPING_INIT, output = AA_RING_MAPPING_INIT;
    struct r18_transcode *transcoder = NULL;
#if AID10_WIDGETS
    struct aid_widget_runtime *widgets = NULL;
#endif
    const char *failure = "startup_input_attach";
    int exit_code = 3;
    if (aa_ring_attach(&input, argv[2], boot, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD))
        goto startup_failed;
    /* Keep the output pathname absent until the transcode threads are ready.
     * A timed-out process must leave no output for MOST to attach to and no
     * exclusive pathname that would block the next supervised attempt. */
    int started = r18_transcode_create(&transcoder,
        "/extbin/apps/bin/.aa-live-permanent-r1/aa-hwve-worker");
    if (started != R18_TRANSCODE_START_OK) {
        if (started == R18_TRANSCODE_START_TIMEOUT) {
            exit_code = AA_CODEC_PRESTREAM_TIMEOUT;
            failure = "startup_worker_timeout";
        } else {
            exit_code = 4;
            failure = "startup_worker";
        }
        goto startup_failed;
    }
    uint32_t reason = 0;
    if (disabled(disable_path))
        reason = AA_RING_REASON_SHUTDOWN;
    else if ((uint32_t)getppid() != parent || aa_ring_producer_alive(parent) != 1)
        reason = AA_RING_REASON_WRITER_LOST;
    if (reason) {
        r18_transcode_close(transcoder);
        aa_ring_detach(&output);
        aa_ring_detach(&input);
        status("terminated", argv[4], 0, reason, &empty_h264, NULL);
        return 0;
    }
    failure = "startup_output_create";
    if (aa_ring_create(&output, R14_BOOTSTRAP_OUTPUT, boot,
                       AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD))
        goto startup_failed;
    failure = "startup_engine";
    if (r16_engine_init(&engine, input.ring, output.ring, boot, parent, r14_tables,
                        r16_slate_au, sizeof(r16_slate_au), now_ns()))
        goto startup_failed;
    engine.transcoder = transcoder;
#if AID10_SPEED_LIMIT
    r18_transcode_set_speed_limit_source(transcoder, input.ring);
#endif
#if AID10_WIDGETS
    widgets = aid_widget_runtime_create(boot);
    r18_transcode_set_widgets(transcoder, widgets);
#endif
    reason = run(argv[4], disable_path, parent);
    uint64_t stopped_ns = now_ns();
    struct r18_codec_timing timing;
    r18_transcode_timing_select(transcoder, aa_debug_timing_epoch(argv[4], stopped_ns));
    int timed = r18_transcode_timing_snapshot(transcoder, &timing);
    int stopped = r16_engine_stop(&engine, reason, stopped_ns);
    struct aa_h264_snapshot snapshot;
    ve_blocked = r18_transcode_close_snapshot(transcoder, &snapshot, &ve_first, &ve_last);
#if AID10_WIDGETS
    aid_widget_runtime_destroy(widgets);
#endif
    if (ve_blocked && !engine.first_fail_stage)
        engine.first_fail_stage = "ve_close";
    (void)h264_status(argv[4], &snapshot);
    engine.transcoder = NULL;
    aa_ring_detach(&output);
    aa_ring_detach(&input);
    if (timed && aa_debug_timing_epoch(argv[4], now_ns()) != timing.selection)
        timed = 0;
    int clean = !stopped && !ve_blocked &&
        (reason == AA_RING_REASON_SHUTDOWN || reason == AA_RING_REASON_WRITER_LOST);
    status(clean ? "terminated" : "quarantined", argv[4], R16_ENGINE_GENERATION, reason,
           &snapshot, timed ? &timing : NULL);
    return clean ? 0 : 4;

startup_failed:
    engine.first_fail_stage = failure;
    r18_transcode_close(transcoder);
    aa_ring_detach(&output);
    aa_ring_detach(&input);
    status("quarantined", argv[4], 0, AA_RING_REASON_CORRUPT, &empty_h264, NULL);
    return exit_code;
}
