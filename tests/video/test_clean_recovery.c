/* The controller code is compiled unchanged. The fixture controls the
 * clock, child process, route and coherent publication from the client. */
#if !defined(__QNXNTO__)
#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "permanent_control.h"
#include "r14_recovery.h"
#include "recovery_fault_writer.h"
#include "clean_tx_types.inc"

struct permanent_manual_source { unsigned start; };

struct permanent_runtime {
    struct aa_perm_value command;
    struct r14_recovery recovery;
    struct { unsigned aa_frames, carplay_frames, slate_frames, carplay_generation; } stream;
    struct { int fd; } tx;
    unsigned cleanup_at, child_reaped, terminal, quarantined, stopping, opted_out, parked_since;
    unsigned child_exit_unproven;
    unsigned cancel_idle_at, cancel_requested_at, cancelled_leg, tx_io_pending;
    struct permanent_manual_source manual_source;
    unsigned waiting_clean, closed_for_recovery, status_at, media_reason, tx_error, control_reason;
    unsigned tx_id, tx_close_errno;
    unsigned executor;
    unsigned reset_stage, reset_at, reset_ready, reset_attempted, reset_failed, route_lost;
    unsigned recovery_baseline, recovery_old_leg, recovery_binding, recovery_replug_at;
    struct recovery_fault_record fault_record;
    struct recovery_clean_check clean_check;
};

static struct aa_perm_page control;
static struct aa_perm_mapping g_perm_map = { .page = &control };
static unsigned g_clock_bad, clock_ms, route_owned, process_running;
static int reap_result;
static uint64_t g_perm_boot = 42, g_perm_parent_start = 100;
static unsigned g_perm_pid = 199;
static int endpoint_client_pid = 200;
static const char *status;
static unsigned journal_reports, change_on_lookup, revoke_calls;
static unsigned cm_close_debt, direct_retry_route_conflict, spawn_requests;
static unsigned cm_cancel_generation;
static unsigned phone_token, phone_token_reread, phone_reads, witness_binding, witness_begin;
static struct {unsigned failed;} cm_runtime;
static struct aa_perm_value lookup_reply;
static struct recovery_fault_record journal;

#if !defined(__QNXNTO__)
#include "clean_runtime_wait.inc"
static int use_real_wait;
#endif

static unsigned tx_executor_state(unsigned state) { return state; }
static unsigned now_ms(void) { return clock_ms; }
static int permanent_route_owned(void) { return route_owned; }
int aa_perm_reap_retired(int pid)
{
    assert(pid == endpoint_client_pid);
#if !defined(__QNXNTO__)
    if (use_real_wait) return fixture_aa_perm_reap_retired(pid);
#endif
    return reap_result;
}
static int live_owner_running(int pid)
{
    assert(pid == endpoint_client_pid);
#if !defined(__QNXNTO__)
    if (use_real_wait) return fixture_live_owner_running(pid);
#endif
    if (change_on_lookup) aa_perm_write(&control.reply, lookup_reply);
    return process_running;
}
static void permanent_record_leg(struct permanent_runtime *rt, int clean) { (void)rt; (void)clean; }
static void log_line(const char *event, unsigned leg, const char *name, unsigned detail)
{ (void)event; (void)leg; (void)name; (void)detail; }
unsigned recovery_fault_stage_for_status(const char *name)
{
    if (!strcmp(name, "WAIT_CLEANUP")) return REC_FAULT_WAIT_CLEANUP;
    if (!strcmp(name, "NEGOTIATING")) return REC_FAULT_NEGOTIATING;
    if (!strcmp(name, "CLEANUP")) return REC_FAULT_REVOKED;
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
void permanent_revoke(struct permanent_runtime *rt, unsigned now)
{
    if (rt->command.state & AA_PERM_REVOKE) return;
    ++revoke_calls;
    rt->command.state |= AA_PERM_REVOKE;
    rt->cleanup_at = now;
}

#include "clean_runtime_types.inc"

static int cm_runtime_close_pending(void) { return cm_close_debt; }
static int cm_runtime_cancel_confirmed(uint32_t generation)
{ return cm_cancel_generation == generation && !cm_close_debt && !cm_runtime.failed; }
static int direct_retry_route(void) { return route_owned; }
static void direct_poll(void) {}
static int __attribute__((unused)) permanent_child_identity(struct permanent_runtime *rt)
{ (void)rt; return process_running; }
static int permanent_recovery_spawn(struct permanent_runtime *rt, unsigned now)
{
    assert(rt->child_reaped && !cm_close_debt);
    ++spawn_requests;
    rt->reset_stage = PERM_RESET_STARTING;
    rt->reset_at = now;
    return 1;
}
static void permanent_publish(struct permanent_runtime *rt, unsigned flags)
{
    rt->command.state = flags;
    rt->command.stamp_ms = now_ms();
    aa_perm_write(&control.command, rt->command);
}
static uint32_t permanent_connection(const struct permanent_runtime *rt, uint32_t *owner)
{
    *owner = rt->recovery.connection_pid;
    return phone_reads++ ? phone_token_reread : phone_token;
}
static int permanent_replug_source(const struct permanent_runtime *rt,
                                   struct permanent_replug_witness *witness, unsigned now)
{
    (void)rt;
    (void)now;
    *witness = (struct permanent_replug_witness){witness_binding, witness_begin};
    return witness_begin != 0;
}
static void permanent_recovery_note(struct permanent_runtime *rt, enum permanent_recovery_note reason,
                                    unsigned owner, unsigned token)
{ (void)rt; (void)reason; (void)owner; (void)token; }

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
    control.magic = AA_PERM_MAGIC;
    control.version = AA_PERM_VERSION;
    control.bytes = sizeof control;
    control.boot_lo = (uint32_t)g_perm_boot;
    control.parent_pid = g_perm_pid;
    control.parent_start_lo = (uint32_t)g_perm_parent_start;
    control.child_pid = (uint32_t)endpoint_client_pid;
    control.child_start_lo = 200;
    control.bridge_status_floor = 8;
    g_clock_bad = change_on_lookup = journal_reports = revoke_calls = 0;
    reap_result = 0;
    cm_close_debt = cm_runtime.failed = direct_retry_route_conflict = spawn_requests = 0;
    cm_cancel_generation = 0;
    phone_token = phone_token_reread = phone_reads = witness_binding = witness_begin = 0;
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
    assert(rt.child_reaped && !rt.stopping && !rt.closed_for_recovery);
    assert(rt.child_exit_unproven && rt.waiting_clean && rt.quarantined && !rt.terminal);
    assert(!strcmp(status, "WAIT_CLEANUP"));
    assert(rt.clean_check.result == REC_CLEAN_STALE);
    puts("PASS terminal proof checks current time, stale exits do not permit replacement");
}

static void check_retire_evidence(void)
{
    for (unsigned blocker=0; blocker<6; ++blocker) {
        struct permanent_runtime rt=session(0);
        unsigned flags=AA_PERM_DETAIL_RETIRE_OK;
        if (blocker==0) cm_close_debt=1;
        if (blocker==1) control.bridge_status_floor=0;
        if (blocker==2) control.child_pid++;
        if (blocker==3) flags|=AA_PERM_DETAIL_OPT_OUT; /* Floors did not carry withdrawal. */
        if (blocker==4) reap_result=-1;
        if (blocker==5) rt.command.state|=AA_PERM_TX_UNKNOWN;
        if (!reap_result) reap_result=1;
        clock_ms=9000;
        process_running=0;
        (void)publish(1, AA_PERM_TERMINAL, clock_ms, flags);
        permanent_observe_exit(&rt, clock_ms);
        assert(rt.child_exit_unproven && !rt.closed_for_recovery && !rt.stopping);
        assert(rt.clean_check.result==REC_CLEAN_RETIRE_UNPROVEN);
    }

    struct permanent_runtime rt=session(0);
    control.bridge_selection_withdrawn=1;
    clock_ms=10000;
    process_running=0;
    reap_result=1;
    struct aa_perm_value terminal=publish(1, AA_PERM_TERMINAL, clock_ms,
                                           AA_PERM_DETAIL_RETIRE_OK|AA_PERM_DETAIL_OPT_OUT);
    permanent_observe_exit(&rt, clock_ms);
    assert(rt.opted_out && rt.closed_for_recovery && rt.child_reaped);
    r14_recovery_arm_replug(&rt.recovery, 901, 7);
    phone_token=phone_token_reread=witness_binding=8;
    witness_begin=9900;
    assert(!permanent_recovery_tick(&rt, &terminal, 1, 0, clock_ms));
    assert(!rt.reset_attempted && !spawn_requests);
    puts("PASS retirement requires current child, Java floors and settled CM; withdrawal survives");
}

static void check_replug_pending(void)
{
    struct permanent_runtime rt=session(0);
    r14_recovery_arm_replug(&rt.recovery, 901, 7);
    clock_ms=10000;
    struct aa_perm_value reply=publish(1, AA_PERM_CLEAN, clock_ms, AA_PERM_DETAIL_RETIRE_OK);
    phone_token=phone_token_reread=witness_binding=8;
    assert(!permanent_recovery_tick(&rt, &reply, 1, 0, clock_ms));
    assert(!rt.reset_attempted && rt.recovery.connection_token==7 && !rt.recovery_binding);

    phone_reads=0;
    witness_begin=9900;
    phone_token_reread=9;
    assert(!permanent_recovery_tick(&rt, &reply, 1, 0, clock_ms));
    assert(!rt.reset_attempted && rt.recovery.connection_token==7 && !rt.recovery_binding);

    phone_reads=0;
    phone_token_reread=8;
    assert(permanent_recovery_tick(&rt, &reply, 1, 0, clock_ms));
    assert(rt.reset_attempted && rt.recovery.connection_token==8 && rt.recovery_binding==8);
    assert(rt.recovery_replug_at==9900 && (rt.command.state&AA_PERM_RETIRE));
    assert(!spawn_requests && rt.reset_stage==PERM_RESET_RETIRING);

    process_running=0;
    reap_result=1;
    reply=publish(1, AA_PERM_RETIRED, clock_ms, AA_PERM_DETAIL_RETIRE_OK);
    assert(permanent_recovery_tick(&rt, &reply, 1, 0, clock_ms));
    assert(spawn_requests==1 && rt.reset_stage==PERM_RESET_STARTING);

    permanent_reset_fail(&rt, 32u, PERM_REC_SPAWN_FAILED);
    assert(!rt.stopping && rt.quarantined && rt.reset_failed && rt.reset_attempted);
    assert(!strcmp(status, "RECOVERY_FAILED"));
    assert(!permanent_recovery_tick(&rt, &reply, 1, 0, clock_ms));
    assert(spawn_requests==1);
    puts("PASS no replacement budget spent before stable replug witness; failed spawn keeps controller");
}

static void check_reap_failure(void)
{
    struct permanent_runtime rt=session(0);
    rt.reset_stage=PERM_RESET_RETIRING;
    rt.reset_attempted=1;
    rt.command.state|=AA_PERM_RETIRE;
    process_running=0;
    reap_result=1;
    clock_ms=10000;
    struct aa_perm_value stale=publish(1, AA_PERM_RETIRED, 6000, AA_PERM_DETAIL_RETIRE_OK);
    assert(!permanent_recovery_tick(&rt, &stale, 1, 0, clock_ms));
    assert(!rt.stopping && rt.child_reaped && rt.child_exit_unproven &&
           rt.quarantined && rt.waiting_clean && !spawn_requests);
    assert(!strcmp(status, "WAIT_CLEANUP"));
}

static void check_unannounced_exit(void)
{
    struct permanent_runtime rt = session(0);
    rt.command.state=AA_PERM_ROUTE;
    rt.opted_out=1;
    rt.tx.fd=5;
    process_running=0;
    clock_ms=7000;
    reap_result=0;
    permanent_observe_exit(&rt, clock_ms);
    assert(!rt.child_reaped && !rt.quarantined && !rt.stopping && !status);

    reap_result=-1;
    permanent_observe_exit(&rt, clock_ms);
    assert(rt.child_reaped && rt.quarantined && rt.waiting_clean && !rt.stopping);
    assert(rt.child_exit_unproven && rt.opted_out && rt.tx.fd==5 && revoke_calls==1);
    assert((rt.command.state & AA_PERM_REVOKE) && !(rt.command.state & AA_PERM_TXDONE));
    assert(!strcmp(status, "WAIT_CLEANUP"));
    struct aa_perm_value old_clean=publish(1, AA_PERM_CLEAN, 7100, 0);
    assert(!permanent_complete_leg(&rt, &old_clean, 1, 7100));
    assert(!permanent_confirm_delayed_cleanup(&rt, &old_clean, 1, 7100));
    assert(rt.recovery.active && rt.waiting_clean && rt.opted_out && !rt.stopping);

    /* A real TX return and fd close can settle only the TX side. */
    rt.command.state|=AA_PERM_TXDONE;
    rt.tx.fd=-1;
    assert(permanent_complete_leg(&rt, &old_clean, 1, 7100));
    assert(!strcmp(status, "WAIT_CLEANUP"));
    struct aa_perm_value loose_terminal=publish(1, AA_PERM_TERMINAL, 7200, AA_PERM_DETAIL_OPT_OUT);
    assert(!permanent_confirm_delayed_cleanup(&rt, &loose_terminal, 1, 7200));
    assert(rt.recovery.active && rt.waiting_clean && rt.opted_out && !rt.stopping);

    rt=session(0);
    rt.command=(struct aa_perm_value){0};
    process_running=0;reap_result=-1;
    permanent_observe_exit(&rt, 7300);
    assert(rt.child_exit_unproven && rt.waiting_clean && !rt.stopping);
    assert(!rt.command.state && !revoke_calls);

    rt=session(0);
    rt.stopping=1;
    process_running=0;reap_result=-1;
    permanent_observe_exit(&rt, 7400);
    assert(rt.child_reaped && rt.quarantined && rt.stopping && !rt.closed_for_recovery);
    puts("PASS child loss keeps controller waiting, revoke and actual TX drain remain separate");
}

#if !defined(__QNXNTO__)
static void check_actual_wait(void)
{
    for (unsigned killed=0; killed<2; ++killed) {
        struct permanent_runtime rt=session(0);
        pid_t child=fork();
        assert(child>=0);
        if (!child) {
            if (killed) for (;;) pause();
            _exit(0);
        }

        if (killed) assert(kill(child, SIGKILL)==0);
        siginfo_t exited={0};
        assert(waitid(P_PID,(id_t)child,&exited,WEXITED|WNOWAIT)==0 && exited.si_pid==child);
        int saved_pid=endpoint_client_pid;
        endpoint_client_pid=(int)child;
        control.child_pid=(uint32_t)child;
        clock_ms=10000;
        /* An ordinary unannounced exit supplies no receipt. A matching
         * synthetic certificate still cannot turn SIGKILL into exit zero. */
        if (killed) (void)publish(1,AA_PERM_TERMINAL,clock_ms,AA_PERM_DETAIL_RETIRE_OK);
        use_real_wait=1;
        permanent_observe_exit(&rt, clock_ms);
        use_real_wait=0;
        endpoint_client_pid=saved_pid;
        assert(rt.child_reaped && rt.child_exit_unproven && !rt.stopping && !rt.closed_for_recovery);
        assert(!strcmp(status,"WAIT_CLEANUP"));
    }
    puts("PASS actual host waitid/waitpid for unannounced exit zero and SIGKILL");
}
#endif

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

static void check_cancel_drain(void)
{
    for (unsigned blocked = 0; blocked < 8; ++blocked) {
        struct permanent_runtime rt = session(0);
        rt.executor = TX_IDLE;
        clock_ms = 10000;
        permanent_cancel_after_drain(&rt, clock_ms);
        assert(rt.cancel_idle_at == clock_ms && !rt.cancel_requested_at);
        switch (blocked) {
        case 0: rt.command.state |= AA_PERM_TX_UNKNOWN; break;
        case 1: rt.tx.fd = 3; break;
        case 2: rt.tx_io_pending = 1; break;
        case 3: rt.tx_error = 1; break;
        case 4: rt.executor = TX_ENTERED; break;
        case 5: g_clock_bad = 1; break;
        case 6: process_running = 0; break;
        case 7: route_owned = 0; break;
        }
        clock_ms += 3000;
        permanent_cancel_after_drain(&rt, clock_ms);
        assert(!(rt.command.state & AA_PERM_CANCEL_OWN));
        assert(!rt.cancel_requested_at);
    }
    struct permanent_runtime rt = session(0);
    rt.executor = TX_IDLE;
    clock_ms = 10000;
    permanent_cancel_after_drain(&rt, clock_ms);
    clock_ms = 12999;
    permanent_cancel_after_drain(&rt, clock_ms);
    assert(!(rt.command.state & AA_PERM_CANCEL_OWN));
    clock_ms = 13000;
    permanent_cancel_after_drain(&rt, clock_ms);
    assert(rt.command.state & AA_PERM_CANCEL_OWN);
    assert(rt.cancel_requested_at == clock_ms);
    clock_ms = 14000;
    permanent_cancel_after_drain(&rt, clock_ms);
    assert(rt.cancel_requested_at == 13000);
    puts("PASS cancellation waits for actual drain, closed FD, idle executor and a live owner");
}

static void check_cancel_receipt(void)
{
    for (unsigned source = 0; source < 3; ++source) {
        struct permanent_runtime rt = session(source == 1);
        if (source == 2) rt.stream.aa_frames = rt.stream.carplay_frames = 0;
        rt.waiting_clean = rt.quarantined = 1;
        rt.command.state |= AA_PERM_CANCEL_OWN;
        rt.cancel_requested_at = 10000;
        clock_ms = 14000;
        struct aa_perm_value reply = publish(1, AA_PERM_CLEAN, clock_ms,
                                             AA_PERM_DETAIL_CANCELLED);
        assert(permanent_live_clean(&rt, &reply, clock_ms) == REC_CLEAN_GUARDED);
        cm_cancel_generation = 2;
        assert(permanent_live_clean(&rt, &reply, clock_ms) == REC_CLEAN_GUARDED);
        cm_cancel_generation = 1;
        /* A refused cleanup can clear waiting_clean while retaining the
         * cancellation command. Its later terminal must remain consumable. */
        rt.waiting_clean = 0;
        assert(permanent_confirm_delayed_cleanup(&rt, &reply, 1, clock_ms));
        assert(!rt.waiting_clean && !rt.quarantined && rt.cancelled_leg == 1);
        assert(!rt.recovery.active && !rt.opted_out && !phone_reads);
        assert(!strcmp(status, "IDLE_CLEAN"));
        assert(!(rt.command.state & AA_PERM_CANCEL_OWN));
        unsigned ended = rt.recovery.ended_ms;
        clock_ms += 100;
        assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, clock_ms));
        assert(rt.recovery.ended_ms == ended);
        /* Recovery is reusable within the same client, including a slate
         * without a phone. An old generation's CM receipt cannot unlock it. */
        unsigned delay = r14_retry_delay(rt.recovery.attempts);
        assert(r14_recovery_start(&rt.recovery, 901, 7, clock_ms + delay) == 2);
        rt.command.generation = 2;
        rt.command.state |= AA_PERM_CANCEL_OWN;
        rt.waiting_clean = rt.quarantined = 1;
        clock_ms += delay + 100;
        reply = publish(2, AA_PERM_CLEAN, clock_ms, AA_PERM_DETAIL_CANCELLED);
        assert(permanent_live_clean(&rt, &reply, clock_ms) == REC_CLEAN_GUARDED);
        cm_cancel_generation = 2;
        assert(permanent_confirm_delayed_cleanup(&rt, &reply, 1, clock_ms));
        assert(rt.cancelled_leg == 2 && !rt.waiting_clean && !rt.quarantined && !phone_reads);
    }
    puts("PASS matching CM cancellation unlocks repeated AA, CarPlay and slate generations without phone replug");
}

static void check_cancel_race(void)
{
    for (unsigned scenario = 0; scenario < 3; ++scenario) {
        struct permanent_runtime rt = session(0);
        rt.waiting_clean = 1;
        rt.command.state |= AA_PERM_CANCEL_OWN;
        rt.stopping = scenario != 0;
        if (rt.stopping) rt.command.state |= AA_PERM_SHUTDOWN;
        clock_ms = 14000;
        unsigned kind = scenario == 1 ? AA_PERM_TERMINAL : AA_PERM_CLEAN;
        unsigned detail = scenario == 2 ? AA_PERM_DETAIL_CANCELLED : 0;
        if (detail) {
            cm_cancel_generation = rt.command.generation;
            rt.quarantined = 1;
        }
        struct aa_perm_value reply = publish(1, kind, clock_ms, detail);
        assert(permanent_confirm_delayed_cleanup(&rt, &reply, 1, clock_ms));
        assert(!rt.waiting_clean && !rt.quarantined);
        assert(!(rt.command.state & AA_PERM_CANCEL_OWN));
        assert(!!(rt.command.state & AA_PERM_SHUTDOWN) == !!rt.stopping);
        unsigned ended = rt.recovery.ended_ms;
        clock_ms += 100;
        assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, clock_ms));
        assert(rt.recovery.ended_ms == ended);
    }
    puts("PASS normal CLEAN and shutdown race consume cancellation once and preserve shutdown");
}

static void check_cancel_opt_out(void)
{
    for (unsigned delayed = 0; delayed < 2; ++delayed) {
        struct permanent_runtime rt = session(1);
        rt.stream.carplay_frames = 0;
        rt.waiting_clean = delayed;
        clock_ms = 14000;
        struct aa_perm_value reply = publish(1, AA_PERM_QUARANTINED, clock_ms,
                                             AA_PERM_DETAIL_OPT_OUT | 24u);
        if (delayed) assert(!permanent_confirm_delayed_cleanup(&rt, &reply, 1, clock_ms));
        else assert(permanent_complete_leg(&rt, &reply, 1, clock_ms));
        assert(rt.quarantined && rt.opted_out && !rt.stopping);
        rt.command.state |= AA_PERM_CANCEL_OWN;
        cm_cancel_generation = 1;
        reply = publish(1, AA_PERM_CLEAN, clock_ms,
                        AA_PERM_DETAIL_CANCELLED | AA_PERM_DETAIL_OPT_OUT);
        assert(permanent_confirm_delayed_cleanup(&rt, &reply, 1, clock_ms));
        assert(!rt.quarantined && !rt.waiting_clean && !rt.stopping && rt.opted_out);
        assert(!rt.recovery.active && !(rt.command.state & AA_PERM_CANCEL_OWN));
    }
    puts("PASS failed opt-out before phone binding remains parked after local cancellation");
}

static void check_startup_journal_then_session_fault(void)
{
    struct permanent_runtime rt = session(0);
    rt.fault_record = (struct recovery_fault_record){
        .origin_leg=0, .origin_control=REC_STARTUP_SPAWN,
        .stage=REC_FAULT_STARTUP_READY, .origin_ms=1000
    };
    clock_ms = 2000;
    permanent_status(&rt, "NEGOTIATING");
    assert(journal.origin_leg == 0 && journal.leg == 1 && journal.origin_control == REC_STARTUP_SPAWN);
    assert(journal.stage == REC_FAULT_NEGOTIATING);
    rt.control_reason = REC_CONTROL_IO_UNAVAILABLE;
    clock_ms = 3000;
    permanent_status(&rt, "CLEANUP");
    assert(journal.origin_leg == 1 && journal.origin_control == REC_CONTROL_IO_UNAVAILABLE);
    assert(journal.stage == REC_FAULT_REVOKED && journal.origin_ms == 3000);
    puts("PASS first actual session fault replaces prior generation-zero startup fault after negotiation");
}

int main(void)
{
    check_sources(0);
    check_sources(1);
    check_guards();
    check_terminal();
    check_retire_evidence();
    check_replug_pending();
    check_reap_failure();
    check_unannounced_exit();
#if !defined(__QNXNTO__)
    check_actual_wait();
#endif
    check_shutdown();
    check_cancel_drain();
    check_cancel_receipt();
    check_cancel_race();
    check_cancel_opt_out();
    check_startup_journal_then_session_fault();
    return 0;
}
