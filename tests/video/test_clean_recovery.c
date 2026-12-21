/* The controller code is compiled unchanged. The fixture controls the
 * clock, child process, route and coherent publication from the client. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "permanent_control.h"
#include "r14_recovery.h"
#include "recovery_fault_writer.h"

struct permanent_manual_source { unsigned start; };

struct permanent_runtime {
    struct aa_perm_value command;
    struct r14_recovery recovery;
    struct { unsigned aa_frames, carplay_frames, slate_frames, carplay_generation; } stream;
    struct { int fd; } tx;
    unsigned cleanup_at, child_reaped, terminal, quarantined, stopping, opted_out, parked_since;
    struct permanent_manual_source manual_source;
    unsigned waiting_clean, closed_for_recovery, status_at, media_reason, tx_error, control_reason;
    unsigned tx_id, tx_close_errno;
    unsigned executor;
    struct recovery_fault_record fault_record;
    struct recovery_clean_check clean_check;
};

static struct aa_perm_page control;
static struct aa_perm_mapping g_perm_map = { .page = &control };
static unsigned g_clock_bad, clock_ms, route_owned, process_running, reap_result;
static uint64_t g_perm_boot = 42;
static int endpoint_client_pid = 200;
static const char *status;
static unsigned journal_reports, change_on_lookup;
static struct aa_perm_value lookup_reply;
static struct recovery_fault_record journal;

static unsigned tx_executor_state(unsigned state) { return state; }
static unsigned now_ms(void) { return clock_ms; }
static int permanent_route_owned(void) { return route_owned; }
int aa_perm_reap_retired(int pid) { assert(pid == endpoint_client_pid); return reap_result; }
static int live_owner_running(int pid)
{
    assert(pid == endpoint_client_pid);
    if (change_on_lookup) aa_perm_write(&control.reply, lookup_reply);
    return process_running;
}
static void permanent_record_leg(struct permanent_runtime *rt, int clean) { (void)rt; (void)clean; }
static void log_line(const char *event, unsigned leg, const char *name, unsigned detail)
{ (void)event; (void)leg; (void)name; (void)detail; }
unsigned recovery_fault_stage_for_status(const char *name)
{
    if (!strcmp(name, "WAIT_CLEANUP")) return REC_FAULT_WAIT_CLEANUP;
    if (!strcmp(name, "IDLE_CLEAN")) return REC_FAULT_CLEAN;
    if (!strcmp(name, "QUARANTINED")) return REC_FAULT_QUARANTINED;
    if (!strcmp(name, "PLAYING")) return REC_FAULT_MAP;
    return 0;
}
void recovery_fault_report(const struct recovery_fault_record *record)
{
    journal = *record;
    ++journal_reports;
}
static void permanent_status(struct permanent_runtime *rt, const char *name);

#include "clean_runtime.inc"

static void permanent_status(struct permanent_runtime *rt, const char *name)
{
    status = name;
    rt->status_at = clock_ms;
    permanent_fault_status(rt, name);
}

static struct permanent_runtime session(int cp)
{
    memset(&control, 0, sizeof(control));
    g_clock_bad = reap_result = change_on_lookup = journal_reports = 0;
    status = NULL;
    route_owned = process_running = 1;
    struct permanent_runtime runtime = {
        .command = {1, AA_PERM_ROUTE | AA_PERM_REVOKE | AA_PERM_TXDONE, 0, 0},
        .tx = {-1}, .cleanup_at = 100
    };
    assert(r14_recovery_start(&runtime.recovery, 901, 7, 50) == 1);
    runtime.stream.aa_frames = cp ? 0u : 10u;
    runtime.stream.carplay_frames = cp ? 10u : 0u;
    runtime.stream.carplay_generation = cp ? 1u : 0u;
    return runtime;
}

static struct aa_perm_value publish(unsigned generation, unsigned state, unsigned stamp, unsigned detail)
{
    aa_perm_write(&control.reply, (struct aa_perm_value){generation, state, stamp, detail});
    struct aa_perm_value snapshot;
    assert(aa_perm_read(&control.reply, &snapshot));
    return snapshot;
}

static void require_clean(struct permanent_runtime *rt, unsigned end)
{
    assert(!strcmp(status, "IDLE_CLEAN"));
    assert(!rt->quarantined && !rt->waiting_clean && !rt->recovery.active);
    assert(rt->recovery.ended_ms == end);
    uint32_t previous_leg = rt->recovery.leg;
    assert(r14_recovery_start(&rt->recovery, 901, 7, end + 899) == 0);
    assert(r14_recovery_start(&rt->recovery, 901, 7, end + 900) == previous_leg + 1);
    assert(r14_recovery_start(&rt->recovery, 901, 7, end + 900) == 0);
}

static void check_sources(int cp)
{
    struct permanent_runtime rt = session(cp);
    struct aa_perm_value reply = publish(1, AA_PERM_CLEAN, 5001, 23);
    clock_ms = 5001;
    assert(permanent_complete_leg(&rt, &reply, 1, 5000));
    assert(rt.clean_check.result == REC_CLEAN_ACCEPTED && rt.clean_check.loop_ms == 5000);
    require_clean(&rt, 5001);

    /* A clean opt-out stays parked even before AA binding or PLAYING. */
    rt = session(cp);
    rt.stream.aa_frames=rt.stream.carplay_frames=0;
    reply = publish(1, AA_PERM_CLEAN, 5001, 23 | AA_PERM_DETAIL_OPT_OUT);
    assert(permanent_complete_leg(&rt, &reply, 1, 5000));
    assert(rt.opted_out && rt.parked_since==5001 && !rt.stopping && !rt.recovery.active);

    rt = session(cp);
    reply = publish(1, AA_PERM_CLEAN, 5000, 23 | AA_PERM_DETAIL_OPT_OUT);
    clock_ms = 9001;
    assert(permanent_complete_leg(&rt, &reply, 1, 5000));
    assert(rt.waiting_clean && !rt.quarantined && !rt.opted_out && rt.recovery.active);
    assert(!strcmp(status, "WAIT_CLEANUP") && journal_reports == 1);
    assert(journal.clean_check.result == REC_CLEAN_STALE);
    assert(journal.clean_check.checked_ms == 9001 && journal.clean_check.reply_ms == 5000);
    assert(journal.aa_frames == (cp ? 0u : 10u) && journal.carplay_frames == (cp ? 10u : 0u));
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 9001));
    clock_ms = 9400;
    reply = publish(1, AA_PERM_CLEAN, 9400, 23);
    assert(permanent_confirm_delayed_cleanup(&rt, &reply, 1, 9399));
    require_clean(&rt, 9400);
    assert(journal.clean_check.result == REC_CLEAN_STALE);
    rt.stream.aa_frames = rt.stream.carplay_frames = 0;
    rt.stream.slate_frames = 1;
    permanent_status(&rt, "PLAYING");
    assert(journal.stage == REC_FAULT_SLATE);
    if (cp) rt.stream.carplay_frames = 1;
    else rt.stream.aa_frames = 1;
    permanent_status(&rt, "PLAYING");
    assert(journal.stage == REC_FAULT_MAP);

    rt.command.generation = 2;
    rt.cleanup_at = 11000;
    clock_ms = 11300;
    reply = publish(2, AA_PERM_CLEAN, 11300, 23);
    assert(permanent_complete_leg(&rt, &reply, 1, 11299));
    require_clean(&rt, 11300);
    assert(rt.recovery.leg == 3);
    printf("PASS %s late CLEAN, two consecutive recoveries, one admission per leg, map versus slate\n",
           cp ? "CarPlay" : "AA");
}

static void check_guards(void)
{
    struct permanent_runtime rt = session(0);
    struct aa_perm_value reply = publish(1, AA_PERM_CLEAN, 12001, 23);
    clock_ms = 12000;
    assert(permanent_complete_leg(&rt, &reply, 1, 11999));
    assert(rt.clean_check.result == REC_CLEAN_FUTURE && rt.waiting_clean);
    rt.command.state &= ~AA_PERM_TXDONE;
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    rt.command.state |= AA_PERM_TXDONE | AA_PERM_TX_UNKNOWN;
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    rt.command.state &= ~AA_PERM_TX_UNKNOWN;
    rt.tx.fd = 5;
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    rt.tx.fd = -1;
    process_running = 0;
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    process_running = 1;
    route_owned = 0;
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    route_owned = 1;
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 0, 12000));
    change_on_lookup = 1;
    lookup_reply = (struct aa_perm_value){2, AA_PERM_CLEAN, 11999, 23};
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    assert(rt.clean_check.result == REC_CLEAN_REPLY_CHANGED);
    lookup_reply = (struct aa_perm_value){1, AA_PERM_QUARANTINED, 12000, 28};
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    assert(rt.waiting_clean && !rt.quarantined && rt.recovery.active);
    assert(aa_perm_read(&control.reply, &reply));
    assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 12000));
    assert(!rt.waiting_clean && rt.quarantined && rt.recovery.active);

    rt = session(0);
    reply = publish(1, AA_PERM_CLEAN, UINT32_MAX - 2000, 23);
    clock_ms = 999;
    assert(permanent_complete_leg(&rt, &reply, 1, 998));
    require_clean(&rt, 999);

    rt = session(0);
    reply = publish(1, AA_PERM_CLEAN, 5000, 23);
    clock_ms = 5000;
    g_clock_bad = 1;
    assert(permanent_complete_leg(&rt, &reply, 1, 4999));
    assert(rt.quarantined && rt.recovery.active);
    assert(rt.clean_check.result == REC_CLEAN_CLOCK_INVALID);
    puts("PASS CLEAN authority, stale/future stamps, 3000 ms across wrap and failed clock");
}

static void check_terminal(void)
{
    struct permanent_runtime rt = session(0);
    (void)publish(1, AA_PERM_TERMINAL, 5001, AA_PERM_DETAIL_RETIRE_OK);
    clock_ms = 5001;
    process_running = 0;
    reap_result = 1;
    permanent_observe_exit(&rt, 5000);
    assert(rt.child_reaped && rt.closed_for_recovery && !rt.stopping);

    rt = session(1);
    (void)publish(1, AA_PERM_TERMINAL, 5000, AA_PERM_DETAIL_RETIRE_OK);
    clock_ms = 8001;
    process_running = 0;
    reap_result = 1;
    permanent_observe_exit(&rt, 5000);
    assert(rt.child_reaped && rt.stopping && !rt.closed_for_recovery);
    assert(rt.clean_check.result == REC_CLEAN_STALE);
    puts("PASS terminal proof checks current time, stale exits do not permit replacement");
}

static void check_shutdown(void)
{
    for (unsigned stopping = 0; stopping < 2; ++stopping) {
        struct permanent_runtime rt = session(stopping);
        rt.stopping = stopping;
        struct aa_perm_value reply = publish(1, AA_PERM_CLEAN, 5000, 23);
        clock_ms = 9001;
        assert(permanent_complete_leg(&rt, &reply, 1, 9000));
        assert(rt.waiting_clean && !rt.quarantined);
        rt.stopping = 1;
        reply = publish(1, AA_PERM_CLEAN, 9100, 23);
        clock_ms = 9100;
        assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, 9100));
        reply = publish(1, AA_PERM_TERMINAL, 9200, 0);
        clock_ms = 9200;
        assert(permanent_confirm_delayed_cleanup(&rt, &reply, 1, 9200));
        assert(rt.stopping && !rt.waiting_clean && !rt.quarantined && !rt.recovery.active);
        assert(!strcmp(status, "IDLE_CLEAN"));
    }
    puts("PASS graceful shutdown with stale CLEAN before or after stopping");
}

int main(void)
{
    check_sources(0);
    check_sources(1);
    check_guards();
    check_terminal();
    check_shutdown();
    return 0;
}
