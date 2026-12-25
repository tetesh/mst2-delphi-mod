#include "../../common/park_intent.h"
#include "../../common/menu_reboot_hold.h"
#include "r14_focus_posix.h"
#include "tx_executor.h"
#include "tx_keyframe.h"
#include "progress_watchdog.h"
#include "recovery_fault_writer.h"
#include "../../../common/aa_debug_timing_stats.h"
#include "process_identity.h"
#include "owner_lease.h"

static uint64_t g_perm_parent_start;
static unsigned g_perm_owner_epoch = 1;
static struct recovery_fault_record g_startup_fault;
static unsigned g_startup_retries, g_startup_errno;
static unsigned g_startup_authorized, g_status_writer_started, g_journal_started;
static unsigned g_diagnostic_retry_at, g_diagnostic_retry_set;
enum { PERMANENT_STARTUP_RETRY_MS = 1000 };
int aa_perm_menu_hold_read(struct aa_menu_reboot_hold *, uint64_t);
int aa_perm_menu_held_publish(const struct aa_menu_reboot_hold *, uint32_t, uint64_t,
                              uint32_t, uint32_t);
#include "r14_recovery.h"
#include "r16_wire.h"
#include "cm_history.h"
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
#include "../../../common/cp111_most_wire.h"
#include "carplay_selection.h"
#endif

static struct cm_history g_cm_history;
static struct tx_keyframe g_tx_keyframe;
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
    return status_writer_first(path,data,bytes);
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

enum { PERM_RESET_IDLE, PERM_RESET_RETIRING, PERM_RESET_STARTING, PERM_RESET_PREPARING };
enum { PES_RESUME_IDLE, PES_RESUME_INPUT, PES_RESUME_SLATE, PES_RESUME_AA, PES_RESUME_FAST };
enum { PES_RESUME_TIMEOUT_MS = 10000u, PES_TIMING_DEPTH = 8u };
enum { TX_TIME_QUEUE, TX_TIME_GATE, TX_TIME_CALL, TX_TIME_COLLECT, TX_TIME_TOTAL, TX_TIME_COUNT };
enum { TX_TIMING_WORST = 4 };

struct permanent_pes_event {
    struct aa_perm_pts_fault fault;
    uint32_t leg, view, time_ms, offset, tx_job;
    const char *outcome;
};

struct permanent_tx_sample {
    unsigned leg, job, result;
    uint32_t us[TX_TIME_COUNT];
};

struct permanent_cleanup_sample {
    unsigned leg, generation, elapsed_ms, tx_state, tx_done, reply_owner;
    unsigned reply_generation, reply_state, reply_detail, reply_age_ms;
    const char *phase;
};

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
struct permanent_cp_phone {
    uint64_t start;
    uint32_t pid, generation;
};
#endif

/* Called by the existing pinned Most worker after its verified arm claim.
 * Only this thread drives route ownership, admission and stream state. */
struct permanent_manual_source {
    uint64_t start;
    uint32_t type, pid, generation, binding;
};

struct permanent_runtime {
    struct aa_ring_mapping input, output;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    struct aa_ring_mapping android_output, carplay_output;
    uint64_t carplay_start, carplay_after_ns, carplay_hint_ns;
    uint32_t carplay_pid, carplay_bad_generation, carplay_probe_at, carplay_hint_generation;
    uint32_t carplay_reopen_after;
    uint32_t carplay_after_generation;
    uint64_t carplay_view_after_ns;
    struct permanent_cp_phone carplay_recreate_phone;
    unsigned carplay_handoff_at, carplay_probe_turn, carplay_resync, carplay_resyncs;
    struct cp_selection_source selection;
#endif
    struct aa_perm_value command;
    struct r14_recovery recovery;
    struct r14_focus_mapping focus;
    struct aa_perm_stream stream;
    struct aa_perm_progress_watchdog progress;
    struct aa_perm_live_observer live_progress;
    uint32_t phone_pid, phone_generation, phone_binding, focus_at;
    uint32_t view_epoch, view_pending_epoch;
    unsigned blocks, busy, tx_last_ms, tx_gap_ms, media_reason;
    unsigned iso_writes, callback_accepts;
    unsigned control_reason, first_media_reason, first_control_reason, first_failure_leg;
    unsigned first_raw_leg, first_trace_queued;
    uint32_t first_raw_fault;
    uint64_t first_raw_sample_ns;
    struct tx_route tx;
    struct tx_executor *executor;
    unsigned tx_id, tx_started_at;
    unsigned tx_io_pending, tx_io_id, tx_io_generation, tx_open_known;
    unsigned tx_first_stall_id, media_submitted_event;
    const char *disable_path;
    const char *status_state;
    unsigned status_at, loop_seq;
    unsigned requested_at, cleanup_at, last_status, source_seen_at, playing_stamp;
    unsigned client_loop_checked_at, client_loop_seen, client_loop_watch_at;
    uint32_t client_loop_generation;
    unsigned route_lost, quarantined, waiting_clean, stopping, terminal;
    unsigned cancel_idle_at, cancel_requested_at, cancelled_leg;
    unsigned child_reaped, child_exit_unproven, tx_attempted, tx_error, tx_close_errno;
    int menu_hold;
    struct aa_menu_reboot_hold menu_ticket, menu_held;
    unsigned reset_stage, reset_at, reset_attempted, reset_failed;
    unsigned reset_ready, opted_out, closed_for_recovery;
    uint32_t parked_since, park_write_at, last_manual_revision;
    uint64_t park_nonce;
    char park_path[80], park_intent_path[80];
    struct permanent_manual_source manual_source;
    unsigned recovery_old_leg, recovery_baseline, recovery_binding, recovery_replug_at;
    unsigned disable_sample, disable_known;
    unsigned disable_waiting, disable_wait_started;
    unsigned probe_retry_at, probe_retry_set;
    int disable_error;
    unsigned carplay_identity_wait_at;
    unsigned last_recovery_note, last_recovery_owner, last_recovery_token;
    unsigned last_recovery_alive, last_recovery_route;
    unsigned initial_slate_at, initial_slate_pending, start_capture_state;
    uint32_t connection_owner, connection_token;
    uint64_t connection_start, recovery_connection_start;
    uint32_t pes_resume_state, pes_resume_at, pes_resume_phone, pes_resume_pid;
    uint32_t pes_resume_coid, pes_resume_child, pes_resume_binding;
    unsigned pes_resume_retired_head;
    struct aa_perm_pes_retry pes_retry;
    struct permanent_pes_event pes_events[PES_TIMING_DEPTH];
    uint32_t pes_event_next, pes_event_count, pes_event_epoch, pes_event_active;
    unsigned pes_event_dirty, pes_event_report_at;
    struct aa_debug_timing_stat tx_timing[TX_TIME_COUNT];
    struct aa_perm_aa_timing aa_timing;
    struct permanent_tx_sample worst_tx[TX_TIMING_WORST], expired_tx;
    struct permanent_cleanup_sample cleanup_sample;
    struct recovery_fault_record fault_record;
    struct recovery_clean_check clean_check;
    struct aa_perm_clock_fault first_clock_fault;
    struct tx_priority most_priority, worker_priority;
};

static enum control_probe_state permanent_disable_at(unsigned now)
{
    const struct control_probe_key key={.boot=g_perm_boot,.parent_start=g_perm_parent_start,
        .generation=g_perm_owner_epoch,.parent_pid=g_perm_pid,.kind=CP_DISABLE};
    return control_probe_disable(&key,AA_PERM_DISABLE_PATH,now);
}

static enum control_probe_state permanent_disable_probe(void)
{
    return permanent_disable_at(now_ms());
}

static enum process_identity_result permanent_identity_check(const struct permanent_runtime *runtime,
                                                               enum control_probe_kind kind,
                                                               uint32_t pid,uint64_t start)
{
    if (!pid || !start) return PROCESS_UNKNOWN;
    if (aa_ring_producer_alive(pid)==0) return PROCESS_DEAD;
    const struct control_probe_key key={.boot=g_perm_boot,.parent_start=g_perm_parent_start,
        .generation=runtime->command.generation?runtime->command.generation:1u,
        .parent_pid=g_perm_pid,.pid=pid,.start=start,.kind=kind};
    enum control_probe_state state=control_probe_identity(&key,now_ms(),0);
    return state==CP_VALID?PROCESS_LIVE_SAME:state==CP_INVALID?PROCESS_REUSED:PROCESS_UNKNOWN;
}

static uint64_t permanent_identity_start(const struct permanent_runtime *runtime,
                                        enum control_probe_kind kind,uint32_t pid,uint32_t source)
{
    const struct control_probe_key key={.boot=g_perm_boot,.parent_start=g_perm_parent_start,
        .generation=runtime->command.generation?runtime->command.generation:1u,
        .parent_pid=g_perm_pid,.pid=pid,.kind=kind,.source=source};
    uint64_t start=0;
    return control_probe_identity(&key,now_ms(),&start)==CP_VALID?start:0;
}

static int permanent_disable_fresh(struct permanent_runtime *runtime,
                                   enum control_probe_state state,unsigned age,unsigned now)
{
    if (state==CP_VALID) {
        runtime->disable_sample=now-age;
        runtime->disable_known=1;
    } else if (state==CP_INVALID || state==CP_UNAVAILABLE) {
        runtime->disable_known=0;
    }
    return runtime->disable_known &&
        now-runtime->disable_sample<=CONTROL_PROBE_DISABLE_MAX_AGE_MS;
}

static int permanent_disable_admit(struct permanent_runtime *runtime)
{
    const struct control_probe_key key={.boot=g_perm_boot,.parent_start=g_perm_parent_start,
        .generation=g_perm_owner_epoch,.parent_pid=g_perm_pid,.kind=CP_DISABLE};
    unsigned now=now_ms(),age=UINT32_MAX;
    enum control_probe_state state=control_probe_disable_sample(&key,AA_PERM_DISABLE_PATH,now,&age);
    (void)permanent_disable_fresh(runtime,state,age,now);
    return state==CP_VALID;
}

static int permanent_route_owned(void)
{
    return !direct_retry_route_conflict && direct_binding.owned && direct_coid >= 0 &&
           rb_worker_read(0) == direct_binding.new_coid;
}

/* The child can attach with its PID while the read-only procfs worker is
 * pending. No new control leg is admitted until its real start is pinned. */
static int permanent_child_identity(struct permanent_runtime *runtime)
{
    if (runtime->stopping || runtime->child_reaped || endpoint_client_pid<=0 ||
        aa_perm_get(&g_perm_map.page->child_pid)!=(unsigned)endpoint_client_pid) return 0;
    if (aa_perm_get(&g_perm_map.page->child_start_lo) ||
        aa_perm_get(&g_perm_map.page->child_start_hi)) return 1;
    uint64_t start=permanent_identity_start(runtime,CP_ID_CLIENT,(unsigned)endpoint_client_pid,0);
    if (!start) return 0;
    aa_perm_put(&g_perm_map.page->child_start_lo,(uint32_t)start);
    aa_perm_put(&g_perm_map.page->child_start_hi,(uint32_t)(start>>32));
    return 1;
}
/* Child identity discovery ends here. */


#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
#include "cm_owner_runtime.inc"
#endif

static void permanent_publish(struct permanent_runtime *runtime, unsigned flags)
{
    runtime->command.state = flags;
    runtime->command.stamp_ms = now_ms();
    unsigned coid = (flags & AA_PERM_ROUTE) && aa_perm_drain_proven(flags) && direct_coid > 0
        ? (unsigned)direct_coid : 0u;
    send_probe_disconnect_arm(coid ? runtime->command.generation : 0u,coid);
    aa_perm_write(&g_perm_map.page->command, runtime->command);
}

static unsigned permanent_hex(char *, uint32_t, unsigned);

/* Sample the actual client loop. Only stalled negotiation can request
 * an ordinary revoke. During cleanup the age is diagnostic only. */
static int permanent_client_loop_sample(struct permanent_runtime *runtime, unsigned now)
{
    enum { POLL_MS = 1000, MAX_POLL_GAP_MS = 2500, STALL_MS = 5000 };
    unsigned previous = runtime->client_loop_checked_at;
    if (previous && now - previous < POLL_MS) return 0;
    runtime->client_loop_checked_at = now;
    runtime->client_loop_generation = 0;
    runtime->client_loop_seen = 0;
    if (!now || (previous && now - previous > MAX_POLL_GAP_MS)) {
        runtime->client_loop_watch_at = 0;
        return 0;
    }

    const struct aa_perm_page *page = g_perm_map.page;
    uint32_t generation = runtime->command.generation;
    struct aa_perm_value reply;
    if (!generation || runtime->child_reaped || endpoint_client_pid <= 0 ||
        !aa_perm_matches(page, g_perm_boot, g_perm_pid) ||
        aa_perm_get(&page->child_pid) != (uint32_t)endpoint_client_pid ||
        !(aa_perm_get(&page->child_start_lo) || aa_perm_get(&page->child_start_hi)) ||
        !aa_perm_read(&page->reply, &reply) || reply.generation != generation ||
        (reply.state != AA_PERM_NEGOTIATING && reply.state != AA_PERM_REVOKED)) {
        runtime->client_loop_watch_at = 0;
        return 0;
    }

    unsigned stamp = aa_perm_get(&page->child_loop_ms);
    unsigned started = runtime->command.state & AA_PERM_REVOKE ? runtime->cleanup_at : runtime->requested_at;
    int started_valid = started && (int32_t)(now - started) >= 0;
    if (started_valid && aa_perm_fresh(now, stamp, now - started)) {
        runtime->client_loop_generation = generation;
        runtime->client_loop_seen = stamp;
    }
    if (runtime->command.state != AA_PERM_ROUTE || reply.state != AA_PERM_NEGOTIATING ||
        !started_valid ||
        !aa_perm_fresh(now, reply.stamp_ms, now - started) ||
        (stamp && (int32_t)(now - stamp) < 0)) {
        runtime->client_loop_watch_at = 0;
        return 0;
    }

    /* A fresh NEGOTIATING publication supplies the starting point even when
     * the first receive never returns. Require continuous observations so
     * the controller waking up after sleep does not cancel by itself. */
    unsigned progress = runtime->client_loop_seen;
    if (!progress || now - progress > now - reply.stamp_ms)
        progress = reply.stamp_ms;
    if (!runtime->client_loop_watch_at)
        runtime->client_loop_watch_at = now;
    return now - runtime->client_loop_watch_at >= STALL_MS && now - progress >= STALL_MS;
}

static void permanent_diagnostic_start(struct permanent_runtime *runtime, unsigned now);

static void permanent_fault_status(struct permanent_runtime *runtime, const char *state)
{
    if (!runtime->command.generation) return;
    unsigned stage = recovery_fault_stage_for_status(state);
    if (!stage) return;
    struct recovery_fault_record *record = &runtime->fault_record;
    const unsigned severe = runtime->media_reason || runtime->tx_error ||
        (runtime->control_reason && runtime->control_reason != 10u);
    /* A routine tab pause or explicit selection does not start a report. A
     * stuck drain or cleanup is still a fault even when revocation was normal. */
    if (!record->stage || record->stage == REC_FAULT_MAP ||
        (!record->origin_leg &&
         (stage == REC_FAULT_REVOKED || stage == REC_FAULT_WAIT_TX ||
          stage == REC_FAULT_WAIT_CLEANUP || stage == REC_FAULT_QUARANTINED))) {
        if (stage == REC_FAULT_REVOKED ? (!severe || runtime->stopping) :
            stage != REC_FAULT_WAIT_TX && stage != REC_FAULT_WAIT_CLEANUP &&
            stage != REC_FAULT_QUARANTINED)
            return;
        *record = (struct recovery_fault_record){
            .boot_hi = (uint32_t)(g_perm_boot >> 32), .boot_lo = (uint32_t)g_perm_boot,
            .origin_leg = runtime->command.generation, .origin_ms = runtime->status_at,
            .origin_media = runtime->media_reason, .origin_control = runtime->control_reason,
            .disconnect_state = UINT32_MAX
        };
    }
    unsigned carplay_frames = 0;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    carplay_frames = runtime->stream.carplay_frames;
#endif
    if (stage == REC_FAULT_MAP) {
        if (runtime->stream.aa_frames || carplay_frames)
            stage = REC_FAULT_MAP;
        else if (runtime->stream.slate_frames)
            stage = REC_FAULT_SLATE;
        else
            return;
    }
    int first_clean_refusal = record->origin_leg == runtime->command.generation &&
        (!record->clean_check.result || record->clean_check.result == REC_CLEAN_MISSING) &&
        runtime->clean_check.result > REC_CLEAN_ACCEPTED &&
        runtime->clean_check.result != record->clean_check.result;
    if (record->stage == stage && record->leg == runtime->command.generation && !first_clean_refusal)
        return;
    if (first_clean_refusal) record->clean_check = runtime->clean_check;
    record->aa_frames = runtime->stream.aa_frames;
    record->carplay_frames = carplay_frames;
    record->slate_frames = runtime->stream.slate_frames;
    record->stage = stage;
    record->leg = runtime->command.generation;
    record->sampled_ms = runtime->status_at;
    record->last_media = runtime->media_reason;
    record->last_control = runtime->control_reason;
    if (record->origin_leg == record->leg) {
        struct release_record old;
        record->tx_done = !!(runtime->command.state & AA_PERM_TXDONE);
        record->tx_job = runtime->tx_id;
        record->tx_state = tx_executor_state(runtime->executor);
        record->tx_error = runtime->tx_error;
        record->tx_close_errno = runtime->tx_close_errno;
        record->cleanup = runtime->command.detail;
        if (g_perm_map.page && release_read(&g_perm_map.page->mutation[MUT_DISCONNECT], &old) &&
            old.generation == record->origin_leg) {
            record->disconnect_state = old.state;
            record->disconnect_result = old.result;
        }
    }
    recovery_fault_report(record);
}

static void permanent_status(struct permanent_runtime *runtime, const char *state)
{
    char report[768];
    runtime->status_state = state;
    runtime->status_at = now_ms();
    if (!runtime->loop_seq) runtime->loop_seq=1;
    permanent_fault_status(runtime, state);
    permanent_diagnostic_start(runtime, runtime->status_at);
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
    n += scpy(report + n, " client_loop_ms=");
    if (runtime->client_loop_generation == runtime->command.generation &&
        runtime->client_loop_seen &&
        (int32_t)(runtime->status_at - runtime->client_loop_seen) >= 0)
        n += u2s(report + n, runtime->status_at - runtime->client_loop_seen);
    else
        n += scpy(report + n, "unknown");
    n += scpy(report + n, " sample_ms="); n += u2s(report + n, runtime->status_at);
    n += scpy(report + n, " loop_seq="); n += u2s(report + n, runtime->loop_seq);
    n += scpy(report + n, " status_errno="); n += u2s(report + n, (unsigned)status_writer_error());
    n += scpy(report + n, " status_dropped="); n += u2s(report + n, status_writer_dropped());
    n += scpy(report + n, " journal_errno=");
    n += u2s(report + n, (unsigned)recovery_fault_writer_error());
    n += scpy(report + n, " startup_reason="); n += u2s(report + n, g_startup_fault.origin_control);
    n += scpy(report + n, " startup_retries="); n += u2s(report + n, g_startup_retries);
    n += scpy(report + n, " startup_errno="); n += u2s(report + n, g_startup_errno);
    n += scpy(report + n, " disable_errno="); n += u2s(report + n, (unsigned)runtime->disable_error);
    n += scpy(report + n, " end=1\n");
    /* QNX /dev/shmem has no rename. A complete one-write snapshot has a
     * closing marker. Restore checks that marker and the boot identity. */
    (void)status_writer_offer(ppath(AA_PERM_STATUS_FILE), report, n);
}

/* These diagnostic workers have independent lifecycles and are not an
 * admission prerequisite. Retry creation at a bounded rate and replay the
 * newest coherent fault if the persistent writer was initially unavailable. */
static void permanent_diagnostic_start(struct permanent_runtime *runtime, unsigned now)
{
    if (g_diagnostic_retry_set && now - g_diagnostic_retry_at < PERMANENT_STARTUP_RETRY_MS)
        return;
    if (g_status_writer_started && (!g_startup_authorized || g_journal_started)) return;
    g_diagnostic_retry_set = 1;
    g_diagnostic_retry_at = now;
    if (!g_status_writer_started) g_status_writer_started = status_writer_start();
    if (g_startup_authorized && !g_journal_started) {
        g_journal_started = recovery_fault_writer_start();
        if (g_journal_started && runtime->fault_record.stage)
            recovery_fault_report(&runtime->fault_record);
    }
}

/* A startup failure can precede the first admitted video generation.
 * recovery.leg survives ending a leg and replacing the endpoint, even
 * while the new command page has generation zero.
 * Write one journal entry per cause/stage, not one flash write per retry. */
static void permanent_startup_note(struct permanent_runtime *runtime, unsigned reason,
                                   unsigned error, unsigned stage, unsigned now)
{
    if (runtime->command.generation || runtime->recovery.leg) return;
    g_startup_errno = error;
    if (g_startup_fault.stage != stage || g_startup_fault.origin_control != reason) {
        if (g_startup_fault.origin_control != reason || g_startup_fault.stage == REC_FAULT_STARTUP_READY)
            g_startup_fault = (struct recovery_fault_record){
                .boot_hi = (uint32_t)(g_perm_boot >> 32), .boot_lo = (uint32_t)g_perm_boot,
                .origin_ms = now, .origin_control = reason, .disconnect_state = UINT32_MAX
            };
        g_startup_fault.stage = stage;
        g_startup_fault.sampled_ms = now;
        g_startup_fault.last_control = reason;
        recovery_fault_report(&g_startup_fault);
    }
    runtime->fault_record = g_startup_fault;
}

static void permanent_startup_ready(struct permanent_runtime *runtime, unsigned now)
{
    if (!runtime->command.generation && !runtime->recovery.leg &&
        g_startup_fault.stage == REC_FAULT_STARTUP_RETRY)
        permanent_startup_note(runtime, g_startup_fault.origin_control, g_startup_errno,
                               REC_FAULT_STARTUP_READY, now);
}

/* This function is called by the controller worker only. Other threads
 * consume observations but cannot start an observer. */
static enum control_probe_state permanent_disable_sample_runtime(struct permanent_runtime *runtime,
                                                                  unsigned now, unsigned *age)
{
    const struct control_probe_key key={.boot=g_perm_boot,.parent_start=g_perm_parent_start,
        .generation=g_perm_owner_epoch,.parent_pid=g_perm_pid,.kind=CP_DISABLE};
    int error = 0;
    enum control_probe_state state = control_probe_disable_result(&key, AA_PERM_DISABLE_PATH,
                                                                   now, age, &error);
    runtime->disable_error = error;
    if (state == CP_UNAVAILABLE) {
        int due = !runtime->probe_retry_set || now - runtime->probe_retry_at >= PERMANENT_STARTUP_RETRY_MS;
        if (due) {
            runtime->probe_retry_set = 1;
            runtime->probe_retry_at = now;
            (void)control_probe_ensure_running();
            if (!runtime->command.generation && !runtime->recovery.leg) {
                if (g_startup_retries != UINT32_MAX) ++g_startup_retries;
                permanent_startup_note(runtime, REC_CONTROL_IO_UNAVAILABLE, (unsigned)error,
                                      REC_FAULT_STARTUP_RETRY, now);
                permanent_status(runtime, "WAIT_CONTROL_IO");
            }
        }
    } else if (state == CP_VALID) {
        runtime->probe_retry_set = 0;
    }
    return state;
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

static uint64_t permanent_tx_clock_ns(void);

static unsigned permanent_hex64(char *out, uint64_t value)
{
    permanent_hex(out, (uint32_t)(value >> 32), 8);
    permanent_hex(out + 8, (uint32_t)value, 8);
    return 16;
}

static void permanent_timing_epoch(struct permanent_runtime *runtime, uint32_t epoch)
{
    if (runtime->pes_event_epoch == epoch) return;
    runtime->pes_event_epoch = epoch;
    runtime->pes_event_next = runtime->pes_event_count = runtime->pes_event_active = 0;
    runtime->pes_event_dirty = epoch != 0;
    memset(runtime->tx_timing, 0, sizeof(runtime->tx_timing));
    memset(&runtime->aa_timing, 0, sizeof(runtime->aa_timing));
    memset(runtime->worst_tx, 0, sizeof(runtime->worst_tx));
    runtime->expired_tx = (struct permanent_tx_sample){0};
    runtime->cleanup_sample = (struct permanent_cleanup_sample){0};
}

static void permanent_tx_timing(struct permanent_runtime *runtime, const struct tx_job *job)
{
    const struct tx_timing *time = &job->timing;
    if (!time->epoch || time->epoch != runtime->pes_event_epoch) return;
    const uint64_t collected = permanent_tx_clock_ns();
    const uint64_t start[] = {time->queued_ns, time->entered_ns, time->call_ns,
                              time->returned_ns, time->queued_ns};
    const uint64_t end[] = {time->entered_ns, time->call_ns ? time->call_ns : time->returned_ns,
                            time->returned_ns, collected, collected};
    struct permanent_tx_sample sample = {
        .leg = runtime->recovery.leg, .job = job->id, .result = (unsigned)job->result
    };
    for (unsigned i = 0; i < TX_TIME_COUNT; ++i) {
        sample.us[i] = UINT32_MAX;
        if (start[i] && end[i] >= start[i]) {
            uint64_t ns = end[i] - start[i];
            if (ns / 1000u < UINT32_MAX) sample.us[i] = (uint32_t)(ns / 1000u);
            aa_debug_timing_add(&runtime->tx_timing[i], ns);
        }
    }
    if (job->result == AA_PERM_TX_EXPIRED) runtime->expired_tx = sample;
    if (sample.us[TX_TIME_TOTAL] != UINT32_MAX) {
        for (unsigned i = 0; i < TX_TIMING_WORST; ++i) {
            struct permanent_tx_sample *slot = &runtime->worst_tx[i];
            if (!slot->job || sample.us[TX_TIME_TOTAL] > slot->us[TX_TIME_TOTAL]) {
                struct permanent_tx_sample displaced = *slot;
                *slot = sample;
                sample = displaced;
                if (!sample.job) break;
            }
        }
    }
    runtime->pes_event_dirty = 1;
}

static void permanent_cleanup_timing(struct permanent_runtime *runtime, unsigned now,
                                     const struct aa_perm_value *reply, int own_reply,
                                     const char *phase)
{
    if (!runtime->pes_event_epoch) return;
    unsigned elapsed = now - runtime->cleanup_at;
    if (runtime->cleanup_sample.leg == runtime->recovery.leg &&
        runtime->cleanup_sample.phase == phase && elapsed - runtime->cleanup_sample.elapsed_ms < 250u)
        return;
    unsigned sampled = now_ms();
    runtime->cleanup_sample = (struct permanent_cleanup_sample){
        .leg = runtime->recovery.leg, .generation = runtime->command.generation,
        .elapsed_ms = elapsed, .tx_state = tx_executor_state(runtime->executor),
        .tx_done = !!(runtime->command.state & AA_PERM_TXDONE), .reply_owner = own_reply,
        .reply_generation = reply->generation, .reply_state = reply->state,
        .reply_detail = reply->detail, .reply_age_ms =
            !sampled || !reply->stamp_ms || sampled - reply->stamp_ms >= UINT32_C(0x80000000) ?
                UINT32_MAX : sampled - reply->stamp_ms, .phase = phase
    };
    runtime->pes_event_dirty = 1;
}

static unsigned permanent_pes_record(struct permanent_runtime *runtime, unsigned now,
                                     const char *outcome)
{
    uint32_t epoch = aa_perm_pes_timing_epoch(g_perm_boot_hex, permanent_tx_clock_ns());
    permanent_timing_epoch(runtime, epoch);
    if (!epoch) return 0;
    unsigned slot = runtime->pes_event_next;
    runtime->pes_event_next = (slot + 1u) % PES_TIMING_DEPTH;
    if (runtime->pes_event_count < PES_TIMING_DEPTH) ++runtime->pes_event_count;
    runtime->pes_events[slot] = (struct permanent_pes_event){
        .fault = runtime->stream.pts_fault, .leg = runtime->recovery.leg,
        .view = runtime->view_epoch, .time_ms = now, .offset = runtime->stream.offset,
        .tx_job = runtime->tx_id, .outcome = outcome
    };
    runtime->pes_event_dirty = 1;
    return slot + 1u;
}

static void permanent_pes_mark(struct permanent_runtime *runtime, const char *outcome)
{
    if (!runtime->pes_event_active) return;
    runtime->pes_events[runtime->pes_event_active - 1u].outcome = outcome;
    runtime->pes_event_active = 0;
    runtime->pes_event_dirty = 1;
}

static unsigned permanent_tx_row(char *out, const char *tag, const struct permanent_tx_sample *sample)
{
    if (!sample->job) return 0;
    unsigned n = scpy(out, tag);
    n += scpy(out + n, " leg="); n += u2s(out + n, sample->leg);
    n += scpy(out + n, " job="); n += u2s(out + n, sample->job);
    n += scpy(out + n, " result="); n += u2s(out + n, sample->result);
    n += scpy(out + n, " us=");
    for (unsigned i = 0; i < TX_TIME_COUNT; ++i) {
        if (i) out[n++] = '/';
        if (sample->us[i] == UINT32_MAX) out[n++] = '-';
        else n += u2s(out + n, sample->us[i]);
    }
    out[n++] = '\n';
    return n;
}

static unsigned permanent_decimal64(char *out, uint64_t value)
{
    char digits[20];
    unsigned n = 0;
    do {
        digits[n++] = '0' + (value % 10u);
        value /= 10u;
    } while (value);
    for (unsigned i = 0; i < n; ++i) out[i] = digits[n - 1u - i];
    return n;
}

static unsigned permanent_aa_frame_scope(char *out, const struct aa_perm_aa_frame *frame)
{
    unsigned n = scpy(out, " leg="); n += u2s(out + n, frame->leg);
    n += scpy(out + n, " view="); n += u2s(out + n, frame->view);
    n += scpy(out + n, " phone="); n += u2s(out + n, frame->phone);
    return n;
}

static unsigned permanent_aa_pause_row(char *out, const struct aa_perm_aa_frame *frame,
                                        const struct aa_perm_aa_pause *pause, int completed)
{
    unsigned n = scpy(out, completed ? "aa_pause_max" : "aa_pause_open");
    n += permanent_aa_frame_scope(out + n, frame);
    n += scpy(out + n, completed ? " end_ms=" : " start_ms=");
    n += permanent_decimal64(out + n, frame->accepted_ms);
    if (completed) {
        n += scpy(out + n, " gap_ms="); n += u2s(out + n, frame->gap_ms);
    }
    n += scpy(out + n, " sampled_ms="); n += u2s(out + n, pause->elapsed_ms);
    n += scpy(out + n, " n="); n += u2s(out + n, pause->samples);
    /* out: empty/unavailable/max slots. state: pending/busy/unready/view off. */
    n += scpy(out + n, " out="); n += u2s(out + n, pause->empty);
    out[n++] = '/'; n += u2s(out + n, pause->unavailable);
    out[n++] = '/'; n += u2s(out + n, pause->max_depth);
    n += scpy(out + n, " state="); n += u2s(out + n, pause->pending);
    out[n++] = '/'; n += u2s(out + n, pause->busy);
    out[n++] = '/'; n += u2s(out + n, pause->driver_unready);
    out[n++] = '/'; n += u2s(out + n, pause->view_not_playing);
    out[n++] = '\n';
    return n;
}

static unsigned permanent_aa_timing_report(char *out, unsigned capacity,
                                            const struct aa_perm_aa_timing *timing)
{
    if (!timing->recent_count) return 0;
    uint32_t gap_p95, au_p95;
    aa_perm_aa_timing_p95(timing, &gap_p95, &au_p95);
    char row[320];
    unsigned size = scpy(row, "aa_frame_summary clock=monotonic at=driver_return");
    size += scpy(row + size, " count/p95_upper/max gap_ms=");
    size += u2s(row + size, timing->gaps.count);
    row[size++] = '/'; size += u2s(row + size, gap_p95);
    row[size++] = '/'; size += u2s(row + size, timing->gaps.max);
    size += scpy(row + size, " au_bytes=");
    size += u2s(row + size, timing->au_bytes.count);
    row[size++] = '/'; size += u2s(row + size, au_p95);
    row[size++] = '/'; size += u2s(row + size, timing->au_bytes.max);
    row[size++] = '\n';
    if (size > capacity) return 0;
    memcpy(out, row, size);
    unsigned n = size;

    unsigned newest = (timing->recent_next + AA_PERM_AA_FRAME_SAMPLES - 1u) %
                      AA_PERM_AA_FRAME_SAMPLES;
    if (timing->gaps.max >= AA_PERM_AA_PAUSE_MS) {
        size = permanent_aa_pause_row(row, &timing->worst_frame, &timing->worst_pause, 1);
        if (size <= capacity - n) { memcpy(out + n, row, size); n += size; }
    }
    if (timing->pause.samples) {
        size = permanent_aa_pause_row(row, &timing->recent[newest], &timing->pause, 0);
        if (size <= capacity - n) { memcpy(out + n, row, size); n += size; }
    }
    for (unsigned i = 0; i < timing->recent_count; ++i) {
        const struct aa_perm_aa_frame *frame = &timing->recent[
            (newest + AA_PERM_AA_FRAME_SAMPLES - i) % AA_PERM_AA_FRAME_SAMPLES];
        size = scpy(row, "aa_frame");
        size += permanent_aa_frame_scope(row + size, frame);
        size += scpy(row + size, " accepted_ms=");
        size += permanent_decimal64(row + size, frame->accepted_ms);
        size += scpy(row + size, " gap_ms=");
        if (frame->gap_ms == UINT32_MAX) row[size++] = '-';
        else size += u2s(row + size, frame->gap_ms);
        size += scpy(row + size, " au_bytes="); size += u2s(row + size, frame->au_bytes);
        size += scpy(row + size, " blocks="); size += u2s(row + size, frame->blocks);
        row[size++] = '\n';
        if (size > capacity - n) break;
        memcpy(out + n, row, size);
        n += size;
    }
    return n;
}

static void permanent_pes_report(struct permanent_runtime *runtime, unsigned now)
{
    if (now - runtime->pes_event_report_at < 500u) return;
    runtime->pes_event_report_at = now;
    permanent_timing_epoch(runtime, aa_perm_pes_timing_epoch(g_perm_boot_hex, permanent_tx_clock_ns()));
    if (!runtime->pes_event_dirty) return;

    /* Fit the AA rows in the space left by the existing PTS, TX and cleanup rows. */
    char report[4096];
    unsigned n = scpy(report, "boot="); n += scpy(report + n, g_perm_boot_hex);
    n += scpy(report + n, " epoch="); n += u2s(report + n, runtime->pes_event_epoch);
    n += scpy(report + n, "\n");
    unsigned first = (runtime->pes_event_next + PES_TIMING_DEPTH - runtime->pes_event_count) % PES_TIMING_DEPTH;
    for (unsigned i = 0; i < runtime->pes_event_count; ++i) {
        const struct permanent_pes_event *event = &runtime->pes_events[(first + i) % PES_TIMING_DEPTH];
        const struct aa_perm_pts_fault *fault = &event->fault;
        n += scpy(report + n, "leg="); n += u2s(report + n, event->leg);
        n += scpy(report + n, " view="); n += u2s(report + n, event->view);
        n += scpy(report + n, " ms="); n += u2s(report + n, event->time_ms);
        n += scpy(report + n, " phase=");
        n += scpy(report + n, fault->phase == AA_PERM_PTS_ORDER ? "order" :
                             fault->phase == AA_PERM_PTS_PREPARE ? "prepare" : "tx_entry");
        n += scpy(report + n, " pts90="); n += permanent_hex64(report + n, fault->pts90);
        n += scpy(report + n, " pcr90="); n += permanent_hex64(report + n, fault->pcr90);
        n += scpy(report + n, " needed90="); n += u2s(report + n, fault->needed90);
        n += scpy(report + n, " remaining90=");
        int negative = fault->pts90 < fault->pcr90;
        report[n++] = negative ? '-' : '+';
        n += permanent_hex64(report + n, negative ? fault->pcr90 - fault->pts90 :
                                                   fault->pts90 - fault->pcr90);
        n += scpy(report + n, " blocks="); n += u2s(report + n, fault->blocks);
        n += scpy(report + n, " total="); n += u2s(report + n, fault->total);
        n += scpy(report + n, " offset="); n += u2s(report + n, event->offset);
        n += scpy(report + n, " source="); n += u2s(report + n, fault->source);
        n += scpy(report + n, " phone="); n += u2s(report + n, fault->phone_generation);
        n += scpy(report + n, " outcome="); n += scpy(report + n, event->outcome);
        n += scpy(report + n, " tx_job="); n += u2s(report + n, event->tx_job);
        n += scpy(report + n, "\n");
    }
    static const char *const names[] = {" queue=", " gate=", " call=", " collect=", " total="};
    n += scpy(report + n, "tx_summary_us count/mean/max");
    for (unsigned i = 0; i < TX_TIME_COUNT; ++i) {
        const struct aa_debug_timing_stat *stat = &runtime->tx_timing[i];
        n += scpy(report + n, names[i]); n += u2s(report + n, stat->count);
        report[n++] = '/'; n += u2s(report + n, stat->count ? stat->total_us / stat->count : 0);
        report[n++] = '/'; n += u2s(report + n, stat->max_us);
    }
    report[n++] = '\n';
    n += scpy(report + n, "priority controller="); n += u2s(report + n, runtime->most_priority.before);
    report[n++] = '/'; n += u2s(report + n, runtime->most_priority.after);
    report[n++] = '/'; n += u2s(report + n, runtime->most_priority.error);
    n += scpy(report + n, " worker="); n += u2s(report + n, runtime->worker_priority.before);
    report[n++] = '/'; n += u2s(report + n, runtime->worker_priority.after);
    report[n++] = '/'; n += u2s(report + n, runtime->worker_priority.error);
    report[n++] = '\n';
#if defined(AA_MOST_TARGET_PRIORITY)
    n += scpy(report + n, "priority_policy controller=");
    n += runtime->most_priority.policy < 0 ? scpy(report + n, "unknown") :
                                             u2s(report + n, runtime->most_priority.policy);
    n += scpy(report + n, " worker=");
    n += runtime->worker_priority.policy < 0 ? scpy(report + n, "unknown") :
                                               u2s(report + n, runtime->worker_priority.policy);
    report[n++] = '\n';
#endif
    for (unsigned i = 0; i < TX_TIMING_WORST; ++i)
        n += permanent_tx_row(report + n, "tx_worst", &runtime->worst_tx[i]);
    n += permanent_tx_row(report + n, "tx_expired", &runtime->expired_tx);
    const struct permanent_cleanup_sample *cleanup = &runtime->cleanup_sample;
    if (cleanup->phase) {
        n += scpy(report + n, "cleanup phase="); n += scpy(report + n, cleanup->phase);
        n += scpy(report + n, " leg="); n += u2s(report + n, cleanup->leg);
        n += scpy(report + n, " gen="); n += u2s(report + n, cleanup->generation);
        n += scpy(report + n, " elapsed_ms="); n += u2s(report + n, cleanup->elapsed_ms);
        n += scpy(report + n, " tx_state="); n += u2s(report + n, cleanup->tx_state);
        n += scpy(report + n, " tx_done="); n += u2s(report + n, cleanup->tx_done);
        n += scpy(report + n, " own_reply="); n += u2s(report + n, cleanup->reply_owner);
        n += scpy(report + n, " reply_gen="); n += u2s(report + n, cleanup->reply_generation);
        n += scpy(report + n, " reply_state="); n += u2s(report + n, cleanup->reply_state);
        n += scpy(report + n, " reply_detail="); n += u2s(report + n, cleanup->reply_detail);
        n += scpy(report + n, " reply_age_ms="); n += u2s(report + n, cleanup->reply_age_ms);
        report[n++] = '\n';
    }
    n += permanent_aa_timing_report(report + n, sizeof(report) - n - (sizeof("end=1\n") - 1u),
                                    &runtime->aa_timing);
    n += scpy(report + n, "end=1\n");
    if (status_writer_offer(ppath("pes-timing.status"), report, n))
        runtime->pes_event_dirty = 0; /* Accepted by the diagnostic mailbox, not an I/O receipt. */
}

static void permanent_write_media_status(struct permanent_runtime *runtime, const char *state,
                                         const char *name)
{
    /* Decimal counters plus the first detailed clock fault fit at their
     * maximum widths. The collector accepts a larger bounded status record. */
    char report[1024];
    unsigned n = scpy(report, "state="); n += scpy(report + n, state);
    n += scpy(report + n, " boot="); n += scpy(report + n, g_perm_boot_hex);
    n += scpy(report + n, " generation="); n += u2s(report + n, runtime->stream.generation);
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
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
                         runtime->stream.last_source == R16_SOURCE_CARPLAY ? "carplay" :
#endif
                         runtime->stream.last_source == R16_SOURCE_SLATE ? "slate" : "none");
    n += scpy(report + n, " aa_runs="); n += u2s(report + n, runtime->stream.aa_runs);
    n += scpy(report + n, " aa_frames="); n += u2s(report + n, runtime->stream.aa_frames);
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    n += scpy(report + n, " cp_frames="); n += u2s(report + n, runtime->stream.carplay_frames);
    n += scpy(report + n, " media_epoch="); n += u2s(report + n, runtime->stream.media_epoch);
    n += scpy(report + n, " cp_generation="); n += u2s(report + n, runtime->stream.carplay_generation);
    n += scpy(report + n, " cp_resyncs="); n += u2s(report + n, runtime->carplay_resyncs);
    n += scpy(report + n, " cp_start_age_ms="); n += u2s(report + n, runtime->stream.carplay_start_age_ms);
    n += scpy(report + n, " cp_first_tx_ms="); n += u2s(report + n, runtime->stream.carplay_first_tx_ms);
    n += scpy(report + n, " cp_due_waits="); n += u2s(report + n, runtime->stream.carplay_due_waits);
    n += scpy(report + n, " cp_legacy_due_frames="); n += u2s(report + n, runtime->stream.carplay_legacy_due_frames);
    n += scpy(report + n, " cp_legacy_due_max_ms="); n += u2s(report + n, runtime->stream.carplay_legacy_due_max_ms);
#endif
    n += scpy(report + n, " slate_frames="); n += u2s(report + n, runtime->stream.slate_frames);
    n += scpy(report + n, " clock_blocks="); n += u2s(report + n, runtime->stream.clock_blocks);
    n += scpy(report + n, " clock_waits="); n += u2s(report + n, runtime->stream.clock_waits);
    n += scpy(report + n, " phone_generation="); n += u2s(report + n, runtime->stream.last_phone_generation);
    n += scpy(report + n, " discarded="); n += u2s(report + n, runtime->stream.discarded);
    if (runtime->first_raw_leg) {
        n += scpy(report + n, " r16_fault=");
        n += permanent_hex(report + n, runtime->first_raw_fault, 2);
        n += permanent_hex(report + n, runtime->first_raw_leg, 8);
        n += permanent_hex(report + n, (uint32_t)(runtime->first_raw_sample_ns / 1000u), 8);
    }
    if (runtime->first_clock_fault.phase) {
        const struct aa_perm_clock_fault *fault = &runtime->first_clock_fault;
        n += scpy(report + n, " clock_phase="); n += u2s(report + n, fault->phase);
        n += scpy(report + n, " clock_ns="); n += permanent_hex64(report + n, fault->ns);
        n += scpy(report + n, " clock_base_ns="); n += permanent_hex64(report + n, fault->base_ns);
        n += scpy(report + n, " clock_pcr27="); n += permanent_hex64(report + n, fault->pcr27);
        n += scpy(report + n, " clock_last_pcr27="); n += permanent_hex64(report + n, fault->last_pcr27);
        n += scpy(report + n, " clock_last_ns="); n += permanent_hex64(report + n, fault->last_ns);
        n += scpy(report + n, " clock_observed_ns=");
        n += permanent_hex64(report + n, fault->last_observed_ns);
    }
    n += scpy(report + n, " end=1\n");
    (void)status_writer_offer(ppath(name), report, n);
}

static void permanent_media_status(struct permanent_runtime *runtime, const char *state)
{
    permanent_write_media_status(runtime, state, "media.status");
}

static int permanent_prepare(void)
{
    g_status_writer_started = status_writer_start();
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
    struct tx_priority probe_priority;
    if (tx_priority_raise(TX_PRIORITY_DELTA,&probe_priority))
        log_line("control I/O priority unavailable",(unsigned)probe_priority.error,0,0);
    (void)control_probe_start();
    char receipt[104];
    unsigned n = scpy(receipt, "boot=");
    n += scpy(receipt + n, g_perm_boot_hex);
    n += scpy(receipt + n, " parent=");
    n += u2s(receipt + n, g_perm_pid);
    n += scpy(receipt + n, " start=");
    n += permanent_hex(receipt + n, (uint32_t)(g_perm_parent_start >> 32), 8);
    n += permanent_hex(receipt + n, (uint32_t)g_perm_parent_start, 8);
    n += scpy(receipt + n, " epoch=1 end=1\n");
    for (;;) {
        unsigned now = now_ms();
        enum control_probe_state disabled = permanent_disable_sample_runtime(&runtime, now, 0);
        if (disabled == CP_INVALID) {
            permanent_status(&runtime, "DISABLED");
            return 0;
        }
        if (g_clock_bad || (disabled != CP_VALID && ms_sleep(CONTROL_PROBE_POLL_MS) != 0)) {
            permanent_startup_note(&runtime, REC_STARTUP_CLOCK, (unsigned)errno_get(),
                                   REC_FAULT_STARTUP_BLOCKED, now);
            permanent_status(&runtime, "STARTUP_BLOCKED");
            return 0;
        }
        if (disabled == CP_VALID) break;
        if (!runtime.status_at || now_ms()-runtime.status_at>=500u)
            permanent_status(&runtime,"WAIT_CONTROL_IO");
    }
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
    for (unsigned i = 0; i <= budget / CONTROL_PROBE_POLL_MS + 1u; ++i) {
        unsigned now = now_ms();
        enum control_probe_state disabled = permanent_disable_sample_runtime(&runtime, now, 0);
        if (disabled == CP_INVALID) {
            permanent_status(&runtime, "DISABLED");
            return ARM_WAIT_EXPIRED;
        }
        if (disabled != CP_VALID) {
            if (g_clock_bad || now - start >= budget || ms_sleep(CONTROL_PROBE_POLL_MS) != 0) break;
            continue;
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
    return !g_clock_bad && !runtime->stopping && !runtime->quarantined && !runtime->menu_hold &&
           generation == runtime->stream.generation &&
           (runtime->stream.carplay_generation ||
            (runtime->stream.owner == runtime->recovery.source_pid &&
             generation == runtime->recovery.source_generation)) &&
           r14_recovery_matches(&runtime->recovery, runtime->command.generation,
                                 runtime->recovery.source_pid, runtime->recovery.source_generation) &&
           rd32(A_READY_ST) == 7u && permanent_route_owned();
}

static enum aa_perm_gate permanent_permit(void *context, uint32_t generation)
{
    struct permanent_runtime *runtime = context;
    enum control_probe_state disabled=permanent_disable_probe();
    if (disabled!=CP_VALID) return disabled==CP_INVALID?AA_PERM_DENY:AA_PERM_RETRY;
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
    enum control_probe_state disabled=permanent_disable_probe();
    if (disabled!=CP_VALID) return disabled==CP_INVALID?AA_PERM_DENY:AA_PERM_RETRY;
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

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
static void permanent_selection_observe(struct permanent_runtime *runtime, int in_leg,
                                        int periodic, int has_reply, const struct aa_perm_value *reply,
                                        enum aa_perm_gate source, unsigned now)
{
    /* recovery.leg is the process-local high-water mark. Recovery can clear
     * command.generation temporarily while it replaces the control endpoint. */
    struct cp_selection_source inactive = {.generation = runtime->recovery.leg};
    struct cp_selection_source selected = inactive;
    int fresh_source = source == AA_PERM_ALLOW || (source == AA_PERM_RETRY &&
        aa_perm_fresh(now, runtime->source_seen_at, AA_PERM_TTL_MS));
    int playing = has_reply ? reply->generation == runtime->command.generation &&
        reply->state == AA_PERM_PLAYING && reply->detail == runtime->view_epoch &&
        aa_perm_fresh(now, reply->stamp_ms, AA_PERM_TTL_MS) :
        aa_perm_fresh(now, runtime->playing_stamp, AA_PERM_TTL_MS);
    if (in_leg && runtime->recovery.admitted_at_ns && !runtime->stopping &&
        !runtime->quarantined && !g_clock_bad && runtime->command.state == AA_PERM_ROUTE &&
        runtime->output.ring && fresh_source && playing) {
        if (runtime->output.ring == runtime->carplay_output.ring &&
            runtime->stream.carplay_generation && runtime->carplay_start &&
            runtime->stream.owner == runtime->carplay_pid) {
            selected.source = CPS_CARPLAY;
            selected.video_pid = runtime->carplay_pid;
            selected.video_start = runtime->carplay_start;
            selected.video_generation = runtime->stream.carplay_generation;
        } else if (runtime->output.ring == runtime->android_output.ring &&
                   !runtime->stream.carplay_generation) {
            selected.source = CPS_AA;
        }
    }

    int changed = !cp_selection_same(&selected, &runtime->selection);
    if (!changed && !periodic) return;
    if (selected.source != CPS_NONE) {
        enum aa_perm_gate permit = permanent_permit_final(runtime, runtime->stream.generation, now_ms());
        /* A seqlock retry cannot admit a new source. Retain the already
         * observed selection through a retry while its source and reply are fresh. */
        if (permit == AA_PERM_DENY || (permit == AA_PERM_RETRY && changed)) selected = inactive;
    }
    changed = !cp_selection_same(&selected, &runtime->selection);
    runtime->selection = selected;
    if (changed || periodic) cp_selection_submit(&selected, now, changed);
}
#endif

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
    if (!marker && (runtime->stream.offset || (runtime->stream.pes.type != R16_SOURCE_SLATE
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        && runtime->stream.pes.type != R16_SOURCE_CARPLAY
#endif
        )))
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
    (void)status_writer_blob(ppath("tx-start.bin"), capture, end + TRAILER, 0, 0);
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

/* The shared-memory writer has no rename/fsync contract. A single write
 * keeps publication bounded. A reader verifies the complete wire record. */
static void permanent_publish_keyframe(const struct aa_perm_stream *stream)
{
    struct tx_keyframe *capture = &g_tx_keyframe;
    int aa = capture->source == R16_SOURCE_AA;
    unsigned size = tx_keyframe_finish(capture, aa ? stream->aa_frames : stream->carplay_frames);
    if (!size || capture->epoch != aa_perm_pes_timing_epoch(g_perm_boot_hex, permanent_tx_clock_ns()))
        return;
    const char *path = ppath(aa ? TX_KEYFRAME_AA_NAME : TX_KEYFRAME_CARPLAY_NAME);
    (void)status_writer_blob(path, capture->bytes, size, 0, 0);
}

static unsigned permanent_tx_now(void)
{
    return (unsigned)(permanent_tx_clock_ns() / 1000000u);
}

/* The executor publishes the result under its lock. On EXPIRED, the
 * controller reads this sample after collecting that job and before queuing
 * any more work. Only the TX thread writes it. */
static uint64_t permanent_tx_expired_ns;

static int permanent_tx_driver(struct tx_job *job, const void *bytes)
{
    uint64_t checked_ns=permanent_tx_clock_ns();
    if (!checked_ns) return AA_PERM_TX_CLOCK_FAULT;
    /* This worker uses its own clock sample; it must not write the
     * controller's g_clock_bad/g_clock_errno. Pending means no lower entry. */
    if (permanent_disable_at((unsigned)(checked_ns/1000000u))!=CP_VALID)
        return AA_PERM_TX_CANCELLED;
    if (job->operation==TX_OPEN) {
        struct aa_perm_value command,reply;
        struct aa_perm_page *page=(struct aa_perm_page *)job->fence.control;
        /* The immutable entry key and APC1 storage are retained until this
         * job is collected. Do not read mutable controller route globals. */
        if (!page || !aa_perm_matches(page,job->fence.boot,job->fence.parent) ||
            aa_perm_get(&page->child_pid)!=job->fence.child ||
            !aa_perm_read(&page->command,&command) || !aa_perm_read(&page->reply,&reply) ||
            command.generation!=job->generation || command.state!=AA_PERM_ROUTE ||
            reply.generation!=job->generation || reply.state!=AA_PERM_PLAYING ||
            !aa_perm_fresh((unsigned)(checked_ns/1000000u),reply.stamp_ms,AA_PERM_TTL_MS) ||
            rd32(A_READY_ST)!=7u || !job->fence.coid ||
            rb_worker_read(0)!=job->fence.coid) return AA_PERM_TX_CANCELLED;
        return 1;
    }
    if (!aa_perm_tx_entry_allowed(&job->fence, job->generation,
                                  job->view_epoch, permanent_tx_now) ||
        rd32(A_READY_ST) != 7u || rb_worker_read(0) != job->fence.coid)
        return AA_PERM_TX_CANCELLED;
    if (job->fence.carplay && (rd32(A_BUSY) & 1u))
        return 0;
    uint64_t ns = 0;
    if (job->fence.entry_deadline_ns || job->fence.view_started_ns || job->fence.recovery_started_ns) {
        ns = permanent_tx_clock_ns();
        int deadline_status = aa_perm_tx_deadline_status(&job->fence, ns);
        if (deadline_status == AA_PERM_TX_EXPIRED) permanent_tx_expired_ns = ns;
        if (deadline_status) return deadline_status;
    }
    if (job->timing.epoch || (job->fence.carplay && job->fence.entry_deadline_ns))
        job->timing.call_ns = ns ? ns : permanent_tx_clock_ns();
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
    if (runtime->tx_io_pending || !runtime->tx_open_known) return 0;
    unsigned id = runtime->tx_id + 1u;
    if (!id) {
        g_tx_keyframe.used = 0;
        return -1;
    }
    struct aa_perm_tx_fence fence = {
        .control = g_perm_map.page, .boot = g_perm_boot, .parent = g_perm_pid,
        .child = (uint32_t)endpoint_client_pid, .coid = (uint32_t)direct_coid,
        .output = runtime->output.ring, .output_pid = runtime->stream.owner,
        .output_generation = runtime->stream.generation,
        .media_epoch = runtime->stream.media_epoch, .output_ticket = runtime->stream.record.ticket,
        .check_output_ticket = runtime->stream.media_epoch && !runtime->stream.prepared.clock_only,
        .carplay = runtime->stream.carplay_generation != 0,
        .finish_carplay = runtime->stream.finish_carplay,
        .phone_generation = runtime->stream.prepared.phone_generation,
        .phone_binding = runtime->stream.prepared.phone_binding,
        .phone_state = runtime->stream.prepared.phone_state,
        .record_accepted_aa = runtime->stream.prepared.final_aa,
        .entry_deadline_ns = runtime->stream.prepared.entry_deadline_ns,
        .view_started_ns = runtime->stream.prepared.view_started_ns,
        .recovery_started_ns = runtime->stream.prepared.recovery_started_ns
    };
    if (fence.phone_generation) {
        struct aa_ring_snapshot phone;
        fence.input = runtime->input.ring;
        if (!fence.input || aa_ring_snapshot(fence.input, &phone) != AA_RING_OK ||
            phone.generation != fence.phone_generation || phone.state != fence.phone_state || !phone.producer_pid ||
            (runtime->stream.prepared.phone_pid && phone.producer_pid != runtime->stream.prepared.phone_pid) ||
            (fence.phone_binding && aa_ring_connection_read(fence.input) != fence.phone_binding)) {
            g_tx_keyframe.used = 0;
            return AA_PERM_TX_CANCELLED;
        }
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
                            runtime->tx.fd, bytes, size, &fence, runtime->pes_event_epoch)) {
        record.state = NOT_SUBMITTED;
        release_write(ledger, record);
        g_tx_keyframe.used = 0;
        return -1;
    }
    runtime->tx_id = id;
    runtime->tx_started_at = now_ms();
    return AA_PERM_TX_COMPLETE_PENDING;
}

static void
permanent_media_fault(struct permanent_runtime *, unsigned, unsigned, unsigned);
static void permanent_pts_fault(struct permanent_runtime *, unsigned);
static void permanent_view_fallback(struct permanent_runtime *, unsigned);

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

static int permanent_resource_submit(struct permanent_runtime *runtime,
                                     enum tx_operation operation, unsigned now)
{
    if (runtime->tx_io_pending) return 0;
    unsigned id=runtime->tx_id+1u;
    if (!id) {runtime->tx_error=1;return 0;}
    const struct aa_perm_tx_fence entry={.control=g_perm_map.page,.boot=g_perm_boot,
        .parent=g_perm_pid,.child=(unsigned)endpoint_client_pid,.coid=(unsigned)direct_coid};
    if (!tx_executor_submit_resource(runtime->executor,operation,
            runtime->command.generation,id,runtime->tx.fd,&entry)) return 0;
    runtime->tx_id=runtime->tx_io_id=id;
    runtime->tx_io_generation=runtime->command.generation;
    runtime->tx_io_pending=(unsigned)operation;
    runtime->tx_started_at=now;
    return 1;
}

static int permanent_resource_collect(struct permanent_runtime *runtime,const struct tx_job *job)
{
    if (job->operation==TX_MEDIA) return 0;
    if (!runtime->tx_io_pending || job->operation!=(enum tx_operation)runtime->tx_io_pending ||
        job->id!=runtime->tx_io_id || job->generation!=runtime->tx_io_generation) {
        runtime->tx_error=1;permanent_status(runtime,"RESOURCE_IDENTITY_ERROR");return 1;
    }
    runtime->tx_io_pending=0;
    if (job->operation==TX_OPEN) {
        runtime->tx.fd=job->fd;
        runtime->tx_open_known=job->result<=0;
        if (job->result>0 && job->result!=AA_PERM_TX_CANCELLED) {
            runtime->tx_error=1;permanent_status(runtime,"RESOURCE_ENTRY_ERROR");
        }
        if (job->result<0)
            log_line("permanent isoTX fallback",(unsigned)-job->result,"leg",job->generation);
    } else if (job->result==0 && job->fd==-1) {
        runtime->tx.fd=-1;runtime->tx_open_known=0;
    } else {
        /* A failed close has an uncertain FD state. Never retry by its raw
         * number, or declare TXDONE, while that uncertainty remains. */
        runtime->tx_close_errno=job->result<0?(unsigned)-job->result:5u;
        runtime->tx_error=1;permanent_status(runtime,"WAIT_TX_DRAIN");
    }
    if (job->generation!=runtime->command.generation) {
        runtime->tx_error=1;permanent_status(runtime,"RESOURCE_STALE");
    }
    return 1;
}

static void permanent_tx_collect(struct permanent_runtime *runtime, unsigned now)
{
    struct tx_job job;
    if (!tx_executor_collect(runtime->executor, &job)) return;
    if (permanent_resource_collect(runtime,&job)) return;
    if (job.generation != runtime->command.generation || job.id != runtime->tx_id ||
        job.fd != runtime->tx.fd || job.fence.output != runtime->output.ring ||
        job.fence.media_epoch != runtime->stream.media_epoch || !runtime->stream.prepared.active) {
        g_tx_keyframe.used = 0;
        runtime->tx_error = 1;
        return;
    }
    permanent_tx_timing(runtime, &job);

    int result = job.result;
    if (job.id == runtime->tx_first_stall_id)
        permanent_tx_note("tx.return-after-stall.status", job.generation, job.id, (unsigned)result);
    struct release_record record;
    struct release_lane *ledger = &g_perm_map.page->mutation[MUT_TX];
    if (!release_read(ledger, &record) || record.tag != job.id ||
        record.generation != job.generation || record.state != SUBMITTING) {
        g_tx_keyframe.used = 0;
        runtime->tx_error = 1;
        return;
    }
    int no_entry = result == AA_PERM_TX_CANCELLED || result == AA_PERM_TX_EXPIRED ||
                   result == AA_PERM_TX_CLOCK_FAULT || result == AA_PERM_TX_VIEW_EXPIRED ||
                   result == AA_PERM_TX_RECOVERY_EXPIRED;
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
    if (job.timing.epoch && job.timing.epoch == runtime->pes_event_epoch &&
        aa_perm_aa_timing_accept(&runtime->aa_timing, &runtime->stream, result,
                                 job.timing.returned_ns, runtime->recovery.leg, job.view_epoch))
        runtime->pes_event_dirty = 1;
    int resumed_view = runtime->stream.view.after_ns != 0;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    unsigned prior_carplay = runtime->stream.carplay_started;
    if (result == 1 && runtime->stream.carplay_generation && !prior_carplay &&
        runtime->stream.prepared.first) {
        runtime->stream.carplay_start_age_ms = (uint32_t)((runtime->stream.prepared.ns -
            runtime->stream.pes.captured_ns) / 1000000u);
        if (job.timing.call_ns)
            runtime->stream.carplay_first_tx_ms = (uint32_t)(job.timing.call_ns / 1000000u) -
                runtime->stream.carplay_selected_at_ms;
    }
#endif
    uint64_t result_ns = job.timing.returned_ns;
    if (result == AA_PERM_TX_EXPIRED)
        result_ns = permanent_tx_expired_ns;
    else if (result == 1 && job.fence.carplay && runtime->stream.prepared.first)
        result_ns = job.timing.call_ns;
    int complete_keyframe = tx_keyframe_collect(&g_tx_keyframe, &runtime->stream, &job,
        runtime->command.generation, runtime->pes_event_epoch, runtime->view_epoch);
    unsigned prior_slate = runtime->stream.slate_frames, prior_aa = runtime->stream.aa_frames;
    enum aa_perm_stream_result step = aa_perm_stream_complete(&runtime->stream, runtime->output.ring,
        result, now, result_ns);
    if (step != AA_PERM_STREAM_PROGRESS && step != AA_PERM_STREAM_WAIT)
        g_tx_keyframe.used = 0;
    if (complete_keyframe && step == AA_PERM_STREAM_PROGRESS)
        permanent_publish_keyframe(&runtime->stream);
    if (!prior_slate && runtime->stream.slate_frames)
        log_line("FIRST_SLATE_TX_COMPLETE", job.generation, "job", job.id);
    if (!prior_aa && runtime->stream.aa_frames)
        log_line("FIRST_AA_TX_COMPLETE", job.generation, "job", job.id);
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (step == AA_PERM_STREAM_PROGRESS && !prior_carplay && runtime->stream.carplay_started)
        log_line("CP111_FIRST_IDR_TX", runtime->recovery.leg, "generation", runtime->stream.carplay_generation);
#endif
    if (step == AA_PERM_STREAM_PROGRESS && resumed_view && !runtime->stream.view.after_ns) {
        const struct aa_perm_phone phone = {
            job.fence.phone_pid, job.fence.phone_generation, job.fence.phone_binding
        };
        aa_perm_pes_retry_view_accepted(&runtime->pes_retry, &runtime->stream, phone, job.view_epoch);
        log_line("VIEW_RESUME_IDR", runtime->recovery.leg, "view", job.view_epoch);
    }
    if (step == AA_PERM_STREAM_VIEW_FALLBACK) {
        permanent_view_fallback(runtime, now);
    } else if (step == AA_PERM_STREAM_EXPIRED) {
        permanent_pts_fault(runtime, now);
    } else if (step == AA_PERM_STREAM_ERROR) {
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
    runtime->phone_pid = runtime->phone_generation = runtime->phone_binding = 0;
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
    uint32_t binding = aa_ring_connection_read(runtime->input.ring);
    const struct aa_perm_view_resume *view = &runtime->stream.view;
    if (view->after_ns && (source.producer_pid != view->prior.pid || binding != view->prior.binding ||
                          source.generation < view->prior.generation)) {
        permanent_focus_stop(runtime, now);
        return;
    }
    struct aa_ring_snapshot checked;
    if (aa_ring_snapshot(runtime->input.ring, &checked) != AA_RING_OK ||
        checked.state != AA_RING_ACTIVE || checked.producer_pid != source.producer_pid ||
        checked.generation != source.generation ||
        binding != aa_ring_connection_read(runtime->input.ring) ||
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
    /* A replacement binding can become visible just before the old INPUT
     * generation is retired. Retain the binding first seen for this focus. */
    if (!runtime->phone_binding) runtime->phone_binding = binding;
    if (view->after_ns && view->phone_generation != source.generation)
        aa_perm_stream_view_focus(&runtime->stream, runtime->output.ring,
                                   source.generation, permanent_ns(runtime));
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

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
static enum aa_perm_gate permanent_android_source(const struct permanent_runtime *runtime)
{
    struct aa_ring_snapshot input;
    int rc = aa_ring_snapshot(runtime->input.ring, &input);
    if (rc == AA_RING_RETRY) return AA_PERM_RETRY;
    if (rc != AA_RING_OK || input.boot != g_perm_boot || input.state != AA_RING_ACTIVE ||
        !input.generation || aa_ring_producer_alive(input.producer_pid) != 1)
        return AA_PERM_DENY;
    unsigned now = now_ms();
    if (aa_perm_fresh(now, input.heartbeat_ms, AA_PERM_TTL_MS)) return AA_PERM_ALLOW;
    return aa_perm_fresh(input.heartbeat_ms, now, AA_PERM_TTL_MS) ? AA_PERM_RETRY : AA_PERM_DENY;
}

static void permanent_carplay_hint(struct permanent_runtime *runtime, uint32_t generation)
{
    uint64_t ns = permanent_ns(runtime);
    if (!ns || (runtime->carplay_hint_generation == generation &&
                ns - runtime->carplay_hint_ns < UINT64_C(2000000000)))
        return;
    if (aa_ring_request_recovery(runtime->carplay_output.ring, generation, generation, ns) == AA_RING_OK) {
        runtime->carplay_hint_generation = generation;
        runtime->carplay_hint_ns = ns;
        log_line("CP111_IDR_HINT", runtime->command.generation, "generation", generation);
    }
}

static void permanent_carplay_forget(struct permanent_runtime *runtime, uint32_t pid,
                                       uint32_t generation)
{
    runtime->carplay_identity_wait_at=0;
    aa_ring_detach(&runtime->carplay_output);
    runtime->carplay_pid = runtime->carplay_bad_generation = 0;
    runtime->carplay_hint_generation = runtime->carplay_after_generation = 0;
    runtime->carplay_after_ns = runtime->carplay_start = 0;
    log_line("CP111_OUTPUT_OWNER_LOST", pid, "generation", generation);
}

static int permanent_carplay_first(struct permanent_runtime *runtime,
                                   struct aa_ring_snapshot *ready)
{
    struct aa_ring *ring = runtime->carplay_output.ring;
    if (aa_ring_snapshot(ring, ready) != AA_RING_OK || ready->boot != g_perm_boot ||
        !ready->producer_pid || (runtime->carplay_pid && runtime->carplay_pid != ready->producer_pid))
        return 0;

    if (runtime->carplay_reopen_after &&
        (int32_t)(ready->heartbeat_ms - runtime->carplay_reopen_after) <= 0) {
        if (runtime->output.ring != ring) aa_ring_detach(&runtime->carplay_output);
        return 0;
    }
    if (!runtime->carplay_pid) {
        uint64_t start = permanent_identity_start(runtime,CP_ID_READY,ready->producer_pid,ready->generation);
        if (start) {
            runtime->carplay_pid = ready->producer_pid;
            runtime->carplay_start = start;
        }
    }
    enum process_identity_result owner = runtime->carplay_start ?
        permanent_identity_check(runtime,CP_ID_READY,ready->producer_pid,runtime->carplay_start) :
        aa_ring_producer_alive(ready->producer_pid) == 0 ? PROCESS_DEAD : PROCESS_UNKNOWN;
    if (owner == PROCESS_DEAD || owner == PROCESS_REUSED) {
        if (runtime->output.ring != ring)
            permanent_carplay_forget(runtime, ready->producer_pid, ready->generation);
        return 0;
    }
    if (owner != PROCESS_LIVE_SAME || !ready->generation) return 0;
    runtime->carplay_reopen_after = 0;
    unsigned now = now_ms();
    if (now != ready->heartbeat_ms && aa_perm_fresh(ready->heartbeat_ms, now, AA_PERM_TTL_MS))
        return 0;
    int eligible = ready->state == AA_RING_ACTIVE &&
        aa_perm_fresh(now, ready->heartbeat_ms, AA_PERM_TTL_MS) &&
        runtime->carplay_bad_generation != ready->generation;
    for (unsigned i = 0; i < CP111_MOST_OUTPUT_SLOTS; ++i) {
        struct aa_ring_record record;
        int rc = aa_ring_peek(ring, &record);
        if (rc == AA_RING_INVALID && eligible) {
            runtime->carplay_bad_generation = ready->generation;
            log_line("CP111_OUTPUT_RING_REJECTED", ready->generation, "owner", ready->producer_pid);
        }
        if (rc == AA_RING_EMPTY && eligible)
            permanent_carplay_hint(runtime, ready->generation);
        if (rc != AA_RING_OK || record.generation > ready->generation) return 0;
        uint64_t after = runtime->carplay_after_generation == ready->generation ?
                         runtime->carplay_after_ns : 0;
        int first = eligible ? aa_perm_carplay_first(&record, ready->generation,
            after, permanent_ns(runtime)) : 0;
        if (first < 0) {
            runtime->carplay_bad_generation = ready->generation;
            eligible = 0;
            log_line("CP111_START_RECORD_REJECTED", ready->generation, "owner", ready->producer_pid);
        }
        if (first > 0)
            return aa_perm_media_current(ring, g_perm_boot, ready->producer_pid,
                                         ready->generation, now_ms, 0) == AA_PERM_ALLOW;
        if (aa_ring_consume(ring, &record) != AA_RING_OK) return 0;
    }
    if (eligible) permanent_carplay_hint(runtime, ready->generation);
    return 0;
}

static int permanent_carplay_candidate(struct permanent_runtime *runtime,
                                       struct aa_ring_snapshot *ready, unsigned now)
{
    if (permanent_android_source(runtime) != AA_PERM_DENY || runtime->reset_ready) return 0;
    if (!runtime->carplay_output.ring) {
        if (runtime->carplay_probe_at && now - runtime->carplay_probe_at < AA_PERM_TTL_MS)
            return 0;
        runtime->carplay_probe_at = now;
        if (permanent_attach(&runtime->carplay_output, CP111_MOST_OUTPUT_PATH,
                             CP111_MOST_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD) != 1)
            return 0;
    }
    return permanent_carplay_first(runtime, ready);
}
#endif

static inline int permanent_is_carplay(const struct permanent_runtime *runtime)
{
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    return runtime->stream.carplay_generation != 0;
#else
    (void)runtime;
    return 0;
#endif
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

static void permanent_rotate_log(const struct permanent_runtime *runtime)
{
    if (runtime->command.generation) {
        if (status_writer_rotate(F_LOG,F_LOGPREV,MAX_LOG_LINES*160u))
            g_log_broken=g_log_lines=0;
    }
}

static void permanent_start_leg(struct permanent_runtime *runtime, uint32_t leg, unsigned now)
{
    runtime->cancel_idle_at = runtime->cancel_requested_at = 0;
    runtime->carplay_identity_wait_at=0;
    runtime->command.generation = leg;
    runtime->command.detail = 0;
    runtime->requested_at = runtime->source_seen_at = now;
    runtime->clean_check = (struct recovery_clean_check){0};
    runtime->cleanup_at = runtime->playing_stamp = runtime->client_loop_watch_at = 0;
    runtime->tx_attempted = runtime->tx_error = runtime->tx_close_errno = 0;
    runtime->tx_open_known=0;
    runtime->tx_io_id=runtime->tx_io_generation=0;
    runtime->media_submitted_event = 0;
    runtime->pes_resume_state = PES_RESUME_IDLE;
    runtime->pes_retry = (struct aa_perm_pes_retry){0};
    runtime->pes_resume_retired_head = 0;
    runtime->blocks = runtime->busy = runtime->tx_last_ms = runtime->tx_gap_ms = 0;
    runtime->iso_writes = runtime->callback_accepts = 0;
    runtime->media_reason = runtime->control_reason = 0;
    runtime->focus_at = 0;
    runtime->connection_owner = runtime->connection_token = 0;
    runtime->connection_start = 0;
    runtime->view_epoch = runtime->view_pending_epoch = 0;
    runtime->initial_slate_at = 0;
    runtime->start_capture_state = 0;
    runtime->initial_slate_pending = leg > 1u || runtime->reset_ready;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    runtime->carplay_handoff_at = runtime->carplay_resync = runtime->carplay_resyncs = 0;
    runtime->carplay_view_after_ns = 0;
    if (runtime->reset_ready)
        runtime->carplay_recreate_phone = (struct permanent_cp_phone){0};
#endif
    runtime->reset_ready = 0;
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
    runtime->pes_resume_state = PES_RESUME_IDLE;
    permanent_pes_mark(runtime, "fallback");
    runtime->cleanup_at = now;
    permanent_publish(runtime, runtime->command.state | AA_PERM_REVOKE);
    tx_executor_cancel_queued(runtime->executor);
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    runtime->carplay_view_after_ns = 0;
    runtime->carplay_recreate_phone = (struct permanent_cp_phone){0};
    if (runtime->stream.carplay_generation) {
        runtime->carplay_after_ns = permanent_ns(runtime);
        runtime->carplay_after_generation = runtime->stream.carplay_generation;
        log_line("CP111_REVOKE", runtime->recovery.leg, "generation", runtime->stream.carplay_generation);
    }
#endif
    if (runtime->connection_token) {
        runtime->recovery_connection_start = runtime->connection_start;
        r14_recovery_arm_replug(&runtime->recovery, runtime->connection_owner, runtime->connection_token);
    }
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

/* A pending observation withholds new lower entries, but is not evidence
 * that an already negotiated MOST route was revoked. Keep its heartbeat
 * alive; fresh admission and the TX worker still require CP_VALID. */
static int permanent_disable_active(struct permanent_runtime *runtime,
                                    enum control_probe_state state, unsigned age,
                                    unsigned now, int in_leg)
{
    int fresh = permanent_disable_fresh(runtime, state, age, now);
    if (state == CP_INVALID) runtime->stopping = 1;
    if (in_leg && (state == CP_INVALID || state == CP_UNAVAILABLE)) {
        if (!(runtime->command.state & AA_PERM_REVOKE)) {
            log_line("CONTROL_CHECK_REJECTED", runtime->command.generation, "state", (unsigned)state);
            if (state == CP_UNAVAILABLE) runtime->control_reason = REC_CONTROL_IO_UNAVAILABLE;
            permanent_revoke(runtime, now);
        }
    } else if (in_leg && !fresh) {
        if (!runtime->disable_waiting) {
            runtime->disable_waiting = 1;
            runtime->disable_wait_started = now;
            log_line("CONTROL_CHECK_WAIT", runtime->command.generation, "age_ms",
                     runtime->disable_known ? now - runtime->disable_sample : UINT32_MAX);
        }
    }
    if (runtime->disable_waiting && (!in_leg || fresh || state == CP_INVALID || state == CP_UNAVAILABLE)) {
        log_line(fresh ? "CONTROL_CHECK_RESUMED" : "CONTROL_CHECK_ENDED",
                 runtime->command.generation, "wait_ms",
                 now - runtime->disable_wait_started);
        runtime->disable_waiting = 0;
    }
    return state != CP_INVALID && state != CP_UNAVAILABLE && (in_leg || fresh);
}

static unsigned permanent_route_flags(const struct permanent_runtime *runtime,
                                      int disable_allowed, int route_owned)
{
    unsigned flags = runtime->command.state;
    if (runtime->stopping) flags |= AA_PERM_SHUTDOWN;
    /* A confirmed stop denies media, not the old generation's Disconnect
     * and CLEAN. Those still need the owned route until teardown completes. */
    int cleanup = runtime->command.generation && (flags & AA_PERM_REVOKE);
    if (route_owned && (disable_allowed || cleanup)) flags |= AA_PERM_ROUTE;
    else flags &= ~AA_PERM_ROUTE;
    return flags;
}

static void permanent_finish_tx(struct permanent_runtime *runtime, unsigned now)
{
    unsigned flags = runtime->command.state;
    if (aa_perm_drain_proven(flags)) return;
    /* The old live owner must observe both return and lower idle. Never
     * invalidate the fd or mapping while an old call could still use it. */
    int work_pending = runtime->stream.prepared.active || runtime->tx_io_pending;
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
        (void)permanent_resource_submit(runtime,TX_CLOSE,now);
        return;
    }
    aa_perm_put(&g_perm_map.page->tx_drained_id, runtime->tx_id);
    aa_perm_put(&g_perm_map.page->tx_drained_generation, runtime->command.generation);
    permanent_publish(runtime, (flags & ~AA_PERM_TX_UNKNOWN) | AA_PERM_TXDONE);
    permanent_cm_save();
}

struct permanent_trace_capture { uint8_t bytes[TRC_DUMP_MAX]; unsigned used; };
static struct permanent_trace_capture permanent_trace_snapshot;
static long permanent_trace_write(void *context, const void *bytes, unsigned count)
{
    struct permanent_trace_capture *capture=context;
    if (count > sizeof(capture->bytes)-capture->used) return -1;
    memcpy(capture->bytes+capture->used,bytes,count);capture->used+=count;
    return (long)count;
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
    struct permanent_trace_capture *capture=&permanent_trace_snapshot;
    capture->used=0;
    const char *first=(!runtime->first_trace_queued &&
        (!clean || runtime->first_raw_leg==runtime->recovery.leg))
        ? ppath("txtrace.first-failure.bin") : 0;
    /* ppath uses a bounded rotating path pool. The mailbox copies every name. */
    if (trace_dump(capture,permanent_trace_write)==0 &&
        status_writer_blob(ppath("txtrace.bin"),capture->bytes,capture->used,
                           ppath("txtrace.previous.bin"),first) && first)
        runtime->first_trace_queued=1; /* First capture queued; status_errno records later I/O failures. */
    if (!clean)
        (void)status_writer_copy(F_LOG,ppath("log.first-failure.txt"),MAX_LOG_LINES*160u);
}

static int permanent_cleanup_confirmed(const struct permanent_runtime *runtime)
{
    return aa_perm_drain_proven(runtime->command.state) && runtime->tx.fd < 0;
}

/* A missing remote completion is not an unlimited veto after our actual
 * transmitter drained. Ask the same client/CM owner to cancel this exact
 * old context; only its independently checked terminal admits a successor. */
static void permanent_cancel_after_drain(struct permanent_runtime *runtime, unsigned now)
{
    if (!runtime->recovery.active || !runtime->command.generation ||
        !(runtime->command.state & AA_PERM_REVOKE) ||
        !permanent_cleanup_confirmed(runtime) || runtime->tx_io_pending || runtime->tx_error ||
        tx_executor_state(runtime->executor) != TX_IDLE || g_clock_bad) {
        runtime->cancel_idle_at = 0;
        return;
    }
    if (runtime->command.state & AA_PERM_CANCEL_OWN) return;
    if (!runtime->cancel_idle_at) {
        runtime->cancel_idle_at = now;
        return;
    }
    if (now - runtime->cancel_idle_at < 3000u || runtime->child_reaped ||
        !live_owner_running(endpoint_client_pid) || !permanent_route_owned()) return;
    runtime->cancel_requested_at = now;
    permanent_publish(runtime, runtime->command.state | AA_PERM_CANCEL_OWN);
    log_line("CANCEL_OWN_REQUEST", runtime->command.generation, "idle_ms",
             now - runtime->cancel_idle_at);
    permanent_status(runtime, "RECOVERY_CANCELLING");
}

/* A receive receipt settles one old Disconnect. The client still checks the
 * peer and parked request and must independently finish resource cleanup. */
static int permanent_match_disconnect_receipt(const struct permanent_runtime *runtime,
                                               struct release_record *ack, int *retained)
{
    struct release_record pending;
    if (!permanent_cleanup_confirmed(runtime) || direct_coid <= 0 || runtime->child_reaped)
        return 0;
    struct aa_perm_page *page = g_perm_map.page;
    unsigned generation = runtime->command.generation;
    *retained = release_read(&page->disconnect_ack, ack) && ack->generation == generation;
    if (!*retained && (!send_probe_disconnect_ack(ack) || ack->generation != generation ||
                       ack->endpoint != (unsigned)direct_coid))
        return 0;
    if (!release_read(&page->mutation[MUT_DISCONNECT], &pending))
        return aa_perm_get(&page->mutation[MUT_DISCONNECT].sequence) ? -1 : 0;
    if (!disconnect_ack_correlates(ack, &pending, generation, (unsigned)direct_coid) ||
        (pending.state != SUBMITTING && pending.state != SUBMITTED && pending.state != DELIVERY_UNKNOWN &&
         !(pending.state == ACKED && pending.result == D6_DISCONNECT_ACK)))
        return 0;
    uint64_t expected = (uint64_t)aa_perm_get(&page->child_start_hi) << 32 |
                        aa_perm_get(&page->child_start_lo);
    return expected && aa_perm_matches(page, g_perm_boot, g_perm_pid) &&
        aa_perm_get(&page->child_pid) == (unsigned)endpoint_client_pid &&
        live_owner_running(endpoint_client_pid) &&
        permanent_identity_check(runtime,CP_ID_CLIENT,(unsigned)endpoint_client_pid,expected) == PROCESS_LIVE_SAME;
}

static void permanent_publish_disconnect_receipt(const struct release_record *ack)
{
    release_write(&g_perm_map.page->disconnect_ack, *ack);
    log_line("Disconnect ACK retained", ack->generation, "tag", ack->tag);
}

static void permanent_recheck_disconnect_receipt(const struct permanent_runtime *runtime)
{
    struct release_record ack;
    int retained;
    if (runtime->stopping || runtime->quarantined || !permanent_route_owned() ||
        !permanent_cleanup_confirmed(runtime))
        return;
    if (release_read(&g_perm_map.page->disconnect_ack, &ack) &&
        ack.generation == runtime->command.generation)
        return;
    if (permanent_match_disconnect_receipt(runtime, &ack, &retained) == 1 && !retained)
        permanent_publish_disconnect_receipt(&ack);
}

/* A local SAL failure can retire a coid while gfxclient remains alive. */
static int permanent_restore_disconnect_route(struct permanent_runtime *runtime)
{
    struct release_record ack;
    int retained;
    int matched = permanent_match_disconnect_receipt(runtime, &ack, &retained);
    if (matched <= 0) return matched < 0;
    int result = direct_recover_disconnect_route();
    if (result == RB_BOUND) {
        if (!retained) permanent_publish_disconnect_receipt(&ack);
        runtime->route_lost = 0;
        return 1;
    }
    return result == RB_LOCK_FAILED;
}

static void permanent_finish_clean(struct permanent_runtime *runtime, const struct aa_perm_value *reply,
                                   unsigned now)
{
    if (reply->state == AA_PERM_CLEAN && (reply->detail & AA_PERM_DETAIL_CANCELLED)) {
        runtime->cancelled_leg = runtime->command.generation;
        runtime->quarantined = runtime->waiting_clean = 0;
        log_line("CANCEL_OWN_COMPLETE", runtime->command.generation, "wait_ms",
                 runtime->cancel_requested_at ? now - runtime->cancel_requested_at : 0u);
    }
    /* A normal cleanup can win the race with cancellation. Consume the
     * command after either verified terminal, including shutdown, once. */
    if (runtime->command.state & AA_PERM_CANCEL_OWN)
        permanent_publish(runtime, runtime->command.state & ~AA_PERM_CANCEL_OWN);
    if (reply->state == AA_PERM_CLEAN && (reply->detail & AA_PERM_DETAIL_OPT_OUT)) {
        runtime->opted_out = 1;
        runtime->parked_since = now;
    }
    runtime->manual_source = (struct permanent_manual_source){0};
    /* A slate is not recovery of the requested map. Empty/repeated failures
     * retain exponential backoff until a real complete AA picture was sent. */
    if (runtime->stream.aa_frames
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        || runtime->stream.carplay_frames
#endif
        )
        runtime->recovery.attempts = 0;
    r14_recovery_end(&runtime->recovery, now);
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (runtime->stream.carplay_generation)
        log_line("CP111_CLEAN", runtime->recovery.leg, "frames", runtime->stream.carplay_frames);
#endif
}

static void permanent_note_clean_check(struct permanent_runtime *runtime, unsigned result,
                                       const struct aa_perm_value *reply, unsigned loop_ms,
                                       unsigned checked_ms)
{
    runtime->clean_check = (struct recovery_clean_check){
        .result = result, .loop_ms = loop_ms, .checked_ms = checked_ms,
        .reply_ms = reply->stamp_ms, .reply_generation = reply->generation,
        .reply_state = reply->state, .reply_detail = reply->detail,
        .command_flags = runtime->command.state,
        .client_pid = endpoint_client_pid > 0 ? (unsigned)endpoint_client_pid : 0u
    };
}

static unsigned permanent_clean_freshness(const struct aa_perm_value *reply, unsigned now)
{
    if (g_clock_bad) return REC_CLEAN_CLOCK_INVALID;
    if (!now || !reply->stamp_ms) return REC_CLEAN_UNSTAMPED;
    unsigned age = now - reply->stamp_ms;
    if (age <= AA_PERM_PARENT_TTL_MS) return REC_CLEAN_ACCEPTED;
    return age >= UINT32_C(0x80000000) ? REC_CLEAN_FUTURE : REC_CLEAN_STALE;
}

static unsigned permanent_live_clean(struct permanent_runtime *runtime,
                                     struct aa_perm_value *reply, unsigned loop_ms)
{
    unsigned result;
    int cancelled = 0;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    cancelled = (reply->detail & AA_PERM_DETAIL_CANCELLED) &&
        (runtime->command.state & AA_PERM_CANCEL_OWN) &&
        cm_runtime_cancel_confirmed(runtime->command.generation);
#endif
    if ((runtime->quarantined && !cancelled) ||
        ((reply->detail & AA_PERM_DETAIL_CANCELLED) && !cancelled))
        result = REC_CLEAN_GUARDED;
    else if (!permanent_cleanup_confirmed(runtime))
        result = REC_CLEAN_TX_UNPROVEN;
    else if (runtime->child_reaped || !live_owner_running(endpoint_client_pid))
        result = REC_CLEAN_CHILD_GONE;
    else if (!permanent_route_owned())
        result = REC_CLEAN_ROUTE_LOST;
    else {
        /* The identity lookup may block. Decide with the current coherent
         * reply and a clock sampled afterwards, never the loop's start time. */
        struct aa_perm_value latest = {0};
        int stable = aa_perm_read(&g_perm_map.page->reply, &latest);
        unsigned checked = now_ms();
        *reply = latest;
        int cancel_proven = !(latest.detail & AA_PERM_DETAIL_CANCELLED);
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
        if (!cancel_proven)
            cancel_proven = (runtime->command.state & AA_PERM_CANCEL_OWN) &&
                cm_runtime_cancel_confirmed(runtime->command.generation);
#endif
        result = g_clock_bad ? REC_CLEAN_CLOCK_INVALID : !cancel_proven ||
            (runtime->quarantined && !(latest.detail & AA_PERM_DETAIL_CANCELLED)) ? REC_CLEAN_GUARDED :
            !stable || latest.generation != runtime->command.generation ||
            latest.state != AA_PERM_CLEAN ? REC_CLEAN_REPLY_CHANGED :
            permanent_clean_freshness(&latest, checked);
        permanent_note_clean_check(runtime, result, reply, loop_ms, checked);
        return result;
    }
    permanent_note_clean_check(runtime, result, reply, loop_ms, now_ms());
    return result;
}

static int permanent_complete_leg(struct permanent_runtime *runtime,
                                 const struct aa_perm_value *reply, int own_reply, unsigned now)
{
    if (!(runtime->command.state & AA_PERM_TXDONE)) return 0;
    if (runtime->child_exit_unproven) {
        permanent_record_leg(runtime, 0);
        permanent_status(runtime, "WAIT_CLEANUP");
        return 1;
    }
    int timed_out = now - runtime->cleanup_at >= 60000u ||
                    (runtime->child_reaped && !runtime->terminal);
    int final_reply = own_reply && (reply->state == AA_PERM_CLEAN ||
                      reply->state == AA_PERM_QUARANTINED || reply->state == AA_PERM_TERMINAL);
    if (!timed_out && !final_reply) return 0;

    struct aa_perm_value confirmed = *reply;
    int drained = permanent_cleanup_confirmed(runtime);
    unsigned result;
    if (final_reply && reply->state == AA_PERM_CLEAN) {
        result = permanent_live_clean(runtime, &confirmed, now);
    } else {
        int terminal = !runtime->quarantined && drained && final_reply &&
            reply->state == AA_PERM_TERMINAL && runtime->stopping && !reply->detail;
        result = terminal ? REC_CLEAN_ACCEPTED : final_reply ? REC_CLEAN_REFUSED : REC_CLEAN_MISSING;
        permanent_note_clean_check(runtime, result, reply, now, now_ms());
    }
    int clean = result == REC_CLEAN_ACCEPTED;
    int retry = result == REC_CLEAN_REPLY_CHANGED || result == REC_CLEAN_UNSTAMPED ||
                result == REC_CLEAN_FUTURE || result == REC_CLEAN_STALE;
    int authoritative = clean || (final_reply && reply->state != AA_PERM_CLEAN);
    runtime->command.detail = authoritative ? confirmed.detail & ~AA_PERM_DETAIL_FLAGS : 28u;
    if (authoritative && confirmed.state != AA_PERM_CLEAN &&
        (confirmed.detail & AA_PERM_DETAIL_OPT_OUT)) {
        runtime->opted_out = 1;
        if (confirmed.state == AA_PERM_TERMINAL && !runtime->recovery.connection_token)
            runtime->stopping = 1;
    }
    /* Missing or unusable evidence cannot admit new work. The same live
     * endpoint can still establish clean teardown for the revoked leg. */
    if (!clean) {
        if ((retry || (timed_out && !final_reply && !runtime->stopping)) &&
            drained && !runtime->quarantined && !runtime->child_reaped && !g_clock_bad)
            runtime->waiting_clean = 1;
        else
            runtime->quarantined = 1;
    }
    if (clean) permanent_finish_clean(runtime, &confirmed, runtime->clean_check.checked_ms);
    permanent_record_leg(runtime, clean);
    permanent_status(runtime, clean ? "IDLE_CLEAN" :
                     runtime->waiting_clean ? "WAIT_CLEANUP" : "QUARANTINED");
    return 1;
}

static int permanent_confirm_delayed_cleanup(struct permanent_runtime *runtime,
                                            const struct aa_perm_value *reply, int own_reply,
                                            unsigned now)
{
    if (runtime->child_exit_unproven || !own_reply ||
        (!runtime->waiting_clean && !(runtime->command.state & AA_PERM_CANCEL_OWN))) return 0;
    if (reply->state == AA_PERM_TERMINAL && runtime->stopping && !reply->detail &&
        !runtime->quarantined && permanent_cleanup_confirmed(runtime)) {
        unsigned checked = now_ms();
        permanent_note_clean_check(runtime, REC_CLEAN_ACCEPTED, reply, now, checked);
        runtime->waiting_clean = 0;
        runtime->command.detail = 0;
        permanent_finish_clean(runtime, reply, checked);
        permanent_status(runtime, "IDLE_CLEAN");
        return 1;
    }
    if (reply->state == AA_PERM_QUARANTINED || reply->state == AA_PERM_TERMINAL) {
        permanent_note_clean_check(runtime, REC_CLEAN_REFUSED, reply, now, now_ms());
        runtime->waiting_clean = 0;
        runtime->quarantined = 1;
        runtime->command.detail = reply->detail & ~AA_PERM_DETAIL_FLAGS;
        if (reply->detail & AA_PERM_DETAIL_OPT_OUT) {
            runtime->opted_out = 1;
            if (reply->state == AA_PERM_TERMINAL && !runtime->recovery.connection_token)
                runtime->stopping = 1;
        }
        permanent_status(runtime, "QUARANTINED");
        return 0;
    }
    if (reply->state != AA_PERM_CLEAN ||
        (runtime->stopping && !(reply->detail & AA_PERM_DETAIL_CANCELLED))) return 0;
    struct aa_perm_value confirmed = *reply;
    if (permanent_live_clean(runtime, &confirmed, now) != REC_CLEAN_ACCEPTED)
        return 0;
    runtime->waiting_clean = 0;
    runtime->command.detail = confirmed.detail & ~AA_PERM_DETAIL_FLAGS;
    permanent_finish_clean(runtime, &confirmed, runtime->clean_check.checked_ms);
    permanent_status(runtime, "IDLE_CLEAN");
    log_line("permanent late clean", runtime->command.generation, "detail", confirmed.detail);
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
    if (!status_writer_offer(ppath("recovery.status"),record,n)) return;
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
    runtime->reset_failed = runtime->quarantined = 1;
    runtime->reset_ready = 0;
    if (note == PERM_REC_REAP_FAILED && runtime->child_reaped)
        runtime->child_exit_unproven = runtime->waiting_clean = 1;
    runtime->command.detail = reason;
    permanent_recovery_note(runtime, note, runtime->recovery.connection_pid, runtime->recovery_binding);
    permanent_status(runtime, runtime->child_exit_unproven ? "WAIT_CLEANUP" : "RECOVERY_FAILED");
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

struct permanent_replug_witness { uint32_t binding, begin_ms; };

static int permanent_replug_source(const struct permanent_runtime *runtime,
                                   struct permanent_replug_witness *witness,
                                   unsigned now)
{
    struct aa_ring_snapshot input;
    uint32_t binding, begin_ms;
    if (!runtime->recovery_connection_start ||
        !aa_ring_connection_witness_read(runtime->input.ring, &binding, &begin_ms) ||
        aa_ring_snapshot(runtime->input.ring, &input) != AA_RING_OK || input.boot != g_perm_boot ||
        input.state != AA_RING_ACTIVE || !input.generation ||
        !r14_recovery_new_connection(&runtime->recovery, input.producer_pid, binding) ||
        !aa_perm_fresh(now, input.heartbeat_ms, AA_PERM_TTL_MS) ||
        !aa_perm_fresh(now, begin_ms, 120000u) ||
        permanent_identity_check(runtime,CP_ID_CONNECTION,input.producer_pid,runtime->recovery_connection_start) != PROCESS_LIVE_SAME)
        return 0;
    uint32_t current_binding, current_begin;
    struct aa_ring_snapshot current;
    if (aa_ring_snapshot(runtime->input.ring, &current) != AA_RING_OK ||
        current.boot != input.boot || current.producer_pid != input.producer_pid ||
        current.state != AA_RING_ACTIVE || current.generation != input.generation ||
        !aa_ring_connection_witness_read(runtime->input.ring, &current_binding, &current_begin) ||
        binding != current_binding || begin_ms != current_begin)
        return 0;
    *witness = (struct permanent_replug_witness){binding, begin_ms};
    return 1;
}

/* A clean leg can reuse its SAL queue after F01. A cross-child retirement
 * cannot rely on that ordering and still requires its separate barrier. */
static int permanent_same_child_replug(const struct permanent_runtime *runtime,
                                       struct permanent_replug_witness *witness,
                                       unsigned now)
{
    if (!runtime->opted_out || runtime->waiting_clean || runtime->quarantined ||
        runtime->stopping || runtime->child_reaped || runtime->reset_stage || runtime->reset_ready ||
        permanent_is_carplay(runtime) || g_clock_bad ||
        runtime->command.generation != runtime->recovery.leg ||
        runtime->command.state != (AA_PERM_ROUTE | AA_PERM_REVOKE | AA_PERM_TXDONE) ||
        !permanent_cleanup_confirmed(runtime))
        return 0;

    const struct aa_perm_page *page = g_perm_map.page;
    uint32_t child = (uint32_t)endpoint_client_pid;
    struct aa_perm_value reply;
    if (endpoint_client_pid <= 0 || !aa_perm_matches(page, g_perm_boot, g_perm_pid) ||
        aa_perm_get(&page->child_pid) != child ||
        !aa_perm_read(&page->reply, &reply) || reply.generation != runtime->command.generation ||
        reply.state != AA_PERM_CLEAN ||
        (reply.detail & AA_PERM_DETAIL_FLAGS) != AA_PERM_DETAIL_OPT_OUT ||
        !aa_perm_fresh(now, reply.stamp_ms, AA_PERM_PARENT_TTL_MS))
        return 0;

    uint64_t child_start = (uint64_t)aa_perm_get(&page->child_start_hi) << 32 |
                           aa_perm_get(&page->child_start_lo);
    if (!child_start || permanent_identity_check(runtime,CP_ID_CLIENT,child,child_start) != PROCESS_LIVE_SAME)
        return 0;
    /* The child identity lookup may block. Sample the live phone witness
     * only afterwards so a revoke during that lookup cannot authorize APR1. */
    struct permanent_replug_witness observed;
    if (!permanent_replug_source(runtime, &observed, now_ms()))
        return 0;
    if (!permanent_route_owned() || !aa_perm_read(&page->reply, &reply) ||
        reply.generation != runtime->command.generation || reply.state != AA_PERM_CLEAN ||
        (reply.detail & AA_PERM_DETAIL_FLAGS) != AA_PERM_DETAIL_OPT_OUT)
        return 0;
    now = now_ms();
    if (permanent_clean_freshness(&reply, now) != REC_CLEAN_ACCEPTED ||
        !aa_perm_fresh(now, observed.begin_ms, 120000u))
        return 0;
    *witness = observed;
    return 1;
}

static int permanent_parked_reply(const struct permanent_runtime *runtime)
{
    struct aa_perm_value reply;
    return permanent_route_owned() && aa_perm_read(&g_perm_map.page->reply, &reply) &&
           reply.generation == runtime->command.generation && reply.state == AA_PERM_CLEAN &&
           (reply.detail & AA_PERM_DETAIL_OPT_OUT) &&
           permanent_clean_freshness(&reply, now_ms()) == REC_CLEAN_ACCEPTED;
}

/* Both publications name the old, verified endpoint. A file can carry
 * intent but cannot replace the shared control/cleanup evidence. */
static int permanent_parked_current(const struct permanent_runtime *runtime)
{
    uint32_t leg = runtime->command.generation;
    if (!runtime->park_nonce || !runtime->parked_since || !runtime->opted_out ||
        runtime->recovery.active || runtime->waiting_clean || runtime->quarantined ||
        runtime->stopping || runtime->child_reaped || runtime->reset_stage || runtime->reset_ready ||
        g_clock_bad || !leg || leg != runtime->recovery.leg ||
        runtime->command.state != (AA_PERM_ROUTE | AA_PERM_REVOKE | AA_PERM_TXDONE) ||
        !permanent_cleanup_confirmed(runtime))
        return 0;
    const struct aa_perm_page *page = g_perm_map.page;
    uint32_t child = (uint32_t)endpoint_client_pid;
    if (endpoint_client_pid <= 0 || !aa_perm_matches(page, g_perm_boot, g_perm_pid) ||
        aa_perm_get(&page->child_pid) != child)
        return 0;
    uint64_t start = (uint64_t)aa_perm_get(&page->child_start_hi) << 32 |
                     aa_perm_get(&page->child_start_lo);
    return start && permanent_identity_check(runtime,CP_ID_CLIENT,child,start) == PROCESS_LIVE_SAME &&
           permanent_parked_reply(runtime);
}

static void permanent_park_publish(struct permanent_runtime *runtime, unsigned now)
{
    if (runtime->park_write_at && now - runtime->park_write_at < 250u) return;
    if (!permanent_parked_current(runtime)) return;
    runtime->park_write_at = now;
    uint64_t stamp = permanent_tx_clock_ns() / UINT64_C(1000000);
    if (!stamp) return;
    unsigned char record[AA_PARK_BYTES];
    aa_park_record(record, runtime->park_nonce, runtime->command.generation, stamp);
    int fd = open(runtime->park_path, Q_WRONLY | Q_CREAT | Q_TRUNC | Q_NONBLOCK, 0600);
    if (fd >= 0) {
        long written = write(fd, record, sizeof record);
        int closed = close(fd);
        if (written != (long)sizeof record || closed) unlink(runtime->park_path);
    }
}

static int permanent_park_ticket(const struct permanent_runtime *runtime, struct aa_park_intent *intent)
{
    if (!runtime->park_write_at || !permanent_parked_current(runtime)) return 0;
    unsigned char record[AA_PARK_INTENT_BYTES + 1u];
    int fd = open(runtime->park_intent_path, Q_RDONLY | Q_NONBLOCK);
    if (fd < 0) return 0;
    long received = read(fd, record, sizeof record);
    int closed = close(fd);
    if (closed || received != AA_PARK_INTENT_BYTES || !permanent_parked_reply(runtime))
        return 0;
    struct aa_park_intent observed;
    uint64_t now = permanent_tx_clock_ns() / UINT64_C(1000000);
    if (!now || !aa_park_decode_intent(&observed, record, (size_t)received, runtime->park_nonce,
                                       runtime->command.generation, now))
        return 0;
    /* The legitimate record is at most 1500 ms old. Compare its low word
     * against the time at which this controller accepted CLEAN. */
    unsigned age = (unsigned)now - runtime->parked_since;
    if ((uint64_t)age > now ||
        !aa_park_new_selection(&observed, runtime->last_manual_revision, now - age))
        return 0;
    *intent = observed;
    return 1;
}

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
static enum aa_perm_gate permanent_manual_carplay(struct permanent_runtime *runtime,
                                                 struct aa_ring_snapshot *source)
{
    int parked = !runtime->recovery.active && runtime->opted_out &&
        permanent_cleanup_confirmed(runtime);
    if (parked && runtime->carplay_pid && runtime->carplay_start && runtime->carplay_output.ring &&
        runtime->output.ring != runtime->carplay_output.ring) {
        enum process_identity_result owner =
            permanent_identity_check(runtime,CP_ID_READY,runtime->carplay_pid,runtime->carplay_start);
        if (owner == PROCESS_UNKNOWN) return AA_PERM_RETRY;
        if (owner == PROCESS_DEAD || owner == PROCESS_REUSED) {
            unsigned now = now_ms();
            if (!now || g_clock_bad) return AA_PERM_RETRY;
            permanent_carplay_forget(runtime, runtime->carplay_pid, 0);
            runtime->carplay_reopen_after = now;
        }
    }

    int attached = permanent_attach(&runtime->carplay_output, CP111_MOST_OUTPUT_PATH,
                                    CP111_MOST_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD);
    if (attached != 1) return attached < 0 ? AA_PERM_DENY : AA_PERM_RETRY;
    struct aa_ring *ring = runtime->carplay_output.ring;
    int sample = aa_ring_snapshot(ring, source);
    if (sample == AA_RING_RETRY) return AA_PERM_RETRY;
    /* A reused PID on the old file is still stale. Only a heartbeat
     * published after proven retirement can establish another producer. */
    if (runtime->carplay_reopen_after &&
        (sample != AA_RING_OK || (int32_t)(source->heartbeat_ms - runtime->carplay_reopen_after) <= 0)) {
        if (parked && runtime->output.ring != ring) aa_ring_detach(&runtime->carplay_output);
        return AA_PERM_RETRY;
    }
    if (sample != AA_RING_OK ||
        (runtime->carplay_pid && source->producer_pid != runtime->carplay_pid))
        return AA_PERM_DENY;
    return AA_PERM_ALLOW;
}
#endif

static enum aa_perm_gate permanent_manual_source(struct permanent_runtime *runtime,
                                                 struct permanent_manual_source *witness)
{
    struct aa_ring *ring = runtime->input.ring;
    struct aa_ring_snapshot source;
    int result = aa_ring_snapshot(ring, &source);
    if (result == AA_RING_RETRY) return AA_PERM_RETRY;
    uint32_t type = R16_SOURCE_AA;
    uint32_t binding = aa_ring_connection_read(ring);
    int active_aa = result == AA_RING_OK && source.boot == g_perm_boot &&
        source.state == AA_RING_ACTIVE && source.generation &&
        aa_perm_fresh(now_ms(), source.heartbeat_ms, AA_PERM_TTL_MS) &&
        aa_ring_producer_alive(source.producer_pid) == 1;
    if (active_aa && !binding) return AA_PERM_RETRY;
    if (!active_aa) {
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        if (permanent_android_source(runtime) != AA_PERM_DENY) return AA_PERM_RETRY;
        enum aa_perm_gate carplay = permanent_manual_carplay(runtime, &source);
        if (carplay != AA_PERM_ALLOW) return carplay;
        ring = runtime->carplay_output.ring;
        type = R16_SOURCE_CARPLAY;
        binding = 0;
#else
        return AA_PERM_DENY;
#endif
    }
    uint64_t start = permanent_identity_start(runtime,CP_ID_PHONE,source.producer_pid,source.generation);
    if (!start) return aa_ring_producer_alive(source.producer_pid)==0 ? AA_PERM_DENY : AA_PERM_RETRY;
    enum aa_perm_gate current = aa_perm_media_current(ring, g_perm_boot, source.producer_pid,
                                                      source.generation, now_ms, aa_ring_producer_alive);
    if (current != AA_PERM_ALLOW) return current;
    if (binding && aa_ring_connection_read(ring) != binding) return AA_PERM_RETRY;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (type == R16_SOURCE_CARPLAY) {
        enum aa_perm_gate android = permanent_android_source(runtime);
        if (android != AA_PERM_DENY)
            return android == AA_PERM_RETRY ? AA_PERM_RETRY : AA_PERM_DENY;
        if (runtime->carplay_start && start != runtime->carplay_start) return AA_PERM_DENY;
        runtime->carplay_pid = source.producer_pid;
        runtime->carplay_start = start;
        runtime->carplay_reopen_after = 0;
    }
#endif
    *witness = (struct permanent_manual_source){start,type,source.producer_pid,source.generation,binding};
    return AA_PERM_ALLOW;
}

static int permanent_manual_source_same(const struct permanent_manual_source *a,
                                        const struct permanent_manual_source *b)
{
    return a->start == b->start && a->type == b->type && a->pid == b->pid &&
           a->generation == b->generation && a->binding == b->binding;
}

static enum aa_perm_gate permanent_manual_continuity(struct permanent_runtime *runtime)
{
    struct permanent_manual_source current;
    enum aa_perm_gate gate = permanent_manual_source(runtime, &current);
    const struct permanent_manual_source *expected = &runtime->manual_source;
    if (gate == AA_PERM_ALLOW)
        return permanent_manual_source_same(expected, &current) ? AA_PERM_ALLOW : AA_PERM_DENY;
    if (gate == AA_PERM_RETRY) {
        struct aa_ring *ring = runtime->input.ring;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        if (expected->type == R16_SOURCE_CARPLAY) ring = runtime->carplay_output.ring;
#endif
        struct aa_ring_snapshot observed;
        if (aa_ring_snapshot(ring, &observed) == AA_RING_OK &&
            (observed.boot != g_perm_boot || observed.state != AA_RING_ACTIVE ||
             observed.producer_pid != expected->pid || observed.generation != expected->generation))
            return AA_PERM_DENY;
    }
    return gate;
}

/* A reap only proves that the old child exited. Only a current retirement
 * receipt can certify completion of its old context and Java bridge. */
static void permanent_observe_exit(struct permanent_runtime *runtime, unsigned now)
{
    if (runtime->child_reaped || live_owner_running(endpoint_client_pid)) return;
    int reaped = aa_perm_reap_retired(endpoint_client_pid);
    if (!reaped) return;
    runtime->child_reaped = 1;
    struct aa_perm_page *page = g_perm_map.page;
    struct aa_perm_value reply = {0};
    int terminal = aa_perm_read(&page->reply, &reply) &&
        reply.generation == runtime->command.generation && reply.state == AA_PERM_TERMINAL;
    if (runtime->stopping) {
        if (terminal) runtime->terminal = 1;
        if (!terminal || reply.detail) runtime->quarantined = 1;
        return;
    }
    uint64_t parent_start = (uint64_t)aa_perm_get(&page->parent_start_hi) << 32 |
                            aa_perm_get(&page->parent_start_lo);
    uint64_t child_start = (uint64_t)aa_perm_get(&page->child_start_hi) << 32 |
                           aa_perm_get(&page->child_start_lo);
    int retire_proven = terminal && reaped == 1 && runtime->command.generation &&
        permanent_cleanup_confirmed(runtime) && (reply.detail & ~AA_PERM_DETAIL_OPT_OUT) == AA_PERM_DETAIL_RETIRE_OK &&
        aa_perm_matches(page, g_perm_boot, g_perm_pid) && parent_start == g_perm_parent_start &&
        aa_perm_get(&page->child_pid) == (unsigned)endpoint_client_pid && child_start &&
        aa_perm_get(&page->bridge_status_floor) &&
        aa_perm_get(&page->bridge_selection_withdrawn) == !!(reply.detail & AA_PERM_DETAIL_OPT_OUT);
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    if (cm_runtime.failed || cm_runtime_close_pending()) retire_proven = 0;
#endif
    unsigned checked = now_ms();
    unsigned result = retire_proven ? permanent_clean_freshness(&reply, checked) :
        terminal ? REC_CLEAN_RETIRE_UNPROVEN : REC_CLEAN_CHILD_GONE;
    permanent_note_clean_check(runtime, result, &reply, now, checked);
    if (result == REC_CLEAN_ACCEPTED) {
        runtime->terminal = runtime->closed_for_recovery = runtime->quarantined = 1;
        if (reply.detail & AA_PERM_DETAIL_OPT_OUT) runtime->opted_out = 1;
        return;
    }
    runtime->child_exit_unproven = runtime->quarantined = runtime->waiting_clean = 1;
    if (runtime->command.generation) permanent_revoke(runtime, now);
    permanent_status(runtime, "WAIT_CLEANUP");
}

static int permanent_recovery_spawn(struct permanent_runtime *runtime, unsigned now)
{
    if (permanent_disable_probe()!=CP_VALID || runtime->menu_hold) {
        runtime->reset_stage=PERM_RESET_PREPARING;
        permanent_status(runtime,"RECOVERY_WAIT_CONTROL_IO");return 1;
    }
    if (g_clock_bad) {
        permanent_reset_fail(runtime,31u,PERM_REC_ROUTE_CONFLICT);return 0;
    }
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    enum cmown_result ready=cm_runtime_next_child_prepare(runtime->child_reaped);
    if (ready==CMOWN_BUSY) {
        runtime->reset_stage=PERM_RESET_PREPARING;
        permanent_status(runtime,"RECOVERY_WAIT_CM");return 1;
    }
    if (ready!=CMOWN_DONE) {
        permanent_reset_fail(runtime,32u,PERM_REC_SPAWN_FAILED);return 0;
    }
#endif
    int route=direct_retire_for_retry();
    if (!route) {
        runtime->reset_stage=PERM_RESET_PREPARING;
        permanent_status(runtime,"RECOVERY_WAIT_ROUTE");return 1;
    }
    if (route<0) {
        permanent_reset_fail(runtime,31u,PERM_REC_ROUTE_CONFLICT);return 0;
    }
    if (!permanent_replace_page()) {
        permanent_reset_fail(runtime,32u,PERM_REC_SPAWN_FAILED);return 0;
    }
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    aa_perm_put(&g_perm_map.page->parent_start_lo,(uint32_t)g_perm_parent_start);
    aa_perm_put(&g_perm_map.page->parent_start_hi,(uint32_t)(g_perm_parent_start>>32));
    cm_runtime_next_child_commit();
#endif
    aa_perm_put(&g_perm_map.page->recovery_baseline, runtime->recovery_baseline);
    aa_perm_put(&g_perm_map.page->recovery_binding, runtime->recovery_binding);
    aa_perm_put(&g_perm_map.page->recovery_replug_ms, runtime->recovery_replug_at);
    aa_perm_put(&g_perm_map.page->recovery_generation, runtime->recovery_old_leg + 1u);
    /* The fresh page has no TX completion belonging to the former child. */
    runtime->command = (struct aa_perm_value){0};
    if (!session_mint_endpoint('r') || ctrl_spawn() <= 0) {
        permanent_reset_fail(runtime, 32u, PERM_REC_SPAWN_FAILED);
        return 0;
    }
    runtime->child_reaped = runtime->terminal = runtime->closed_for_recovery = 0;
    aa_perm_put(&g_perm_map.page->child_start_lo, 0);
    aa_perm_put(&g_perm_map.page->child_start_hi, 0);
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
    if (runtime->stopping || runtime->child_exit_unproven || runtime->reset_failed) return 0;
    if (runtime->reset_stage==PERM_RESET_PREPARING)
        return permanent_recovery_spawn(runtime,now);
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
        if (!permanent_child_identity(runtime) || !permanent_route_owned()) {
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
    if (in_leg || !runtime->recovery.connection_token || runtime->reset_attempted ||
        (runtime->closed_for_recovery && runtime->opted_out)) return 0;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    if (cm_runtime_close_pending()) return 0;
#endif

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
    struct permanent_replug_witness witness;
    /* An async identity lookup may still be pending. Do not spend the finite
     * replacement budget or publish a zero APR1 witness in that case. */
    if (!permanent_replug_source(runtime,&witness,now) || witness.binding!=token) return 0;
    uint32_t checked_owner=0;
    if (permanent_connection(runtime,&checked_owner)!=token || checked_owner!=owner) return 0;
    unsigned begin_ms=witness.begin_ms;
    runtime->recovery_baseline = runtime->recovery.connection_token;
    if (!r14_recovery_replug(&runtime->recovery, owner, token)) return 0;
    runtime->recovery_old_leg = runtime->recovery.leg;
    runtime->recovery_binding = token;
    runtime->recovery_replug_at = begin_ms;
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
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (runtime->stream.carplay_generation && reason == AA_RING_REASON_CORRUPT)
        runtime->carplay_bad_generation = runtime->stream.carplay_generation;
#endif
    if (!runtime->first_raw_leg) {
        runtime->first_raw_leg = runtime->recovery.leg;
        runtime->first_raw_fault = fault;
        runtime->first_raw_sample_ns = permanent_ns(runtime);
        if (fault == AA_PERM_FAULT_CLOCK)
            runtime->first_clock_fault = runtime->stream.clock_fault;
    }
    permanent_revoke(runtime, now);
}

static void permanent_pes_fallback(struct permanent_runtime *runtime, unsigned now, const char *cause)
{
    permanent_pes_mark(runtime, cause);
    log_line("PES_DEADLINE_FALLBACK", runtime->recovery.leg, "stage", runtime->pes_resume_state);
    permanent_media_fault(runtime, AA_RING_REASON_INTERRUPTED, AA_PERM_FAULT_PTS, now);
}

static void permanent_pes_start_slate(struct permanent_runtime *runtime, unsigned now)
{
    struct aa_perm_stream *stream = &runtime->stream;
    enum aa_perm_gate gate = permanent_permit(runtime, stream->generation);
    if (gate == AA_PERM_RETRY) return;
    if (gate != AA_PERM_ALLOW) {
        permanent_pes_fallback(runtime, now, "authority_lost");
        return;
    }
    if (aa_ring_producer_alive(runtime->pes_resume_pid) != 1 ||
        aa_ring_producer_alive(stream->owner) != 1) {
        permanent_pes_fallback(runtime, now, "authority_lost");
        return;
    }
    struct aa_ring_snapshot input;
    int rc = aa_ring_snapshot(runtime->input.ring, &input);
    if (rc == AA_RING_RETRY) return;
    if (rc != AA_RING_OK || input.boot != g_perm_boot || input.state != AA_RING_ACTIVE ||
        input.producer_pid != runtime->pes_resume_pid || input.generation != runtime->pes_resume_phone ||
        aa_ring_connection_read(runtime->input.ring) != runtime->pes_resume_binding ||
        runtime->phone_pid != input.producer_pid || runtime->phone_generation != input.generation ||
        runtime->phone_binding != runtime->pes_resume_binding) {
        permanent_pes_fallback(runtime, now, "phone_changed");
        return;
    }
    uint32_t checked_at = now_ms();
    if (input.heartbeat_ms != checked_at && aa_perm_fresh(input.heartbeat_ms, checked_at, AA_PERM_TTL_MS))
        return;
    if (!aa_perm_fresh(checked_at, input.heartbeat_ms, AA_PERM_TTL_MS)) {
        permanent_pes_fallback(runtime, now, "phone_stale");
        return;
    }

    gate = aa_perm_media_current(runtime->output.ring, g_perm_boot,
                                     stream->owner, stream->generation, now_ms, 0);
    if (gate == AA_PERM_ALLOW)
        gate = permanent_permit_final(runtime, stream->generation, now_ms());
    if (gate == AA_PERM_RETRY) return;
    if (gate != AA_PERM_ALLOW) {
        permanent_pes_fallback(runtime, now, "authority_lost");
        return;
    }

    now = now_ms();
    runtime->pes_resume_state = PES_RESUME_INPUT;
    runtime->pes_resume_at = now;
    stream->recovery_request_ns = 0;
    stream->recovery_phone = (struct aa_perm_phone){0};
    permanent_focus_stop(runtime, now);
    runtime->focus_at = 0;
    log_line("PES_DEADLINE_RECOVERY", runtime->recovery.leg, "phone", runtime->pes_resume_phone);
}

static void permanent_pts_fault(struct permanent_runtime *runtime, unsigned now)
{
    struct aa_perm_stream *stream = &runtime->stream;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (stream->carplay_generation) {
        log_line("CP111_PTS_FAULT", runtime->recovery.leg, "phase", stream->pts_fault.phase);
        if (stream->offset) {
            /* The first block already committed this PES presentation
             * timestamp. A new anchor cannot make the rest timely. */
            permanent_media_fault(runtime, AA_RING_REASON_INTERRUPTED, AA_PERM_FAULT_PTS, now);
        } else {
            runtime->carplay_resync = 1;
        }
        return;
    }
#endif
    struct aa_ring_snapshot input;
    if (runtime->pes_resume_state == PES_RESUME_FAST &&
        stream->pts_fault.phase != AA_PERM_PTS_ORDER)
        return; /* Keep the fault until the recovery turn revalidates ownership. */
    if (stream->view.after_ns && stream->pts_fault.phase != AA_PERM_PTS_ORDER) {
        permanent_view_fallback(runtime, now);
        return;
    }
    int idle = runtime->pes_resume_state == PES_RESUME_IDLE;
    if (idle) runtime->pes_resume_retired_head = 0;
    const struct aa_perm_phone phone = {runtime->phone_pid, runtime->phone_generation, runtime->phone_binding};
    int retry_allowed = idle &&
        aa_perm_pes_retry_allowed(&runtime->pes_retry, stream, phone, runtime->view_epoch, permanent_ns(runtime));
    if (stream->pts_fault.phase == AA_PERM_PTS_ORDER || !retry_allowed ||
        !runtime->recovery.admitted_at_ns || runtime->tx_error || stream->prepared.active ||
        (!stream->offset && stream->last_source != R16_SOURCE_AA) ||
        !stream->submitted || stream->resume_slate ||
        stream->pes.type != R16_SOURCE_AA || !runtime->phone_pid || !runtime->phone_generation ||
        stream->pes.phone_generation != runtime->phone_generation || !runtime->focus.page ||
        !runtime->phone_binding ||
        aa_ring_connection_read(runtime->input.ring) != runtime->phone_binding ||
        tx_executor_state(runtime->executor) != TX_IDLE ||
        permanent_permit(runtime, stream->generation) != AA_PERM_ALLOW ||
        aa_ring_producer_alive(runtime->phone_pid) != 1 ||
        aa_perm_media_current(runtime->output.ring, g_perm_boot, stream->owner, stream->generation,
                             now_ms, aa_ring_producer_alive) != AA_PERM_ALLOW ||
        aa_ring_snapshot(runtime->input.ring, &input) != AA_RING_OK ||
        input.boot != g_perm_boot || input.state != AA_RING_ACTIVE ||
        input.producer_pid != runtime->phone_pid || input.generation != runtime->phone_generation ||
        !aa_perm_fresh(now_ms(), input.heartbeat_ms, AA_PERM_TTL_MS) ||
        aa_ring_connection_read(runtime->input.ring) != runtime->phone_binding ||
        permanent_permit_final(runtime, stream->generation, now_ms()) != AA_PERM_ALLOW) {
        const char *cause = retry_allowed ? "ineligible" : "second_fault";
        (void)permanent_pes_record(runtime, now, cause);
        permanent_pes_fallback(runtime, now, cause);
        return;
    }

    runtime->pes_resume_phone = input.generation;
    runtime->pes_resume_pid = input.producer_pid;
    runtime->pes_resume_coid = (uint32_t)direct_coid;
    runtime->pes_resume_child = (uint32_t)endpoint_client_pid;
    runtime->pes_resume_binding = runtime->phone_binding;
    runtime->pes_event_active = permanent_pes_record(runtime, now, "pending");
    uint64_t request_ns = permanent_ns(runtime);
    uint32_t request_ms = (uint32_t)(request_ns / 1000000u);
    if (!request_ns ||
        !aa_perm_pes_retry_allowed(&runtime->pes_retry, stream, phone, runtime->view_epoch, request_ns) ||
        !aa_perm_fresh(request_ms, input.heartbeat_ms, AA_PERM_TTL_MS) ||
        aa_ring_connection_read(runtime->input.ring) != phone.binding ||
        permanent_permit_final(runtime, stream->generation, request_ms) != AA_PERM_ALLOW) {
        permanent_pes_fallback(runtime, now, "request_stale");
        return;
    }
    aa_perm_pes_retry_started(&runtime->pes_retry);
    if (stream->offset && stream->last_source != R16_SOURCE_AA) {
        permanent_pes_start_slate(runtime, now_ms());
        return;
    }
    if (!aa_perm_stream_recover_idr(stream, runtime->output.ring, phone, request_ns) ||
        aa_ring_request_recovery(runtime->output.ring, stream->generation,
                                 input.generation, request_ns) != AA_RING_OK) {
        permanent_pes_fallback(runtime, now, "request_failed");
        return;
    }
    runtime->pes_resume_retired_head = 1;
    runtime->pes_resume_state = PES_RESUME_FAST;
    runtime->pes_resume_at = request_ms;
    log_line("PES_DEADLINE_IDR_REQUEST", runtime->recovery.leg, "phone", input.generation);
}

static int permanent_pes_resume_turn(struct permanent_runtime *runtime, unsigned now)
{
    unsigned stage = runtime->pes_resume_state;
    if (stage == PES_RESUME_IDLE)
        return 1;
    struct aa_perm_stream *stream = &runtime->stream;
    if (!permanent_control_owned(runtime, stream->generation) ||
        runtime->pes_resume_coid != (uint32_t)direct_coid ||
        runtime->pes_resume_child != (uint32_t)endpoint_client_pid) {
        permanent_pes_fallback(runtime, now, "authority_lost");
        return 0;
    }
    /* A reply sampled before STOP cannot authorize the recovery slate. */
    if (stage != PES_RESUME_FAST && (int32_t)(runtime->playing_stamp - runtime->pes_resume_at) <= 0)
        return 0;

    struct aa_ring_snapshot input, output;
    int input_rc = aa_ring_snapshot(runtime->input.ring, &input);
    int output_rc = aa_ring_snapshot(runtime->output.ring, &output);
    if (input_rc == AA_RING_RETRY || output_rc == AA_RING_RETRY)
        return 0;
    if (input_rc != AA_RING_OK || input.boot != g_perm_boot ||
        input.producer_pid != runtime->pes_resume_pid || input.state == AA_RING_IDLE ||
        input.generation < runtime->pes_resume_phone || aa_ring_producer_alive(input.producer_pid) != 1 ||
        aa_ring_connection_read(runtime->input.ring) != runtime->pes_resume_binding) {
        permanent_pes_fallback(runtime, now, "phone_changed");
        return 0;
    }
    unsigned checked_at = now_ms();
    if (aa_perm_fresh(input.heartbeat_ms, checked_at, AA_PERM_TTL_MS) && input.heartbeat_ms != checked_at)
        return 0;
    if (!aa_perm_fresh(checked_at, input.heartbeat_ms, AA_PERM_TTL_MS)) {
        permanent_pes_fallback(runtime, now, "phone_stale");
        return 0;
    }
    if (output_rc != AA_RING_OK || output.boot != g_perm_boot || output.state != AA_RING_ACTIVE ||
        output.producer_pid != stream->owner || output.generation != stream->generation) {
        permanent_pes_fallback(runtime, now, "output_lost");
        return 0;
    }
    enum aa_perm_gate permission = aa_perm_media_current(runtime->output.ring, g_perm_boot,
                                     stream->owner, stream->generation, now_ms, aa_ring_producer_alive);
    if (permission == AA_PERM_ALLOW)
        permission = permanent_permit_final(runtime, stream->generation, now_ms());
    if (permission == AA_PERM_RETRY)
        return 0;
    if (permission == AA_PERM_DENY) {
        permanent_pes_fallback(runtime, now, "authority_lost");
        return 0;
    }

    const struct aa_perm_phone phone = {input.producer_pid, input.generation, runtime->pes_resume_binding};
    if (stage == PES_RESUME_FAST) {
        if (input.state != AA_RING_ACTIVE || input.generation != runtime->pes_resume_phone) {
            permanent_pes_fallback(runtime, now, "phone_changed");
            return 0;
        }
        if (!stream->recovery_request_ns) {
            runtime->pes_resume_state = PES_RESUME_IDLE;
            aa_perm_pes_retry_resumed(&runtime->pes_retry, stream, phone, runtime->view_epoch);
            permanent_pes_mark(runtime, "idr_resumed");
            log_line("PES_DEADLINE_IDR_RESUMED", runtime->recovery.leg, "phone", input.generation);
            return 1;
        }
        uint64_t ns = permanent_ns(runtime);
        if (ns < stream->recovery_request_ns) {
            permanent_pes_fallback(runtime, now, "clock_fault");
            return 0;
        }
        if (stream->fault == AA_PERM_FAULT_PTS ||
            (!stream->offset && ns - stream->recovery_request_ns >= AA_PERM_RECOVERY_WAIT_NS)) {
            permanent_pes_start_slate(runtime, now_ms());
            return 0;
        }
        return 1;
    }
    int retired = input.state == AA_RING_REVOKED && input.generation == runtime->pes_resume_phone &&
                  input.reason == AA_RING_REASON_STOP;
    int replaced = input.state == AA_RING_ACTIVE && input.generation > runtime->pes_resume_phone;
    if (stage == PES_RESUME_INPUT) {
        if (input.state == AA_RING_REVOKED && !retired &&
            (input.generation != runtime->pes_resume_phone || input.reason != AA_RING_REASON_INTERRUPTED)) {
            permanent_pes_fallback(runtime, now, "phone_changed");
            return 0;
        }
        if ((!retired && !replaced) || (rd32(A_BUSY) & 1u))
            return 0;
        int flushed = runtime->pes_resume_retired_head ?
            aa_perm_stream_flush_view(stream, runtime->output.ring, output.available) :
            aa_perm_stream_resume_deadline(stream, runtime->output.ring, output.available);
        if (!flushed) {
            permanent_pes_fallback(runtime, now, "flush_failed");
            return 0;
        }
        stream->skip_recovery_slate = 1;
        stream->fault = AA_PERM_FAULT_NONE;
        runtime->pes_resume_state = PES_RESUME_SLATE;
    } else if (stage == PES_RESUME_SLATE && !stream->resume_slate) {
        if (!r14_recovery_refocus(&runtime->recovery)) {
            permanent_pes_fallback(runtime, now, "focus_failed");
            return 0;
        }
        runtime->pes_resume_state = PES_RESUME_AA;
        log_line("PES_DEADLINE_SLATE", runtime->recovery.leg, "phone", runtime->pes_resume_phone);
    } else if (stage == PES_RESUME_AA && replaced && stream->last_source == R16_SOURCE_AA &&
               stream->last_phone_generation > runtime->pes_resume_phone &&
               input.generation == stream->last_phone_generation) {
        runtime->pes_resume_state = PES_RESUME_IDLE;
        aa_perm_pes_retry_resumed(&runtime->pes_retry, stream, phone, runtime->view_epoch);
        permanent_pes_mark(runtime, "resumed");
        log_line("PES_DEADLINE_AA", runtime->recovery.leg, "phone", stream->last_phone_generation);
    }
    if (runtime->pes_resume_state == PES_RESUME_SLATE || runtime->pes_resume_state == PES_RESUME_AA) {
        if (!retired && !replaced) {
            permanent_pes_fallback(runtime, now, "phone_changed");
            return 0;
        }
        /* The slate and first complete AA picture still belong to this input binding.
         * Before driver entry, allow only the sampled retired or replacement generation. */
        stream->recovery_phone = phone;
        stream->recovery_phone_state = input.state;
    }
    return 1;
}

static int permanent_view_ready(struct permanent_runtime *runtime,
                               const struct aa_perm_value *reply, unsigned now)
{
    if (reply->state == AA_PERM_PLAYING && reply->detail == runtime->view_epoch &&
        runtime->view_pending_epoch == runtime->view_epoch)
        return 1;
    if (!reply->detail || reply->detail < runtime->view_pending_epoch)
        return 0;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (runtime->stream.carplay_generation) {
        runtime->view_pending_epoch = reply->detail;
        if (reply->state == AA_PERM_PAUSED) {
            runtime->carplay_view_after_ns = 0;
            return 0;
        }
        if (runtime->recovery.admitted_at_ns && reply->detail != runtime->view_epoch) {
            runtime->carplay_view_after_ns = permanent_ns(runtime);
            if (!runtime->carplay_view_after_ns) {
                permanent_media_fault(runtime, AA_RING_REASON_INTERRUPTED, AA_PERM_FAULT_CLOCK, now);
                return 0;
            }
        }
        runtime->view_epoch = reply->detail;
        return 1;
    }
    if (reply->state == AA_PERM_PAUSED)
        runtime->carplay_view_after_ns = 0;
#endif
    if (reply->detail != runtime->view_pending_epoch) {
        struct aa_perm_phone phone = {0};
        if (runtime->recovery.admitted_at_ns && !runtime->initial_slate_pending)
            phone = (struct aa_perm_phone){runtime->phone_pid, runtime->phone_generation,
                                           runtime->phone_binding};
        aa_perm_stream_view_pause(&runtime->stream, phone);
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
     * epoch also has to pass through the queue and focus boundary. */
    if (runtime->recovery.admitted_at_ns && !r14_recovery_refocus(&runtime->recovery)) {
        permanent_revoke(runtime, now);
        return 0;
    }
    if (runtime->stream.view.prior.generation) {
        if (aa_perm_stream_view_playing(&runtime->stream, permanent_ns(runtime)) < 0) {
            permanent_media_fault(runtime, AA_RING_REASON_INTERRUPTED, AA_PERM_FAULT_CLOCK, now);
            return 0;
        }
        log_line("VIEW_RESUME_WAIT_IDR", runtime->recovery.leg, "view", reply->detail);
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

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
static int permanent_carplay_resume(struct permanent_runtime *runtime, uint32_t pid,
                                    uint32_t generation, unsigned now)
{
    runtime->carplay_identity_wait_at=0;
    if (!aa_perm_stream_carplay_resume(&runtime->stream, pid, generation,
                                       runtime->carplay_view_after_ns)) {
        permanent_revoke(runtime, now);
        return 0;
    }
    runtime->output = runtime->carplay_output;
    runtime->initial_slate_pending = 0;
    runtime->carplay_view_after_ns = 0;
    runtime->carplay_handoff_at = 0;
    runtime->carplay_hint_generation = 0; /* Request even after a recent startup hint. */
    runtime->last_status = 0;
    runtime->source_seen_at = now;
    runtime->stream.carplay_selected_at_ms = now;
    runtime->stream.carplay_start_age_ms = 0;
    runtime->stream.carplay_first_tx_ms = UINT32_MAX;
    permanent_carplay_hint(runtime, generation);
    log_line("CP111_VIEW_WAIT_IDR", runtime->recovery.leg, "view", runtime->view_epoch);
    return 1;
}

/* Only a view interruption after a committed CP block can carry this
 * witness through the existing revoke/drain/CLEAN path. Use it at most once. */
static enum aa_perm_gate permanent_carplay_recreate_ready(struct permanent_runtime *runtime)
{
    const struct permanent_cp_phone *phone = &runtime->carplay_recreate_phone;
    if (!phone->generation) return AA_PERM_DENY;
    if (!runtime->carplay_view_after_ns)
        runtime->carplay_view_after_ns = permanent_ns(runtime);
    uint64_t now = permanent_ns(runtime);
    if (!now || now < runtime->carplay_view_after_ns) {
        g_clock_bad = 1;
        return AA_PERM_DENY;
    }
    if (now - runtime->carplay_view_after_ns >= AA_PERM_VIEW_WAIT_NS ||
        phone->pid != runtime->carplay_pid || phone->start != runtime->carplay_start)
        return AA_PERM_DENY;
    enum aa_perm_gate android = permanent_android_source(runtime);
    if (android != AA_PERM_DENY)
        return android == AA_PERM_ALLOW ? AA_PERM_DENY : AA_PERM_RETRY;
    enum process_identity_result owner = permanent_identity_check(runtime,CP_ID_READY,phone->pid,phone->start);
    if (owner != PROCESS_LIVE_SAME)
        return owner == PROCESS_UNKNOWN ? AA_PERM_RETRY : AA_PERM_DENY;
    return aa_perm_media_current(runtime->carplay_output.ring, g_perm_boot, phone->pid,
                                 phone->generation, now_ms, 0);
}
#endif

static void permanent_view_fallback(struct permanent_runtime *runtime, unsigned now)
{
    uint32_t generation = runtime->stream.generation;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (runtime->stream.carplay_view_after_ns) {
        if (permanent_permit_final(runtime, generation, now_ms()) == AA_PERM_ALLOW) {
            runtime->carplay_resync = 1;
            log_line("CP111_VIEW_SLATE_FALLBACK", runtime->recovery.leg, "view", runtime->view_epoch);
        }
        return;
    }
#endif
    enum aa_perm_gate gate = permanent_permit(runtime, generation);
    if (gate == AA_PERM_RETRY) return;
    if (gate != AA_PERM_ALLOW) {
        permanent_revoke(runtime, now);
        return;
    }
    struct aa_ring_snapshot output;
    int rc = aa_ring_snapshot(runtime->output.ring, &output);
    if (rc == AA_RING_RETRY) return;
    if (rc != AA_RING_OK || output.boot != g_perm_boot || output.state != AA_RING_ACTIVE ||
        output.producer_pid != runtime->stream.owner || output.generation != generation) {
        permanent_media_fault(runtime, AA_RING_REASON_WRITER_LOST, AA_PERM_FAULT_OWNER, now);
        return;
    }
    permanent_focus_stop(runtime, now);
    runtime->focus_at = 0;
    aa_perm_stream_view_pause(&runtime->stream, (struct aa_perm_phone){0});
    if (!aa_perm_stream_flush_view(&runtime->stream, runtime->output.ring, output.available)) {
        permanent_media_fault(runtime, AA_RING_REASON_CORRUPT, AA_PERM_FAULT_RING, now);
        return;
    }
    log_line("VIEW_RESUME_SLATE_FALLBACK", runtime->recovery.leg, "view", runtime->view_epoch);
}

static void permanent_media_turn(struct permanent_runtime *runtime, unsigned now)
{
    uint32_t gen = runtime->stream.generation;
    if (!runtime->recovery.admitted_at_ns) {
        if (permanent_permit(runtime, gen) != AA_PERM_ALLOW) {
            if (now - runtime->requested_at >= 120000u) permanent_revoke(runtime, now);
            return;
        }
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        enum aa_perm_gate recreate = permanent_carplay_recreate_ready(runtime);
        if (recreate == AA_PERM_RETRY) return;
        if (g_clock_bad) {
            permanent_media_fault(runtime, AA_RING_REASON_INTERRUPTED, AA_PERM_FAULT_CLOCK, now);
            return;
        }
        if (recreate == AA_PERM_DENY) {
            runtime->carplay_recreate_phone = (struct permanent_cp_phone){0};
            runtime->carplay_view_after_ns = 0;
        }
        if (recreate != AA_PERM_ALLOW && !permanent_recovery_slate(runtime, now)) return;
#else
        if (!permanent_recovery_slate(runtime, now)) return;
#endif
        if (runtime->manual_source.start) {
            enum aa_perm_gate manual = permanent_manual_continuity(runtime);
            if (manual == AA_PERM_RETRY) return;
            if (manual == AA_PERM_DENY) {
                log_line("MANUAL_MAP_SOURCE_CHANGED", runtime->command.generation, "source",
                         runtime->manual_source.type);
                permanent_revoke(runtime, now);
                return;
            }
        }
        if (runtime->tx_io_pending) return;
        if (!runtime->tx_open_known) {
            (void)permanent_resource_submit(runtime,TX_OPEN,now);
            return;
        }
        enum aa_perm_gate gate = permanent_permit(runtime, gen);
        if (gate == AA_PERM_RETRY) {
            if (runtime->tx.fd>=0) (void)permanent_resource_submit(runtime,TX_CLOSE,now);
            else runtime->tx_open_known=0;
            return;
        }
        if (gate != AA_PERM_ALLOW || !r14_recovery_focused(&runtime->recovery, permanent_ns(runtime))) {
            permanent_revoke(runtime, now);
            return;
        }
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        if (recreate == AA_PERM_ALLOW) {
            struct permanent_cp_phone phone = runtime->carplay_recreate_phone;
            runtime->carplay_recreate_phone = (struct permanent_cp_phone){0};
            (void)permanent_carplay_resume(runtime, phone.pid, phone.generation, now);
            return;
        }
#endif
        /* AID can retain the previous transport program across a HU reboot.
         * Start ordinary admission with a stream boundary and a slate. */
        runtime->stream.discontinuity = 1;
        runtime->stream.resume_slate = 1;
    }

    if (runtime->stream.prepared.active || !permanent_pes_resume_turn(runtime, now)) return;
    uint64_t view_after_ns = runtime->stream.view.after_ns;
    int view_wait_expired = view_after_ns && !runtime->stream.offset &&
        (int32_t)(now - (uint32_t)(view_after_ns / 1000000u)) >= (int32_t)AA_PERM_VIEW_WAIT_MS;
    if (!permanent_is_carplay(runtime) && !runtime->stream.resume_slate && !view_wait_expired &&
        (!runtime->focus_at || now - runtime->focus_at >= 200u)) {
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
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        /* The stream can close between the controller snapshot and the
         * media fence. Classify the final ring reason on the next turn. */
        if (permanent_is_carplay(runtime) && !runtime->stream.finish_carplay &&
            runtime->stream.fault == AA_PERM_FAULT_OWNER)
            return;
#endif
        if (runtime->stream.fault == AA_PERM_FAULT_OWNER)
            permanent_media_fault(runtime, AA_RING_REASON_WRITER_LOST, AA_PERM_FAULT_OWNER, now);
        else
            permanent_revoke(runtime, now);
        return;
    }
    if (step == AA_PERM_STREAM_VIEW_FALLBACK) {
        permanent_view_fallback(runtime, now);
        return;
    }
    if (step == AA_PERM_STREAM_EXPIRED ||
        (step == AA_PERM_STREAM_ERROR && runtime->stream.fault == AA_PERM_FAULT_PTS)) {
        permanent_pts_fault(runtime, now);
        return;
    }
    if (step == AA_PERM_STREAM_ERROR) {
        unsigned fault = runtime->stream.fault;
        int corrupt = fault == AA_PERM_FAULT_RING || fault == AA_PERM_FAULT_RECORD ||
                      fault == AA_PERM_FAULT_STAMP;
        if (corrupt && !permanent_is_carplay(runtime)) runtime->stopping = 1;
        permanent_media_fault(runtime, corrupt ? AA_RING_REASON_CORRUPT :
                              fault == AA_PERM_FAULT_BUSY ? AA_RING_REASON_OVERLOAD :
                              AA_RING_REASON_INTERRUPTED, fault, now);
        return;
    }
    if (runtime->recovery_old_leg && runtime->stream.aa_frames)
        permanent_recovery_note(runtime, PERM_REC_MEDIA, runtime->recovery.connection_pid,
                                runtime->recovery_binding);
    if (!runtime->stream.resume_slate && !runtime->stream.view.after_ns &&
        !runtime->stream.carplay_view_after_ns && runtime->blocks &&
        (!runtime->last_status || now - runtime->last_status >= 1000u)) {
        permanent_status(runtime, "PLAYING");
        permanent_media_status(runtime, "PLAYING");
        runtime->last_status = now;
    }
}

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
static int permanent_handoff_wait(struct permanent_runtime *runtime, unsigned now)
{
    if (!runtime->carplay_handoff_at) runtime->carplay_handoff_at = now;
    return !runtime->tx_error && now - runtime->carplay_handoff_at < 1500u;
}

static int permanent_handoff_drained(struct permanent_runtime *runtime, unsigned now)
{
    if (!runtime->tx_error && !runtime->stream.prepared.active &&
        tx_executor_state(runtime->executor) == TX_IDLE && !(rd32(A_BUSY) & 1u))
        return 1;
    if (!permanent_handoff_wait(runtime, now)) {
        log_line("CP111_HANDOFF_TX_UNCONFIRMED", runtime->recovery.leg, "tx", runtime->tx_id);
        permanent_revoke(runtime, now);
    }
    return 0;
}

static int permanent_handoff_authorized(struct permanent_runtime *runtime,
                                         enum aa_perm_gate gate, unsigned now)
{
    if (gate == AA_PERM_ALLOW) return 1;
    if (gate == AA_PERM_RETRY && permanent_handoff_wait(runtime, now)) return 0;
    log_line("CP111_HANDOFF_AUTHORITY", runtime->recovery.leg, "gate", (unsigned)gate);
    permanent_revoke(runtime, now);
    return 0;
}

static int permanent_carplay_to_slate(struct permanent_runtime *runtime, unsigned now)
{
    runtime->carplay_identity_wait_at=0;
    struct aa_ring *ring = runtime->android_output.ring;
    struct aa_ring_snapshot next;
    if (!permanent_handoff_drained(runtime, now)) return 0;
    int rc = aa_ring_snapshot(ring, &next);
    if (rc == AA_RING_RETRY && permanent_handoff_wait(runtime, now)) return 0;
    if (rc != AA_RING_OK || next.producer_pid != runtime->recovery.source_pid ||
        next.generation != runtime->recovery.source_generation) {
        log_line("CP111_SLATE_OWNER_LOST", runtime->recovery.leg, "source", runtime->recovery.source_generation);
        permanent_revoke(runtime, now);
        return 0;
    }
    enum aa_perm_gate gate = aa_perm_media_current(ring, g_perm_boot, next.producer_pid,
                                                  next.generation, now_ms, aa_ring_producer_alive);
    if (gate == AA_PERM_ALLOW)
        gate = permanent_permit_final(runtime, runtime->stream.generation, now_ms());
    if (!permanent_handoff_authorized(runtime, gate, now)) return 0;
    /* Discard the pre-handoff Android queue. The media stream also skips
     * one slate which may already be in the producer's publication turn. */
    for (uint32_t i = 0; i < next.available; ++i) {
        struct aa_ring_record record;
        if (aa_ring_peek(ring, &record) != AA_RING_OK || record.generation != next.generation ||
            record.kind != AA_RING_DATA || aa_ring_consume(ring, &record) != AA_RING_OK) {
            permanent_revoke(runtime, now);
            return 0;
        }
    }
    uint64_t after = permanent_ns(runtime);
    uint32_t previous = runtime->stream.carplay_generation;
    gate = permanent_permit_final(runtime, runtime->stream.generation, now_ms());
    if (!permanent_handoff_authorized(runtime, gate, now)) return 0;
    if (!aa_perm_stream_switch_source(&runtime->stream, next.producer_pid, next.generation, 0, after)) {
        permanent_revoke(runtime, now);
        return 0;
    }
    runtime->output = runtime->android_output;
    if (runtime->carplay_resync && runtime->carplay_resyncs != UINT32_MAX)
        ++runtime->carplay_resyncs;
    runtime->carplay_after_ns = after;
    runtime->carplay_after_generation = previous;
    runtime->carplay_handoff_at = runtime->carplay_resync = 0;
    runtime->carplay_view_after_ns = 0;
    runtime->focus_at = 0;
    runtime->last_status = 0;
    runtime->source_seen_at = now;
    log_line("CP111_MEDIA_TO_SLATE", runtime->recovery.leg, "generation", previous);
    return 1;
}

enum permanent_cp_end { CP_END_WAIT, CP_END_STOP, CP_END_REPLACED };

static enum permanent_cp_end permanent_carplay_ended(struct permanent_runtime *runtime, unsigned now)
{
    struct aa_ring_snapshot next;
    int rc = aa_ring_snapshot(runtime->carplay_output.ring, &next);
    if (rc == AA_RING_RETRY && permanent_handoff_wait(runtime, now)) return CP_END_WAIT;
    if (rc == AA_RING_OK && next.boot == g_perm_boot &&
        next.producer_pid == runtime->stream.owner &&
        next.generation == runtime->stream.carplay_generation &&
        next.state == AA_RING_REVOKED && next.reason == AA_RING_REASON_INTERRUPTED &&
        permanent_handoff_wait(runtime, now))
        return CP_END_WAIT;
    if (rc == AA_RING_OK && next.boot == g_perm_boot && next.producer_pid == runtime->stream.owner) {
        if (next.generation > runtime->stream.carplay_generation) return CP_END_REPLACED;
        if (next.generation == runtime->stream.carplay_generation &&
            next.state == AA_RING_REVOKED && next.reason == AA_RING_REASON_STOP)
            return CP_END_STOP;
    }
    permanent_media_fault(runtime, AA_RING_REASON_WRITER_LOST, AA_PERM_FAULT_OWNER, now);
    return CP_END_WAIT;
}

static int permanent_carplay_identity_ready(struct permanent_runtime *runtime,unsigned now)
{
    enum process_identity_result identity=permanent_identity_check(runtime,CP_ID_READY,
        runtime->carplay_pid,runtime->carplay_start);
    if (identity==PROCESS_UNKNOWN) {
        if (!runtime->carplay_identity_wait_at) runtime->carplay_identity_wait_at=now;
        if (now-runtime->carplay_identity_wait_at>=AA_PERM_TTL_MS)
            permanent_media_fault(runtime,AA_RING_REASON_WRITER_LOST,AA_PERM_FAULT_OWNER,now);
        return 0;
    }
    runtime->carplay_identity_wait_at=0;
    if (identity!=PROCESS_LIVE_SAME) {
        permanent_media_fault(runtime,AA_RING_REASON_WRITER_LOST,AA_PERM_FAULT_OWNER,now);
        return 0;
    }
    return 1;
}

/* Return whether this turn may run the selected media. Keep the route
 * generation, view, lower fd and TX ledger through a source change. */
static int permanent_carplay_turn(struct permanent_runtime *runtime,
                                  enum aa_perm_gate *source, unsigned now)
{
    struct aa_ring_snapshot next;
    if (!runtime->recovery.admitted_at_ns)
        return *source == AA_PERM_ALLOW;
    if (permanent_is_carplay(runtime)) {
        if (!permanent_carplay_identity_ready(runtime,now)) return 0;
        int missing = *source == AA_PERM_DENY ||
            (*source == AA_PERM_RETRY && now - runtime->source_seen_at > AA_PERM_TTL_MS);
        if (runtime->stream.offset && (runtime->carplay_view_after_ns || runtime->carplay_resync)) {
            struct permanent_cp_phone phone = {0};
            if (!missing && runtime->carplay_view_after_ns && !runtime->carplay_resync &&
                runtime->stream.carplay_frames && !runtime->stream.finish_carplay &&
                runtime->stream.owner == runtime->carplay_pid)
                phone = (struct permanent_cp_phone){runtime->carplay_start, runtime->carplay_pid,
                                                     runtime->stream.carplay_generation};
            log_line("CP111_PARTIAL_VIEW_LOST", runtime->recovery.leg, "view", runtime->view_epoch);
            permanent_revoke(runtime, now);
            if (phone.start)
                runtime->carplay_recreate_phone = phone;
            return 0;
        }
        if (missing) {
            if (runtime->stream.finish_carplay) return 1;
            enum permanent_cp_end ended = permanent_carplay_ended(runtime, now);
            if (ended == CP_END_WAIT) return 0;
            if (runtime->stream.offset) {
                if (ended != CP_END_STOP) {
                    permanent_revoke(runtime, now);
                    return 0;
                }
                /* Finish only the committed head. The producer's STOP
                 * preserves the borrowed slot and never grants another AU. */
                runtime->stream.finish_carplay = 1;
                log_line("CP111_FINISH_PES", runtime->recovery.leg, "ticket", runtime->stream.record.ticket);
                return 1;
            }
        }
        if (!missing && !runtime->carplay_resync &&
            (permanent_android_source(runtime) != AA_PERM_ALLOW || runtime->stream.offset)) {
            if (runtime->carplay_view_after_ns) {
                if (*source != AA_PERM_ALLOW || !permanent_handoff_drained(runtime, now))
                    return 0;
                struct aa_perm_stream *stream = &runtime->stream;
                enum aa_perm_gate gate = aa_perm_media_current(runtime->carplay_output.ring,
                    g_perm_boot, stream->owner, stream->generation, now_ms, 0);
                if (gate != AA_PERM_ALLOW) return 0;
                if (!permanent_handoff_authorized(runtime,
                        permanent_permit_final(runtime, stream->generation, now_ms()), now))
                    return 0;
                if (permanent_carplay_resume(runtime, stream->owner, stream->carplay_generation, now) &&
                    runtime->carplay_resyncs != UINT32_MAX)
                    ++runtime->carplay_resyncs;
                return 0;
            }
            runtime->carplay_handoff_at = 0;
            if (*source == AA_PERM_ALLOW && !runtime->stream.carplay_started &&
                !runtime->stream.record.data &&
                (runtime->stream.carplay_view_after_ns ||
                 (aa_ring_snapshot(runtime->carplay_output.ring, &next) == AA_RING_OK &&
                  !next.available)))
                permanent_carplay_hint(runtime, runtime->stream.carplay_generation);
            return *source == AA_PERM_ALLOW;
        }
        if (permanent_carplay_to_slate(runtime, now)) *source = AA_PERM_ALLOW;
        return 0;
    }

    if (*source != AA_PERM_ALLOW || runtime->stream.resume_slate || runtime->stream.offset ||
        runtime->stream.view.after_ns || runtime->pes_resume_state != PES_RESUME_IDLE)
        return *source == AA_PERM_ALLOW;
    if (!runtime->carplay_handoff_at && runtime->carplay_probe_turn &&
        now - runtime->carplay_probe_turn < AA_PERM_TICK_MS)
        return 1;
    runtime->carplay_probe_turn = now;
    if (!permanent_carplay_candidate(runtime, &next, now)) {
        runtime->carplay_handoff_at = 0;
        return 1;
    }
    if (!permanent_handoff_drained(runtime, now)) return 0;
    if (!permanent_handoff_authorized(runtime,
            permanent_permit_final(runtime, runtime->stream.generation, now_ms()), now))
        return 0;
    if (aa_perm_media_current(runtime->carplay_output.ring, g_perm_boot, next.producer_pid,
                              next.generation, now_ms, 0) != AA_PERM_ALLOW)
        return 0;
    if (permanent_android_source(runtime) != AA_PERM_DENY) {
        runtime->carplay_handoff_at = 0;
        return 1;
    }
    uint64_t after = runtime->carplay_after_generation == next.generation ?
                     runtime->carplay_after_ns : 1u;
    if (!aa_perm_stream_switch_source(&runtime->stream, next.producer_pid, next.generation,
                                      next.generation, after)) {
        permanent_revoke(runtime, now);
        return 0;
    }
    runtime->output = runtime->carplay_output;
    runtime->stream.carplay_selected_at_ms = now_ms();
    runtime->stream.carplay_start_age_ms = 0;
    runtime->stream.carplay_first_tx_ms = UINT32_MAX;
    runtime->carplay_handoff_at = 0;
    runtime->last_status = 0;
    runtime->source_seen_at = now;
    permanent_focus_stop(runtime, now);
    runtime->carplay_identity_wait_at=0;
    log_line("CP111_MEDIA_TO_PHONE", runtime->recovery.leg, "generation", next.generation);
    return 0;
}
#endif

static void permanent_service_view(struct permanent_runtime *runtime, int has_reply,
                                   const struct aa_perm_value *reply,
                                   enum aa_perm_gate *source, unsigned now)
{
    enum aa_perm_gate permission = aa_perm_playing_reply(
        has_reply, *reply, runtime->command.generation, runtime->playing_stamp, now_ms);
    int paused = has_reply && reply->generation == runtime->command.generation &&
                 reply->state == AA_PERM_PAUSED && permission == AA_PERM_RETRY && reply->detail;
    if (permission == AA_PERM_ALLOW || paused)
        runtime->playing_stamp = reply->stamp_ms;
    if (runtime->pes_resume_state != PES_RESUME_IDLE) {
        if ((int32_t)(now - runtime->pes_resume_at) >= (int32_t)PES_RESUME_TIMEOUT_MS) {
            permanent_pes_fallback(runtime, now, "timeout");
            return;
        }
        if (paused || permission == AA_PERM_DENY ||
            (permission == AA_PERM_ALLOW && reply->detail != runtime->view_epoch)) {
            permanent_pes_fallback(runtime, now, "authority_lost");
            return;
        }
    }
    if (runtime->stream.prepared.active &&
        (paused || (permission == AA_PERM_ALLOW && reply->detail != runtime->view_epoch)))
        tx_executor_cancel_queued(runtime->executor);
    if ((permission == AA_PERM_ALLOW || paused) &&
        (*source == AA_PERM_ALLOW || permanent_is_carplay(runtime))) {
        if (runtime->stream.prepared.active || !permanent_view_ready(runtime, reply, now))
            return;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        if (!permanent_carplay_turn(runtime, source, now)) return;
#endif
        permanent_media_turn(runtime, now);
    } else if ((runtime->playing_stamp && permission == AA_PERM_DENY) ||
               (!runtime->playing_stamp && now - runtime->requested_at >= 120000u)) {
        /* Seqlock retry permits no submissions. Stale or withdrawn
         * authority ends even an otherwise retained generation. */
        permanent_revoke(runtime, now);
    }
}

/* Only the controller owns the output tail. Inspect the current record's
 * bounded header without consuming it or borrowing a producer-owned slot. */
static int permanent_progress_record(struct permanent_runtime *runtime,
                                     const struct aa_ring_snapshot *output,
                                     uint32_t source, uint32_t phone_generation,
                                     struct aa_ring_record *record)
{
    return output->available && aa_ring_peek(runtime->output.ring, record) == AA_RING_OK &&
        record->kind == AA_RING_DATA && record->generation == output->generation &&
        record->data && record->size > R16_PES_HEADER &&
        record->data[0] == 'R' && record->data[1] == '1' &&
        record->data[2] == '6' && record->data[3] == 'P' &&
        r16_u32(record->data + 12) == output->generation &&
        r16_u32(record->data + 4) == source &&
        r16_u32(record->data + 8) == phone_generation;
}

static void permanent_progress_poll(struct permanent_runtime *runtime, int in_leg,
                                     enum aa_perm_gate source, unsigned now)
{
    struct aa_perm_progress_sample aa = {
        .leg = runtime->recovery.leg, .view = runtime->view_epoch,
        .phone_pid = runtime->phone_pid, .phone_generation = runtime->phone_generation,
        .phone_binding = runtime->phone_binding, .aa_frames = runtime->stream.aa_frames
    };
    struct aa_perm_live_progress live = {
        .leg = runtime->recovery.leg, .view = runtime->view_epoch, .blocks = runtime->blocks
    };
    struct aa_ring_snapshot input, output;
    if (in_leg && source == AA_PERM_ALLOW && !runtime->stopping && !runtime->quarantined &&
        runtime->recovery.admitted_at_ns && runtime->pes_resume_state == PES_RESUME_IDLE &&
        !runtime->initial_slate_pending && !runtime->stream.resume_slate &&
        !runtime->stream.view.after_ns && runtime->command.state == AA_PERM_ROUTE &&
        aa_ring_snapshot(runtime->output.ring, &output) == AA_RING_OK &&
        output.boot == g_perm_boot && output.state == AA_RING_ACTIVE &&
        output.producer_pid == runtime->stream.owner && output.generation == runtime->stream.generation &&
        aa_perm_fresh(now, output.heartbeat_ms, AA_PERM_TTL_MS) &&
        permanent_permit_final(runtime, runtime->stream.generation, now) == AA_PERM_ALLOW) {
        if (!permanent_is_carplay(runtime) && runtime->phone_pid &&
            aa_ring_snapshot(runtime->input.ring, &input) == AA_RING_OK &&
            input.boot == g_perm_boot && input.state == AA_RING_ACTIVE &&
            input.producer_pid == runtime->phone_pid && input.generation == runtime->phone_generation &&
            aa_ring_connection_read(runtime->input.ring) == runtime->phone_binding &&
            aa_perm_fresh(now, input.heartbeat_ms, AA_PERM_TTL_MS)) {
            aa.permitted = 1;
            live.source = R16_SOURCE_AA;
            live.frames = runtime->stream.aa_frames;
            live.phone_pid = input.producer_pid;
            live.phone_generation = input.generation;
            live.phone_binding = runtime->phone_binding;
            live.input_pending = input.available;
        }
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        else if (permanent_is_carplay(runtime) && !runtime->stream.carplay_view_after_ns &&
                 !runtime->carplay_view_after_ns && !runtime->carplay_resync &&
                 !runtime->stream.finish_carplay && runtime->carplay_start &&
                 output.producer_pid == runtime->carplay_pid &&
                 output.generation == runtime->stream.carplay_generation) {
            live.source = R16_SOURCE_CARPLAY;
            live.frames = runtime->stream.carplay_frames;
            live.phone_pid = output.producer_pid;
            live.phone_generation = output.generation;
        }
#endif
        if (live.source) {
            struct aa_ring_record record;
            int current_head = permanent_progress_record(runtime, &output, live.source,
                                                         live.phone_generation, &record);
            int partial = runtime->stream.offset && runtime->stream.pes.type == live.source &&
                runtime->stream.pes.phone_generation == live.phone_generation;
            aa.pending = live.input_pending || partial || current_head;
            if (live.input_pending) live.phase = AA_PERM_PROGRESS_INPUT;
            if (partial || current_head) {
                live.phase = AA_PERM_PROGRESS_OUTPUT;
                live.output_pending = output.available;
                live.output_ticket = current_head ? record.ticket : runtime->stream.record.ticket;
                if (runtime->stream.prepared.active) {
                    enum tx_job_state state = tx_executor_state(runtime->executor);
                    if (state == TX_ENTERED) live.phase = AA_PERM_PROGRESS_TX_ENTERED;
                    if (state == TX_QUEUED) live.phase = AA_PERM_PROGRESS_TX_QUEUED;
                    if (live.phase >= AA_PERM_PROGRESS_TX_QUEUED) live.tx_id = runtime->tx_id;
                }
            }
        }
    }
    if (aa_perm_live_observe(&runtime->live_progress, live, now)) {
        const char *event = live.source == R16_SOURCE_CARPLAY ? "CP111_PROGRESS_WAIT" : "AA_PROGRESS_WAIT";
        log_line(event, live.leg, "phase", live.phase);
        log_line("PROGRESS_VIEW", live.view, "phone_generation", live.phone_generation);
        log_line("PROGRESS_PHONE", live.phone_pid, "binding", live.phone_binding);
        log_line("PROGRESS_QUEUES", live.input_pending, "output_pending", live.output_pending);
        log_line("PROGRESS_ACCEPTED", live.blocks, "complete_frames", live.frames);
    }
    /* Keep the established AA-only recovery rule. The typed samples above
     * only report evidence and never affect session ownership or TX. */
    if (aa_perm_progress_stalled(&runtime->progress, aa, now)) {
        log_line("AA_PROGRESS_STALL", runtime->recovery.leg, "phone", runtime->phone_generation);
        permanent_media_fault(runtime, AA_RING_REASON_INTERRUPTED, AA_PERM_FAULT_PROGRESS, now);
    }
}

static void permanent_aa_pause_poll(struct permanent_runtime *runtime, unsigned now,
                                    int view_playing)
{
    struct aa_perm_aa_timing *timing = &runtime->aa_timing;
    if (!aa_perm_aa_pause_due(timing, runtime->recovery.leg, runtime->view_epoch,
                              runtime->phone_generation, now))
        return;
    struct aa_ring_snapshot output;
    uint32_t depth = UINT32_MAX;
    if (aa_ring_snapshot(runtime->output.ring, &output) == AA_RING_OK &&
        output.boot == g_perm_boot && output.state == AA_RING_ACTIVE &&
        output.producer_pid == runtime->stream.owner && output.generation == runtime->stream.generation)
        depth = output.available;
    unsigned flags = 0;
    if (runtime->stream.prepared.active) flags |= AA_PERM_AA_TX_PENDING;
    if (runtime->stream.waiting_busy) flags |= AA_PERM_AA_TX_BUSY;
    if (rd32(A_READY_ST) == 7u) flags |= AA_PERM_AA_DRIVER_READY;
    if (view_playing) flags |= AA_PERM_AA_VIEW_PLAYING;
    aa_perm_aa_timing_pause(timing, now, depth, flags);
    runtime->pes_event_dirty = 1;
}

static int permanent_menu_hold_poll(struct permanent_runtime *runtime)
{
    struct aa_menu_reboot_hold ticket = {0};
    int hold = aa_perm_menu_hold_read(&ticket, g_perm_boot);
    if (hold != runtime->menu_hold || (hold == 1 &&
        !aa_menu_reboot_equal(&runtime->menu_ticket, &ticket))) {
        log_line(hold ? "MENU_REBOOT_HOLD" : "MENU_REBOOT_RELEASE",
                 runtime->command.generation, "stage", hold == 1 ? ticket.stage : 0u);
    }
    runtime->menu_hold = hold;
    runtime->menu_ticket = ticket;
    return hold;
}

static void permanent_menu_hold_ack(struct permanent_runtime *runtime, unsigned now)
{
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    if (cm_runtime_close_pending()) return;
#endif
    if (runtime->menu_hold != 1 || runtime->stopping || runtime->quarantined ||
        runtime->waiting_clean || runtime->reset_stage || runtime->recovery.active || g_clock_bad ||
        runtime->stream.prepared.active || runtime->tx.fd >= 0 ||
        tx_executor_state(runtime->executor) != TX_IDLE ||
        aa_menu_reboot_equal(&runtime->menu_ticket, &runtime->menu_held))
        return;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    /* CLEAN is the resource-release proof. Let its final CLOSE bookkeeping
     * reach the native observer too, or require its matched reset close. */
    if (cm_runtime.failed || ((cm_runtime.graph_bound || cm_runtime.prepared_valid) &&
        !cm_runtime.reset_closed))
        return;
#endif

    uint32_t leg = runtime->command.generation;
    if (!leg) {
        /* This worker has never admitted a leg. Only the worker that owns
         * admission can confirm this; a missing controller file proves nothing. */
        if (runtime->recovery.leg || runtime->tx_id || runtime->tx_attempted) return;
    } else {
        struct aa_perm_page *page = g_perm_map.page;
        uint32_t child = (uint32_t)endpoint_client_pid;
        uint64_t start = (uint64_t)aa_perm_get(&page->child_start_hi) << 32 |
                         aa_perm_get(&page->child_start_lo);
        struct aa_perm_value reply = {0};
        if (runtime->clean_check.result != REC_CLEAN_ACCEPTED ||
            runtime->clean_check.reply_generation != leg ||
            runtime->clean_check.reply_state != AA_PERM_CLEAN ||
            !aa_perm_matches(page, g_perm_boot, g_perm_pid) ||
            aa_perm_get(&page->child_pid) != child || !child || !start ||
            permanent_identity_check(runtime,CP_ID_CLIENT,child,start) != PROCESS_LIVE_SAME)
            return;
        /* Recheck the still-live matching terminal proof after the identity
         * lookup. A torn read may be retried on the next held turn. */
        if (!permanent_cleanup_confirmed(runtime) || !permanent_route_owned() ||
            !aa_perm_read(&page->reply, &reply) || reply.generation != leg ||
            reply.state != AA_PERM_CLEAN ||
            permanent_clean_freshness(&reply, now_ms()) != REC_CLEAN_ACCEPTED)
            return;
    }
    if (aa_perm_menu_held_publish(&runtime->menu_ticket, g_perm_pid, g_perm_parent_start,
                                  leg, now_ms())) {
        runtime->menu_held = runtime->menu_ticket;
        permanent_status(runtime, "MENU_REBOOT_HELD");
        log_line("MENU_REBOOT_HELD", leg, "stage", runtime->menu_ticket.stage);
    } else if (now - runtime->last_status >= 1000u) {
        permanent_status(runtime, "MENU_REBOOT_ACK_WAIT");
        runtime->last_status = now;
    }
}

/* Stay in the same authorized controller while a prerequisite is unavailable.
 * Poll the explicit stop marker and honor menu hold between every attempt.
 * No child or lower transfer exists during this stage of startup. */
static int permanent_startup_gate(struct permanent_runtime *runtime)
{
    for (;;) {
        unsigned now = now_ms();
        enum control_probe_state disabled = permanent_disable_sample_runtime(runtime, now, 0);
        if (disabled == CP_INVALID) return 0;
        if (g_clock_bad) break;
        if (permanent_menu_hold_poll(runtime)) {
            permanent_menu_hold_ack(runtime, now);
            permanent_status_refresh(runtime, now);
        } else if (disabled == CP_VALID) {
            return 1;
        } else if (!runtime->status_at || now - runtime->status_at >= 500u) {
            permanent_status(runtime, "WAIT_CONTROL_IO");
        }
        if (ms_sleep(CONTROL_PROBE_POLL_MS) != 0) break;
    }
    permanent_startup_note(runtime, REC_STARTUP_CLOCK, (unsigned)errno_get(),
                           REC_FAULT_STARTUP_BLOCKED, now_ms());
    permanent_status(runtime, "STARTUP_BLOCKED");
    return 0;
}

static int permanent_startup_pause(struct permanent_runtime *runtime, unsigned reason,
                                   unsigned error)
{
    if (g_startup_retries != UINT32_MAX) ++g_startup_retries;
    int changed = g_startup_fault.origin_control != reason || g_startup_fault.stage != REC_FAULT_STARTUP_RETRY;
    permanent_startup_note(runtime, reason, error, REC_FAULT_STARTUP_RETRY, now_ms());
    permanent_status(runtime, "STARTUP_RETRY");
    if (changed || g_startup_retries % 60u == 0)
        log_line("STARTUP_RETRY", g_startup_retries, "reason", reason);
    /* A fixed bounded-rate retry, including when clocks cannot advance.
     * An intervening marker/hold is checked before any subsequent attempt. */
    if (ms_sleep(PERMANENT_STARTUP_RETRY_MS) == 0)
        return permanent_startup_gate(runtime);
    permanent_startup_note(runtime, REC_STARTUP_CLOCK, (unsigned)errno_get(),
                           REC_FAULT_STARTUP_BLOCKED, now_ms());
    permanent_status(runtime, "STARTUP_BLOCKED");
    return 0;
}

/* Each successful stage remains owned and idle. Each repeat is confined to
 * a failed allocation/creation call which has returned; exclusive mappings
 * and the existing process-lifetime observers remain in force. */
static int permanent_startup_client(struct permanent_runtime *runtime)
{
    if (!permanent_startup_gate(runtime)) return 0;
    while (!aa_perm_create(&g_perm_map, ppath(AA_PERM_PAGE_FILE), g_perm_boot, g_perm_pid)) {
        if (!permanent_startup_pause(runtime, REC_STARTUP_CONTROL_PAGE, 0))
            return 0;
    }
    aa_perm_put(&g_perm_map.page->parent_start_lo, (uint32_t)g_perm_parent_start);
    aa_perm_put(&g_perm_map.page->parent_start_hi, (uint32_t)(g_perm_parent_start >> 32));
    if (!permanent_startup_gate(runtime)) return 0;
    while (!r14_focus_create(&runtime->focus, g_perm_boot, g_perm_pid, g_perm_parent_start)) {
        if (!permanent_startup_pause(runtime, REC_STARTUP_FOCUS_PAGE, 0))
            return 0;
    }
    if (!permanent_startup_gate(runtime)) return 0;
    while (!(runtime->executor = tx_executor_start(permanent_tx_driver, permanent_tx_clock_ns))) {
        if (!permanent_startup_pause(runtime, REC_STARTUP_TX_EXECUTOR, 0))
            return 0;
    }
    runtime->worker_priority = tx_executor_priority(runtime->executor);
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    if (!cp_selection_start(g_perm_boot, g_perm_pid, g_perm_parent_start, now_ms()))
        log_line("CP_ROUTE_SELECTION_UNAVAILABLE", 0, 0, 0);
#endif
    tx_priority_raise(TX_PRIORITY_DELTA, &runtime->most_priority);
    if (!permanent_startup_gate(runtime)) return 0;
    while (!session_mint_endpoint('w')) {
        if (!permanent_startup_pause(runtime, REC_STARTUP_SESSION, 0))
            return 0;
    }
    endpoint_start();
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    for (;;) {
        if (!permanent_startup_gate(runtime)) return 0;
        enum cmown_result cm_started = cm_runtime_start();
        if (cm_started == CMOWN_DONE) break;
        if (cm_started == CMOWN_WAITING) {
            if (!permanent_startup_pause(runtime, REC_STARTUP_CM_SETUP, 0))
                return 0;
        } else if (cm_started == CMOWN_BUSY) {
            permanent_status(runtime, "WAIT_CM_START");
            if (ms_sleep(AA_PERM_TICK_MS) != 0) {
                permanent_startup_note(runtime, REC_STARTUP_CLOCK, (unsigned)errno_get(),
                                       REC_FAULT_STARTUP_BLOCKED, now_ms());
                return 0;
            }
        } else {
            /* An ambiguous native install failure has no restart proof. */
            permanent_startup_note(runtime, REC_STARTUP_CM_REFUSED, 0,
                                   REC_FAULT_STARTUP_BLOCKED, now_ms());
            permanent_status(runtime, "CM_OWNER_ERROR");
            return 0;
        }
    }
#endif
    if (!permanent_startup_gate(runtime)) return 0;
    /* The existing exclusive receipt is published once. A failed publication
     * may have left an ambiguous record, so it remains terminal. */
    if (!aa_owner_publish(ppath(AA_PERM_SPAWN_INTENT_FILE), g_perm_boot, g_perm_pid,
                          g_perm_parent_start, g_perm_owner_epoch)) {
        permanent_startup_note(runtime, REC_STARTUP_SPAWN_INTENT, 0,
                               REC_FAULT_STARTUP_BLOCKED, now_ms());
        permanent_status(runtime, "SPAWN_ERROR");
        return 0;
    }
    /* A failed P_NOWAIT spawn has returned without a child. Retry the single
     * creation operation in this owner, never mint a second ownership record.
     * Recheck installation readiness and any menu hold before spawning. */
    do {
        if (!permanent_startup_gate(runtime)) return 0;
        if (ctrl_spawn() > 0) {
            permanent_startup_ready(runtime, now_ms());
            return 1;
        }
    } while (permanent_startup_pause(runtime, REC_STARTUP_SPAWN, (unsigned)errno_get()));
    return 0;
}

/* No client or lower resource has been admitted on this path. Stop the
 * independent observers before unmapping their inputs. A BUSY CM observer
 * keeps its mapping and this controller alive until deactivation succeeds. */
static int permanent_startup_cleanup(struct permanent_runtime *runtime)
{
    runtime->stopping=1;
    control_probe_stop();
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    cp_selection_stop();
#endif
    if (!tx_executor_stop(runtime->executor)) {
        permanent_status(runtime,"SHUTDOWN_PENDING");return 0;
    }
    runtime->executor=0;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    while (cm_runtime_stop()!=CMOWN_DONE) {
        permanent_status(runtime,"SHUTDOWN_CM_WAIT");
        if (ms_sleep(AA_PERM_TICK_MS)!=0) {
            /* Retain the uncertain observer's storage on a failed OS wait. */
            recovery_fault_writer_stop();return 0;
        }
    }
#endif
    session_end();
    r14_focus_close(&runtime->focus);
    aa_perm_close(&g_perm_map,ppath(AA_PERM_PAGE_FILE));
    permanent_status(runtime, runtime->fault_record.stage == REC_FAULT_STARTUP_BLOCKED ?
                     "STARTUP_BLOCKED" : "SHUTDOWN_CLEAN");
    recovery_fault_writer_stop();return 0;
}

static int permanent_worker(void)
{
    struct permanent_runtime runtime = {.tx = {.fd = -1}};
    runtime.disable_path = AA_PERM_DISABLE_PATH;
    runtime.park_nonce = aa_park_nonce(getenv("AIDNAV_NONCE_HEX"));
    if (runtime.park_nonce) {
        aa_park_path(runtime.park_path, "/dev/shmem/aidnav-", runtime.park_nonce, "park.bin");
        aa_park_path(runtime.park_intent_path, "/dev/shmem/aidnav-", runtime.park_nonce, "park-intent.bin");
    }
    runtime.fault_record = g_startup_fault;
    if (permanent_disable_probe()==CP_INVALID) {
        permanent_status(&runtime, "DISABLED");
        return 0;
    }
    /* A single unchanged authorization for the entire controller lifetime. */
    if (g_perm_owner_epoch == 1 &&
        (!arm_retire(arm_table(), g_dir, "used") ||
         !aa_owner_publish(ppath(AA_PERM_AUTHORITY_FILE), g_perm_boot, g_perm_pid,
                           g_perm_parent_start, 1))) {
        permanent_startup_note(&runtime, REC_STARTUP_AUTHORITY, 0,
                               REC_FAULT_STARTUP_BLOCKED, now_ms());
        permanent_status(&runtime, "AUTHORITY_ERROR");
        return 0;
    }
    /* Only the established unique controller can own the persistent journal.
     * Startup diagnostics collected before this point were RAM-only. */
    g_startup_authorized = 1;
    g_diagnostic_retry_set = 0;
    permanent_diagnostic_start(&runtime, now_ms());
    if (!permanent_startup_client(&runtime)) return permanent_startup_cleanup(&runtime);
    send_install(1);
    aa_perm_put(&g_perm_map.page->child_start_lo, 0);
    aa_perm_put(&g_perm_map.page->child_start_hi, 0);
    aa_perm_put(&g_perm_map.page->child_pid, (unsigned)endpoint_client_pid);
    permanent_publish(&runtime, 0);
    permanent_status(&runtime, "WAIT_ROUTE");
    permanent_menu_hold_poll(&runtime);
    unsigned startup = now_ms(), last_tick = startup - AA_PERM_TICK_MS;
    unsigned shutdown_at = 0, shutdown_turns = 0, failed_sleeps = 0;
    unsigned clock_iterations = 0, last_clock = startup;
    int in_leg = 0;
    enum aa_perm_gate source = AA_PERM_RETRY;
    for (;;) {
        unsigned now = now_ms();
        if (!++runtime.loop_seq) ++runtime.loop_seq;
        if (now != last_clock) clock_iterations = 0;
        last_clock = now;
        if (++clock_iterations > 4096u) g_clock_bad = 1;
        if (g_clock_bad || failed_sleeps > SLEEP_FAIL_MAX) runtime.quarantined = runtime.stopping = 1;

        unsigned disable_age=UINT32_MAX;
        enum control_probe_state disable_state = permanent_disable_sample_runtime(&runtime, now, &disable_age);
        int disable_route_allowed=permanent_disable_active(&runtime,disable_state,
                                                          disable_age,now,in_leg);
        permanent_tx_collect(&runtime, now);
        int child_identity_ready=permanent_child_identity(&runtime);
        if (disable_state == CP_VALID && !runtime.command.generation && !runtime.recovery.leg &&
            !runtime.stopping && !runtime.quarantined && !runtime.child_exit_unproven && !runtime.child_reaped && child_identity_ready)
            permanent_startup_ready(&runtime, now);
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
        cm_runtime_tick(&runtime, now);
#endif
        if (in_leg && runtime.stream.prepared.active && !runtime.tx_first_stall_id &&
            now - runtime.tx_started_at >= 250u && tx_executor_state(runtime.executor) == TX_ENTERED) {
            runtime.tx_first_stall_id = runtime.tx_id;
            permanent_tx_note("tx.first-stall.status", runtime.command.generation,
                              runtime.tx_id, now - runtime.tx_started_at);
        }
        if (in_leg && (runtime.tx_error || ((runtime.stream.prepared.active || runtime.tx_io_pending) &&
            now - runtime.tx_started_at >= AA_PERM_BUSY_TIMEOUT_MS)))
            permanent_revoke(&runtime, now);

        struct aa_perm_value reply = {0};
        int has_reply = aa_perm_read(&g_perm_map.page->reply, &reply);
        int own_reply = has_reply && reply.generation == runtime.command.generation;
        if (runtime.stopping && !runtime.child_exit_unproven && own_reply && reply.state == AA_PERM_TERMINAL) {
            runtime.terminal = 1;
            if (reply.detail) runtime.quarantined = 1;
        }

        if (in_leg && !g_cm_history_bytes)
            cm_history_sample(&g_cm_history, now, rd8);

        int periodic = now - last_tick >= AA_PERM_TICK_MS ||
                       (runtime.stopping && !(runtime.command.state & AA_PERM_SHUTDOWN));
        if (periodic) {
            last_tick = now;
            if (disable_state==CP_INVALID) runtime.stopping=1;
            if (permanent_menu_hold_poll(&runtime) && in_leg) permanent_revoke(&runtime, now);
            int reset_owns_turn = (!runtime.menu_hold || runtime.reset_stage) &&
                permanent_recovery_tick(&runtime, &reply, own_reply, in_leg, now);
            if (!reset_owns_turn) permanent_observe_exit(&runtime, now);
            if (!reset_owns_turn) {
                /* A route operation may wait for the original registry lock.
                 * While media can hold lower work, keep that lock outside control. */
                if (!runtime.stopping && !runtime.quarantined &&
                    !runtime.stream.prepared.active &&
                    (disable_state != CP_UNAVAILABLE || in_leg || runtime.waiting_clean || runtime.reset_stage))
                    direct_poll();
                if (direct_binding.published && !permanent_route_owned()) {
                    if (runtime.stream.prepared.active) {
                        runtime.route_lost = 1;
                        if (in_leg) permanent_revoke(&runtime, now);
                    } else {
                        /* A repaired path carries only cleanup traffic until
                         * the existing CLEAN and fresh admission gates pass. */
                        runtime.route_lost = 1;
                        if (in_leg) permanent_revoke(&runtime, now);
                        if (runtime.stopping || runtime.quarantined) {
                            runtime.quarantined = 1;
                        } else if (!permanent_restore_disconnect_route(&runtime)) {
                            if (!direct_known_base_return()) runtime.quarantined = 1;
                            else if (direct_rebind_known_base()) runtime.route_lost = 0;
                        }
                    }
                }
                if (!direct_binding.published && !runtime.stopping && !runtime.quarantined &&
                    now - runtime.last_status >= 1000u) {
                    permanent_status(&runtime, "WAIT_ROUTE");
                    runtime.last_status = now;
                }
                unsigned flags = permanent_route_flags(&runtime,disable_route_allowed,
                                                       permanent_route_owned());
                permanent_publish(&runtime, flags);
                if (in_leg || runtime.waiting_clean)
                    permanent_recheck_disconnect_receipt(&runtime);
            }
            if (!runtime.stopping && !runtime.quarantined && !permanent_is_carplay(&runtime)) {
                uint32_t owner = 0, token = permanent_connection(&runtime, &owner);
                if (in_leg && own_reply && reply.state == AA_PERM_PLAYING &&
                    !(runtime.command.state & AA_PERM_REVOKE) && token) {
                    if (runtime.connection_owner!=owner || runtime.connection_token!=token ||
                        !runtime.connection_start) {
                        uint64_t observed=permanent_identity_start(&runtime,CP_ID_CONNECTION,owner,token);
                        if (observed) {
                            runtime.connection_start=observed;
                            runtime.connection_owner=owner;
                            runtime.connection_token=token;
                        }
                    }
                }
            }
        }

        if (!in_leg && (runtime.waiting_clean || runtime.quarantined ||
                       (runtime.command.state & AA_PERM_CANCEL_OWN)) &&
            !runtime.child_exit_unproven) {
            permanent_cancel_after_drain(&runtime, now);
            int completed = permanent_confirm_delayed_cleanup(&runtime, &reply, own_reply, now);
            permanent_cleanup_timing(&runtime, now, &reply, own_reply,
                completed ? runtime.status_state :
                (runtime.command.state & AA_PERM_CANCEL_OWN) ? "cancel_own" : "wait_clean_reply");
            /* Next admission must use a loop clock at or after the CLEAN
             * decision, even if a check blocked in this turn. */
            if (completed) continue;
        }

        if (!in_leg && periodic && runtime.menu_hold) permanent_menu_hold_ack(&runtime, now);

        struct permanent_replug_witness replug = {0};
        struct aa_park_intent manual = {0};
        if (!in_leg && periodic && !runtime.menu_hold && runtime.opted_out) {
            permanent_park_publish(&runtime, now);
            (void)permanent_park_ticket(&runtime, &manual);
        }
        if (!in_leg && !runtime.menu_hold && !runtime.stopping && !runtime.reset_stage &&
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
            !cm_runtime_close_pending() &&
#endif
            !runtime.tx_io_pending && child_identity_ready && permanent_disable_probe()==CP_VALID &&
            !runtime.quarantined && !runtime.waiting_clean && permanent_route_owned() &&
            (!runtime.opted_out || manual.revision ||
             permanent_same_child_replug(&runtime, &replug, now))) {
            (void)permanent_attach(&runtime.input, AA_RING_INPUT_PATH,
                                   AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD);
            struct aa_ring_snapshot ready_source;
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
            int output = permanent_attach(&runtime.android_output, AA_RING_OUTPUT_PATH,
                                          AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD);
            if (output == 1) runtime.output = runtime.android_output;
#else
            int output = permanent_attach(&runtime.output, AA_RING_OUTPUT_PATH,
                                          AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD);
#endif
            if (output < 0) runtime.quarantined = 1;
            int first = output == 1 ? (runtime.reset_ready
                ? permanent_recovery_output(&runtime, &ready_source)
                : permanent_first(&runtime, &ready_source)) : 0;
            if (first < 0) runtime.quarantined = 1;
            struct permanent_manual_source selected = {0};
            struct aa_park_intent latest;
            if (first == 1 && manual.revision) {
                if (permanent_manual_source(&runtime, &selected) != AA_PERM_ALLOW ||
                    (ready_source.generation == runtime.recovery.source_generation &&
                     now - runtime.recovery.ended_ms < r14_retry_delay(runtime.recovery.attempts))) {
                    first = 0;
                } else {
                    permanent_rotate_log(&runtime);
                    struct permanent_manual_source current;
                    if (permanent_manual_source(&runtime, &current) != AA_PERM_ALLOW ||
                        !permanent_manual_source_same(&selected, &current))
                        first = 0;
                }
            }
            if (first == 1 && !g_clock_bad && permanent_route_owned() &&
                live_owner_running(endpoint_client_pid) &&
                (!replug.binding || permanent_same_child_replug(&runtime, &replug, now_ms())) &&
                (!manual.revision ||
                 (permanent_park_ticket(&runtime, &latest) && latest.revision == manual.revision)) &&
                !permanent_menu_hold_poll(&runtime) && permanent_disable_admit(&runtime)) {
                uint32_t leg = r14_recovery_start(&runtime.recovery, ready_source.producer_pid,
                                                  ready_source.generation, now);
                if (leg) {
                    if (replug.binding) {
                        struct aa_perm_page *page = g_perm_map.page;
                        aa_perm_put(&page->recovery_baseline, runtime.recovery.connection_token);
                        aa_perm_put(&page->recovery_binding, replug.binding);
                        aa_perm_put(&page->recovery_replug_ms, replug.begin_ms);
                        aa_perm_put(&page->recovery_generation, leg);
                        (void)r14_recovery_replug(&runtime.recovery, runtime.recovery.connection_pid,
                                                  replug.binding);
                        runtime.opted_out = 0;
                        log_line("replug same client", leg, "binding", replug.binding);
                    }
                    if (manual.revision) {
                        struct aa_perm_page *page = g_perm_map.page;
                        aa_perm_put(&page->park_cleaned_leg, manual.leg);
                        aa_perm_put(&page->park_revision, manual.revision);
                        aa_perm_put(&page->park_new_leg, leg);
                        runtime.last_manual_revision = manual.revision;
                        runtime.manual_source = selected;
                        runtime.opted_out = 0;
                    } else permanent_rotate_log(&runtime);
                    source = AA_PERM_ALLOW;
                    permanent_start_leg(&runtime, leg, now);
                    if (runtime.park_write_at) {
                        unlink(runtime.park_path);
                        runtime.park_write_at = 0;
                    }
                    in_leg = 1;
                }
            }
            if (!in_leg && runtime.reset_ready && now - runtime.reset_at >= 15000u)
                permanent_reset_fail(&runtime, 35u, PERM_REC_WAIT_OUTPUT);
            if (!in_leg && !runtime.reset_ready && now - runtime.last_status >= 1000u) {
                permanent_status(&runtime, "WAIT_SOURCE");
                runtime.last_status = now;
            }
        } else if (in_leg) {
            if (periodic && runtime.manual_source.start && !runtime.recovery.admitted_at_ns &&
                !(runtime.command.state & AA_PERM_REVOKE)) {
                enum aa_perm_gate manual_gate = permanent_manual_continuity(&runtime);
                if (manual_gate == AA_PERM_DENY ||
                    (manual_gate == AA_PERM_RETRY && now - runtime.requested_at >= 120000u)) {
                    log_line("MANUAL_MAP_SOURCE_CHANGED", runtime.command.generation, "source",
                             runtime.manual_source.type);
                    permanent_revoke(&runtime, now);
                }
            }
            if (own_reply && reply.state == AA_PERM_REVOKED && reply.detail)
                runtime.control_reason = reply.detail;
            if (runtime.stopping || runtime.quarantined ||
                (own_reply && (reply.state == AA_PERM_REVOKED || reply.state == AA_PERM_CLEAN ||
                               reply.state == AA_PERM_QUARANTINED || reply.state == AA_PERM_TERMINAL)))
                permanent_revoke(&runtime, now);

            if (!(runtime.command.state & AA_PERM_REVOKE)) {
                if (periodic || source == AA_PERM_RETRY)
                    source = aa_perm_media_current(runtime.output.ring, g_perm_boot,
                                                    runtime.stream.owner, runtime.stream.generation,
                                                    now_ms, aa_ring_producer_alive);
                if (source == 1) runtime.source_seen_at = now;
                if (!permanent_is_carplay(&runtime) &&
                    (source < 0 || (source == 0 && now - runtime.source_seen_at > AA_PERM_TTL_MS)))
                    permanent_media_fault(&runtime, AA_RING_REASON_WRITER_LOST, AA_PERM_FAULT_OWNER, now);
                if (!(runtime.command.state & AA_PERM_REVOKE))
                    permanent_service_view(&runtime, has_reply, &reply, &source, now);
            }
            if (runtime.command.state & AA_PERM_REVOKE) {
                permanent_finish_tx(&runtime, now);
                permanent_cancel_after_drain(&runtime, now);
                int completed = permanent_complete_leg(&runtime, &reply, own_reply, now);
                permanent_cleanup_timing(&runtime, now, &reply, own_reply,
                    completed ? runtime.status_state :
                    (runtime.command.state & AA_PERM_CANCEL_OWN) ? "cancel_own" :
                    (runtime.command.state & AA_PERM_TXDONE) ? "wait_clean_reply" : "wait_tx_drain");
                if (completed) {
                    in_leg = 0;
                    if (runtime.reset_attempted && runtime.opted_out)
                        permanent_recovery_note(&runtime, PERM_REC_SELECTION,
                            runtime.recovery.connection_pid, runtime.recovery_binding);
                }
            }
        }

        if (periodic) permanent_progress_poll(&runtime, in_leg, source, now);

        if ((runtime.quarantined || runtime.opted_out) && !runtime.stopping &&
            !runtime.reset_stage && now - runtime.last_status >= 1000u) {
            permanent_status(&runtime, runtime.child_exit_unproven ? "WAIT_CLEANUP" :
                (runtime.command.state & AA_PERM_CANCEL_OWN) ? "RECOVERY_CANCELLING" :
                runtime.reset_failed ? "RECOVERY_FAILED" :
                runtime.quarantined ? "QUARANTINED" : "RECOVERY_WAIT_BINDING");
            runtime.last_status = now;
        }
        if (runtime.stopping) {
            if (!shutdown_at) shutdown_at = now;
            if (runtime.child_reaped && !in_leg && !runtime.stream.prepared.active &&
                !runtime.tx_io_pending && runtime.tx.fd < 0)
                break;
            if (shutdown_turns < 34000u) ++shutdown_turns;
            if ((shutdown_turns == 34000u || now - shutdown_at >= 65000u) &&
                now - runtime.last_status >= 1000u) {
                permanent_status(&runtime, "SHUTDOWN_PENDING");
                runtime.last_status = now;
            }
        }
        if (runtime.pes_event_epoch && in_leg && !(runtime.command.state & AA_PERM_REVOKE))
            permanent_aa_pause_poll(&runtime, now, own_reply && reply.state == AA_PERM_PLAYING &&
                reply.detail == runtime.view_epoch && aa_perm_fresh(now, reply.stamp_ms, AA_PERM_TTL_MS));
        if (periodic && (!runtime.client_loop_checked_at ||
                         now - runtime.client_loop_checked_at >= 1000u)) {
            unsigned observed = now_ms();
            if (permanent_client_loop_sample(&runtime, observed) && in_leg &&
                !runtime.stopping && !runtime.quarantined && !g_clock_bad) {
                permanent_revoke(&runtime, observed);
                log_line("CLIENT_LOOP_STALL", runtime.command.generation, "last_ms", runtime.client_loop_seen);
            }
        }
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
        permanent_selection_observe(&runtime, in_leg, periodic, has_reply, &reply, source, now);
#endif
        permanent_status_refresh(&runtime, now);
        permanent_pes_report(&runtime, now);
        int wait_rc = in_leg && (runtime.stream.prepared.active || runtime.tx_io_pending)
            ? tx_executor_wait(runtime.executor, 2u) : ms_sleep(in_leg ? 2u : CONTROL_PROBE_POLL_MS);
        if (wait_rc != 0) ++failed_sleeps;
        else failed_sleeps = 0;
    }

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    cp_selection_stop();
#endif
    if (!runtime.terminal || !runtime.child_reaped || in_leg || runtime.waiting_clean || runtime.route_lost ||
        g_clock_bad || (direct_binding.published && !permanent_route_owned()))
        runtime.quarantined = 1;
    if (!tx_executor_stop(runtime.executor)) {
        permanent_status(&runtime, "SHUTDOWN_PENDING");
        recovery_fault_writer_stop();
        return 1;
    }
    runtime.executor = 0;
    control_probe_stop();
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    while (cm_runtime_stop()!=CMOWN_DONE) {
        permanent_status(&runtime,"SHUTDOWN_CM_WAIT");
        if (ms_sleep(AA_PERM_TICK_MS)!=0) {recovery_fault_writer_stop();return 1;}
    }
#endif
    r14_focus_close(&runtime.focus);
    send_probe_disconnect_arm(0,0);
    log_line("send probe remove rc",(unsigned)send_probe_remove(),0,0);
#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
    aa_ring_detach(&runtime.android_output);
    aa_ring_detach(&runtime.carplay_output);
#else
    aa_ring_detach(&runtime.output);
#endif
    aa_ring_detach(&runtime.input);
    int restored;
    while ((restored=direct_stop())==RB_LOCK_FAILED) {
        permanent_status(&runtime,"SHUTDOWN_ROUTE_WAIT");
        if (ms_sleep(AA_PERM_TICK_MS)!=0) {recovery_fault_writer_stop();return 1;}
    }
    if (direct_binding.published && restored != RB_RESTORED) runtime.quarantined = 1;
    if (runtime.terminal && runtime.child_reaped)
        aa_perm_close(&g_perm_map, ppath(AA_PERM_PAGE_FILE));
    else
        aa_perm_close(&g_perm_map, 0); /* leave the failed control identity visible */
    unlink(F_SKEY);
    unsetenv("AAVIDEO_SESSION");
    permanent_status(&runtime, runtime.quarantined ? "SHUTDOWN_QUARANTINED" : "SHUTDOWN_CLEAN");
    recovery_fault_writer_stop();
    return 1;
}
