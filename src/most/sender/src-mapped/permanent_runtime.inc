#include "r14_focus_posix.h"
#include "tx_executor.h"
#include "process_identity.h"
#include "owner_lease.h"

static uint64_t g_perm_parent_start;
static unsigned g_perm_owner_epoch = 1;
#include "r14_recovery.h"
#include "r16_wire.h"
#include "cm_history.h"

static struct cm_history g_cm_history;
static unsigned char g_cm_history_dump[CM_HISTORY_DUMP_BYTES];
static unsigned g_cm_history_saved, g_cm_history_bytes;
static void permanent_cm_freeze(void)
{
    if (!g_cm_history_bytes)
        g_cm_history_bytes = cm_history_dump(&g_cm_history, g_perm_boot,
                                             g_cm_history_dump, sizeof g_cm_history_dump);
}
static int permanent_cm_write(const char *path, const void *data, unsigned bytes)
{
    int fd = open(path, Q_WRONLY | Q_CREAT | Q_EXCL, 0600);
    if (fd < 0) return 0;
    unsigned at = 0;
    while (at < bytes) {
        int written = write(fd, (const unsigned char *)data + at, bytes - at);
        if (written <= 0) break;
        at += (unsigned)written;
    }
    int closed = close(fd);
    if (at == bytes && closed == 0) return 1;
    unlink(path); /* Only the file just created by this call is owned. */
    return 0;
}
static void permanent_cm_save(void)
{
    if (g_cm_history_saved || !g_cm_history_bytes) return;
    if (!permanent_cm_write(ppath("cm.first-revoke.bin"), g_cm_history_dump, g_cm_history_bytes))
        return;
    char record[128];
    unsigned n = scpy(record, "boot="); n += scpy(record+n, g_perm_boot_hex);
    n += scpy(record+n, " state=CM_FROZEN bytes="); n += u2s(record+n, g_cm_history_bytes);
    n += scpy(record+n, " end=1\n");
    if (permanent_cm_write(ppath("cm.first-revoke.status"), record, n))
        g_cm_history_saved = 1;
}

enum { PERM_RESET_IDLE, PERM_RESET_RETIRING, PERM_RESET_STARTING };

/* Called by the existing pinned Most worker after its verified arm claim.
 * Only this thread drives route ownership, admission and stream state. */
struct permanent_runtime {
    struct aa_ring_mapping input, output;
    struct aa_perm_value command;
    struct r14_recovery recovery;
    struct r14_focus_mapping focus;
    struct aa_perm_stream stream;
    uint32_t phone_pid, phone_generation, focus_at;
    uint32_t view_epoch, view_pending_epoch;
    unsigned blocks, busy, tx_last_ms, tx_gap_ms, media_reason;
    unsigned iso_writes, callback_accepts;
    unsigned control_reason, first_media_reason, first_control_reason, first_failure_leg;
    unsigned first_raw_leg, first_trace_saved;
    uint32_t first_raw_fault;
    uint64_t first_raw_sample_ns;
    struct tx_route tx;
    struct tx_executor *executor;
    unsigned tx_id, tx_started_at;
    unsigned tx_first_stall_id, media_submitted_event;
    const char *disable_path;
    const char *status_state;
    unsigned status_at;
    unsigned requested_at, cleanup_at, last_status, source_seen_at, playing_stamp;
    unsigned route_lost, quarantined, waiting_clean, stopping, terminal;
    unsigned child_reaped, tx_attempted, tx_error;
    unsigned reset_stage, reset_at, reset_attempted;
    unsigned reset_ready, opted_out, closed_for_recovery;
    unsigned recovery_old_leg, recovery_baseline, recovery_binding, recovery_replug_at;
    unsigned last_recovery_note, last_recovery_owner, last_recovery_token;
    unsigned last_recovery_alive, last_recovery_route;
    unsigned initial_slate_at, initial_slate_pending, prior_ts_submitted, start_capture_state;
    uint32_t connection_owner, connection_token;
};

static int permanent_route_owned(void)
{
    return direct_binding.owned && direct_coid >= 0 &&
           rb_worker_read(0) == direct_binding.new_coid;
}

static void permanent_publish(struct permanent_runtime *runtime, unsigned flags)
{
    runtime->command.state = flags;
    runtime->command.stamp_ms = now_ms();
    aa_perm_write(&g_perm_map.page->command, runtime->command);
}

static unsigned permanent_hex(char *, uint32_t, unsigned);

static void permanent_status(struct permanent_runtime *runtime, const char *state)
{
    char report[448];
    runtime->status_state = state;
    runtime->status_at = now_ms();
    unsigned n = 0;
    n += scpy(report + n, "state="); n += scpy(report + n, state);
    n += scpy(report + n, " boot="); n += scpy(report + n, g_perm_boot_hex);
    n += scpy(report + n, " generation="); n += u2s(report + n, runtime->command.generation);
    n += scpy(report + n, " parent="); n += u2s(report + n, g_perm_pid);
    n += scpy(report + n, " start=");
    n += permanent_hex(report + n, (uint32_t)(g_perm_parent_start >> 32), 8);
    n += permanent_hex(report + n, (uint32_t)g_perm_parent_start, 8);
    n += scpy(report + n, " child="); n += u2s(report + n, endpoint_client_pid > 0 ?
                                                         (unsigned)endpoint_client_pid : 0u);
    n += scpy(report + n, " coid="); n += u2s(report + n, direct_coid < 0 ? 0u : (unsigned)direct_coid);
    n += scpy(report + n, " blocks="); n += u2s(report + n, runtime->blocks);
    n += scpy(report + n, " busy="); n += u2s(report + n, runtime->busy);
    n += scpy(report + n, " flags="); n += u2s(report + n, runtime->command.state);
    n += scpy(report + n, " cleanup="); n += u2s(report + n, runtime->command.detail);
    n += scpy(report + n, " heartbeat="); n += u2s(report + n, runtime->command.stamp_ms);
    n += scpy(report + n, " job="); n += u2s(report + n, runtime->tx_id);
    n += scpy(report + n, " tx_state="); n += u2s(report + n, tx_executor_state(runtime->executor));
    n += scpy(report + n, " end=1\n");
    /* QNX /dev/shmem has no rename. A complete one-write snapshot has a
     * closing marker. Restore checks that marker and the boot identity. */
    int fd = open(ppath(AA_PERM_STATUS_FILE), Q_WRONLY | Q_CREAT | Q_TRUNC | Q_NONBLOCK, 0600);
    if (fd >= 0) {
        write(fd, report, n);
        close(fd);
    }
}

static void permanent_status_refresh(struct permanent_runtime *runtime, unsigned now)
{
    if (runtime->status_state && (int32_t)(now - runtime->status_at) >= 500)
        permanent_status(runtime, runtime->status_state);
}

static unsigned permanent_hex(char *out, uint32_t value, unsigned digits)
{
    const char alphabet[] = "0123456789abcdef";
    for (unsigned i = digits; i; --i) {
        out[i - 1] = alphabet[value & 15u];
        value >>= 4;
    }
    return digits;
}

static void permanent_write_media_status(struct permanent_runtime *runtime, const char *state,
                                         const char *name)
{
    char report[512];
    unsigned n = scpy(report, "state="); n += scpy(report + n, state);
    n += scpy(report + n, " boot="); n += scpy(report + n, g_perm_boot_hex);
    n += scpy(report + n, " generation="); n += u2s(report + n, runtime->recovery.source_generation);
    n += scpy(report + n, " leg="); n += u2s(report + n, runtime->recovery.leg);
    n += scpy(report + n, " epoch="); n += u2s(report + n, runtime->recovery.epoch);
    n += scpy(report + n, " view="); n += u2s(report + n, runtime->view_pending_epoch);
    n += scpy(report + n, " blocks="); n += u2s(report + n, runtime->blocks);
    n += scpy(report + n, " busy="); n += u2s(report + n, runtime->busy);
    n += scpy(report + n, " reason="); n += u2s(report + n, runtime->media_reason);
    n += scpy(report + n, " control_reason="); n += u2s(report + n, runtime->control_reason);
    n += scpy(report + n, " first_reason="); n += u2s(report + n, runtime->first_media_reason);
    n += scpy(report + n, " first_control="); n += u2s(report + n, runtime->first_control_reason);
    n += scpy(report + n, " first_leg="); n += u2s(report + n, runtime->first_failure_leg);
    n += scpy(report + n, " gap_ms="); n += u2s(report + n, runtime->tx_gap_ms);
    n += scpy(report + n, " last_ms="); n += u2s(report + n, runtime->tx_last_ms);
    n += scpy(report + n, " iso_write_ok="); n += u2s(report + n, runtime->iso_writes);
    n += scpy(report + n, " callback_accepted="); n += u2s(report + n, runtime->callback_accepts);
    n += scpy(report + n, " source=");
    n += scpy(report + n, runtime->stream.last_source == R16_SOURCE_AA ? "aa" :
                         runtime->stream.last_source == R16_SOURCE_SLATE ? "slate" : "none");
    n += scpy(report + n, " aa_runs="); n += u2s(report + n, runtime->stream.aa_runs);
    n += scpy(report + n, " aa_frames="); n += u2s(report + n, runtime->stream.aa_frames);
    n += scpy(report + n, " slate_frames="); n += u2s(report + n, runtime->stream.slate_frames);
    n += scpy(report + n, " clock_blocks="); n += u2s(report + n, runtime->stream.clock_blocks);
    n += scpy(report + n, " phone_generation="); n += u2s(report + n, runtime->stream.last_phone_generation);
    n += scpy(report + n, " discarded="); n += u2s(report + n, runtime->stream.discarded);
    if (runtime->first_raw_leg) {
        n += scpy(report + n, " r16_fault=");
        n += permanent_hex(report + n, runtime->first_raw_fault, 2);
        n += permanent_hex(report + n, runtime->first_raw_leg, 8);
        n += permanent_hex(report + n, (uint32_t)(runtime->first_raw_sample_ns / 1000u), 8);
    }
    n += scpy(report + n, " end=1\n");
    int fd = open(ppath(name), Q_WRONLY | Q_CREAT | Q_TRUNC | Q_NONBLOCK, 0600);
    if (fd >= 0) {
        write(fd, report, n);
        close(fd);
    }
}

static void permanent_media_status(struct permanent_runtime *runtime, const char *state)
{
    permanent_write_media_status(runtime, state, "media.status");
}

static int permanent_prepare(void)
{
    struct permanent_runtime runtime = {.tx = {.fd = -1}};
    g_perm_pid = (unsigned)getpid();
    const char *disable = getenv(AA_PERM_DISABLE_ENV);
    const char *expected = AA_PERM_DISABLE_PATH;
    unsigned equal = 0;
    if (disable) while (disable[equal] && disable[equal] == expected[equal]) ++equal;
    g_perm_parent_start = process_identity_start(g_perm_pid);
    if (!g_perm_boot || !g_perm_parent_start || !disable || expected[equal] || disable[equal]) {
        permanent_status(&runtime, "CONFIG_ERROR");
        return 0;
    }
    char receipt[104];
    unsigned n = scpy(receipt, "boot=");
    n += scpy(receipt + n, g_perm_boot_hex);
    n += scpy(receipt + n, " parent=");
    n += u2s(receipt + n, g_perm_pid);
    n += scpy(receipt + n, " start=");
    n += permanent_hex(receipt + n, (uint32_t)(g_perm_parent_start >> 32), 8);
    n += permanent_hex(receipt + n, (uint32_t)g_perm_parent_start, 8);
    n += scpy(receipt + n, " epoch=1 end=1\n");
    if (aa_perm_disable_requested(AA_PERM_DISABLE_PATH)) return 0;
    if (!aa_perm_publish_started(ppath(AA_PERM_STARTED_FILE), receipt, n)) {
        struct aa_owner_lease old;
        if (!aa_owner_read(ppath(AA_PERM_AUTHORITY_FILE), g_perm_boot, &old) ||
            old.epoch != 1 || old.pid == g_perm_pid)
            return 0;
        char paths[2][96];
        scpy(paths[0], ppath(AA_PERM_SPAWN_INTENT_FILE));
        scpy(paths[1], ppath(AA_PERM_PAGE_FILE));
        if (!aa_owner_no_spawn(&old, paths[0], paths[1], R14_FOCUS_PATH)) {
            static const char restricted[] = "ACTIVE_OWNER_TAKEOVER_RESTRICTED\n";
            (void)aa_perm_publish_started(ppath(AA_PERM_TAKEOVER_FILE), restricted,
                                          sizeof restricted - 1u);
            return 0;
        }
        if (!aa_owner_publish(ppath(AA_PERM_SUCCESSOR_FILE), g_perm_boot,
                              g_perm_pid, g_perm_parent_start, 2))
            return 0;
        g_perm_owner_epoch = 2;
        return 2;
    }
    permanent_status(&runtime, "WAIT_ARM");
    return 1;
}

static int permanent_wait_arm(unsigned budget, char *why, unsigned capacity)
{
    struct permanent_runtime runtime = {.tx = {.fd = -1}};
    unsigned start = now_ms();
    for (unsigned i = 0; i <= budget / ARM_POLL_MS + 1u; ++i) {
        if (aa_perm_disable_requested(AA_PERM_DISABLE_PATH)) {
            permanent_status(&runtime, "DISABLED");
            return ARM_WAIT_EXPIRED;
        }
        int ready = aa_perm_arm_ready(ppath(AA_PERM_ARM_READY_FILE));
        if (ready < 0) {
            permanent_status(&runtime, "ARM_REJECTED");
            return ARM_POLL_FOREIGN;
        }
        if (ready == 1) {
            int state = arm_poll(arm_table(), g_dir, g_shmem, why, capacity);
            if (state == ARM_POLL_VALID) return state;
            permanent_status(&runtime, "ARM_REJECTED");
            return state == ARM_POLL_ABSENT ? ARM_POLL_FOREIGN : state;
        }
        if (g_clock_bad || now_ms() - start >= budget) break;
        if (ms_sleep(ARM_POLL_MS) != 0) break;
    }
    permanent_status(&runtime, "ARM_EXPIRED");
    return ARM_WAIT_EXPIRED;
}

static uint64_t permanent_ns(void *context)
{
    (void)context;
    struct { long s; long ns; } time;
    if (clock_gettime(AAV_CLOCK_MONOTONIC, &time) != 0 ||
        time.s < 0 || time.ns < 0 || time.ns >= 1000000000L) {
        g_clock_bad = 1;
        return 0;
    }
    return (uint64_t)time.s * UINT64_C(1000000000) + (unsigned long)time.ns;
}

static int permanent_control_owned(const struct permanent_runtime *runtime, uint32_t generation)
{
    return !g_clock_bad && !runtime->stopping && !runtime->quarantined &&
           r14_recovery_matches(&runtime->recovery, runtime->command.generation,
                                 runtime->stream.owner, generation) &&
           rd32(A_READY_ST) == 7u && permanent_route_owned();
}

static enum aa_perm_gate permanent_permit(void *context, uint32_t generation)
{
    struct permanent_runtime *runtime = context;
    if (!permanent_control_owned(runtime, generation) || !live_owner_running(endpoint_client_pid))
        return AA_PERM_DENY;
    enum aa_perm_gate gate = aa_perm_may_tx(g_perm_map.page, g_perm_boot, g_perm_pid,
                                           (unsigned)endpoint_client_pid, runtime->recovery.leg,
                                           runtime->view_epoch, now_ms);
    return !g_clock_bad && rd32(A_READY_ST) == 7u ? gate : AA_PERM_DENY;
}

/* Recheck peer revocation after all potentially yielding work. This fence
 * uses the attempt clock and only coherent shared words/MMIO. */
static enum aa_perm_gate permanent_permit_final(void *context, uint32_t generation, uint32_t now)
{
    struct permanent_runtime *runtime = context;
    struct aa_perm_page *page = g_perm_map.page;
    uint32_t child = (unsigned)endpoint_client_pid;
    struct aa_perm_value command, reply;
    if (!permanent_control_owned(runtime, generation) || !child ||
        !aa_perm_matches(page, g_perm_boot, g_perm_pid) || aa_perm_get(&page->child_pid) != child)
        return AA_PERM_DENY;
    if (!aa_perm_read(&page->command, &command) || !aa_perm_read(&page->reply, &reply))
        return AA_PERM_RETRY;
    if (command.generation != runtime->recovery.leg || command.state != AA_PERM_ROUTE ||
        reply.generation != command.generation)
        return AA_PERM_DENY;
    if (reply.state != AA_PERM_PLAYING && !(reply.state == AA_PERM_PAUSED && reply.detail))
        return AA_PERM_DENY;
    if (aa_perm_fresh(now, reply.stamp_ms, AA_PERM_TTL_MS)) {
        return reply.state == AA_PERM_PLAYING && reply.detail == runtime->view_epoch
            ? AA_PERM_ALLOW : AA_PERM_RETRY;
    }
    return aa_perm_fresh(reply.stamp_ms, now, AA_PERM_TTL_MS) ? AA_PERM_RETRY : AA_PERM_DENY;
}

/* The receiver can be invisible despite local driver acceptance. Preserve
 * only the initial marker and static slate, with the exact boot and leg.
 * QNX shmem lacks rename, so a single bounded write carries its byte count
 * and closing magic. Neither capture nor its failure affects admission. */
static void permanent_capture_start(struct permanent_runtime *runtime, const void *bytes,
                                    unsigned size, unsigned now)
{
    enum { HEADER = 36, TRAILER = 4, CAPTURED = 2 };
    static uint8_t capture[HEADER + 2 * AA_PERM_BLOCK_BYTES + TRAILER];
    if (runtime->start_capture_state == CAPTURED ||
        runtime->blocks > 2 || size != AA_PERM_BLOCK_BYTES)
        return;
    int marker = runtime->stream.discontinuity && !runtime->stream.submitted;
    if (!marker && (runtime->stream.pes.type != R16_SOURCE_SLATE || runtime->stream.offset))
        return;
    if (!runtime->start_capture_state) {
        memcpy(capture, "TSP1", 4);
        r16_put64(capture + 8, g_perm_boot);
        r16_put32(capture + 16, runtime->command.generation);
        r16_put32(capture + 20, runtime->recovery.source_generation);
        r16_put32(capture + 24, now);
        r16_put32(capture + 32, (marker ? 1u : 0u) | (runtime->tx.fd >= 0 ? 2u : 0u));
    }
    unsigned end = HEADER + runtime->start_capture_state * AA_PERM_BLOCK_BYTES + size;
    memcpy(capture + end - size, bytes, size);
    if (marker) {
        runtime->start_capture_state = 1;
        return;
    }
    runtime->start_capture_state = CAPTURED;
    r16_put32(capture + 4, end + TRAILER);
    r16_put32(capture + 28, now);
    memcpy(capture + end, "TSE1", TRAILER);
    int fd = open(ppath("tx-start.bin"), Q_WRONLY | Q_CREAT | Q_TRUNC | Q_NONBLOCK, 0600);
    if (fd >= 0) {
        long written = write(fd, capture, end + TRAILER);
        int close_rc = close(fd);
        if (written != (long)(end + TRAILER) || close_rc != 0)
            unlink(ppath("tx-start.bin"));
    }
}

/* The executor owns only the bounded block and lower call. It must not
 * write stream state, clocks, diagnostics, route state or mappings. */
static uint64_t permanent_tx_clock_ns(void)
{
    struct { long s; long ns; } time;
    if (clock_gettime(AAV_CLOCK_MONOTONIC, &time) != 0 ||
        time.s < 0 || time.ns < 0 || time.ns >= 1000000000L)
        return 0;
    return (uint64_t)time.s * 1000000000u + (unsigned)time.ns;
}

static unsigned permanent_tx_now(void)
{
    return (unsigned)(permanent_tx_clock_ns() / 1000000u);
}

static int permanent_tx_driver(const struct tx_job *job, const void *bytes)
{
    if (!aa_perm_tx_entry_allowed(&job->fence, job->generation,
                                  job->view_epoch, permanent_tx_now) ||
        rd32(A_READY_ST) != 7u || rb_worker_read(0) != job->fence.coid)
        return AA_PERM_TX_CANCELLED;
    if (job->fence.entry_deadline_ns) {
        uint64_t ns = permanent_tx_clock_ns();
        if (!ns || ns > job->fence.entry_deadline_ns) return AA_PERM_TX_EXPIRED;
    }
    if (job->fd >= 0) {
        long written = write(job->fd, bytes, job->size);
        if (written == (long)job->size) return 1;
        if (written == 0 || (written < 0 && errno_get() == Q_EAGAIN)) return 0;
        return -1;
    }
    int result = ((tx_fn_t)A_TX_FN)(bytes, job->size);
    return result == 0 || result == 1 ? result : -1;
}

static int permanent_tx(void *context, const void *bytes, unsigned short size)
{
    struct permanent_runtime *runtime = context;
    unsigned id = runtime->tx_id + 1u;
    if (!id) return -1;
    struct aa_perm_tx_fence fence = {
        .control = g_perm_map.page, .boot = g_perm_boot, .parent = g_perm_pid,
        .child = (uint32_t)endpoint_client_pid, .coid = (uint32_t)direct_coid,
        .output = runtime->output.ring, .output_pid = runtime->stream.owner,
        .output_generation = runtime->stream.generation,
        .phone_generation = runtime->stream.prepared.phone_generation,
        .entry_deadline_ns = runtime->stream.prepared.entry_deadline_ns
    };
    if (fence.phone_generation) {
        struct aa_ring_snapshot phone;
        fence.input = runtime->input.ring;
        if (!fence.input || aa_ring_snapshot(fence.input, &phone) != AA_RING_OK ||
            phone.generation != fence.phone_generation || !phone.producer_pid)
            return AA_PERM_TX_CANCELLED;
        fence.phone_pid = phone.producer_pid;
    }
    struct release_record record = {
        .generation = runtime->command.generation, .context = g_perm_pid,
        .function = 70, .tag = id, .resource = (uint32_t)runtime->tx.fd,
        .state = SUBMITTING
    };
    struct release_lane *ledger = &g_perm_map.page->mutation[MUT_TX];
    release_write(ledger, record);
    if (!tx_executor_submit(runtime->executor, record.generation, id, runtime->view_epoch,
                            runtime->tx.fd, bytes, size, &fence)) {
        record.state = NOT_SUBMITTED;
        release_write(ledger, record);
        return -1;
    }
    runtime->tx_id = id;
    runtime->tx_started_at = now_ms();
    return AA_PERM_TX_COMPLETE_PENDING;
}

static void
permanent_media_fault(struct permanent_runtime *, unsigned, unsigned, unsigned);

static void permanent_tx_note(const char *name, unsigned generation, unsigned job, unsigned value)
{
    char note[160];
    unsigned n = scpy(note, "boot="); n += scpy(note + n, g_perm_boot_hex);
    n += scpy(note + n, " generation="); n += u2s(note + n, generation);
    n += scpy(note + n, " job="); n += u2s(note + n, job);
    n += scpy(note + n, " value="); n += u2s(note + n, value);
    n += scpy(note + n, " end=1\n");
    (void)permanent_cm_write(ppath(name), note, n);
}

static void permanent_tx_collect(struct permanent_runtime *runtime, unsigned now)
{
    struct tx_job job;
    if (!tx_executor_collect(runtime->executor, &job)) return;
    if (job.generation != runtime->command.generation || job.id != runtime->tx_id ||
        job.fd != runtime->tx.fd || !runtime->stream.prepared.active) {
        runtime->tx_error = 1;
        return;
    }

    int result = job.result;
    if (job.id == runtime->tx_first_stall_id)
        permanent_tx_note("tx.return-after-stall.status", job.generation, job.id, (unsigned)result);
    struct release_record record;
    struct release_lane *ledger = &g_perm_map.page->mutation[MUT_TX];
    if (!release_read(ledger, &record) || record.tag != job.id ||
        record.generation != job.generation || record.state != SUBMITTING) {
        runtime->tx_error = 1;
        return;
    }
    int no_entry = result == AA_PERM_TX_CANCELLED || result == AA_PERM_TX_EXPIRED;
    record.state = result == 1 ? SUBMITTED : result == 0 || no_entry ? NOT_SUBMITTED : DELIVERY_UNKNOWN;
    record.result = (uint32_t)result;
    release_write(ledger, record);
    if (!no_entry) {
        runtime->tx_attempted = 1;
        int trace_result = 0;
        if (result == 0) {
            ++runtime->busy;
            trace_result = job.fd >= 0 ? 2 : rd32(A_READY_ST) != 7u ? 1 : rd32(A_BUSY) ? 2 : 3;
        } else if (result != 1) {
            trace_result = 0x41;
            runtime->tx_error = 1;
        }
        tx_trace_submit(job.size, trace_result, runtime->stream.block);
    }
    if (result == 1) {
        ++runtime->blocks;
        if (!runtime->media_submitted_event && !runtime->stream.prepared.clock_only) {
            runtime->media_submitted_event = 1;
            log_line("MEDIA_SUBMITTED", job.generation, "source", runtime->stream.pes.type);
        }
        if (job.fd >= 0) ++runtime->iso_writes;
        else ++runtime->callback_accepts;
        unsigned gap = now - runtime->tx_last_ms;
        if (runtime->tx_last_ms && gap > runtime->tx_gap_ms) runtime->tx_gap_ms = gap;
        runtime->tx_last_ms = now;
        permanent_capture_start(runtime, runtime->stream.block, job.size, now);
    }
    if (aa_perm_stream_complete(&runtime->stream, runtime->output.ring, result, now) ==
         AA_PERM_STREAM_ERROR) {
        unsigned fault = runtime->stream.fault;
        permanent_media_fault(runtime, fault == AA_PERM_FAULT_BUSY ? AA_RING_REASON_OVERLOAD :
                              fault == AA_PERM_FAULT_RING ? AA_RING_REASON_CORRUPT :
                              AA_RING_REASON_INTERRUPTED, fault, now);
    }
}

static void permanent_focus_stop(struct permanent_runtime *runtime, unsigned now)
{
    if (!runtime->focus.page || !runtime->phone_pid) return;
    const struct r14_focus_request request = {
        runtime->phone_pid, runtime->phone_generation,
        runtime->recovery.epoch, now, R14_FOCUS_STOP
    };
    r14_focus_write(runtime->focus.page, &request);
    runtime->phone_pid = runtime->phone_generation = 0;
}

static void permanent_focus_refresh(struct permanent_runtime *runtime, unsigned now)
{
    if (!runtime->focus.page || !runtime->input.ring) return;
    struct aa_ring_snapshot source;
    int rc = aa_ring_snapshot(runtime->input.ring, &source);
    if (rc == AA_RING_RETRY) return;
    if (rc == AA_RING_OK && aa_perm_fresh(source.heartbeat_ms, now, AA_PERM_TTL_MS) &&
        source.heartbeat_ms != now)
        return;
    if (rc != AA_RING_OK || source.state != AA_RING_ACTIVE || source.boot != g_perm_boot ||
        !aa_perm_fresh(now, source.heartbeat_ms, AA_PERM_TTL_MS) ||
        aa_ring_producer_alive(source.producer_pid) != 1) {
        permanent_focus_stop(runtime, now);
        return;
    }
    struct aa_ring_snapshot checked;
    if (aa_ring_snapshot(runtime->input.ring, &checked) != AA_RING_OK ||
        checked.state != AA_RING_ACTIVE || checked.producer_pid != source.producer_pid ||
        checked.generation != source.generation ||
        permanent_permit_final(runtime, runtime->stream.generation, now_ms()) != AA_PERM_ALLOW)
        return;
    if (runtime->phone_pid != source.producer_pid || runtime->phone_generation != source.generation)
        permanent_focus_stop(runtime, now);
    const struct r14_focus_request request = {
        source.producer_pid, source.generation, runtime->recovery.epoch, now, R14_FOCUS
    };
    r14_focus_write(runtime->focus.page, &request);
    runtime->phone_pid = source.producer_pid;
    runtime->phone_generation = source.generation;
}

static int permanent_attach(struct aa_ring_mapping *mapping, const char *path,
                            unsigned slots, unsigned payload)
{
    if (mapping->ring) return 1;
    if (aa_ring_attach(mapping, path, g_perm_boot, slots, payload) == 0) return 1;
    /* ENOENT until producer starts, EAGAIN while it initializes the mapping. */
    int error = errno_get();
    return error == Q_ENOENT || error == Q_EAGAIN ? 0 : -1;
}

static int permanent_first(struct permanent_runtime *runtime,
                           struct aa_ring_snapshot *ready)
{
    int rc = aa_ring_snapshot(runtime->output.ring, ready);
    if (rc != AA_RING_OK) return rc == AA_RING_RETRY ? 0 : -1;
    if (ready->boot != g_perm_boot ||
        (runtime->recovery.source_pid && ready->producer_pid != runtime->recovery.source_pid))
        return -1;
    if (ready->state != AA_RING_ACTIVE || !ready->generation ||
        aa_perm_media_current(runtime->output.ring, g_perm_boot, ready->producer_pid,
                              ready->generation, now_ms, aa_ring_producer_alive) != AA_PERM_ALLOW)
        return 0;

    /* Each resource leg starts at a genuine slate/keyframe. Until a real
     * CLEAN state, this function is unreachable and cannot discard the
     * current leg's records. The worker supplies slate after input revoke. */
    for (unsigned i = 0; i <= R16_OUTPUT_MAX_AUS; ++i) {
        struct aa_ring_record record;
        rc = aa_ring_peek(runtime->output.ring, &record);
        if (rc == AA_RING_EMPTY || rc == AA_RING_RETRY) return 0;
        if (rc != AA_RING_OK || record.generation != ready->generation) return -1;
        struct aa_perm_pes pes;
        if (!aa_perm_pes_info(&record, &pes)) return -1;
        if (pes.type == R16_SOURCE_SLATE)
            return aa_perm_media_current(runtime->output.ring, g_perm_boot, ready->producer_pid,
                       ready->generation, now_ms, aa_ring_producer_alive) == AA_PERM_ALLOW;
        if (aa_ring_consume(runtime->output.ring, &record) != AA_RING_OK) return -1;
    }
    return 0;
}

static void permanent_start_leg(struct permanent_runtime *runtime, uint32_t leg, unsigned now)
{
    if (runtime->command.generation) {
        aa_perm_retire_snapshot(F_LOG, F_LOGPREV, MAX_LOG_LINES * 160u);
        g_log_broken = g_log_lines = 0;
    }
    runtime->command.generation = leg;
    runtime->command.detail = 0;
    runtime->requested_at = runtime->source_seen_at = now;
    runtime->cleanup_at = runtime->playing_stamp = 0;
    runtime->tx_attempted = runtime->tx_error = runtime->media_submitted_event = 0;
    runtime->blocks = runtime->busy = runtime->tx_last_ms = runtime->tx_gap_ms = 0;
    runtime->iso_writes = runtime->callback_accepts = 0;
    runtime->media_reason = runtime->control_reason = 0;
    runtime->focus_at = 0;
    runtime->connection_owner = runtime->connection_token = 0;
    runtime->view_epoch = runtime->view_pending_epoch = 0;
    runtime->initial_slate_at = 0;
    runtime->start_capture_state = 0;
    runtime->initial_slate_pending = leg > 1u || runtime->reset_ready;
    runtime->reset_ready = 0;
    runtime->prior_ts_submitted |= runtime->stream.submitted;
    runtime->stream = (struct aa_perm_stream){
        .generation = runtime->recovery.source_generation, .owner = runtime->recovery.source_pid
    };
    runtime->stream.resume_slate = runtime->initial_slate_pending;
    runtime->tx = (struct tx_route){.fn = (tx_fn_t)A_TX_FN, .fd = -1};
    g_perm_tx_generation = leg;
    trace_reset();
    permanent_publish(runtime, AA_PERM_ROUTE);
    runtime->last_status = 0;
    permanent_status(runtime, "NEGOTIATING");
    permanent_media_status(runtime, "NEGOTIATING");
    log_line("permanent leg", leg, "source", runtime->recovery.source_generation);
}

static void permanent_revoke(struct permanent_runtime *runtime, unsigned now)
{
    if (runtime->command.state & AA_PERM_REVOKE) return;
    runtime->cleanup_at = now;
    permanent_publish(runtime, runtime->command.state | AA_PERM_REVOKE);
    tx_executor_cancel_queued(runtime->executor);
    if (runtime->connection_token)
        r14_recovery_arm_replug(&runtime->recovery, runtime->connection_owner, runtime->connection_token);
    if (!runtime->first_failure_leg && (runtime->media_reason || runtime->control_reason)) {
        runtime->first_failure_leg = runtime->recovery.leg;
        runtime->first_media_reason = runtime->media_reason;
        runtime->first_control_reason = runtime->control_reason;
    }
    if (runtime->media_reason && runtime->first_raw_leg == runtime->recovery.leg)
        permanent_write_media_status(runtime, "MEDIA_FAULT", "media.first-failure.status");
    permanent_cm_freeze();
    permanent_focus_stop(runtime, now);
    permanent_status(runtime, "CLEANUP");
    permanent_media_status(runtime, "CLEANUP");
}

static void permanent_finish_tx(struct permanent_runtime *runtime, unsigned now)
{
    unsigned flags = runtime->command.state;
    if (aa_perm_drain_proven(flags)) return;
    /* The old live owner must observe both return and lower idle. Never
     * invalidate the fd or mapping while an old call could still use it. */
    int work_pending = runtime->stream.prepared.active;
    int driver_busy = runtime->tx_attempted && (rd32(A_BUSY) & 1u);
    if (work_pending || driver_busy || runtime->tx_error || g_clock_bad) {
        if (now - runtime->cleanup_at >= 1500u || runtime->tx_error || g_clock_bad) {
            if (!(flags & AA_PERM_TX_UNKNOWN)) {
                permanent_publish(runtime, flags | AA_PERM_TX_UNKNOWN);
                permanent_status(runtime, "WAIT_TX_DRAIN");
            }
        }
        return;
    }
    if (runtime->tx.fd >= 0) {
        if (close(runtime->tx.fd) != 0) {
            runtime->tx_error = 1;
            permanent_publish(runtime, flags | AA_PERM_TX_UNKNOWN);
            return;
        }
        runtime->tx.fd = -1;
    }
    aa_perm_put(&g_perm_map.page->tx_drained_id, runtime->tx_id);
    aa_perm_put(&g_perm_map.page->tx_drained_generation, runtime->command.generation);
    permanent_publish(runtime, (flags & ~AA_PERM_TX_UNKNOWN) | AA_PERM_TXDONE);
    permanent_cm_save();
}

static long permanent_trace_write(void *context, const void *bytes, unsigned count)
{
    return av_tio_write(*(int *)context, bytes, count);
}

static void permanent_record_leg(struct permanent_runtime *runtime, int clean)
{
    struct trace_meta meta = {0};
    meta.ms = now_ms();
    meta.session = tx_session_id();
    meta.function = 70;
    meta.boundary = TRC_BND_LOWER_TX;
    meta.direction = TRC_OUT;
    meta.fb = TRC_TXK_ENDED;
    meta.result = clean ? 0u : 1u;
    trace_terminal(&meta, 0, 0);
    aa_perm_retire_snapshot(ppath("txtrace.bin"), ppath("txtrace.previous.bin"), TRC_DUMP_MAX);
    int fd = av_tio_open(ppath("txtrace.bin"));
    int complete = 0;
    if (fd >= 0) {
        int dump = trace_dump(&fd, permanent_trace_write);
        complete = av_tio_close(fd) == 0 && dump == 0;
    }
    if (complete && !runtime->first_trace_saved &&
        (!clean || runtime->first_raw_leg == runtime->recovery.leg)) {
        if (aa_perm_preserve_snapshot(ppath("txtrace.bin"), ppath("txtrace.first-failure.bin"), TRC_DUMP_MAX))
            runtime->first_trace_saved = 1;
    }
    if (!clean) {
        aa_perm_preserve_snapshot(F_LOG, ppath("log.first-failure.txt"), MAX_LOG_LINES * 160u);
    }
}

static int permanent_cleanup_confirmed(const struct permanent_runtime *runtime)
{
    return aa_perm_drain_proven(runtime->command.state) && runtime->tx.fd < 0;
}

static void permanent_finish_clean(struct permanent_runtime *runtime, const struct aa_perm_value *reply,
                                   unsigned now)
{
    if (reply->detail & AA_PERM_DETAIL_OPT_OUT) {
        runtime->opted_out = 1;
        if (!runtime->recovery.connection_token) runtime->stopping = 1;
    }
    if (runtime->blocks)
        runtime->recovery.attempts = 0;
    r14_recovery_end(&runtime->recovery, now);
}

static int permanent_complete_leg(struct permanent_runtime *runtime,
                                 const struct aa_perm_value *reply, int own_reply, unsigned now)
{
    if (!(runtime->command.state & AA_PERM_TXDONE)) return 0;
    int timed_out = now - runtime->cleanup_at >= 60000u ||
                    (runtime->child_reaped && !runtime->terminal);
    int final_reply = own_reply && (reply->state == AA_PERM_CLEAN ||
                      reply->state == AA_PERM_QUARANTINED || reply->state == AA_PERM_TERMINAL);
    if (!timed_out && !final_reply) return 0;

    int drained = permanent_cleanup_confirmed(runtime);
    int clean = !runtime->quarantined && drained && final_reply &&
        ((reply->state == AA_PERM_CLEAN && !runtime->child_reaped &&
          permanent_route_owned() && live_owner_running(endpoint_client_pid) &&
          aa_perm_fresh(now, reply->stamp_ms, AA_PERM_PARENT_TTL_MS)) ||
         (reply->state == AA_PERM_TERMINAL && runtime->stopping && !reply->detail));
    runtime->command.detail = final_reply ? reply->detail & ~AA_PERM_DETAIL_FLAGS : 28u;
    if (final_reply && (reply->detail & AA_PERM_DETAIL_OPT_OUT)) {
        runtime->opted_out = 1;
        if (!runtime->recovery.connection_token) runtime->stopping = 1;
    }
    /* A local timeout is missing evidence. Retain the revoked generation
     * until the same live endpoint confirms clean teardown. A negative
     * terminal report, driver uncertainty, or endpoint death is final. */
    if (!clean) {
        if (timed_out && !final_reply && drained && !runtime->quarantined &&
            !runtime->stopping && !runtime->child_reaped)
            runtime->waiting_clean = 1;
        else
            runtime->quarantined = 1;
    }
    if (clean) permanent_finish_clean(runtime, reply, now);
    permanent_record_leg(runtime, clean);
    permanent_status(runtime, clean ? "IDLE_CLEAN" :
                     runtime->waiting_clean ? "WAIT_CLEANUP" : "QUARANTINED");
    return 1;
}

static int permanent_confirm_delayed_cleanup(struct permanent_runtime *runtime,
                                            const struct aa_perm_value *reply, int own_reply)
{
    if (!runtime->waiting_clean || !own_reply) return 0;
    if (reply->state == AA_PERM_QUARANTINED || reply->state == AA_PERM_TERMINAL) {
        runtime->waiting_clean = 0;
        runtime->quarantined = 1;
        runtime->command.detail = reply->detail & ~AA_PERM_DETAIL_FLAGS;
        if (reply->detail & AA_PERM_DETAIL_OPT_OUT) {
            runtime->opted_out = 1;
            if (!runtime->recovery.connection_token) runtime->stopping = 1;
        }
        return 0;
    }
    if (reply->state != AA_PERM_CLEAN || runtime->stopping || runtime->quarantined ||
        runtime->child_reaped || !permanent_cleanup_confirmed(runtime) ||
        !permanent_route_owned() || !live_owner_running(endpoint_client_pid))
        return 0;
    if (!aa_perm_fresh(now_ms(), reply->stamp_ms, AA_PERM_PARENT_TTL_MS) || g_clock_bad)
        return 0;
    runtime->waiting_clean = 0;
    runtime->command.detail = reply->detail & ~AA_PERM_DETAIL_FLAGS;
    permanent_finish_clean(runtime, reply, now_ms());
    permanent_status(runtime, "IDLE_CLEAN");
    log_line("permanent late clean", runtime->command.generation, "detail", reply->detail);
    return 1;
}

static int permanent_replace_page(void)
{
    struct aa_perm_mapping fresh = {0};
    const char *path = ppath(AA_PERM_PAGE_FILE);
    if (!aa_perm_release_name(&g_perm_map, path) ||
        !aa_perm_create(&fresh, path, g_perm_boot, g_perm_pid))
        return 0;
    struct aa_perm_page *old = g_perm_map.page;
    aa_perm_put(&fresh.page->bridge_status_floor, aa_perm_get(&old->bridge_status_floor));
    aa_perm_put(&fresh.page->bridge_ready_floor, aa_perm_get(&old->bridge_ready_floor));
    aa_perm_put(&fresh.page->bridge_command_floor, aa_perm_get(&old->bridge_command_floor));
    aa_perm_put(&fresh.page->bridge_selection_withdrawn,
                aa_perm_get(&old->bridge_selection_withdrawn));
    aa_perm_close(&g_perm_map, 0);
    g_perm_map = fresh;
    return 1;
}

enum permanent_recovery_note {
    PERM_REC_WAIT_BINDING = 1, PERM_REC_DRIVER_UNKNOWN, PERM_REC_CLIENT_UNKNOWN,
    PERM_REC_ROUTE_CONFLICT, PERM_REC_RETIRING, PERM_REC_STARTING, PERM_REC_ENDPOINT,
    PERM_REC_REAP_FAILED, PERM_REC_SPAWN_FAILED, PERM_REC_BIND_FAILED,
    PERM_REC_WAIT_OUTPUT, PERM_REC_WAIT_SLATE, PERM_REC_NO_SLATE,
    PERM_REC_SELECTION, PERM_REC_MEDIA
};

static void permanent_recovery_note(struct permanent_runtime *runtime,
                                    enum permanent_recovery_note reason, unsigned owner,
                                    unsigned token)
{
    const char * const names[] = {"", "WAIT_BINDING", "DRIVER_UNKNOWN", "CLIENT_UNKNOWN",
        "ROUTE_CONFLICT", "RETIRING", "STARTING", "ENDPOINT_READY",
        "RETIRE_FAILED", "SPAWN_FAILED", "REGISTER_FAILED", "WAIT_OUTPUT",
        "WAIT_SLATE", "SLATE_TIMEOUT", "SELECTION_WITHDRAWN", "MEDIA_SUBMITTED"};
    unsigned alive = live_owner_running(endpoint_client_pid), route = permanent_route_owned();
    if (reason == runtime->last_recovery_note && owner == runtime->last_recovery_owner &&
        token == runtime->last_recovery_token && alive == runtime->last_recovery_alive &&
        route == runtime->last_recovery_route) return;
    char record[512];
    unsigned n = scpy(record, "boot="); n += scpy(record + n, g_perm_boot_hex);
    n += scpy(record + n, " phase="); n += scpy(record + n, names[reason]);
    n += scpy(record + n, " reason="); n += u2s(record + n, reason);
    n += scpy(record + n, " baseline="); n += u2s(record + n, runtime->recovery_baseline ?
                runtime->recovery_baseline : runtime->recovery.connection_token);
    n += scpy(record + n, " token="); n += u2s(record + n, token);
    n += scpy(record + n, " owner="); n += u2s(record + n, owner);
    n += scpy(record + n, " child="); n += u2s(record + n,
                endpoint_client_pid > 0 ? (unsigned)endpoint_client_pid : 0u);
    n += scpy(record + n, " alive="); n += u2s(record + n, alive);
    n += scpy(record + n, " route="); n += u2s(record + n, route);
    n += scpy(record + n, " cleanup="); n += u2s(record + n, runtime->command.detail);
    n += scpy(record + n, " flags="); n += u2s(record + n, runtime->command.state);
    n += scpy(record + n, " attempted="); n += u2s(record + n, runtime->reset_attempted);
    n += scpy(record + n, " oldleg="); n += u2s(record + n, runtime->recovery_old_leg ?
                runtime->recovery_old_leg : runtime->command.generation);
    n += scpy(record + n, " leg="); n += u2s(record + n, runtime->command.generation);
    n += scpy(record + n, " end=1\n");
    int fd = open(ppath("recovery.status"), Q_WRONLY | Q_CREAT | Q_TRUNC, 0600);
    if (fd < 0) return;
    int written = write(fd, record, n);
    if (close(fd) != 0 || written != (int)n) return;
    runtime->last_recovery_note = reason;
    runtime->last_recovery_owner = owner;
    runtime->last_recovery_token = token;
    runtime->last_recovery_alive = alive;
    runtime->last_recovery_route = route;
}

static void permanent_reset_fail(struct permanent_runtime *runtime, unsigned reason,
                                 enum permanent_recovery_note note)
{
    runtime->reset_stage = PERM_RESET_IDLE;
    runtime->stopping = 1;
    runtime->command.detail = reason;
    permanent_recovery_note(runtime, note, runtime->recovery.connection_pid, runtime->recovery_binding);
    permanent_status(runtime, "RECOVERY_FAILED");
    log_line("recovery failed", reason, "leg", runtime->recovery.leg);
}

static uint32_t permanent_connection(const struct permanent_runtime *runtime, uint32_t *owner)
{
    struct aa_ring_snapshot source;
    if (!runtime->input.ring || aa_ring_snapshot(runtime->input.ring, &source) != AA_RING_OK ||
        source.boot != g_perm_boot || aa_ring_producer_alive(source.producer_pid) != 1 ||
        !aa_perm_fresh(now_ms(), source.heartbeat_ms, AA_PERM_TTL_MS)) return 0;
    *owner = source.producer_pid;
    return aa_ring_connection_read(runtime->input.ring);
}

/* This records an actual process exit after client evidence of checked
 * cleanup and Java-bridge retirement. An unannounced exit remains fatal. */
static void permanent_observe_exit(struct permanent_runtime *runtime, unsigned now)
{
    if (runtime->child_reaped || live_owner_running(endpoint_client_pid)) return;
    int reaped = aa_perm_reap_retired(endpoint_client_pid);
    if (!reaped) return;
    runtime->child_reaped = 1;
    struct aa_perm_value reply;
    if (aa_perm_read(&g_perm_map.page->reply, &reply) &&
        reply.generation == runtime->command.generation && reply.state == AA_PERM_TERMINAL) {
        runtime->terminal = 1;
        if (runtime->stopping) {
            if (reply.detail) runtime->quarantined = 1;
            return;
        }
        if (reaped == 1 && permanent_cleanup_confirmed(runtime) &&
            (reply.detail & ~AA_PERM_DETAIL_OPT_OUT) == AA_PERM_DETAIL_RETIRE_OK &&
            aa_perm_fresh(now, reply.stamp_ms, AA_PERM_PARENT_TTL_MS)) {
            runtime->closed_for_recovery = 1;
            runtime->quarantined = 1;
            return;
        }
    }
    runtime->quarantined = runtime->stopping = 1;
}

static int permanent_recovery_spawn(struct permanent_runtime *runtime, unsigned now)
{
    if (g_clock_bad || !direct_retire_for_retry()) {
        permanent_reset_fail(runtime, 31u, PERM_REC_ROUTE_CONFLICT);
        return 0;
    }
    if (!permanent_replace_page()) {
        permanent_reset_fail(runtime, 32u, PERM_REC_SPAWN_FAILED);
        return 0;
    }
    aa_perm_put(&g_perm_map.page->recovery_baseline, runtime->recovery_baseline);
    aa_perm_put(&g_perm_map.page->recovery_binding, runtime->recovery_binding);
    aa_perm_put(&g_perm_map.page->recovery_replug_ms, runtime->recovery_replug_at);
    aa_perm_put(&g_perm_map.page->recovery_generation, runtime->recovery_old_leg + 1u);
    if (!session_mint_endpoint('r') || ctrl_spawn() <= 0) {
        permanent_reset_fail(runtime, 32u, PERM_REC_SPAWN_FAILED);
        return 0;
    }
    runtime->child_reaped = runtime->terminal = runtime->closed_for_recovery = 0;
    runtime->command = (struct aa_perm_value){0};
    uint64_t child_start = process_identity_start((unsigned)endpoint_client_pid);
    aa_perm_put(&g_perm_map.page->child_start_lo, (uint32_t)child_start);
    aa_perm_put(&g_perm_map.page->child_start_hi, (uint32_t)(child_start >> 32));
    aa_perm_put(&g_perm_map.page->child_pid, (unsigned)endpoint_client_pid);
    permanent_publish(runtime, 0);
    runtime->reset_at = now;
    runtime->reset_stage = PERM_RESET_STARTING;
    permanent_status(runtime, "RECOVERY_STARTING");
    permanent_recovery_note(runtime, PERM_REC_STARTING, runtime->recovery.connection_pid,
                            runtime->recovery_binding);
    return 1;
}

/* Only a parked completed leg can spend the one boot-wide replacement.
 * This gate has no dependency on frame delivery or the media ring. */
static int permanent_recovery_tick(struct permanent_runtime *runtime,
                                   const struct aa_perm_value *reply,
                                   int own_reply, int in_leg, unsigned now)
{
    if (runtime->stopping) return 0;
    if (runtime->reset_stage == PERM_RESET_STARTING) {
        if (!live_owner_running(endpoint_client_pid) || now - runtime->reset_at >= 15000u) {
            permanent_reset_fail(runtime, 33u, PERM_REC_BIND_FAILED);
            return 0;
        }
        direct_poll();
        if (direct_retry_route_conflict) {
            runtime->route_lost = 1;
            permanent_reset_fail(runtime, 34u, PERM_REC_ROUTE_CONFLICT);
            return 0;
        }
        if (!permanent_route_owned()) {
            permanent_publish(runtime, 0);
            return 1;
        }
        r14_recovery_replace_endpoint(&runtime->recovery, now);
        runtime->reset_stage = PERM_RESET_IDLE;
        runtime->reset_ready = 1;
        runtime->reset_at = now;
        runtime->quarantined = runtime->route_lost = runtime->opted_out = 0;
        permanent_status(runtime, "RECOVERY_ENDPOINT_READY");
        permanent_recovery_note(runtime, PERM_REC_ENDPOINT, runtime->recovery.connection_pid,
                                runtime->recovery_binding);
        log_line("recovery endpoint ready", (unsigned)endpoint_client_pid, "leg", runtime->recovery.leg);
        return 0;
    }
    if (runtime->reset_stage == PERM_RESET_RETIRING) {
        int reaped = aa_perm_reap_retired(endpoint_client_pid);
        if (!reaped && now - runtime->reset_at < 5000u && direct_retry_route()) {
            unsigned flags = runtime->command.state & ~AA_PERM_ROUTE;
            permanent_publish(runtime, flags | (permanent_route_owned() ? AA_PERM_ROUTE : 0));
            return 1;
        }
        runtime->child_reaped = reaped != 0;
        struct aa_perm_value retired = {0};
        if (reaped != 1 || !aa_perm_read(&g_perm_map.page->reply, &retired) ||
            retired.generation != runtime->command.generation || retired.state != AA_PERM_RETIRED ||
            (retired.detail & ~AA_PERM_DETAIL_OPT_OUT) != AA_PERM_DETAIL_RETIRE_OK ||
            !aa_perm_fresh(now_ms(), retired.stamp_ms, AA_PERM_PARENT_TTL_MS)) {
            permanent_reset_fail(runtime, 31u, PERM_REC_REAP_FAILED);
            return 0;
        }
        return permanent_recovery_spawn(runtime, now);
    }
    if (in_leg || !runtime->recovery.connection_token || runtime->reset_attempted) return 0;

    uint32_t owner = 0, token = permanent_connection(runtime, &owner);
    if (!r14_recovery_new_connection(&runtime->recovery, owner, token)) {
        if (runtime->quarantined || runtime->opted_out || runtime->waiting_clean)
            permanent_recovery_note(runtime, PERM_REC_WAIT_BINDING, owner, token);
        return 0;
    }
    if (!permanent_cleanup_confirmed(runtime)) {
        permanent_recovery_note(runtime, PERM_REC_DRIVER_UNKNOWN, owner, token);
        return 0;
    }
    if (runtime->waiting_clean || (!runtime->closed_for_recovery &&
        (!own_reply || (reply->state != AA_PERM_QUARANTINED && reply->state != AA_PERM_CLEAN) ||
         !(reply->detail & AA_PERM_DETAIL_RETIRE_OK) ||
         !aa_perm_fresh(now, reply->stamp_ms, AA_PERM_PARENT_TTL_MS) ||
         !live_owner_running(endpoint_client_pid)))) {
        permanent_recovery_note(runtime, PERM_REC_CLIENT_UNKNOWN, owner, token);
        return 0;
    }
    if (!direct_retry_route()) {
        permanent_recovery_note(runtime, PERM_REC_ROUTE_CONFLICT, owner, token);
        return 0;
    }
    runtime->recovery_baseline = runtime->recovery.connection_token;
    if (!r14_recovery_replug(&runtime->recovery, owner, token)) return 0;
    runtime->recovery_old_leg = runtime->recovery.leg;
    runtime->recovery_binding = token;
    runtime->recovery_replug_at = now;
    runtime->reset_attempted = 1;
    if (runtime->closed_for_recovery)
        return permanent_recovery_spawn(runtime, now);
    runtime->reset_stage = PERM_RESET_RETIRING;
    runtime->reset_at = now;
    permanent_publish(runtime, runtime->command.state | AA_PERM_RETIRE);
    permanent_status(runtime, "RECOVERY_RETIRING");
    permanent_recovery_note(runtime, PERM_REC_RETIRING, owner, token);
    log_line("recovery experimental d6 no wire request id", runtime->recovery.leg,
             "child", (unsigned)endpoint_client_pid);
    return 1;
}

static void permanent_media_fault(struct permanent_runtime *runtime, unsigned reason,
                                  unsigned fault, unsigned now)
{
    runtime->media_reason = reason;
    if (!runtime->first_raw_leg) {
        runtime->first_raw_leg = runtime->recovery.leg;
        runtime->first_raw_fault = fault;
        runtime->first_raw_sample_ns = permanent_ns(runtime);
    }
    permanent_revoke(runtime, now);
}

static int permanent_view_ready(struct permanent_runtime *runtime,
                               const struct aa_perm_value *reply, unsigned now)
{
    if (reply->state == AA_PERM_PLAYING && reply->detail == runtime->view_epoch &&
        runtime->view_pending_epoch == runtime->view_epoch)
        return 1;
    if (!reply->detail || reply->detail < runtime->view_pending_epoch)
        return 0;
    if (reply->detail != runtime->view_pending_epoch) {
        permanent_focus_stop(runtime, now);
        runtime->focus_at = 0;
        runtime->view_pending_epoch = reply->detail;
        runtime->last_status = 0;
    }

    struct aa_ring_snapshot output;
    int rc = aa_ring_snapshot(runtime->output.ring, &output);
    if (rc == AA_RING_RETRY) return 0;
    if (rc != AA_RING_OK || output.boot != g_perm_boot || output.state != AA_RING_ACTIVE ||
        output.producer_pid != runtime->stream.owner || output.generation != runtime->stream.generation) {
        permanent_media_fault(runtime, AA_RING_REASON_WRITER_LOST, AA_PERM_FAULT_OWNER, now);
        return 0;
    }
    if (!aa_perm_stream_flush_view(&runtime->stream, runtime->output.ring, output.available)) {
        permanent_media_fault(runtime, AA_RING_REASON_CORRUPT, AA_PERM_FAULT_RING, now);
        return 0;
    }

    if (reply->state == AA_PERM_PAUSED) {
        if (!runtime->last_status || now - runtime->last_status >= 1000u) {
            permanent_status(runtime, "PAUSED");
            permanent_media_status(runtime, "PAUSED");
            runtime->last_status = now;
        }
        return 0;
    }
    /* The final submission fence independently checks the prepared epoch.
     * A quick Rate2 may reach us before any sampled PAUSED, so its changed
     * epoch also has to pass through this discard and fresh SLATE gate. */
    if (runtime->recovery.admitted_at_ns && !r14_recovery_refocus(&runtime->recovery)) {
        permanent_revoke(runtime, now);
        return 0;
    }
    runtime->view_epoch = reply->detail;
    runtime->last_status = 0;
    return 1;
}

/* A new control leg may negotiate on a healthy output owner even before
 * the media worker has placed a slate in its ring. */
static int permanent_recovery_output(struct permanent_runtime *runtime,
                                     struct aa_ring_snapshot *output)
{
    if (aa_ring_snapshot(runtime->output.ring, output) != AA_RING_OK ||
        output->boot != g_perm_boot || output->producer_pid != runtime->recovery.source_pid ||
        output->generation != runtime->recovery.source_generation)
        return 0;
    return aa_perm_media_current(runtime->output.ring, g_perm_boot, output->producer_pid,
                                 output->generation, now_ms, aa_ring_producer_alive) == AA_PERM_ALLOW;
}

static int permanent_recovery_slate(struct permanent_runtime *runtime, unsigned now)
{
    if (!runtime->initial_slate_pending) return 1;
    struct aa_ring_snapshot output;
    if (!runtime->initial_slate_at) {
        if (!permanent_recovery_output(runtime, &output)) return 0;
        /* Discard the pre-admission snapshot, including any old slate.
         * A new driver session must start with a newly published slate. */
        if (!aa_perm_stream_flush_view(&runtime->stream, runtime->output.ring, output.available)) {
            permanent_media_fault(runtime, AA_RING_REASON_CORRUPT, AA_PERM_FAULT_RING, now);
            return 0;
        }
        runtime->initial_slate_at = now;
    }
    int first = permanent_first(runtime, &output);
    if (first == 1) {
        runtime->initial_slate_pending = 0;
        runtime->stream.discontinuity = runtime->prior_ts_submitted;
        return 1;
    }
    unsigned owner = runtime->recovery.connection_pid, token = runtime->recovery_binding;
    if (first < 0) {
        permanent_media_fault(runtime, AA_RING_REASON_CORRUPT, AA_PERM_FAULT_RECORD, now);
        return 0;
    }
    if (now - runtime->initial_slate_at >= 15000u) {
        permanent_recovery_note(runtime, PERM_REC_NO_SLATE, owner, token);
        permanent_revoke(runtime, now);
    } else {
        permanent_recovery_note(runtime, PERM_REC_WAIT_SLATE, owner, token);
    }
    return 0;
}

static void permanent_media_turn(struct permanent_runtime *runtime, unsigned now)
{
    uint32_t gen = runtime->recovery.source_generation;
    if (!runtime->recovery.admitted_at_ns) {
        if (permanent_permit(runtime, gen) != AA_PERM_ALLOW) {
            if (now - runtime->requested_at >= 120000u) permanent_revoke(runtime, now);
            return;
        }
        if (!permanent_recovery_slate(runtime, now)) return;
        runtime->tx.fd = open("/dev/transport_server/spawn/isoTX", Q_WRONLY | Q_NONBLOCK);
        if (runtime->tx.fd < 0)
            log_line("permanent isoTX fallback", (unsigned)errno_get(), "leg", runtime->command.generation);
        enum aa_perm_gate gate = permanent_permit(runtime, gen);
        if (gate == AA_PERM_RETRY) {
            if (runtime->tx.fd < 0 || close(runtime->tx.fd) == 0) {
                runtime->tx.fd = -1;
                return;
            }
            runtime->tx.fd = -1;
            runtime->tx_error = 1;
            permanent_revoke(runtime, now);
            return;
        }
        if (gate != AA_PERM_ALLOW || !r14_recovery_focused(&runtime->recovery, permanent_ns(runtime))) {
            permanent_revoke(runtime, now);
            return;
        }
    }

    if (runtime->stream.prepared.active) return;
    if (!runtime->stream.resume_slate && (!runtime->focus_at || now - runtime->focus_at >= 200u)) {
        enum aa_perm_gate gate = permanent_permit(runtime, gen);
        if (gate == AA_PERM_DENY) {
            permanent_revoke(runtime, now);
            return;
        }
        if (gate == AA_PERM_ALLOW) {
            permanent_focus_refresh(runtime, now);
            runtime->focus_at = now;
        }
    }
    const struct aa_perm_stream_io io = {
        .permit = permanent_permit, .tx = permanent_tx, .producer_alive = aa_ring_producer_alive,
        .context = runtime, .current_ms = now_ms, .current_ns = permanent_ns,
        .permit_final = permanent_permit_final
    };
    enum aa_perm_stream_result step = aa_perm_stream_step(&runtime->stream, runtime->input.ring,
                                                           runtime->output.ring, g_perm_boot, now, &io);
    if (step == AA_PERM_STREAM_STOP) {
        if (runtime->stream.fault == AA_PERM_FAULT_OWNER)
            permanent_media_fault(runtime, AA_RING_REASON_WRITER_LOST, AA_PERM_FAULT_OWNER, now);
        else
            permanent_revoke(runtime, now);
        return;
    }
    if (step == AA_PERM_STREAM_ERROR) {
        unsigned fault = runtime->stream.fault;
        int corrupt = fault == AA_PERM_FAULT_RING || fault == AA_PERM_FAULT_RECORD ||
                      fault == AA_PERM_FAULT_STAMP;
        if (corrupt) runtime->stopping = 1;
        permanent_media_fault(runtime, corrupt ? AA_RING_REASON_CORRUPT :
                              fault == AA_PERM_FAULT_BUSY ? AA_RING_REASON_OVERLOAD :
                              AA_RING_REASON_INTERRUPTED, fault, now);
        return;
    }
    if (runtime->recovery_old_leg && runtime->stream.aa_frames)
        permanent_recovery_note(runtime, PERM_REC_MEDIA, runtime->recovery.connection_pid,
                                runtime->recovery_binding);
    if (!runtime->stream.resume_slate && runtime->blocks &&
        (!runtime->last_status || now - runtime->last_status >= 1000u)) {
        permanent_status(runtime, "PLAYING");
        permanent_media_status(runtime, "PLAYING");
        runtime->last_status = now;
    }
}

static void permanent_service_view(struct permanent_runtime *runtime, int has_reply,
                                   const struct aa_perm_value *reply,
                                   enum aa_perm_gate source, unsigned now)
{
    enum aa_perm_gate permission = aa_perm_playing_reply(
        has_reply, *reply, runtime->command.generation, runtime->playing_stamp, now_ms);
    int paused = has_reply && reply->generation == runtime->command.generation &&
                 reply->state == AA_PERM_PAUSED && permission == AA_PERM_RETRY && reply->detail;
    if (permission == AA_PERM_ALLOW || paused)
        runtime->playing_stamp = reply->stamp_ms;
    if (paused && runtime->stream.prepared.active)
        tx_executor_cancel_queued(runtime->executor);
    if ((permission == AA_PERM_ALLOW || paused) && source == AA_PERM_ALLOW) {
        if (!runtime->stream.prepared.active && permanent_view_ready(runtime, reply, now))
            permanent_media_turn(runtime, now);
    } else if ((runtime->playing_stamp && permission == AA_PERM_DENY) ||
               (!runtime->playing_stamp && now - runtime->requested_at >= 120000u)) {
        /* Seqlock retry permits no submissions. Stale or withdrawn
         * authority ends even an otherwise retained generation. */
        permanent_revoke(runtime, now);
    }
}

static int permanent_worker(void)
{
    struct permanent_runtime runtime = {.tx = {.fd = -1}};
    runtime.disable_path = AA_PERM_DISABLE_PATH;
    if (aa_perm_disable_requested(runtime.disable_path)) {
        permanent_status(&runtime, "DISABLED");
        return 0;
    }
    /* Boot authority begins only after the genuine claim is retired.
     * Successor 2 uses the existing authority; it never touches the arm. */
    if (g_perm_owner_epoch == 1 &&
        (!arm_retire(arm_table(), g_dir, "used") ||
         !aa_owner_publish(ppath(AA_PERM_AUTHORITY_FILE), g_perm_boot, g_perm_pid,
                           g_perm_parent_start, 1))) {
        permanent_status(&runtime, "AUTHORITY_ERROR");
        return 0;
    }
    if (!aa_perm_create(&g_perm_map, ppath(AA_PERM_PAGE_FILE), g_perm_boot, g_perm_pid)) {
        permanent_status(&runtime, "CONTROL_ERROR");
        return 0;
    }
    aa_perm_put(&g_perm_map.page->parent_start_lo, (uint32_t)g_perm_parent_start);
    aa_perm_put(&g_perm_map.page->parent_start_hi, (uint32_t)(g_perm_parent_start >> 32));
    if (!r14_focus_create(&runtime.focus, g_perm_boot, g_perm_pid, g_perm_parent_start)) {
        permanent_status(&runtime, "CONTROL_ERROR");
        aa_perm_close(&g_perm_map, ppath(AA_PERM_PAGE_FILE));
        return 0;
    }
    runtime.executor = tx_executor_start(permanent_tx_driver);
    if (!runtime.executor) {
        permanent_status(&runtime, "TX_EXECUTOR_ERROR");
        r14_focus_close(&runtime.focus);
        aa_perm_close(&g_perm_map, ppath(AA_PERM_PAGE_FILE));
        return 0;
    }
    session_mint();                    /* endpoint nonce, fixed for this boot */
    endpoint_start();
    /* Publish before any app107 child could exist. If publication tears,
     * the retained name blocks takeover and this owner does not spawn. */
    if (!aa_owner_publish(ppath(AA_PERM_SPAWN_INTENT_FILE), g_perm_boot, g_perm_pid,
                          g_perm_parent_start, g_perm_owner_epoch) || ctrl_spawn() <= 0) {
        permanent_status(&runtime, "SPAWN_ERROR");
        session_end();
        (void)tx_executor_stop(runtime.executor);
        r14_focus_close(&runtime.focus);
        aa_perm_close(&g_perm_map, ppath(AA_PERM_PAGE_FILE));
        return 0;
    }
    uint64_t child_start = process_identity_start((unsigned)endpoint_client_pid);
    aa_perm_put(&g_perm_map.page->child_start_lo, (uint32_t)child_start);
    aa_perm_put(&g_perm_map.page->child_start_hi, (uint32_t)(child_start >> 32));
    aa_perm_put(&g_perm_map.page->child_pid, (unsigned)endpoint_client_pid);
    permanent_publish(&runtime, 0);
    permanent_status(&runtime, "WAIT_ROUTE");
    unsigned startup = now_ms(), last_tick = startup - AA_PERM_TICK_MS;
    unsigned shutdown_at = 0, shutdown_turns = 0, failed_sleeps = 0;
    unsigned clock_iterations = 0, last_clock = startup;
    int in_leg = 0, source = 0;
    for (;;) {
        unsigned now = now_ms();
        if (now != last_clock) clock_iterations = 0;
        last_clock = now;
        if (++clock_iterations > 4096u) g_clock_bad = 1;
        if (g_clock_bad || failed_sleeps > SLEEP_FAIL_MAX) runtime.quarantined = runtime.stopping = 1;

        permanent_tx_collect(&runtime, now);
        if (in_leg && runtime.stream.prepared.active && !runtime.tx_first_stall_id &&
            now - runtime.tx_started_at >= 250u && tx_executor_state(runtime.executor) == TX_ENTERED) {
            runtime.tx_first_stall_id = runtime.tx_id;
            permanent_tx_note("tx.first-stall.status", runtime.command.generation,
                              runtime.tx_id, now - runtime.tx_started_at);
        }
        if (in_leg && (runtime.tx_error || (runtime.stream.prepared.active &&
            now - runtime.tx_started_at >= AA_PERM_BUSY_TIMEOUT_MS)))
            permanent_revoke(&runtime, now);

        struct aa_perm_value reply = {0};
        int has_reply = aa_perm_read(&g_perm_map.page->reply, &reply);
        int own_reply = has_reply && reply.generation == runtime.command.generation;
        if (runtime.stopping && own_reply && reply.state == AA_PERM_TERMINAL) {
            runtime.terminal = 1;
            if (reply.detail) runtime.quarantined = 1;
        }

        if (in_leg && !g_cm_history_bytes)
            cm_history_sample(&g_cm_history, now, rd8);

        int periodic = now - last_tick >= AA_PERM_TICK_MS ||
                       (runtime.stopping && !(runtime.command.state & AA_PERM_SHUTDOWN));
        if (periodic) {
            last_tick = now;
            if (aa_perm_disable_requested(runtime.disable_path)) runtime.stopping = 1;
            int reset_owns_turn = permanent_recovery_tick(&runtime, &reply, own_reply, in_leg, now);
            if (!reset_owns_turn) permanent_observe_exit(&runtime, now);
            if (!reset_owns_turn) {
                /* A route operation may wait for the original registry lock.
                 * While media can hold lower work, keep that lock outside control. */
                if (!runtime.stopping && !runtime.quarantined &&
                    !runtime.stream.prepared.active) direct_poll();
                if (direct_binding.published && !permanent_route_owned()) {
                    if (runtime.stream.prepared.active) {
                        runtime.route_lost = 1;
                        if (in_leg) permanent_revoke(&runtime, now);
                    } else if (runtime.stopping || runtime.quarantined || !direct_known_base_return()) {
                        runtime.route_lost = runtime.quarantined = 1;
                    } else {
                        /* Withdraw old TX permission before changing the local
                         * path. The retained callback may finish its old request. */
                        runtime.route_lost = 1;
                        if (in_leg) permanent_revoke(&runtime, now);
                        if (direct_rebind_known_base()) runtime.route_lost = 0;
                    }
                }
                if (!direct_binding.published && !runtime.stopping &&
                    now - runtime.last_status >= 1000u) {
                    permanent_status(&runtime, "WAIT_ROUTE");
                    runtime.last_status = now;
                }
                unsigned flags = runtime.command.state;
                if (runtime.stopping) flags |= AA_PERM_SHUTDOWN;
                if (permanent_route_owned()) flags |= AA_PERM_ROUTE;
                else flags &= ~AA_PERM_ROUTE;
                permanent_publish(&runtime, flags);
            }
            if (!runtime.stopping && !runtime.quarantined) {
                uint32_t owner = 0, token = permanent_connection(&runtime, &owner);
                if (in_leg && own_reply && reply.state == AA_PERM_PLAYING &&
                    !(runtime.command.state & AA_PERM_REVOKE) && token) {
                    runtime.connection_owner = owner;
                    runtime.connection_token = token;
                }
            }
        }

        if (!in_leg && runtime.waiting_clean)
            permanent_confirm_delayed_cleanup(&runtime, &reply, own_reply);

        if (!in_leg && !runtime.stopping && !runtime.reset_stage &&
            !runtime.quarantined && !runtime.waiting_clean &&
            !runtime.opted_out && permanent_route_owned()) {
            (void)permanent_attach(&runtime.input, AA_RING_INPUT_PATH,
                                   AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD);
            int output = permanent_attach(&runtime.output, AA_RING_OUTPUT_PATH,
                                          AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD);
            if (output < 0) runtime.quarantined = 1;
            if (output == 1) {
                struct aa_ring_snapshot ready_source;
                int first = runtime.reset_ready
                    ? permanent_recovery_output(&runtime, &ready_source)
                    : permanent_first(&runtime, &ready_source);
                if (first < 0) runtime.quarantined = 1;
                if (first == 1 && !g_clock_bad && permanent_route_owned() &&
                    live_owner_running(endpoint_client_pid)) {
                    uint32_t leg = r14_recovery_start(&runtime.recovery, ready_source.producer_pid,
                                                      ready_source.generation, now);
                    if (leg) {
                        source = AA_PERM_ALLOW;
                        permanent_start_leg(&runtime, leg, now);
                        in_leg = 1;
                    }
                }
            }
            if (!in_leg && runtime.reset_ready && now - runtime.reset_at >= 15000u)
                permanent_reset_fail(&runtime, 35u, PERM_REC_WAIT_OUTPUT);
            if (!in_leg && !runtime.reset_ready && now - runtime.last_status >= 1000u) {
                permanent_status(&runtime, "WAIT_SOURCE");
                runtime.last_status = now;
            }
        } else if (in_leg) {
            if (own_reply && reply.state == AA_PERM_REVOKED && reply.detail)
                runtime.control_reason = reply.detail;
            if (runtime.stopping || runtime.quarantined ||
                (own_reply && (reply.state == AA_PERM_REVOKED || reply.state == AA_PERM_CLEAN ||
                               reply.state == AA_PERM_QUARANTINED || reply.state == AA_PERM_TERMINAL)))
                permanent_revoke(&runtime, now);

            if (!(runtime.command.state & AA_PERM_REVOKE)) {
                if (periodic || source == AA_PERM_RETRY)
                    source = aa_perm_media_current(runtime.output.ring, g_perm_boot,
                                                    runtime.recovery.source_pid, runtime.recovery.source_generation,
                                                    now_ms, aa_ring_producer_alive);
                if (source == 1) runtime.source_seen_at = now;
                if (source < 0 || (source == 0 && now - runtime.source_seen_at > AA_PERM_TTL_MS))
                    permanent_media_fault(&runtime, AA_RING_REASON_WRITER_LOST, AA_PERM_FAULT_OWNER, now);
                if (!(runtime.command.state & AA_PERM_REVOKE))
                    permanent_service_view(&runtime, has_reply, &reply, source, now);
            }
            if (runtime.command.state & AA_PERM_REVOKE) {
                permanent_finish_tx(&runtime, now);
                if (permanent_complete_leg(&runtime, &reply, own_reply, now)) {
                    in_leg = 0;
                    if (runtime.reset_attempted && runtime.opted_out)
                        permanent_recovery_note(&runtime, PERM_REC_SELECTION,
                            runtime.recovery.connection_pid, runtime.recovery_binding);
                }
            }
        }

        if ((runtime.quarantined || runtime.opted_out) && !runtime.stopping &&
            !runtime.reset_stage && now - runtime.last_status >= 1000u) {
            permanent_status(&runtime, runtime.quarantined ? "QUARANTINED" : "RECOVERY_WAIT_BINDING");
            runtime.last_status = now;
        }
        if (runtime.stopping) {
            if (!shutdown_at) shutdown_at = now;
            if (runtime.child_reaped && !in_leg && !runtime.stream.prepared.active &&
                runtime.tx.fd < 0)
                break;
            if (shutdown_turns < 34000u) ++shutdown_turns;
            if ((shutdown_turns == 34000u || now - shutdown_at >= 65000u) &&
                now - runtime.last_status >= 1000u) {
                permanent_status(&runtime, "SHUTDOWN_PENDING");
                runtime.last_status = now;
            }
        }
        permanent_status_refresh(&runtime, now);
        if (ms_sleep(in_leg ? 2u : AA_PERM_TICK_MS) != 0) ++failed_sleeps;
        else failed_sleeps = 0;
    }

    if (!runtime.terminal || !runtime.child_reaped || in_leg || runtime.waiting_clean || runtime.route_lost ||
        g_clock_bad || (direct_binding.published && !permanent_route_owned()))
        runtime.quarantined = 1;
    if (!tx_executor_stop(runtime.executor)) {
        permanent_status(&runtime, "SHUTDOWN_PENDING");
        return 1;
    }
    runtime.executor = 0;
    r14_focus_close(&runtime.focus);
    aa_ring_detach(&runtime.output);
    aa_ring_detach(&runtime.input);
    int restored = direct_stop();
    if (direct_binding.published && restored != RB_RESTORED) runtime.quarantined = 1;
    if (runtime.terminal && runtime.child_reaped)
        aa_perm_close(&g_perm_map, ppath(AA_PERM_PAGE_FILE));
    else
        aa_perm_close(&g_perm_map, 0); /* leave the failed control identity visible */
    unlink(F_SKEY);
    unsetenv("AAVIDEO_SESSION");
    permanent_status(&runtime, runtime.quarantined ? "SHUTDOWN_QUARANTINED" : "SHUTDOWN_CLEAN");
    return 1;
}
