/* Exercise the exact staged startup controller with substituted resource
 * creation, monotonic time, explicit-disable and hold observations. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "cm_owner_native.h"
#include "control_probe.h"
#include "owner_lease.h"
#include "permanent_control.h"
#include "r14_focus_posix.h"
#include "r14_recovery.h"
#include "recovery_fault_writer.h"
#include "tx_executor.h"

struct tx_executor { unsigned marker; };
struct permanent_runtime {
    struct aa_perm_value command;
    struct r14_recovery recovery;
    struct r14_focus_mapping focus;
    struct tx_executor *executor;
    struct tx_priority worker_priority, most_priority;
    struct recovery_fault_record fault_record;
    unsigned probe_retry_at, probe_retry_set;
    int disable_error;
    unsigned status_at;
    const char *status_state;
};

static uint64_t g_perm_boot = 17, g_perm_parent_start = 19;
static unsigned g_perm_pid = 31, g_perm_owner_epoch = 1;
static struct recovery_fault_record g_startup_fault;
static unsigned g_startup_retries, g_startup_errno;
static unsigned g_startup_authorized, g_status_writer_started, g_journal_started;
static unsigned g_diagnostic_retry_at, g_diagnostic_retry_set;
enum { PERMANENT_STARTUP_RETRY_MS = 1000 };
static struct aa_perm_page control;
static struct aa_perm_mapping g_perm_map;
static struct r14_focus_page focus;
static struct tx_executor executor;
static unsigned clock_ms, unavailable_until, disabled_at, hold_from, hold_until;
static unsigned map_fail, focus_fail, tx_fail, key_fail, cm_busy, cm_wait, spawn_fail;
static unsigned map_created, focus_created, tx_started, keys_created, cm_started;
static unsigned map_calls, focus_calls, tx_calls, key_calls, cm_calls, spawn_calls, intent_calls;
static unsigned observer_starts, hold_acks, selection_started, endpoint_started, raises, child_live;
static unsigned status_writer_calls, journal_writer_calls, status_writer_fail, journal_writer_fail;
static unsigned journal_reports, status_reports, retry_logs;
static struct recovery_fault_record journal;
static int clock_failed, g_clock_bad, cm_refused, intent_refused, injected_error;

static unsigned now_ms(void) { return clock_ms; }
static int errno_get(void) { return injected_error; }
static const char *ppath(const char *file) { return file; }
static int hold_active(void) { return hold_from && clock_ms >= hold_from && clock_ms < hold_until; }
static int disable_active(void) { return disabled_at && clock_ms >= disabled_at; }
static void allowed(void)
{
    assert(!child_live && !disable_active() && !hold_active() && clock_ms >= unavailable_until);
}
static int ms_sleep(unsigned delay)
{
    assert(delay && delay <= PERMANENT_STARTUP_RETRY_MS);
    if (clock_failed) return -1;
    clock_ms += delay;
    return 0;
}
int control_probe_ensure_running(void)
{
    ++observer_starts;
    return 1;
}
enum control_probe_state control_probe_disable_result(const struct control_probe_key *key,
    const char *path, uint32_t now, uint32_t *age, int *error)
{
    assert(key->boot == g_perm_boot && key->parent_pid == g_perm_pid &&
           key->parent_start == g_perm_parent_start && key->generation == g_perm_owner_epoch);
    assert(!strcmp(path, AA_PERM_DISABLE_PATH) && now == clock_ms);
    if (age) *age = UINT32_MAX;
    if (error) *error = 0;
    if (disable_active()) return CP_INVALID;
    if (now < unavailable_until) {
        if (error) *error = EACCES;
        return CP_UNAVAILABLE;
    }
    if (age) *age = 0;
    return CP_VALID;
}
static int permanent_menu_hold_poll(struct permanent_runtime *rt)
{
    (void)rt;
    return hold_active();
}
static void permanent_menu_hold_ack(struct permanent_runtime *rt, unsigned now)
{
    assert(hold_active() && !child_live && now == clock_ms);
    assert(!rt->command.generation);
    ++hold_acks;
}
int status_writer_start(void)
{
    ++status_writer_calls;
    if (status_writer_fail) { --status_writer_fail; return 0; }
    return 1;
}
int recovery_fault_writer_start(void)
{
    ++journal_writer_calls;
    assert(g_startup_authorized);
    if (journal_writer_fail) { --journal_writer_fail; return 0; }
    return 1;
}
void recovery_fault_report(const struct recovery_fault_record *record)
{
    if (!g_journal_started) return;
    journal = *record;
    ++journal_reports;
}
static void permanent_diagnostic_start(struct permanent_runtime *, unsigned);
static void permanent_status(struct permanent_runtime *rt, const char *state)
{
    rt->status_state = state;
    rt->status_at = clock_ms;
    permanent_diagnostic_start(rt, clock_ms);
    ++status_reports;
}
static void permanent_status_refresh(struct permanent_runtime *rt, unsigned now)
{
    if (rt->status_state && now - rt->status_at >= 500u)
        permanent_status(rt, rt->status_state);
}
static void log_line(const char *event, unsigned attempt, const char *field, unsigned reason)
{
    (void)attempt; (void)field; (void)reason;
    if (!strcmp(event, "STARTUP_RETRY")) ++retry_logs;
}
int aa_perm_create(struct aa_perm_mapping *m, const char *path, uint64_t boot, uint32_t pid)
{
    allowed();
    ++map_calls;
    assert(m == &g_perm_map && !m->page && !map_created && boot == g_perm_boot && pid == g_perm_pid);
    assert(!strcmp(path, AA_PERM_PAGE_FILE));
    if (map_fail) { --map_fail; return 0; }
    ++map_created;
    m->page = &control;
    return 1;
}
int r14_focus_create(struct r14_focus_mapping *m, uint64_t boot, uint32_t pid, uint64_t start)
{
    allowed();
    ++focus_calls;
    assert(map_created == 1 && !focus_created && !m->page);
    assert(boot == g_perm_boot && pid == g_perm_pid && start == g_perm_parent_start);
    if (focus_fail) { --focus_fail; return 0; }
    ++focus_created;
    m->page = &focus;
    return 1;
}
static int permanent_tx_driver(struct tx_job *job, const void *bytes)
{
    (void)job; (void)bytes;
    assert(!"startup must not submit video");
    return 0;
}
static uint64_t permanent_tx_clock_ns(void) { return (uint64_t)clock_ms * 1000000u; }
struct tx_executor *tx_executor_start(tx_driver_call driver, tx_timing_clock timer)
{
    allowed();
    ++tx_calls;
    assert(driver == permanent_tx_driver && timer == permanent_tx_clock_ns);
    assert(focus_created == 1 && !tx_started);
    if (tx_fail) { --tx_fail; return NULL; }
    ++tx_started;
    return &executor;
}
struct tx_priority tx_executor_priority(struct tx_executor *value)
{
    assert(value == &executor);
    return (struct tx_priority){0};
}
int tx_priority_raise(int delta, struct tx_priority *priority)
{
    assert(delta == TX_PRIORITY_DELTA && priority && tx_started == 1);
    ++raises;
    return 0;
}
static int cp_selection_start(uint64_t boot, uint32_t pid, uint64_t start, uint32_t now)
{
    assert(tx_started == 1 && !selection_started && boot == g_perm_boot && pid == g_perm_pid &&
           start == g_perm_parent_start && now == clock_ms);
    ++selection_started;
    return 1;
}
static int session_mint_endpoint(char prefix)
{
    allowed();
    ++key_calls;
    assert(prefix == 'w' && tx_started == 1 && !keys_created);
    if (key_fail) { --key_fail; return 0; }
    ++keys_created;
    return 1;
}
static void endpoint_start(void)
{
    assert(keys_created == 1 && !endpoint_started);
    ++endpoint_started;
}
static enum cmown_result cm_runtime_start(void)
{
    allowed();
    ++cm_calls;
    assert(endpoint_started == 1 && !cm_started);
    if (cm_refused) return CMOWN_REFUSED;
    if (cm_busy) { --cm_busy; return CMOWN_BUSY; }
    if (cm_wait) { --cm_wait; return CMOWN_WAITING; }
    ++cm_started;
    return CMOWN_DONE;
}
int aa_owner_publish(const char *path, uint64_t boot, uint32_t pid, uint64_t start, uint32_t epoch)
{
    allowed();
    assert(cm_started == 1 && !intent_calls && !spawn_calls);
    assert(!strcmp(path, AA_PERM_SPAWN_INTENT_FILE) && boot == g_perm_boot && pid == g_perm_pid &&
           start == g_perm_parent_start && epoch == g_perm_owner_epoch);
    ++intent_calls;
    return !intent_refused;
}
static int ctrl_spawn(void)
{
    allowed();
    assert(intent_calls == 1 && !intent_refused);
    ++spawn_calls;
    if (spawn_fail) { --spawn_fail; return -1; }
    ++child_live;
    return 41;
}

#include "startup_retry_runtime.inc"

static struct permanent_runtime reset(void)
{
    memset(&control, 0, sizeof(control));
    memset(&focus, 0, sizeof(focus));
    g_perm_map = (struct aa_perm_mapping){0};
    g_startup_fault = journal = (struct recovery_fault_record){0};
    g_startup_retries = g_startup_errno = 0;
    g_startup_authorized = 1;
    g_status_writer_started = g_journal_started = g_diagnostic_retry_at = g_diagnostic_retry_set = 0;
    clock_ms = 1000;
    unavailable_until = disabled_at = hold_from = hold_until = 0;
    map_fail = focus_fail = tx_fail = key_fail = cm_busy = cm_wait = spawn_fail = 0;
    map_created = focus_created = tx_started = keys_created = cm_started = 0;
    map_calls = focus_calls = tx_calls = key_calls = cm_calls = spawn_calls = intent_calls = 0;
    observer_starts = hold_acks = selection_started = endpoint_started = raises = child_live = 0;
    status_writer_calls = journal_writer_calls = status_writer_fail = journal_writer_fail = 0;
    journal_reports = status_reports = retry_logs = 0;
    clock_failed = g_clock_bad = cm_refused = intent_refused = 0;
    injected_error = EAGAIN;
    return (struct permanent_runtime){0};
}

static void test_late_start(void)
{
    struct permanent_runtime rt = reset();
    unavailable_until = clock_ms + 300000;
    hold_from = unavailable_until;
    hold_until = hold_from + 2000;
    map_fail = 2; focus_fail = tx_fail = key_fail = 1;
    cm_busy = 4; cm_wait = 2; spawn_fail = 4;
    status_writer_fail = journal_writer_fail = 3;
    assert(permanent_startup_client(&rt));
    assert(child_live == 1 && map_created == 1 && focus_created == 1 && tx_started == 1);
    assert(keys_created == 1 && cm_started == 1 && endpoint_started == 1 && selection_started == 1 && raises == 1);
    assert(map_calls == 3 && focus_calls == 2 && tx_calls == 2 && key_calls == 2 && cm_calls == 7);
    assert(spawn_calls == 5 && intent_calls == 1 && g_startup_retries >= 300);
    assert(observer_starts >= 299 && hold_acks && status_reports > 100);
    assert(status_writer_calls == 4 && journal_writer_calls == 4);
    assert(journal.origin_leg == 0 && journal.stage == REC_FAULT_STARTUP_READY &&
           journal.origin_control == REC_STARTUP_SPAWN && g_startup_errno == EAGAIN);
    assert(clock_ms >= hold_until && g_startup_retries < 350 && retry_logs < 20);
    puts("PASS 5-minute unavailable check, menu hold, every retryable startup stage, one child and ownership receipt");
}

static void test_repeated_spawn(void)
{
    struct permanent_runtime rt = reset();
    spawn_fail = 900;
    assert(permanent_startup_client(&rt));
    assert(clock_ms == 901000 && spawn_calls == 901 && child_live == 1);
    assert(intent_calls == 1 && cm_calls == 1 && keys_created == 1 && map_calls == 1 && tx_calls == 1);
    assert(g_startup_retries == 900 && retry_logs <= 17 && journal_reports == 2);
    assert(journal.origin_leg == 0 && journal.stage == REC_FAULT_STARTUP_READY);
    /* Before first video generation, a new control I/O error cannot terminate
     * the admitted controller or spawn another child. */
    unavailable_until = clock_ms + 5000;
    for (; clock_ms < unavailable_until; clock_ms += 20) {
        assert(permanent_disable_sample_runtime(&rt, clock_ms, NULL) == CP_UNAVAILABLE);
        assert(rt.command.generation == 0 && child_live == 1 && spawn_calls == 901);
    }
    assert(journal.origin_control == REC_CONTROL_IO_UNAVAILABLE && journal.stage == REC_FAULT_STARTUP_RETRY);
    assert(journal_reports == 3 && observer_starts == 5);
    assert(permanent_disable_sample_runtime(&rt, clock_ms, NULL) == CP_VALID);
    permanent_startup_ready(&rt, clock_ms);
    assert(journal.origin_control == REC_CONTROL_IO_UNAVAILABLE && journal.stage == REC_FAULT_STARTUP_READY);
    assert(journal_reports == 4 && spawn_calls == 901 && child_live == 1);
    puts("PASS 15-minute repeated spawn failures, one intent and child; post-spawn generation-zero I/O recovery");
}

static void test_successor_preserves_session_fault(void)
{
    struct permanent_runtime rt = reset();
    unavailable_until = clock_ms + 1000;
    assert(permanent_disable_sample_runtime(&rt, clock_ms, NULL) == CP_UNAVAILABLE);
    assert(journal.origin_leg == 0 && journal.stage == REC_FAULT_STARTUP_RETRY);
    clock_ms = unavailable_until;
    assert(permanent_disable_sample_runtime(&rt, clock_ms, NULL) == CP_VALID);
    permanent_startup_ready(&rt, clock_ms);
    assert(journal.origin_leg == 0 && journal.stage == REC_FAULT_STARTUP_READY);

    /* The actual recovery counter survives ending and replacing an endpoint.
     * Model the zeroed command on the successor page and a prior real fault. */
    rt.command.generation = r14_recovery_start(&rt.recovery, 901, 7, clock_ms);
    assert(rt.command.generation == 1);
    r14_recovery_end(&rt.recovery, clock_ms);
    r14_recovery_replace_endpoint(&rt.recovery, clock_ms);
    assert(rt.recovery.leg == 1 && !rt.recovery.active);
    rt.command = (struct aa_perm_value){0};
    rt.fault_record = (struct recovery_fault_record){
        .boot_hi = (uint32_t)(g_perm_boot >> 32), .boot_lo = (uint32_t)g_perm_boot,
        .origin_leg = 1, .leg = 1, .origin_ms = clock_ms,
        .origin_control = 4, .last_control = 4, .stage = REC_FAULT_WAIT_CLEANUP
    };
    recovery_fault_report(&rt.fault_record);
    struct recovery_fault_record prior = rt.fault_record;
    struct recovery_fault_record startup = g_startup_fault;
    unsigned reports = journal_reports, retries = g_startup_retries, error = g_startup_errno;
    unsigned starts = observer_starts, statuses = status_reports;
    rt.status_state = "RECOVERY_STARTING";

    unavailable_until = clock_ms + 3000;
    for (; clock_ms < unavailable_until; clock_ms += 20) {
        assert(permanent_disable_sample_runtime(&rt, clock_ms, NULL) == CP_UNAVAILABLE);
        assert(rt.disable_error == EACCES);
        assert(!memcmp(&rt.fault_record, &prior, sizeof prior));
        assert(!memcmp(&journal, &prior, sizeof prior));
    }
    assert(observer_starts == starts + 3 && journal_reports == reports);
    assert(!strcmp(rt.status_state, "RECOVERY_STARTING") && status_reports == statuses);
    assert(g_startup_retries == retries && g_startup_errno == error);
    assert(!memcmp(&g_startup_fault, &startup, sizeof startup));
    assert(permanent_disable_sample_runtime(&rt, clock_ms, NULL) == CP_VALID);
    assert(!rt.disable_error);
    permanent_startup_ready(&rt, clock_ms);
    assert(journal_reports == reports);

    /* A first-start progress entry must not be completed by a later client,
     * even if its old phase was still RETRY when the first leg was admitted. */
    g_startup_fault.stage = REC_FAULT_STARTUP_RETRY;
    startup = g_startup_fault;
    permanent_startup_ready(&rt, clock_ms);
    assert(journal_reports == reports && !memcmp(&journal, &prior, sizeof prior));
    assert(!memcmp(&rt.fault_record, &prior, sizeof prior));
    assert(!memcmp(&g_startup_fault, &startup, sizeof startup));
    permanent_startup_note(&rt, REC_STARTUP_SPAWN, EAGAIN, REC_FAULT_STARTUP_RETRY, clock_ms);
    assert(journal_reports == reports && !memcmp(&rt.fault_record, &prior, sizeof prior));
    assert(!memcmp(&g_startup_fault, &startup, sizeof startup));
    puts("PASS successor command zero preserves prior admitted fault and startup provenance during unavailable/valid observations");
}

static void test_terminal_guards(void)
{
    struct permanent_runtime rt = reset();
    disabled_at = clock_ms;
    assert(!permanent_startup_client(&rt));
    assert(!map_calls && !intent_calls && !spawn_calls);
    rt = reset();
    spawn_fail = 100;
    disabled_at = clock_ms + 1000;
    assert(!permanent_startup_client(&rt));
    assert(spawn_calls == 1 && intent_calls == 1 && !child_live);
    rt = reset();
    cm_refused = 1;
    assert(!permanent_startup_client(&rt));
    assert(cm_calls == 1 && !intent_calls && !spawn_calls);
    assert(journal.stage == REC_FAULT_STARTUP_BLOCKED && journal.origin_control == REC_STARTUP_CM_REFUSED);
    rt = reset();
    intent_refused = 1;
    assert(!permanent_startup_client(&rt));
    assert(intent_calls == 1 && !spawn_calls);
    assert(journal.stage == REC_FAULT_STARTUP_BLOCKED && journal.origin_control == REC_STARTUP_SPAWN_INTENT);
    rt = reset();
    spawn_fail = 2;
    clock_failed = 1;
    assert(!permanent_startup_client(&rt));
    assert(intent_calls == 1 && spawn_calls == 1 && !child_live);
    assert(journal.stage == REC_FAULT_STARTUP_BLOCKED && journal.origin_control == REC_STARTUP_CLOCK);
    puts("PASS explicit disable before and during retry, uncertain CM/intent and failed clock wait block startup");
}

int main(void)
{
    test_late_start();
    test_repeated_spawn();
    test_successor_preserves_session_fault();
    test_terminal_guards();
    return 0;
}
