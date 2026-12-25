/* Host contract of the production controller loop with native/procfs doubles.
 * The actual native implementation and original ABI require an ARM stand. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "cm_owner_native.h"
#include "cm_owner_posix.h"
#include "cm_owner_proc.h"
#include "permanent_control.h"

#define F(r,k) ((r).field[CMOC_F_##k])
static struct aa_perm_page control;
static struct aa_perm_mapping g_perm_map={.page=&control};
static uint64_t g_perm_boot=19,g_perm_parent_start=25;
static unsigned g_perm_pid=101;
static int endpoint_client_pid=102,direct_coid=12;
static struct {unsigned new_coid;} direct_binding={12};
struct permanent_runtime {
    struct aa_perm_value command;
    struct {int fd;} tx;
    struct {struct {int active;} prepared;} stream;
    unsigned tx_id, tx_attempted, tx_io_pending, tx_error;
};
static struct permanent_runtime controller;
static struct cmoc_record request;
static unsigned now=1000,epoch=1,resets,disarms,revokes,lease_observed;
static unsigned prepares, binds, services, closes;
static unsigned cancellations, cancel_busy, driver_busy, g_clock_bad;
static unsigned graph_cancellations, graph_detached, graph_released;
static unsigned allocated, allocation_released;
#define A_BUSY 0u
static unsigned rd32(unsigned address){assert(address==A_BUSY);return driver_busy;}
static int install_busy, prepare_busy, watch_busy, bind_busy, service_busy, close_busy, stop_busy;
static int service_reset_notice, service_remove_fault;
static unsigned now_ms(void){return now;}
static const char *ppath(const char *file){return file;}
static int permanent_route_owned(void){return 1;}
static void permanent_revoke(struct permanent_runtime *rt,unsigned ms)
{
    assert(rt==&controller&&ms==now);
    rt->command.state|=AA_PERM_REVOKE;
    ++revokes;
}
#include "cm_owner_runtime.inc"

static unsigned proc_failures, proc_attempts;
int cm_proc_start(void)
{
    ++proc_attempts;
    if (proc_failures) { --proc_failures; return 0; }
    return 1;
}
void cm_proc_stop(void){}
enum cm_proc_state cm_proc_poll(const struct cm_proc_key *key,uint32_t ms)
{
    assert(key->generation==controller.command.generation&&ms==now);
    return CM_PROC_VALID;
}
enum cmown_result cmown_install(const struct cmown_diag_io *diagnostics)
{assert(!diagnostics);return install_busy?CMOWN_BUSY:CMOWN_DONE;}
int cmown_installed(void){return 1;}
enum cmown_result cmown_deactivate(void){return stop_busy?CMOWN_BUSY:CMOWN_DONE;}
enum cmown_result cmown_prepare(uint32_t *value)
{
    if(prepare_busy)return CMOWN_BUSY;
    ++prepares;*value=epoch;return CMOWN_DONE;
}
enum cmown_result cmown_watch(const struct cmoc_record *id,uint32_t armed,uint32_t slots)
{
    assert(F(*id,INSTANCE)==14 && slots==0x1514130eu && armed==epoch);
    return watch_busy?CMOWN_BUSY:CMOWN_DONE;
}
enum cmown_result cmown_disarm(const struct cmoc_record *id)
{
    assert(!F(*id,HANDLE));
    ++disarms;
    return CMOWN_DONE;
}
enum cmown_result cmown_cancel_empty(const struct cmoc_record *id,
                                    uint32_t expected_epoch, int armed)
{
    assert(!F(*id,HANDLE)&&expected_epoch==epoch&&armed);
    if(cancel_busy)return CMOWN_BUSY;
    ++cancellations;
    return CMOWN_DONE;
}
enum cmown_result cmown_cancel_allocation(const struct cmoc_record *id,uint32_t handle,
                                         struct cmoc_record *out)
{
    assert(!F(*id,HANDLE)&&F(*id,OWNER_EPOCH)==epoch);
    if(!allocated)return CMOWN_WAITING;
    if(handle!=UINT32_MAX && handle!=4)return CMOWN_REFUSED;
    F(*out,HANDLE)=4;F(*out,LABEL)=0xaf;F(*out,WIDTH)=32;
    return handle==UINT32_MAX ? CMOWN_NOTICE : allocation_released ? CMOWN_DONE : CMOWN_WAITING;
}
enum cmown_result cmown_cancel_graph(const struct cmoc_record *id,int submitted,int acked,
                                    unsigned *permission)
{
    assert(F(*id,HANDLE)==4&&!acked);
    if(!submitted){
        if(!graph_detached && F(*id,CM_PHASE)==4u)return CMOWN_WAITING;
        *permission=graph_detached ? CMOC_STATE_CANCEL_RELEASE : CMOC_STATE_CANCEL_REMOVE;
        return CMOWN_NOTICE;
    }
    if(!graph_released)return CMOWN_WAITING;
    ++graph_cancellations;
    return CMOWN_DONE;
}
enum cmown_result cmown_refresh(const struct cmoc_record *id,struct cmoc_record *out)
{
    if(!resets)return CMOWN_DONE;
    F(*out,OWNER_EPOCH)=epoch;
    F(*out,RESET_EPOCH)=epoch+resets;
    F(*out,RESET_SERIAL)=resets;
    F(*out,ALLOC_VERSION)=9;
    F(*out,FLAGS)=0;
    F(*out,STATE)=CMOC_STATE_RESET_WAIT;
    if(F(*id,RESET_SERIAL)==resets && F(*id,ACTION)==CMOC_ACTION_RECONCILE && lease_observed){
        F(*out,FLAGS)=CMOC_VALID|CMOC_SOURCE_RETIRED|CMOC_NATIVE_RELEASE;
        F(*out,STATE)=CMOC_STATE_RESET_CLEAR;
    }
    return CMOWN_NOTICE;
}
enum cmown_result cmown_bind(const struct cmoc_record *id)
{
    assert(F(*id,HANDLE)==4);
    if(bind_busy)return CMOWN_BUSY;
    ++binds;
    return CMOWN_DONE;
}
enum cmown_result cmown_service(const struct cmoc_record *id,int ack,struct cmoc_record *out)
{
    assert(cmoc_identity_same(id,&cm_runtime.graph));
    if(service_busy)return CMOWN_BUSY;
    ++services;
    if(service_reset_notice){
        assert(ack);
        F(*out,STATE)=CMOC_STATE_RESET_WAIT;
        F(*out,RESET_SERIAL)=1;
        F(*out,RESET_EPOCH)=epoch+1u;
        return CMOWN_DONE;
    }
    if(service_remove_fault){
        F(*out,STATE)=CMOC_STATE_FAULT;
        F(*out,ERROR)=CMOC_ERROR_OPERATION;
        return CMOWN_DONE;
    }
    F(*out,STATE)=ack?CMOC_STATE_CM_RETIRED:CMOC_STATE_BOUND;
    F(*out,FLAGS)=ack?CMOC_GRAPH|CMOC_VALID|CMOC_SOURCE_RETIRED|CMOC_RELEASE_CONFIRMED:CMOC_GRAPH|CMOC_VALID;
    return CMOWN_DONE;
}
enum cmown_result cmown_close(const struct cmoc_record *id)
{
    assert(cmoc_identity_same(id,&cm_runtime.graph));
    if(close_busy)return CMOWN_BUSY;
    ++closes;
    return CMOWN_DONE;
}

static struct cmoc_record exchange(unsigned age)
{
    struct cmoc_record response;
    now+=AA_PERM_TICK_MS;
    F(request,STAMP_MS)=now-age;
    assert(cmoc_lane_write(&cm_runtime.map.page->request,&request));
    cm_runtime_tick(&controller,now_ms());
    assert(cmoc_lane_read(&cm_runtime.map.page->response,&response));
    return response;
}
static void prepare_request(unsigned generation)
{
    controller.command=(struct aa_perm_value){.generation=generation,.state=AA_PERM_ROUTE};
    request=(struct cmoc_record){0};
    F(request,SERIAL)=generation*8;
    F(request,BOOT_LO)=g_perm_boot;
    F(request,PARENT_PID)=g_perm_pid;
    F(request,PARENT_START_LO)=g_perm_parent_start;
    F(request,CHILD_PID)=endpoint_client_pid;
    F(request,CHILD_START_LO)=control.child_start_lo;
    F(request,GENERATION)=F(request,TOKEN)=F(request,ALLOC_WORD)=generation;
    F(request,CONTEXT)=123;
    F(request,INSTANCE)=14;
    F(request,ACTION)=CMOC_ACTION_BIND;
    F(request,FLAGS)=CMOC_PREPARE;
    static const unsigned tags[]={0xcd01,0x3f0ff,0x30301,0x3d601};
    for(unsigned i=0;i<4;i++)release_write(&control.mutation[MUT_REG_CD+i],
        (struct release_record){.context=123,.generation=generation,.function=0xf00,
           .tag=tags[i],.state=ACKED,.result=i?18+i:14});
}
static void prepare(unsigned generation)
{
    prepare_request(generation);
    struct cmoc_record reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_BOUND&&F(reply,OWNER_EPOCH)==epoch);
}
static void disarm(unsigned owner_epoch)
{
    controller.command.state|=AA_PERM_REVOKE|AA_PERM_TXDONE;
    F(request,ACTION)=CMOC_ACTION_DISARM;
    F(request,OWNER_EPOCH)=owner_epoch;
    ++F(request,SERIAL);
    unsigned before=disarms;
    struct cmoc_record reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_DISARMED&&disarms==before+1);
    now+=CMOC_TTL_MS+1;
    struct cmoc_record stale=exchange(CMOC_TTL_MS+1);
    assert(F(stale,STAMP_MS)==F(reply,STAMP_MS)&&!cm_runtime.failed);
    ++F(request,SERIAL);
    reply=exchange(0);
    assert(F(reply,SERIAL)==F(request,SERIAL)&&F(reply,STATE)==CMOC_STATE_DISARMED);
    assert(disarms==before+1&&!cm_runtime.failed);
}

static void check_service_freshness(unsigned loop_now, unsigned stamp, int fresh)
{
    unsigned calls=services, revoked=revokes;
    struct cmoc_record before, after;
    assert(cmoc_lane_read(&cm_runtime.map.page->response,&before));
    F(request,STAMP_MS)=stamp;
    assert(cmoc_lane_write(&cm_runtime.map.page->request,&request));
    cm_runtime_tick(&controller,loop_now);
    assert(cmoc_lane_read(&cm_runtime.map.page->response,&after));
    if(fresh){
        assert(F(after,STAMP_MS)==now && F(after,SERIAL)==F(request,SERIAL));
        assert(F(after,STATE)==CMOC_STATE_BOUND && services==calls+1 && revokes==revoked);
        assert(controller.command.state==AA_PERM_ROUTE);
    }else{
        assert(F(after,STAMP_MS)==F(before,STAMP_MS) && services==calls && revokes==revoked+1);
        assert(controller.command.state==(AA_PERM_ROUTE|AA_PERM_REVOKE));
        controller.command.state=AA_PERM_ROUTE;
    }
}

static void test_service_freshness(void)
{
    F(request,ACTION)=CMOC_ACTION_SERVICE;
    ++F(request,SERIAL);
    now+=AA_PERM_TICK_MS+1;
    check_service_freshness(now-1,now,1); /* Published on the tick after loop sampling. */
    now+=AA_PERM_TICK_MS;
    check_service_freshness(now,now-CMOC_TTL_MS-1,0);
    now+=AA_PERM_TICK_MS;
    check_service_freshness(now,now+1,0); /* Truly newer than the post-read clock. */
    now=UINT32_MAX-2;
    check_service_freshness(now,now,1);
    now=AA_PERM_TICK_MS-2;
    check_service_freshness(now,UINT32_MAX-1,1);
    puts("PASS CM post-read clock: intervening publication, stale and future requests, wrap");
}

static void close_after_clean(unsigned generation)
{
    prepare(generation);
    release_write(&control.mutation[MUT_ALLOCATE], (struct release_record){
        .generation=generation,.context=123,.function=0xf0a,.tag=generation,
        .resource=14<<16,.endpoint=0xffff0000u,.state=ACKED});
    F(request,OWNER_EPOCH)=epoch;
    F(request,FLAGS)=CMOC_GRAPH;
    F(request,HANDLE)=4;F(request,WIDTH)=32;F(request,LABEL)=0xaf;
    F(request,CM_BUILD_TAG)=3;F(request,CM_REMOVE_TAG)=0x8003;
    ++F(request,SERIAL);
    bind_busy=1;
    struct cmoc_record waiting=exchange(0);
    assert(F(waiting,SERIAL)<F(request,SERIAL)&&!binds);
    bind_busy=0;service_busy=1;
    waiting=exchange(0);
    assert(F(waiting,SERIAL)<F(request,SERIAL)&&binds==1&&!services&&cm_runtime_close_pending());
    service_busy=0;
    struct cmoc_record reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_BOUND&&binds==1&&services==1);
    test_service_freshness();
    unsigned serviced=services;
    F(request,ACTION)=CMOC_ACTION_RELEASED;
    F(request,FLAGS)=CMOC_GRAPH|CMOC_OWN_REMOVE|CMOC_REMOVE_SEEN;
    F(request,EVENT_SERIAL)=19;F(request,SLOT)=1;
    F(request,SOURCE_INDEX)=2;F(request,SINK_INDEX)=3;
    F(request,OP_REQUESTER)=0x100;F(request,OP_TAG)=0x8003;
    F(request,CM_PHASE)=5;
    ++F(request,SERIAL);
    release_write(&control.mutation[MUT_RELEASE], (struct release_record){
        .generation=generation,.context=123,.function=0xf0b,.tag=generation,
        .resource=(14<<16)|4,.endpoint=0xffff0000u,.state=ACKED});
    service_busy=1;
    waiting=exchange(0);
    assert(F(waiting,SERIAL)<F(request,SERIAL)&&services==serviced);
    service_busy=0;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CM_RETIRED&&cm_runtime.retired);

    controller.command.state|=AA_PERM_REVOKE|AA_PERM_TXDONE|AA_PERM_SHUTDOWN;
    struct aa_perm_value clean={.generation=generation,.state=AA_PERM_CLEAN,
        .stamp_ms=now,.detail=AA_PERM_DETAIL_OPT_OUT};
    aa_perm_write(&control.reply,clean);
    service_reset_notice=1; /* CLEAN already published using the preceding retirement. */
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_WAIT&&cm_runtime.reset_active&&cm_runtime.retired);
    service_reset_notice=0;
    F(request,ACTION)=CMOC_ACTION_CLOSE;
    ++F(request,SERIAL);
    unsigned drained=controller.command.state;
    controller.command.state=(drained&~AA_PERM_TXDONE)|AA_PERM_TX_UNKNOWN;
    waiting=exchange(0);
    assert(F(waiting,SERIAL)==F(reply,SERIAL)&&!cm_runtime.failed&&closes==0);
    controller.command.state=drained;
    close_busy=1;
    for(unsigned elapsed=0;elapsed<10000;elapsed+=AA_PERM_TICK_MS) {
        waiting=exchange(0);
        assert(F(waiting,SERIAL)==F(reply,SERIAL)&&F(waiting,STAMP_MS)==F(reply,STAMP_MS));
        assert(!cm_runtime.failed&&cm_runtime_close_pending()&&closes==0);
        assert(cm_runtime_next_child_prepare(1)==CMOWN_BUSY);
    }
    close_busy=0;
    waiting=exchange(10000); /* The one-shot request would have expired. */
    assert(F(waiting,SERIAL)==F(reply,SERIAL)&&!closes);
    reply=exchange(0); /* Client refreshes the same request, without a new serial. */
    assert(F(reply,STATE)==CMOC_STATE_NONE&&F(reply,SERIAL)==F(request,SERIAL));
    assert(!cm_runtime.failed&&!cm_runtime_close_pending()&&!cm_runtime.reset_active&&closes==1);
    now+=10000;
    waiting=exchange(0);
    assert(F(waiting,STAMP_MS)==F(reply,STAMP_MS)&&closes==1);
    assert(control.reply.detail&AA_PERM_DETAIL_OPT_OUT);

    prepare_busy=1;
    assert(cm_runtime_next_child_prepare(1)==CMOWN_BUSY);
    assert(cm_runtime.map.page->response.sequence);
    prepare_busy=0;
    unsigned before=prepares;
    assert(cm_runtime_next_child_prepare(1)==CMOWN_DONE);
    assert(cm_runtime_next_child_prepare(1)==CMOWN_DONE);
    assert(prepares==before+1&&cm_runtime.map.page->response.sequence);
    cm_runtime_next_child_commit();
    assert(!cm_runtime.map.page->request.sequence&&!cm_runtime.map.page->response.sequence);
    puts("PASS CM BIND/RELEASED resume; CLOSE after 10 s BUSY, SHUTDOWN and OPT_OUT; staged child handoff");
}

static void test_cancel_empty(void)
{
    memset(&cm_runtime,0,sizeof cm_runtime);
    resets=0;
    assert(cm_runtime_start()==CMOWN_DONE);
    prepare(10);
    F(request,ACTION)=CMOC_ACTION_CANCEL_OWN;
    F(request,OWNER_EPOCH)=epoch;
    ++F(request,SERIAL);
    controller.tx.fd=-1;
    controller.tx_id=20;
    controller.tx_attempted=1;
    controller.command.state|=AA_PERM_REVOKE|AA_PERM_TXDONE|AA_PERM_TX_UNKNOWN|AA_PERM_CANCEL_OWN;
    control.tx_drained_generation=10;
    control.tx_drained_id=20;
    struct cmoc_record reply=exchange(0);
    assert(F(reply,SERIAL)<F(request,SERIAL)&&!cancellations);
    controller.command.state&=~AA_PERM_TX_UNKNOWN;
    driver_busy=1;
    reply=exchange(0);
    assert(F(reply,SERIAL)<F(request,SERIAL)&&!cancellations);
    driver_busy=0;
    controller.tx.fd=3;
    reply=exchange(0);
    assert(F(reply,SERIAL)<F(request,SERIAL)&&!cancellations);
    controller.tx.fd=-1;
    cm_runtime.failed=CMOC_ERROR_OPERATION;
    cancel_busy=1;
    reply=exchange(0);
    assert(F(reply,SERIAL)<F(request,SERIAL)&&!cancellations&&cm_runtime_close_pending());
    cancel_busy=0;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCELLED_EMPTY&&cancellations==1);
    assert(F(reply,FLAGS)==(CMOC_VALID|CMOC_PREPARE)&&!cm_runtime.failed&&!cm_runtime_close_pending());
    assert(cm_runtime_cancel_confirmed(10)&&!cm_runtime_cancel_confirmed(9));
    ++F(request,SERIAL);
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCELLED_EMPTY&&cancellations==1);
    prepare(11);
    assert(cm_runtime_close_pending());
    assert(cm_runtime_stop()==CMOWN_DONE);
    puts("PASS CM empty cancellation waits for TX drain, retries and starts a fresh PREPARE");
}

static void test_cancel_graph(unsigned generation,unsigned phase)
{
    memset(&cm_runtime,0,sizeof cm_runtime);
    graph_cancellations=graph_detached=graph_released=0;
    assert(cm_runtime_start()==CMOWN_DONE);
    prepare(generation);
    release_write(&control.mutation[MUT_ALLOCATE], (struct release_record){
        .generation=generation,.context=123,.function=0xf0a,.tag=generation,.resource=14<<16,
        .endpoint=0xffff0000u,.state=ACKED});
    F(request,OWNER_EPOCH)=epoch;
    F(request,FLAGS)=CMOC_GRAPH;
    F(request,HANDLE)=4;F(request,WIDTH)=32;F(request,LABEL)=0xaf;
    F(request,CM_BUILD_TAG)=3;F(request,CM_REMOVE_TAG)=0x8003;
    F(request,CM_PHASE)=2;
    ++F(request,SERIAL);
    struct cmoc_record reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_BOUND);

    if(phase==4u) {
        F(request,ACTION)=CMOC_ACTION_SERVICE;
        F(request,CM_PHASE)=phase;
        ++F(request,SERIAL);
        service_remove_fault=1;
        reply=exchange(0);
        service_remove_fault=0;
        assert(F(reply,STATE)==CMOC_STATE_FAULT&&cm_runtime.failed==CMOC_ERROR_OPERATION);
    }
    controller.command.state|=AA_PERM_REVOKE|AA_PERM_TXDONE|AA_PERM_CANCEL_OWN;
    control.tx_drained_generation=generation;
    F(request,ACTION)=CMOC_ACTION_CANCEL_OWN;
    F(request,FLAGS)=CMOC_GRAPH|CMOC_ALLOCATED;
    if(phase==2u) {
        F(request,LABEL)=0xb0;
        ++F(request,SERIAL);
        reply=exchange(0);
        assert(F(reply,STATE)==CMOC_STATE_FAULT&&F(reply,ERROR)==CMOC_ERROR_CANCEL_OWN);
        assert(!cm_runtime.failed&&!graph_cancellations&&cm_runtime_close_pending());
        F(request,LABEL)=0xaf;
    }
    ++F(request,SERIAL);
    struct cmoc_record previous=reply;
    reply=exchange(0);
    if(phase==4u) {
        assert(F(reply,SERIAL)==F(previous,SERIAL)&&F(reply,STATE)==CMOC_STATE_FAULT);
        assert(cm_runtime.failed==CMOC_ERROR_OPERATION);
    } else assert(F(reply,STATE)==CMOC_STATE_CANCEL_REMOVE);
    assert(!cm_runtime_cancel_confirmed(generation));
    graph_detached=1;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCEL_RELEASE&&!cm_runtime_cancel_confirmed(generation));
    release_write(&control.mutation[MUT_RELEASE], (struct release_record){
        .generation=generation,.context=123,.function=0xf0b,.tag=generation,.resource=(14<<16)|4,
        .endpoint=0xffff0000u,.state=SUBMITTED});
    unsigned release_sequence=control.mutation[MUT_RELEASE].sequence;
    struct cmoc_record waiting=exchange(0);
    assert(F(waiting,STAMP_MS)==F(reply,STAMP_MS)&&!graph_cancellations&&cm_runtime_close_pending());
    graph_released=1;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCELLED_GRAPH&&graph_cancellations==1);
    assert(F(reply,FLAGS)==(CMOC_GRAPH|CMOC_ALLOCATED|CMOC_VALID|CMOC_SOURCE_RETIRED|CMOC_NATIVE_RELEASE));
    assert(cm_runtime_cancel_confirmed(generation)&&!cm_runtime.failed&&
           control.mutation[MUT_RELEASE].sequence==release_sequence);
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCELLED_GRAPH&&graph_cancellations==1);
    assert(cm_runtime_stop()==CMOWN_DONE);
    puts(phase==4u ? "PASS phase4 SERVICE fault recovers without second CM Remove or fabricated F0B" :
         "PASS CM graph cancellation matches old owner and retains the actual F0B ledger");
}

static void test_lost_f0a_reply(void)
{
    memset(&cm_runtime,0,sizeof cm_runtime);
    assert(cm_runtime_start()==CMOWN_DONE);
    prepare(13);
    release_write(&control.mutation[MUT_ALLOCATE], (struct release_record){
        .generation=13,.context=123,.function=0xf0a,.tag=13,.resource=14<<16,
        .endpoint=0xffff0000u,.state=DELIVERY_UNKNOWN});
    unsigned allocation_sequence=control.mutation[MUT_ALLOCATE].sequence;
    controller.command.state|=AA_PERM_REVOKE|AA_PERM_TXDONE|AA_PERM_CANCEL_OWN;
    control.tx_drained_generation=13;
    F(request,OWNER_EPOCH)=epoch;
    F(request,ACTION)=CMOC_ACTION_CANCEL_OWN;
    F(request,FLAGS)=CMOC_PREPARE|CMOC_ALLOCATED;
    ++F(request,SERIAL);
    struct cmoc_record reply=exchange(0);
    assert(F(reply,SERIAL)<F(request,SERIAL)&&!cm_runtime_cancel_confirmed(13));
    allocated=1;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCEL_RELEASE&&F(reply,HANDLE)==4&&F(reply,WIDTH)==32);
    assert(F(reply,LABEL)==0xaf&&!cm_runtime_cancel_confirmed(13));
    release_write(&control.mutation[MUT_RELEASE], (struct release_record){
        .generation=13,.context=123,.function=0xf0b,.tag=13,.resource=(14<<16)|4,
        .endpoint=0xffff0000u,.state=SUBMITTED});
    unsigned release_sequence=control.mutation[MUT_RELEASE].sequence;
    allocation_released=1;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCELLED_EMPTY&&F(reply,HANDLE)==4);
    assert(F(reply,FLAGS)==(CMOC_VALID|CMOC_PREPARE|CMOC_ALLOCATED|CMOC_NATIVE_RELEASE));
    assert(cm_runtime_cancel_confirmed(13)&&control.mutation[MUT_ALLOCATE].sequence==allocation_sequence&&
           control.mutation[MUT_RELEASE].sequence==release_sequence);
    ++F(request,SERIAL);
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_CANCELLED_EMPTY&&F(reply,HANDLE)==4&&F(reply,LABEL)==0xaf);
    assert(cm_runtime_stop()==CMOWN_DONE);
    puts("PASS native F0A observation recovers lost reply and retains both wire ledgers");
}

int main(void)
{
    control.child_pid=endpoint_client_pid;
    control.child_start_lo=26;
    install_busy=1;
    assert(cm_runtime_start()==CMOWN_BUSY&&!cm_runtime.map.page);
    install_busy=0;
    /* A foreign/colliding name remains untouched; retry exclusive creation
     * only once the fixture releases it. A later thread creation failure
     * retains our valid mapping and does not create another one. */
    FILE *occupied=fopen(ppath(CMOC_PAGE_FILE),"w");
    assert(occupied && fputs("occupied",occupied)>=0 && fclose(occupied)==0);
    assert(cm_runtime_start()==CMOWN_WAITING && !cm_runtime.map.page && !proc_attempts);
    occupied=fopen(ppath(CMOC_PAGE_FILE),"r");
    assert(occupied && fgetc(occupied)=='o' && fclose(occupied)==0);
    assert(remove(ppath(CMOC_PAGE_FILE))==0);
    proc_failures=2;
    assert(cm_runtime_start()==CMOWN_WAITING && cm_runtime.map.page && proc_attempts==1);
    void *first_map=cm_runtime.map.page;
    assert(cm_runtime_start()==CMOWN_WAITING && cm_runtime.map.page==first_map && proc_attempts==2);
    assert(cm_runtime_start()==CMOWN_DONE && cm_runtime.map.page==first_map && proc_attempts==3);
    assert(cm_runtime_start()==CMOWN_DONE && cm_runtime.map.page==first_map && proc_attempts==3);
    puts("PASS CM startup collision retained; two failed observer creates then one live observer on existing mapping");
    assert(cm_runtime_next_child_prepare(0)==CMOWN_REFUSED);
    prepare(1);
    disarm(0); /* Lost first PREPARE reply. */
    prepare_request(2);
    unsigned before=prepares;
    watch_busy=1;
    struct cmoc_record retained=exchange(0);
    now+=10000;
    struct cmoc_record waiting=exchange(0);
    assert(F(retained,SERIAL)==F(waiting,SERIAL)&&!cm_runtime.failed);
    assert(prepares==before+1);
    watch_busy=0;
    struct cmoc_record resumed=exchange(0);
    assert(F(resumed,STATE)==CMOC_STATE_BOUND&&prepares==before+1);
    disarm(epoch);
    prepare_request(3);
    watch_busy=1;
    waiting=exchange(0);
    assert(F(waiting,SERIAL)<F(request,SERIAL)&&cm_runtime_close_pending());
    controller.command.state|=AA_PERM_REVOKE|AA_PERM_TXDONE;
    F(request,ACTION)=CMOC_ACTION_DISARM;
    ++F(request,SERIAL);
    before=disarms;
    waiting=exchange(0);
    assert(F(waiting,STATE)==CMOC_STATE_DISARMED&&disarms==before&&!cm_runtime_close_pending());
    watch_busy=0;

    close_after_clean(4);
    prepare(5);
    unsigned release_sequence=control.mutation[MUT_RELEASE].sequence;
    ++resets;
    struct cmoc_record reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_WAIT&&!F(reply,FLAGS)&&revokes);
    controller.command.state|=AA_PERM_TXDONE;
    F(request,OWNER_EPOCH)=epoch;
    F(request,ACTION)=CMOC_ACTION_RECONCILE;
    F(request,FLAGS)=CMOC_PREPARE|CMOC_D6_REGISTERED|CMOC_ALLOCATED;
    F(request,RESET_SERIAL)=resets;
    F(request,RESET_EPOCH)=epoch+resets;
    F(request,ALLOC_VERSION)=9;
    F(request,HANDLE)=4;F(request,WIDTH)=32;F(request,LABEL)=0xaf;
    struct release_record grant={.generation=5,.context=123,.function=0xf0a,.tag=5,
        .resource=14<<16,.endpoint=0xffff0000u,.state=DELIVERY_UNKNOWN};
    release_write(&control.mutation[MUT_ALLOCATE],grant);
    ++F(request,SERIAL);
    reply=exchange(0);
    assert(F(reply,SERIAL)<F(request,SERIAL));
    assert(release_ack(&control.mutation[MUT_ALLOCATE],5,5,0));
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_WAIT);
    ++resets;lease_observed=1;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_WAIT&&F(reply,RESET_SERIAL)==resets);
    F(request,RESET_SERIAL)=resets;
    F(request,RESET_EPOCH)=epoch+resets;
    ++F(request,SERIAL);
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_CLEAR&&control.mutation[MUT_RELEASE].sequence==release_sequence);
    ++direct_binding.new_coid;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_FAULT&&F(reply,ERROR)==CMOC_ERROR_ROUTE);
    stop_busy=1;
    assert(cm_runtime_stop()==CMOWN_BUSY&&cm_runtime.map.page);
    stop_busy=0;
    assert(cm_runtime_stop()==CMOWN_DONE&&!cm_runtime.map.page);
    puts("PASS CM reset heartbeat, DISARM replay, pending allocation, repeat reset and route fence");
    test_cancel_empty();
    test_cancel_graph(12,2);
    test_lost_f0a_reply();
    test_cancel_graph(14,4);
}
