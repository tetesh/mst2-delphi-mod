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
struct permanent_runtime {struct aa_perm_value command;};
static struct permanent_runtime controller;
static struct cmoc_record request;
static unsigned now=1000,epoch=1,resets,disarms,revokes,lease_observed;
static const char *ppath(const char *file){return file;}
static int permanent_route_owned(void){return 1;}
static void permanent_revoke(struct permanent_runtime *rt,unsigned ms)
{
    assert(rt==&controller&&ms==now);
    rt->command.state|=AA_PERM_REVOKE;
    ++revokes;
}
#include "cm_owner_runtime.inc"

int cm_proc_start(void){return 1;}
void cm_proc_stop(void){}
enum cm_proc_state cm_proc_poll(const struct cm_proc_key *key,uint32_t ms)
{
    assert(key->generation==controller.command.generation&&ms==now);
    return CM_PROC_VALID;
}
int cmown_install(const struct cmown_diag_io *diagnostics){assert(!diagnostics);return 1;}
int cmown_installed(void){return 1;}
void cmown_deactivate(void){}
int cmown_prepare(uint32_t *value){*value=epoch;return 1;}
int cmown_watch(const struct cmoc_record *id,uint32_t armed,uint32_t slots)
{
    assert(F(*id,INSTANCE)==14 && slots==0x1514130eu && armed==epoch);
    return 1;
}
int cmown_disarm(const struct cmoc_record *id)
{
    assert(!F(*id,HANDLE));
    ++disarms;
    return 1;
}
int cmown_refresh(const struct cmoc_record *id,struct cmoc_record *out)
{
    if(!resets)return 1;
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
    return 2;
}
int cmown_bind(const struct cmoc_record *id){(void)id;assert(0);return 0;}
int cmown_service(const struct cmoc_record *id,int ack,struct cmoc_record *out)
{(void)id;(void)ack;(void)out;assert(0);return 0;}
int cmown_close(const struct cmoc_record *id){(void)id;assert(0);return 0;}

static struct cmoc_record exchange(unsigned age)
{
    struct cmoc_record response;
    now+=AA_PERM_TICK_MS;
    F(request,STAMP_MS)=now-age;
    assert(cmoc_lane_write(&cm_runtime.map.page->request,&request));
    cm_runtime_tick(&controller,now);
    assert(cmoc_lane_read(&cm_runtime.map.page->response,&response));
    return response;
}
static void prepare(unsigned generation)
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
int main(void)
{
    control.child_pid=endpoint_client_pid;
    control.child_start_lo=26;
    assert(cm_runtime_start());
    assert(!cm_runtime_next_child(0));
    prepare(1);
    disarm(0); /* Lost first PREPARE reply. */
    prepare(2);
    disarm(epoch);
    prepare(3);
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
    struct release_record grant={.generation=3,.context=123,.function=0xf0a,.tag=3,
        .resource=14<<16,.endpoint=0xffff0000u,.state=DELIVERY_UNKNOWN};
    release_write(&control.mutation[MUT_ALLOCATE],grant);
    ++F(request,SERIAL);
    reply=exchange(0);
    assert(F(reply,SERIAL)<F(request,SERIAL));
    assert(release_ack(&control.mutation[MUT_ALLOCATE],3,3,0));
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_WAIT);
    ++resets;lease_observed=1;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_WAIT&&F(reply,RESET_SERIAL)==resets);
    F(request,RESET_SERIAL)=resets;
    F(request,RESET_EPOCH)=epoch+resets;
    ++F(request,SERIAL);
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_RESET_CLEAR&&!control.mutation[MUT_RELEASE].sequence);
    ++direct_binding.new_coid;
    reply=exchange(0);
    assert(F(reply,STATE)==CMOC_STATE_FAULT&&F(reply,ERROR)==CMOC_ERROR_ROUTE);
    cm_runtime_stop();
    puts("PASS CM reset heartbeat, DISARM replay, pending allocation, repeat reset and route fence");
}
