#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bounded_ring.h"
#include "park_intent.h"
#include "nav_lease.h"
#include "permanent_control.h"
#include "process_identity.h"
#include "control_probe.h"
#include "ring_posix.h"
#include "qnx_open_flags.h"

enum { R16_SOURCE_AA = 2, R16_SOURCE_CARPLAY = 3,
       CP111_MOST_OUTPUT_SLOTS = 4, REC_CLEAN_ACCEPTED = 1 };
struct aa_ring { unsigned unused; };
#define CP111_MOST_OUTPUT_PATH "carplay"

struct permanent_manual_source {
    uint64_t start;
    uint32_t type, pid, generation, binding;
};
struct permanent_runtime {
    unsigned parked_since, park_write_at, last_manual_revision;
    uint64_t park_nonce, carplay_start, carplay_after_ns;
    char park_path[80], park_intent_path[80];
    unsigned opted_out, waiting_clean, quarantined, stopping, child_reaped, reset_stage, reset_ready;
    unsigned carplay_pid, carplay_bad_generation, carplay_hint_generation, carplay_after_generation;
    unsigned carplay_reopen_after, carplay_identity_wait_at;
    struct aa_perm_value command;
    struct { unsigned active, leg; } recovery;
    struct aa_ring_mapping input, carplay_output, output;
    struct permanent_manual_source manual_source;
};

static const uint64_t nonce = 0x1234, g_perm_boot = 42;
static const unsigned g_perm_pid = 200;
static const uint64_t g_perm_parent_start=1001;
static int endpoint_client_pid=201, route=1, child_same=1, g_clock_bad;
static unsigned clock_ms=1000, binding=11, park_writes, ready_ack_writes;
static struct aa_perm_page control;
static struct aa_perm_mapping g_perm_map={.page=&control}, perm_control={.page=&control};
static unsigned char ticket[AA_PARK_INTENT_BYTES], published[AA_PARK_BYTES], ack[AA_PARK_INTENT_BYTES];
static struct aa_ring rings[2];
static struct aa_ring_snapshot aa, cp;
static unsigned detached, aa_torn;
static enum process_identity_result cp_identity=PROCESS_LIVE_SAME;

static unsigned now_ms(void) { return clock_ms; }
static uint64_t permanent_tx_clock_ns(void) { return clock_ms * UINT64_C(1000000); }
static int permanent_route_owned(void) { return route; }
static int permanent_cleanup_confirmed(const struct permanent_runtime *rt)
{ return aa_perm_drain_proven(rt->command.state); }
static unsigned permanent_clean_freshness(const struct aa_perm_value *reply,unsigned now)
{ return aa_perm_fresh(now,reply->stamp_ms,AA_PERM_PARENT_TTL_MS) ? REC_CLEAN_ACCEPTED : 0; }
enum process_identity_result process_identity_check(uint32_t pid,uint64_t start)
{
    if(pid==(unsigned)endpoint_client_pid) {
        assert(start==7000);
        return child_same ? PROCESS_LIVE_SAME : PROCESS_REUSED;
    }
    assert(start==pid*100u);
    return cp_identity;
}
uint64_t process_identity_start(uint32_t pid)
{
    return pid==aa.producer_pid || pid==cp.producer_pid ? (uint64_t)pid * 100u : 0;
}
int aa_ring_producer_alive(unsigned pid) { return pid==(unsigned)endpoint_client_pid || process_identity_start(pid)!=0; }
/* Completed async identity observations are the boundary of this decision
 * fixture; the actual worker and delayed publication have their own tests. */
enum control_probe_state control_probe_identity(const struct control_probe_key *key,uint32_t now,uint64_t *observed)
{
    (void)now;
    assert(key->boot==g_perm_boot && key->parent_start==g_perm_parent_start && key->parent_pid==g_perm_pid);
    if(observed)*observed=0;
    if(!key->start) {
        uint64_t start=process_identity_start(key->pid);
        if(!start)return CP_PENDING;
        if(observed)*observed=start;
        return CP_VALID;
    }
    enum process_identity_result state=process_identity_check(key->pid,key->start);
    return state==PROCESS_LIVE_SAME?CP_VALID:state==PROCESS_UNKNOWN?CP_PENDING:CP_INVALID;
}
int aa_ring_snapshot(const struct aa_ring *ring,struct aa_ring_snapshot *out)
{
    if (!ring) return AA_RING_INVALID;
    assert(ring==&rings[0] || ring==&rings[1]);
    if (ring==&rings[0] && aa_torn) return AA_RING_RETRY;
    *out=ring==&rings[0] ? aa : cp;
    return AA_RING_OK;
}
uint32_t aa_ring_connection_read(const struct aa_ring *ring)
{ return ring==&rings[0] ? binding : 0; }
static int permanent_attach(struct aa_ring_mapping *mapping,const char *path,unsigned slots,unsigned max)
{
    assert(strcmp(path,"carplay")==0 && slots==CP111_MOST_OUTPUT_SLOTS && max==AA_RING_OUTPUT_PAYLOAD);
    mapping->ring=&rings[1];
    return 1;
}
void aa_ring_detach(struct aa_ring_mapping *mapping)
{
    assert(mapping->ring==&rings[1]);
    mapping->ring=NULL;
    ++detached;
}
static void log_line(const char *event,unsigned pid,const char *label,unsigned gen)
{ (void)event; (void)pid; (void)label; (void)gen; }
static enum aa_perm_gate permanent_android_source(const struct permanent_runtime *rt)
{
    return rt->input.ring && aa.state==AA_RING_ACTIVE ? AA_PERM_ALLOW : AA_PERM_DENY;
}
static enum aa_perm_gate aa_perm_media_current(struct aa_ring *ring,uint64_t boot,uint32_t pid,
                                                uint32_t gen,aa_perm_clock now,int (*alive)(unsigned))
{
    struct aa_ring_snapshot source;
    return aa_ring_snapshot(ring,&source)==AA_RING_OK && source.boot==boot &&
           source.producer_pid==pid && source.generation==gen && source.state==AA_RING_ACTIVE &&
           aa_perm_fresh(now(),source.heartbeat_ms,AA_PERM_TTL_MS) && alive(pid) ? AA_PERM_ALLOW : AA_PERM_DENY;
}
static int fake_open(const char *path,unsigned flags,...)
{
    if (strcmp(path,"park")==0) return 7;
    assert(strcmp(path,"intent")==0 && (flags&Q_NONBLOCK));
    return 8;
}
static int fake_close(int fd) { assert(fd==7 || fd==8); return 0; }
static long fake_write(int fd,const void *bytes,unsigned long n)
{
    assert(fd==7 && n==sizeof published);
    memcpy(published,bytes,n);
    ++park_writes;
    return n;
}
static long fake_read(int fd,void *bytes,unsigned long n)
{
    assert(fd==8 && n==sizeof ticket+1);
    memcpy(bytes,ticket,sizeof ticket);
    return sizeof ticket;
}
static int fake_unlink(const char *path) { (void)path; return 0; }

#define open fake_open
#define close fake_close
#define read fake_read
#define write fake_write
#define unlink fake_unlink
#include "park_runtime_test.inc"
#undef open
#undef close
#undef read
#undef write
#undef unlink

static unsigned nr_manual_cleaned,nr_manual_revision, nr_selection_withdrawn=1, nr_requested;
static uint64_t nr_manual_ack_at;
static unsigned g_admitted, perm_session_abort, perm_generation, perm_enabled=1, nr_command;
static const char *nr_park_intent_path="intent", *nr_park_ack_path="ack";
static struct { uint64_t nonce; unsigned token,flags,label,width; } nr_state = {0x1234,3,17,10,32};
static struct nav_lease ns_lease = {.token=3,.state=NAV_OWNED,.label=10,.width=32};
static void slog(const char *event,unsigned leg,const char *key,unsigned value)
{ (void)event; (void)leg; (void)key; (void)value; }
static void clear_own_go(void) {}
static int perm_wait_forward(void) { return 1; }
static enum aa_perm_gate perm_leg_command(void) { return AA_PERM_ALLOW; }
static uint64_t monotonic_ms(void) { return clock_ms; }
static size_t nav_ram_read(const char *path,unsigned char *bytes,size_t n)
{
    assert(strcmp(path,"intent")==0 && n==sizeof ticket);
    memcpy(bytes,ticket,n);
    return n;
}
static int nav_ram_write(const char *path,const unsigned char *bytes,size_t n)
{
    assert(strcmp(path,"ack")==0 && n==sizeof ack);
    memcpy(ack,bytes,n);
    ++ready_ack_writes;
    return 1;
}
#include "park_client_test.inc"

static unsigned last_generation, empty_clean_generation, empty_clean_detail, clean_publications;
static int quarantine, retire_ready;
static struct aa_perm_value empty_reply;
static struct aa_perm_value empty_command;
static int perm_cleanup_route(void) { return route && (empty_command.state&AA_PERM_ROUTE); }
static void perm_publish(enum aa_perm_phase phase,unsigned detail)
{
    empty_reply=(struct aa_perm_value){perm_generation, phase, clock_ms, detail};
    ++clean_publications;
}
#include "park_empty_test.inc"

static void intent(unsigned leg,unsigned revision,unsigned selection,uint64_t at)
{
    aa_park_put32(ticket,UINT32_C(0x41504931));
    aa_park_put64(ticket+4,nonce);
    aa_park_put32(ticket+12,leg);
    aa_park_put32(ticket+16,revision);
    aa_park_put32(ticket+20,selection);
    aa_park_put64(ticket+24,at);
    aa_park_put32(ticket+32,0);
    aa_park_put32(ticket+36,aa_park_crc(ticket,36));
}

static struct permanent_runtime clean_runtime(void)
{
    struct permanent_runtime rt = {
        .park_nonce=nonce,.parked_since=900,.opted_out=1,.park_path="park",.park_intent_path="intent",
        .command={2,AA_PERM_ROUTE | AA_PERM_REVOKE | AA_PERM_TXDONE,950,0},
        .recovery={.leg=2},.input={.ring=&rings[0]}
    };
    control.magic=AA_PERM_MAGIC;
    control.version=AA_PERM_VERSION;
    control.bytes=sizeof control;
    control.boot_lo=(uint32_t)g_perm_boot;
    control.parent_pid=g_perm_pid;
    control.child_pid=(unsigned)endpoint_client_pid;
    control.child_start_lo=7000;
    aa_perm_write(&control.reply,(struct aa_perm_value){2,AA_PERM_CLEAN,950,AA_PERM_DETAIL_OPT_OUT});
    return rt;
}

static void test_parent(void)
{
    struct permanent_runtime rt=clean_runtime();
    struct aa_park_intent selected={0};
    struct permanent_manual_source first, second;
    intent(2,7,3,950);
    rt.waiting_clean=1;
    permanent_park_publish(&rt,clock_ms);
    assert(!park_writes && !permanent_park_ticket(&rt,&selected));
    rt.waiting_clean=0;
    permanent_park_publish(&rt,clock_ms);
    assert(park_writes==1 && aa_park_u32(published)==UINT32_C(0x41504b31));
    assert(aa_park_u64(published+4)==nonce && aa_park_u32(published+12)==2);
    assert(aa_park_u64(published+16)==1000 && aa_park_crc(published,28)==aa_park_u32(published+28));
    assert(permanent_park_ticket(&rt,&selected) && selected.revision==7);

    rt.last_manual_revision=7;
    assert(!permanent_park_ticket(&rt,&selected));
    intent(2,8,3,910);
    assert(permanent_park_ticket(&rt,&selected));
    intent(2,9,0,910);
    assert(!permanent_park_ticket(&rt,&selected) && selected.revision==8);
    intent(1,9,3,910);
    assert(!permanent_park_ticket(&rt,&selected));
    intent(2,9,3,899);
    assert(!permanent_park_ticket(&rt,&selected));
    intent(2,9,3,950);
    clock_ms=2451;
    assert(!permanent_park_ticket(&rt,&selected));
    clock_ms=1000;
    ticket[37]^=1;
    assert(!permanent_park_ticket(&rt,&selected));
    intent(2,9,3,950);
    route=0;
    assert(!permanent_park_ticket(&rt,&selected));
    route=1;
    child_same=0;
    assert(!permanent_park_ticket(&rt,&selected));
    child_same=1;
    aa_perm_write(&control.reply,(struct aa_perm_value){2,AA_PERM_REVOKED,950,AA_PERM_DETAIL_OPT_OUT});
    assert(!permanent_park_ticket(&rt,&selected));
    aa_perm_write(&control.reply,(struct aa_perm_value){3,AA_PERM_CLEAN,950,AA_PERM_DETAIL_OPT_OUT});
    assert(!permanent_park_ticket(&rt,&selected));

    aa=(struct aa_ring_snapshot){.boot=42,.producer_pid=20,.generation=4,.state=AA_RING_ACTIVE,.heartbeat_ms=990};
    cp=(struct aa_ring_snapshot){.boot=42,.producer_pid=30,.generation=8,.state=AA_RING_ACTIVE,.heartbeat_ms=990};
    assert(permanent_manual_source(&rt,&first)==AA_PERM_ALLOW && first.type==R16_SOURCE_AA && first.binding==11);
    aa.state=AA_RING_REVOKED;
    assert(permanent_manual_source(&rt,&second)==AA_PERM_ALLOW && second.type==R16_SOURCE_CARPLAY && second.binding==0);
    assert(!permanent_manual_source_same(&first,&second));
    first=second;
    ++cp.generation;
    assert(permanent_manual_source(&rt,&second)==AA_PERM_ALLOW && !permanent_manual_source_same(&first,&second));
    cp.state=AA_RING_REVOKED;
    assert(permanent_manual_source(&rt,&first)==AA_PERM_DENY);
    aa_torn=1;
    rt.manual_source=second;
    assert(permanent_manual_continuity(&rt)==AA_PERM_DENY);
    cp.state=AA_RING_ACTIVE;
    assert(permanent_manual_continuity(&rt)==AA_PERM_RETRY);
    aa_torn=0;

    /* Unknown birth is not retirement. A reused PID on the old slot
     * needs a producer heartbeat after the proven retirement. */
    cp.state=AA_RING_ACTIVE;
    cp_identity=PROCESS_UNKNOWN;
    assert(permanent_manual_source(&rt,&second)==AA_PERM_RETRY && !detached);
    cp_identity=PROCESS_REUSED;
    assert(permanent_manual_source(&rt,&second)==AA_PERM_RETRY && detached==2);
    cp_identity=PROCESS_LIVE_SAME;
    clock_ms=1020;
    cp.heartbeat_ms=1010;
    ++cp.producer_pid;
    assert(permanent_manual_source(&rt,&second)==AA_PERM_ALLOW &&
           second.type==R16_SOURCE_CARPLAY && second.pid==31);
    assert(!rt.carplay_reopen_after);
    clock_ms=1000;
}

static void test_client(void)
{
    perm_generation=3;
    aa_perm_put(&control.park_cleaned_leg,2);
    aa_perm_put(&control.park_new_leg,3);
    aa_perm_put(&control.park_revision,7);
    intent(2,7,3,950);
    assert(!navram_manual_begin(1));
    assert(navram_manual_begin(2));
    assert(navram_manual_ack() && ready_ack_writes==1 && nr_selection_withdrawn);
    assert(aa_park_u32(ack)==UINT32_C(0x41504131) && aa_park_u64(ack+4)==nonce);
    assert(aa_park_u32(ack+12)==2 && aa_park_u32(ack+16)==3 && aa_park_u32(ack+20)==7);
    assert(aa_park_u32(ack+24)==3 && aa_park_u64(ack+28)==1000 && aa_park_crc(ack,36)==aa_park_u32(ack+36));
    clock_ms=1249;
    navram_manual_refresh();
    assert(ready_ack_writes==1);
    clock_ms=2800;
    intent(2,7,3,2800);
    assert(navram_manual_current());
    navram_manual_refresh(); /* Java missed the first, now-expired ACK. */
    assert(ready_ack_writes==2 && aa_park_u64(ack+28)==2800);
    nr_selection_withdrawn=0; nr_requested=1;
    clock_ms=3100;
    navram_manual_refresh();
    assert(ready_ack_writes==2);
    intent(2,8,0,3100);
    assert(!navram_manual_current() && perm_session_abort && nr_selection_withdrawn && !nr_requested);
    assert(!navram_manual_ack() && ready_ack_writes==2);

    /* A real user withdrawal before any MAP aborts owned negotiation
     * immediately. A different command or an unallocated leg cannot. */
    perm_session_abort=nr_selection_withdrawn=nr_requested=0;
    observe_user_withdraw(3,14);
    assert(!perm_session_abort && !nr_selection_withdrawn && !nr_command);
    observe_user_withdraw(0,15);
    assert(perm_session_abort && nr_selection_withdrawn && nr_command==15 && !nr_requested);
    perm_session_abort=nr_selection_withdrawn=0;
    observe_user_withdraw(255,16);
    assert(perm_session_abort && nr_selection_withdrawn && nr_command==16);
    ns_lease.state=NAV_IDLE;
    perm_session_abort=nr_selection_withdrawn=0;
    observe_user_withdraw(0,17);
    assert(!perm_session_abort && nr_selection_withdrawn && nr_command==17);
}

static void test_empty_return(void)
{
    last_generation=perm_generation=2;
    retire_ready=1;
    nr_selection_withdrawn=1;
    aa_perm_put(&control.park_cleaned_leg,2);
    aa_perm_put(&control.park_new_leg,3);
    aa_perm_put(&control.park_revision,7);
    empty_command=(struct aa_perm_value){3,AA_PERM_REVOKE | AA_PERM_TXDONE,clock_ms,0};
    observe_empty(empty_command);
    assert(last_generation==3 && !retire_ready && !clean_publications);
    empty_command.state|=AA_PERM_ROUTE;
    observe_empty(empty_command);
    assert(clean_publications==1 && empty_reply.generation==3 && empty_reply.state==AA_PERM_CLEAN);
    assert(empty_reply.detail==(21u|AA_PERM_DETAIL_OPT_OUT));
    ++clock_ms;
    observe_empty(empty_command);
    assert(clean_publications==2 && empty_reply.detail==(21u|AA_PERM_DETAIL_OPT_OUT));
    assert(empty_reply.stamp_ms==clock_ms);

    aa_perm_put(&control.park_cleaned_leg,3);
    aa_perm_put(&control.park_new_leg,4);
    aa_perm_put(&control.park_revision,8);
    empty_command.generation=4;
    observe_empty(empty_command);
    assert(clean_publications==3 && empty_reply.generation==4);
    assert(empty_reply.detail==(21u|AA_PERM_DETAIL_OPT_OUT));

    /* An old published ticket cannot label a newer ordinary empty leg. */
    empty_command.generation=5;
    observe_empty(empty_command);
    assert(clean_publications==4 && empty_reply.generation==5 && empty_reply.detail==21u);
    puts("PASS empty manual leg carries OPT_OUT through delayed and repeated CLEAN, no RETIRE_OK");
}

int main(void)
{
    test_parent();
    test_client();
    test_empty_return();
    puts("PASS manual return after CLEAN+OPT_OUT for AA and CarPlay, current ticket and cancel gates");
    return 0;
}
