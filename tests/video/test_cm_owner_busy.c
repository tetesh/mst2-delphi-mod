/* Host execution of the native owner's decision logic. The test runner
 * substitutes the ARM-only thunks, register image and lower calls. */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned char table[596];
static uint32_t got_lock, got_unlock;
static pthread_mutex_t cm=PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t allocator=PTHREAD_MUTEX_INITIALIZER;
static uint32_t manager_address=0x620000u;
static uint32_t app_address=0x630000u,native_pair;
static unsigned forced_lock_error, ack_calls, retire_calls, lower_failure, wake_calls;
static unsigned char read_native(unsigned address);
static unsigned lower_ack(void *message);
static unsigned lower_retire(uint8_t source);
static void lower_wake(uint16_t events);
#include "cm_owner_native_host.inc"

static unsigned char read_native(unsigned address)
{
    if(address==0x26dda5u || address==0x26ddabu)return 1;
    if(address==0x24c8f2u)return 0;
    assert(address>=CM_BASE && address<CM_BASE+sizeof table);
    return table[address-CM_BASE];
}

static int blocking_lock(void *mutex)
{
    (void)mutex;
    assert(!"own CM operations must never call pthread_mutex_lock");
    return -1;
}

static int try_cm(void *mutex)
{
    assert(mutex==CM_MUTEX || mutex==allocator_mutex(manager_address));
    return forced_lock_error?(int)forced_lock_error:
        pthread_mutex_trylock(mutex==CM_MUTEX?&cm:&allocator);
}

static int unlock_cm(void *mutex)
{
    assert(mutex==CM_MUTEX || mutex==allocator_mutex(manager_address));
    return pthread_mutex_unlock(mutex==CM_MUTEX?&cm:&allocator);
}

static unsigned lower_ack(void *native)
{
    struct native_message *message=native;
    assert(message->length==3 && message->function==0x102 &&
           message->payload[0]==0 && message->payload[1]==0 && message->payload[2]==20);
    ++ack_calls;
    if(lower_failure)return 0;
    table[10]=0x10;
    src(table,0)[7]=0xff;
    return 1;
}

static unsigned lower_retire(uint8_t source)
{
    assert(source==0);
    ++retire_calls;
    if(lower_failure)return 0;
    if(sink(table,0)[3]==source) {
        unsigned slot=0;
        while(slot<3 && active(table,slot)) ++slot;
        assert(slot<3);
        unsigned char *op=table+slot*14;
        op[4]=op[5]=op[6]=op[7]=0xff;
        op[10]=0x4c;op[11]=source;op[12]=0;
        return 0xffff;
    }
    unsigned char *p=src(table,source);
    memset(p,0,8);
    p[2]=p[3]=p[7]=0xff;
    return 0xffff;
}

static void lower_wake(uint16_t events)
{
    assert(events==0x4000);
    assert(!pthread_mutex_trylock(&cm)&&!pthread_mutex_trylock(&allocator));
    assert(!pthread_mutex_unlock(&allocator)&&!pthread_mutex_unlock(&cm));
    ++wake_calls;
}

static void reset_fixture(void)
{
    memset(table,0,sizeof table);
    owner=(struct native_owner){.lock=blocking_lock,.trylock=try_cm,.unlock=unlock_cm,
                               .installed=1,.enabled=1,.epoch=7};
    got_lock=(uint32_t)(uintptr_t)cmown_lock_entry;
    got_unlock=(uint32_t)(uintptr_t)cmown_unlock_entry;
    publish_word(&allocator_unstable,0);
    publish_word(&pending_unlocks,0);
    publish_word(&watching_manager,manager_address);
    forced_lock_error=lower_failure=ack_calls=retire_calls=wake_calls=0;
    native_pair=0;
    allocation=(struct allocation_watch){0};
}

static struct cmoc_record event_fixture(int done)
{
    struct cmoc_record id={0};
    FIELD(&id,GENERATION)=1;
    FIELD(&id,OWNER_EPOCH)=7;
    FIELD(&id,WIDTH)=32;
    FIELD(&id,LABEL)=0xab;
    FIELD(&id,CM_PHASE)=5;
    FIELD(&id,CM_REMOVE_TAG)=0x8005;
    FIELD(&id,EVENT_SERIAL)=3;
    FIELD(&id,SOURCE_INDEX)=0;
    FIELD(&id,SINK_INDEX)=0;
    FIELD(&id,SLOT)=0;
    FIELD(&id,OP_REQUESTER)=0x100;
    FIELD(&id,OP_TAG)=0x8005;
    FIELD(&id,FLAGS)=CMOC_GRAPH|CMOC_OWN_REMOVE;
    table[4]=5;table[5]=0x80;table[7]=1;
    table[10]=done?0:0x0f;
    unsigned char *p=src(table,0);
    p[0]=32;p[2]=0xab;p[4]=0xcd;p[5]=1;p[6]=20;
    for(unsigned i=0;i<20;i++)sink(table,i)[3]=0xff;
    owner.bound=1;owner.watch_epoch=owner.epoch;
    owner.identity=id;owner.incarnation[0]=1;
    owner.events[0]=(struct removal){.serial=3,.epoch=7,.incarnation=1,
                                   .requester=0x100,.tag=0x8005,.done=(uint8_t)done};
    memcpy(owner.events[0].key,p,8);
    snapshot(owner.last);
    return id;
}

static void test_busy(void)
{
    reset_fixture();
    struct cmoc_record id=event_fixture(0), out={0};
    uint32_t epoch=0;
    assert(!pthread_mutex_lock(&cm));
    assert(cmown_prepare(&epoch)==CMOWN_BUSY && !epoch);
    assert(cmown_watch(&id,7,0)==CMOWN_BUSY);
    assert(cmown_bind(&id)==CMOWN_BUSY);
    assert(cmown_service(&id,0,&out)==CMOWN_BUSY);
    assert(cmown_service(&id,1,&out)==CMOWN_BUSY);
    assert(cmown_refresh(&id,&out)==CMOWN_BUSY);
    assert(cmown_disarm(&id)==CMOWN_BUSY);
    assert(cmown_close(&id)==CMOWN_BUSY);
    assert(cmown_deactivate()==CMOWN_BUSY);
    assert(owner.installed && owner.enabled && owner.bound && owner.watch_epoch==7);
    assert(!owner.error && !owner.event && !owner.released && !ack_calls && !retire_calls);
    assert(!pthread_mutex_unlock(&cm));
    forced_lock_error=EINVAL;
    assert(cmown_service(&id,1,&out)==CMOWN_REFUSED && !ack_calls);
    assert(cmown_deactivate()==CMOWN_REFUSED && owner.enabled);
}

static void inject_reset(void)
{
    memset(table,0,sizeof table);
    for(unsigned i=0;i<3;i++)table[i*14+11]=table[i*14+12]=0xff;
    for(unsigned i=0;i<10;i++)src(table,i)[2]=src(table,i)[3]=src(table,i)[7]=0xff;
    for(unsigned i=0;i<20;i++)sink(table,i)[3]=0xff;
    journal(owner.last,table,0x133fd8u);
    assert(!owner.error);
}

static void test_service(void)
{
    reset_fixture();
    struct cmoc_record id=event_fixture(0), out={0};
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && ack_calls==1 && !retire_calls);
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && ack_calls==1 && !retire_calls);
    table[10]=0;
    owner.events[0].done=1; /* Substitute the OEM journal's correlated terminal. */
    snapshot(owner.last);
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && retire_calls==1);
    assert(FIELD(&out,STATE)==CMOC_STATE_CM_RETIRED);
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && retire_calls==1 && ack_calls==1);
    assert(!pthread_mutex_lock(&allocator));
    assert(cmown_close(&id)==CMOWN_BUSY && owner.bound && owner.watch_epoch);
    assert(!pthread_mutex_unlock(&allocator));
    publish_word(&pending_unlocks,1);
    assert(cmown_close(&id)==CMOWN_WAITING && owner.bound && owner.watch_epoch);
    publish_word(&pending_unlocks,0);
    inject_reset(); /* Native reset immediately before the completed CLOSE. */
    assert(owner.reset_seen);
    assert(cmown_close(&id)==CMOWN_DONE && !owner.bound && !owner.watch_epoch);
    inject_reset(); /* Native reset immediately after the completed CLOSE. */
    assert(!owner.reset_seen && !owner.bound);
    assert(cmown_deactivate()==CMOWN_DONE && !owner.enabled);

    reset_fixture();
    id=event_fixture(1);
    lower_failure=1;
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && retire_calls==1);
    assert(FIELD(&out,STATE)==CMOC_STATE_FAULT);
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && retire_calls==1);
    assert(FIELD(&out,STATE)==CMOC_STATE_FAULT);
    assert(cmown_close(&id)==CMOWN_REFUSED && owner.bound);

    reset_fixture();
    id=event_fixture(0);
    lower_failure=1;
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && ack_calls==1);
    assert(FIELD(&out,STATE)==CMOC_STATE_FAULT);
    assert(cmown_service(&id,1,&out)==CMOWN_DONE && ack_calls==1);
    assert(FIELD(&out,STATE)==CMOC_STATE_FAULT);
}

static void arm_cancel_watch(const struct cmoc_record *id)
{
    owner.watched=*id;
    owner.watch_epoch=owner.epoch;
    owner.watch_version=2;
    allocation=(struct allocation_watch){.manager=manager_address,.app=app_address,
        .epoch=owner.epoch,.serial=2,.instance=FIELD(id,INSTANCE),.word=FIELD(id,ALLOC_WORD)};
}

static void test_cancel_own(void)
{
    reset_fixture();
    struct cmoc_record id={0};
    unsigned permission=0;
    FIELD(&id,GENERATION)=1;
    FIELD(&id,ALLOC_WORD)=19;
    FIELD(&id,OWNER_EPOCH)=7;
    arm_cancel_watch(&id);
    owner.error=CMOC_ERROR_OPERATION;
    table[14+10]=2; /* Leave an unrelated native operation exactly intact. */
    snapshot(owner.last);
    assert(!pthread_mutex_lock(&allocator));
    assert(cmown_cancel_empty(&id,7,1)==CMOWN_BUSY&&owner.watch_epoch==7);
    assert(!pthread_mutex_unlock(&allocator));
    publish_word(&pending_unlocks,1);
    assert(cmown_cancel_empty(&id,7,1)==CMOWN_WAITING&&owner.watch_epoch==7);
    publish_word(&pending_unlocks,0);
    allocation.acquired=1;
    assert(cmown_cancel_empty(&id,7,1)==CMOWN_REFUSED&&owner.watch_epoch==7);
    allocation.acquired=0;
    assert(cmown_cancel_empty(&id,8,1)==CMOWN_REFUSED&&owner.watch_epoch==7);
    assert(cmown_cancel_empty(&id,7,1)==CMOWN_DONE&&!owner.watch_epoch&&!owner.error);
    assert(table[14+10]==2&&!ack_calls&&!retire_calls);

    reset_fixture();
    id=event_fixture(0);
    FIELD(&id,HANDLE)=4;
    FIELD(&id,CM_PHASE)=2;
    owner.identity=id;
    arm_cancel_watch(&id);
    allocation.acquired=1;
    allocation.handle=4;
    allocation.width=32;
    allocation.label=0xab;
    allocation.pair=native_pair=0x650000;
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_WAITING&&owner.bound&&!permission);
    struct removal event=owner.events[0];
    --owner.events[0].incarnation; /* A previous graph used the same source index. */
    owner.events[0].done=1;
    table[10]=0;
    unsigned char *t=sink(table,0);
    t[0]=0xd6;t[1]=1;t[2]=20;t[3]=0;
    snapshot(owner.last);
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_NOTICE&&permission==CMOC_STATE_CANCEL_REMOVE);
    assert(owner.bound&&!ack_calls&&!retire_calls&&t[0]==0xd6);
    owner.events[0]=event;
    table[10]=0;
    t[0]=0;t[3]=0xff;
    owner.events[0].done=1; /* Substitute the original CM tick's terminal. */
    snapshot(owner.last);
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_NOTICE&&permission==CMOC_STATE_CANCEL_RELEASE);
    assert(owner.bound&&!ack_calls&&!retire_calls);
    assert(cmown_cancel_graph(&id,1,0,&permission)==CMOWN_WAITING&&owner.bound&&!permission);
    native_pair=0;
    allocation.f0b_seen=1;
    allocation.released=CMOC_RELEASE_CONFIRMED;
    struct cmoc_record foreign=id;
    ++FIELD(&foreign,OWNER_EPOCH);
    assert(cmown_cancel_graph(&foreign,1,0,&permission)==CMOWN_REFUSED&&owner.bound);
    publish_word(&pending_unlocks,1);
    assert(cmown_cancel_graph(&id,1,0,&permission)==CMOWN_WAITING&&owner.bound&&!retire_calls);
    publish_word(&pending_unlocks,0);
    table[14+10]=2;
    table[14+11]=4;
    table[14+12]=5;
    snapshot(owner.last);
    assert(cmown_cancel_graph(&id,1,0,&permission)==CMOWN_WAITING&&owner.bound&&!retire_calls);
    assert(table[14+10]==2&&table[14+11]==4&&table[14+12]==5);
    table[14+10]=0; /* The unrelated operation finishes on its own. */
    snapshot(owner.last);
    assert(cmown_cancel_graph(&id,1,0,&permission)==CMOWN_DONE&&!owner.bound&&!owner.watch_epoch);
    assert(cleared_source(src(table,0))&&!ack_calls&&retire_calls==1);
    assert(cmown_cancel_graph(&id,1,0,&permission)==CMOWN_REFUSED&&retire_calls==1);

    reset_fixture();
    id=(struct cmoc_record){0};
    FIELD(&id,GENERATION)=2;
    FIELD(&id,ALLOC_WORD)=19;
    FIELD(&id,OWNER_EPOCH)=7;
    arm_cancel_watch(&id);
    struct cmoc_record out={0};
    assert(cmown_cancel_allocation(&id,UINT32_MAX,&out)==CMOWN_WAITING);
    allocation.acquired=1;
    allocation.handle=4;
    allocation.label=0xab;
    allocation.width=32;
    allocation.pair=native_pair=0x650000;
    assert(cmown_cancel_allocation(&id,UINT32_MAX,&out)==CMOWN_NOTICE&&owner.watch_epoch==7);
    assert(FIELD(&out,HANDLE)==4&&FIELD(&out,LABEL)==0xab&&FIELD(&out,WIDTH)==32);
    assert(cmown_cancel_allocation(&id,5,&out)==CMOWN_REFUSED);
    assert(cmown_cancel_allocation(&id,4,&out)==CMOWN_WAITING);
    native_pair=0;
    allocation.f0b_seen=1;
    allocation.released=CMOC_RELEASE_CONFIRMED;
    assert(cmown_cancel_allocation(&id,4,&out)==CMOWN_DONE&&!owner.watch_epoch);
    assert(!ack_calls&&!retire_calls);
    puts("PASS native empty and graph cancellation, real lock contention and unrelated slot preservation");
}

static void test_cancel_local_retire(void)
{
    reset_fixture();
    struct cmoc_record id=event_fixture(0);
    FIELD(&id,HANDLE)=4;
    FIELD(&id,CM_PHASE)=4; /* Ordinary tagged Remove is already pending. */
    owner.identity=id;
    arm_cancel_watch(&id);
    allocation.acquired=1;
    allocation.handle=4;
    allocation.label=0xab;
    allocation.width=32;
    allocation.pair=native_pair=0x650000;
    unsigned char *t=sink(table,0);
    t[0]=0xd6;t[1]=1;t[2]=20;t[3]=0;
    table[10]=0x4f;
    for(unsigned i=1;i<3;i++) table[i*14+11]=table[i*14+12]=0xff;
    snapshot(owner.last);
    unsigned permission=0;
    struct cmoc_record ordinary;
    FIELD(&id,ACTION)=CMOC_ACTION_SERVICE;
    assert(cmown_service(&id,0,&ordinary)==CMOWN_DONE&&FIELD(&ordinary,STATE)==CMOC_STATE_RELEASE_OK);
    FIELD(&id,ACTION)=CMOC_ACTION_CANCEL_OWN;
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_WAITING);
    assert(!permission&&!retire_calls&&!wake_calls); /* Old Remove still active. */

    table[10]=0;table[11]=table[12]=0xff;
    journal(owner.last,table,0x13493cu);
    assert(owner.events[0].retained_link&&owner.events[0].invalid&&!owner.events[0].done);
    FIELD(&id,ACTION)=CMOC_ACTION_SERVICE;
    assert(cmown_service(&id,0,&ordinary)==CMOWN_DONE&&FIELD(&ordinary,STATE)==CMOC_STATE_FAULT);
    assert(FIELD(&ordinary,ERROR)==CMOC_ERROR_OPERATION&&!owner.error);
    FIELD(&id,ACTION)=CMOC_ACTION_CANCEL_OWN;
    table[10]=1;table[11]=7;table[12]=8; /* Foreign operation occupies the first slot. */
    snapshot(owner.last);
    struct cmoc_record other=id;
    ++FIELD(&other,LABEL);
    assert(cmown_cancel_graph(&other,0,0,&permission)==CMOWN_REFUSED&&!retire_calls);
    table[SINKS+4+3]=0; /* A second reference blocks local retirement. */
    snapshot(owner.last);
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_WAITING&&!retire_calls);
    table[SINKS+4+3]=0xff;
    snapshot(owner.last);
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_WAITING);
    assert(!permission&&retire_calls==1&&wake_calls==1&&owner.local_slot==2);
    assert(table[10]==1&&table[11]==7&&table[12]==8&&table[14+10]==0x4c&&t[0]==0xd6);
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_WAITING&&retire_calls==1);
    table[14+10]=0x4f;
    journal(owner.last,table,0x13493cu);
    assert(owner.events[0].requester==0xffff&&owner.events[0].tag==0xffff);
    table[14+10]=0;table[14+11]=table[14+12]=0xff;
    t[0]=0;t[3]=0xff;
    journal(owner.last,table,0x13493cu);
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_NOTICE&&permission==CMOC_STATE_CANCEL_RELEASE);
    assert(retire_calls==1&&wake_calls==1&&!ack_calls);
    native_pair=0;
    allocation.released=CMOC_RELEASE_CONFIRMED;
    allocation.f0b_seen=1;
    assert(cmown_cancel_graph(&id,1,0,&permission)==CMOWN_WAITING&&retire_calls==1);
    table[10]=0;table[11]=table[12]=0xff;
    snapshot(owner.last);
    assert(cmown_cancel_graph(&id,1,0,&permission)==CMOWN_DONE&&retire_calls==2&&!ack_calls);
    assert(cleared_source(src(table,0))&&!owner.watch_epoch);

    reset_fixture();
    id=event_fixture(0);
    FIELD(&id,CM_PHASE)=4;
    arm_cancel_watch(&id);
    owner.events[0].invalid=1; /* No original retained-link terminal. */
    assert(cmown_service(&id,0,&ordinary)==CMOWN_DONE&&FIELD(&ordinary,STATE)==CMOC_STATE_FAULT);
    assert(owner.error==CMOC_ERROR_OPERATION);
    assert(cmown_cancel_graph(&id,0,0,&permission)==CMOWN_REFUSED&&!permission&&!retire_calls);
    puts("PASS ordinary SERVICE observes retained-link failure before phase4 cancel, which retries only the local stock path");
}

#include "cm_owner_posix.h"
#include "nav_lease.h"
#include "permanent_control.h"

static struct cmoc_page client_page;
static struct {unsigned phase;} ns_cm_lifecycle;
static uint32_t clock_now;
static unsigned route_owned, client_error, g_clock_bad;
static uint32_t now_ms(void){return clock_now;}
static int perm_cleanup_route(void){return route_owned;}
static int ns_owner_processes(void){return 1;}
static int ns_owner_lease_same(void){return 1;}
int cmoc_map_current(const struct cmoc_mapping *map,const char *path,const struct cmoc_owner *owner_id)
{
    assert(map->page==&client_page && !strcmp(path,CMOC_PAGE_FILE) && owner_id);
    return 1;
}
static const char *ppath(const char *file){return file;}
#include "cm_owner_client_fixture.inc"

static void test_client_close(void)
{
    ns_owner.map.page=&client_page;
    ns_owner.serial=10;
    ns_owner.epoch=7;
    ns_owner.graph=1;
    ns_owner.method=CMOC_OWN_REMOVE;
    ns_owner.remove_seen=1;
    FIELD(&ns_owner.request,GENERATION)=4;
    FIELD(&ns_owner.request,CONTEXT)=123;
    FIELD(&ns_owner.request,TOKEN)=4;
    FIELD(&ns_owner.request,ALLOC_WORD)=4;
    FIELD(&ns_owner.request,INSTANCE)=14;
    FIELD(&ns_owner.request,HANDLE)=4;
    FIELD(&ns_owner.request,EVENT_SERIAL)=19;
    clock_now=1000;
    route_owned=1;
    ns_cm_lifecycle.phase=5;
    ns_owner_close_leg();
    struct cmoc_record pending;
    assert(cmoc_lane_read(&client_page.request,&pending));
    assert(FIELD(&pending,SERIAL)==11 && FIELD(&pending,ACTION)==CMOC_ACTION_CLOSE);

    ns_cm_lifecycle.phase=0; /* A parked menu/route event cannot rewrite the CLOSE keys. */
    for(unsigned i=0;i<100;++i){
        clock_now+=100;
        struct cmoc_record fresh;
        assert(!ns_owner_close_ready());
        assert(cmoc_lane_read(&client_page.request,&fresh));
        assert(FIELD(&fresh,STAMP_MS)==clock_now);
        FIELD(&fresh,STAMP_MS)=FIELD(&pending,STAMP_MS);
        assert(!memcmp(&fresh,&pending,sizeof fresh));
    }
    assert(ns_owner.close_pending&&!client_error);
    struct cmoc_record terminal=pending;
    FIELD(&terminal,FLAGS)=0;
    FIELD(&terminal,STAMP_MS)=clock_now;
    assert(cmoc_lane_write(&client_page.response,&terminal));
    clock_now+=10000; /* A durable terminal is not a renewed CM lease. */
    route_owned=0; /* The parent may have advanced the same child's route. */
    assert(ns_owner_close_ready()&&!ns_owner.close_pending&&!client_error);

    ns_owner.close_pending=1;
    FIELD(&terminal,HANDLE)++;
    assert(cmoc_lane_write(&client_page.response,&terminal));
    assert(!ns_owner_close_ready()&&client_error==CMOC_ERROR_MUTATION);
    puts("PASS client retains old CLOSE, accepts only the correlated durable terminal");
}

int main(void)
{
    test_busy();
    test_service();
    test_cancel_own();
    test_cancel_local_retire();
    test_client_close();
    puts("PASS native CM trylock, repeated ACK/retire, uncertain native failure");
}
