/* Compile controller decisions against substituted identity observations,
 * clock values, and startup cleanup boundaries. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "cm_owner_native.h"
#include "control_probe.h"
#include "permanent_control.h"
#include "recovery_fault_writer.h"
#include "process_identity.h"
#include "r14_focus_posix.h"
#include "tx_executor.h"

struct tx_executor { unsigned can_stop; };
struct permanent_runtime {
    unsigned disable_sample, disable_known;
    unsigned disable_waiting, disable_wait_started, control_reason;
    struct aa_perm_value command;
    unsigned carplay_pid, carplay_identity_wait_at;
    uint64_t carplay_start;
    unsigned stopping;
    struct recovery_fault_record fault_record;
    struct tx_executor *executor;
    struct r14_focus_mapping focus;
};

static enum process_identity_result observation;
static unsigned faults, fault_at, identity_reads;
static unsigned revocations, control_logs;

static void log_line(const char *event, unsigned generation, const char *field, unsigned value)
{
    assert(event && generation && field);
    (void)value;
    ++control_logs;
}

static void permanent_revoke(struct permanent_runtime *rt, unsigned now)
{
    (void)now;
    ++revocations;
    rt->command.state |= AA_PERM_REVOKE;
}

static enum process_identity_result permanent_identity_check(const struct permanent_runtime *rt,
    enum control_probe_kind kind, uint32_t pid, uint64_t start)
{
    assert(kind==CP_ID_READY && pid==407 && start==UINT64_C(0x1234567887654321));
    assert(rt->carplay_pid==pid && rt->carplay_start==start);
    ++identity_reads;
    return observation;
}

static void permanent_media_fault(struct permanent_runtime *rt, unsigned reason,
                                  unsigned fault, unsigned now)
{
    assert(rt->carplay_pid==407);
    assert(reason==AA_RING_REASON_WRITER_LOST && fault==AA_PERM_FAULT_OWNER);
    ++faults;
    fault_at=now;
}

static struct aa_perm_page control;
static struct aa_perm_mapping g_perm_map;
static struct tx_executor executor;
static unsigned cm_busy_steps, cm_steps, cm_stopped, control_stops, selection_stops, sleeps, sleep_fails;
static unsigned sessions_closed, focus_closed, page_closed, writer_stopped;
static const char *status;

void control_probe_stop(void) { ++control_stops; }
static void cp_selection_stop(void) { ++selection_stops; }
int tx_executor_stop(struct tx_executor *current)
{
    assert(current==&executor && control_stops==1 && selection_stops==1 && !cm_steps);
    return current->can_stop;
}
static enum cmown_result cm_runtime_stop(void)
{
    assert(g_perm_map.page==&control && !sessions_closed && !focus_closed && !page_closed);
    if (++cm_steps<=cm_busy_steps) return CMOWN_BUSY;
    cm_stopped=1;
    return CMOWN_DONE;
}
static int ms_sleep(unsigned delay)
{
    assert(delay==AA_PERM_TICK_MS && g_perm_map.page==&control && !cm_stopped);
    assert(status && !strcmp(status,"SHUTDOWN_CM_WAIT"));
    assert(!sessions_closed && !focus_closed && !page_closed && !writer_stopped);
    ++sleeps;
    return sleep_fails?-1:0;
}
static void permanent_status(struct permanent_runtime *rt, const char *name)
{
    assert(rt->stopping);
    status=name;
}
static void session_end(void)
{
    assert(cm_stopped && !sessions_closed && !focus_closed && !page_closed);
    ++sessions_closed;
}
void r14_focus_close(struct r14_focus_mapping *focus)
{
    assert(focus && sessions_closed==1 && !focus_closed && !page_closed);
    ++focus_closed;
}
static const char *ppath(const char *file) { return file; }
void aa_perm_close(struct aa_perm_mapping *map, const char *path)
{
    assert(map==&g_perm_map && map->page==&control && !strcmp(path,AA_PERM_PAGE_FILE));
    assert(sessions_closed==1 && focus_closed==1 && !page_closed);
    map->page=0;
    ++page_closed;
}
void recovery_fault_writer_stop(void)
{
    assert(!writer_stopped);
    ++writer_stopped;
}

#include "control_admission_runtime.inc"

static void test_disable_freshness(void)
{
    struct permanent_runtime rt={0};
    assert(!permanent_disable_fresh(&rt,CP_PENDING,UINT32_MAX,100));
    assert(permanent_disable_fresh(&rt,CP_VALID,90,100));
    assert(rt.disable_sample==10);
    assert(permanent_disable_fresh(&rt,CP_PENDING,0,105));
    assert(permanent_disable_fresh(&rt,CP_PENDING,UINT32_MAX,110));
    assert(!permanent_disable_fresh(&rt,CP_PENDING,0,111));
    assert(rt.disable_sample==10);

    assert(permanent_disable_fresh(&rt,CP_VALID,0,120));
    assert(!permanent_disable_fresh(&rt,CP_INVALID,UINT32_MAX,121));
    assert(!permanent_disable_fresh(&rt,CP_PENDING,UINT32_MAX,122));
    assert(permanent_disable_fresh(&rt,CP_VALID,0,123));
    assert(!permanent_disable_fresh(&rt,CP_UNAVAILABLE,UINT32_MAX,124));
    assert(!permanent_disable_fresh(&rt,CP_PENDING,UINT32_MAX,125));
    assert(permanent_disable_fresh(&rt,CP_VALID,0,126));

    rt=(struct permanent_runtime){0};
    assert(permanent_disable_fresh(&rt,CP_VALID,90,UINT32_MAX-5));
    assert(permanent_disable_fresh(&rt,CP_PENDING,UINT32_MAX,4));
    assert(!permanent_disable_fresh(&rt,CP_PENDING,UINT32_MAX,5));
    assert(rt.disable_sample==UINT32_MAX-95);
    puts("PASS disable age, no renewal on PENDING, revocation on INVALID, wrap");
}

static void test_active_disable_wait(void)
{
    /* The decision is source-independent: retain AA, CarPlay and slate
     * routes through brief and long I/O waits, without granting fresh TX. */
    for (unsigned source=0; source<3; ++source) {
        struct permanent_runtime rt={0};
        rt.command=(struct aa_perm_value){.generation=source+1,.state=AA_PERM_ROUTE};
        unsigned before=revocations, logs=control_logs;
        assert(!permanent_disable_active(&rt,CP_PENDING,UINT32_MAX,1000,0));
        assert(!rt.disable_known && revocations==before);
        assert(permanent_disable_active(&rt,CP_VALID,0,1000,0));
        for (unsigned elapsed=20; elapsed<=5000; elapsed+=20) {
            assert(permanent_disable_active(&rt,CP_PENDING,UINT32_MAX,1000+elapsed,1));
            assert(rt.command.generation==source+1 && rt.command.state==AA_PERM_ROUTE);
            assert(permanent_route_flags(&rt,1,1)==AA_PERM_ROUTE);
            assert(revocations==before && rt.disable_sample==1000);
        }
        assert(rt.disable_waiting && control_logs==logs+1);
        assert(!permanent_disable_fresh(&rt,CP_PENDING,UINT32_MAX,6000));
        assert(!permanent_disable_active(&rt,CP_PENDING,UINT32_MAX,6000,0));
        assert(permanent_disable_active(&rt,CP_VALID,0,6001,1));
        assert(!rt.disable_waiting && !rt.control_reason && revocations==before);
        assert(!permanent_disable_active(&rt,CP_INVALID,UINT32_MAX,6002,1));
        assert(rt.command.state==(AA_PERM_ROUTE|AA_PERM_REVOKE));
        assert(revocations==before+1 && rt.stopping && !rt.control_reason);
        assert(permanent_route_flags(&rt,0,1)==(AA_PERM_ROUTE|AA_PERM_REVOKE|AA_PERM_SHUTDOWN));
        assert(!(permanent_route_flags(&rt,0,0)&AA_PERM_ROUTE));
        assert(permanent_route_flags(&rt,0,1)&AA_PERM_ROUTE);
        rt.command.generation=0;
        assert(!(permanent_route_flags(&rt,0,1)&AA_PERM_ROUTE));
        rt.command.generation=source+1;
        assert(!permanent_disable_active(&rt,CP_INVALID,UINT32_MAX,6003,1));
        assert(revocations==before+1);
    }
    puts("PASS AA/CarPlay/slate keep route through 5s pending; new admission waits; confirmed rejection revokes once");
    for (unsigned source=0; source<3; ++source) {
        struct permanent_runtime rt={0};
        rt.command=(struct aa_perm_value){.generation=source+1,.state=AA_PERM_ROUTE};
        unsigned before=revocations;
        assert(permanent_disable_active(&rt,CP_VALID,0,1000,1));
        assert(!permanent_disable_active(&rt,CP_UNAVAILABLE,UINT32_MAX,1001,1));
        assert(rt.command.state==(AA_PERM_ROUTE|AA_PERM_REVOKE));
        assert(!rt.stopping && rt.control_reason==REC_CONTROL_IO_UNAVAILABLE);
        assert(permanent_route_flags(&rt,0,1)==(AA_PERM_ROUTE|AA_PERM_REVOKE));
        assert(!permanent_disable_active(&rt,CP_UNAVAILABLE,UINT32_MAX,1002,1));
        assert(revocations==before+1 && !rt.stopping);
        /* Substituted CLEAN completion: no admission until fresh checks, then
         * the existing controller can negotiate another generation. */
        rt.command=(struct aa_perm_value){.generation=source+1,.state=0};
        assert(!permanent_disable_active(&rt,CP_UNAVAILABLE,UINT32_MAX,600000,0));
        assert(!rt.stopping && !permanent_route_flags(&rt,0,1));
        assert(permanent_disable_active(&rt,CP_VALID,0,600001,0));
        assert(permanent_route_flags(&rt,1,1)==AA_PERM_ROUTE);
        assert(!rt.stopping);
        assert(!permanent_disable_active(&rt,CP_INVALID,UINT32_MAX,600002,0));
        assert(rt.stopping);
        rt.stopping=0;
        rt.command.state=AA_PERM_REVOKE;
        assert(!permanent_disable_active(&rt,CP_INVALID,UINT32_MAX,600003,1));
        assert(rt.stopping);
    }
    puts("PASS AA/CarPlay/slate unavailable revokes current leg once, preserves cleanup, then readmits; explicit stop latched");
}

static void test_carplay_identity(void)
{
    struct permanent_runtime rt={.carplay_pid=407,.carplay_start=UINT64_C(0x1234567887654321)};
    unsigned began=10000;
    observation=PROCESS_UNKNOWN;
    for (unsigned elapsed=0;elapsed<AA_PERM_TTL_MS;elapsed+=179) {
        assert(!permanent_carplay_identity_ready(&rt,began+elapsed));
        assert(rt.carplay_identity_wait_at==began && !faults);
    }
    assert(!permanent_carplay_identity_ready(&rt,began+AA_PERM_TTL_MS-1));
    assert(!faults);

    observation=PROCESS_LIVE_SAME;
    assert(permanent_carplay_identity_ready(&rt,began+AA_PERM_TTL_MS-1));
    assert(!rt.carplay_identity_wait_at && !faults);
    began+=AA_PERM_TTL_MS;
    observation=PROCESS_UNKNOWN;
    assert(!permanent_carplay_identity_ready(&rt,began));
    assert(!permanent_carplay_identity_ready(&rt,began+AA_PERM_TTL_MS-1));
    assert(!faults);
    assert(!permanent_carplay_identity_ready(&rt,began+AA_PERM_TTL_MS));
    assert(faults==1 && fault_at==began+AA_PERM_TTL_MS);

    observation=PROCESS_DEAD;
    assert(!permanent_carplay_identity_ready(&rt,began+AA_PERM_TTL_MS+1));
    assert(faults==2 && !rt.carplay_identity_wait_at);
    observation=PROCESS_REUSED;
    assert(!permanent_carplay_identity_ready(&rt,began+AA_PERM_TTL_MS+2));
    assert(faults==3 && !rt.carplay_identity_wait_at && identity_reads>=10);
    puts("PASS CarPlay unknown withholds media, live clears wait, dead and reused fault immediately");
}

static struct permanent_runtime startup_fixture(void)
{
    g_perm_map.page=&control;
    executor.can_stop=1;
    cm_busy_steps=cm_steps=cm_stopped=control_stops=selection_stops=sleeps=sleep_fails=0;
    sessions_closed=focus_closed=page_closed=writer_stopped=0;
    status=0;
    return (struct permanent_runtime){.executor=&executor};
}

static void test_startup_cleanup(void)
{
    struct permanent_runtime rt=startup_fixture();
    cm_busy_steps=2;
    assert(permanent_startup_cleanup(&rt)==0 && rt.stopping && !rt.executor);
    assert(cm_steps==3 && sleeps==2 && cm_stopped && writer_stopped);
    assert(sessions_closed==1 && focus_closed==1 && page_closed==1 && !g_perm_map.page);
    assert(!strcmp(status,"SHUTDOWN_CLEAN"));

    rt=startup_fixture();
    cm_busy_steps=sleep_fails=1;
    assert(permanent_startup_cleanup(&rt)==0 && rt.stopping && !rt.executor);
    assert(cm_steps==1 && sleeps==1 && !cm_stopped && writer_stopped);
    assert(!sessions_closed && !focus_closed && !page_closed && g_perm_map.page==&control);
    assert(!strcmp(status,"SHUTDOWN_CM_WAIT"));

    rt=startup_fixture();
    executor.can_stop=0;
    assert(permanent_startup_cleanup(&rt)==0 && rt.stopping && rt.executor==&executor);
    assert(!cm_steps && !sleeps && !sessions_closed && !page_closed && g_perm_map.page==&control);
    assert(!strcmp(status,"SHUTDOWN_PENDING"));
    puts("PASS startup retains mappings while CM or TX is pending; releases after DONE");
}

int main(void)
{
    test_disable_freshness();
    test_active_disable_wait();
    test_carplay_identity();
    test_startup_cleanup();
}
