/* Production client decisions with a substituted SAL and CM peer. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "gfx_client.c"

static struct aa_perm_page control;
static struct cmoc_page owner_page;
static unsigned clock_ms, route_gap, fail_unreg, unregisters, releases, removes;
static const unsigned drained = AA_PERM_ROUTE | AA_PERM_REVOKE | AA_PERM_TXDONE | AA_PERM_CANCEL_OWN;

uint64_t process_identity_start(uint32_t pid){return pid;}
int cmoc_map_join(struct cmoc_mapping *map,const char *path,const struct cmoc_owner *owner){
 (void)path;(void)owner;
 map->page=&owner_page;
 return 1;
}
int cmoc_map_current(const struct cmoc_mapping *map,const char *path,const struct cmoc_owner *owner){
 (void)path;(void)owner;
 return map->page==&owner_page;
}

static int host_clock(int clock,void *out){
 assert(clock==GFXC_CLOCK_MONOTONIC);
 const long sampled[]={clock_ms/1000,(clock_ms%1000)*1000000L};
 memcpy(out,sampled,sizeof sampled);
 return 0;
}

static void issue(unsigned state,unsigned generation){
 aa_perm_write(&control.command,(struct aa_perm_value){generation,state,clock_ms,0});
}

static int host_send(U app,U thread,U event,const void *bytes,U n){
 const U8 *frame=bytes;
 assert(app==34&&thread==7&&event==1435);
 if(frame[3]==3){
  assert(n==29&&frame[5]==2&&frame[6]==1&&frame[7]==6&&frame[21]==0x80&&frame[22]==29);
  ++removes;
  return 0;
 }
 assert(frame[5]==0x0f);
 if(frame[6]==0x0b){
  assert(n==27);
  ++releases;
  return 0; /* Possible delivery consumes the attempt. */
 }
 assert(n==24&&frame[6]==0x01);
 ++unregisters;
 if(route_gap){
  route_gap=0;
  issue(drained&~AA_PERM_ROUTE,perm_generation);
 }
 return !fail_unreg;
}

static void start(void){
 memset(&control,0,sizeof control);
 memset(&owner_page,0,sizeof owner_page);
 perm_enabled=1;
 perm_boot=5;
 perm_self=(unsigned)getpid();
 perm_parent=(unsigned)getppid();
 perm_control.page=&control;
 control.magic=AA_PERM_MAGIC;
 control.version=AA_PERM_VERSION;
 control.bytes=sizeof control;
 control.boot_lo=5;
 control.parent_pid=control.parent_start_lo=perm_parent;
 control.child_pid=control.child_start_lo=perm_self;
 g.clock_gettime=host_clock;
 g.sal_send=host_send;
 g_lines=MAX_LOG;
 g_ctx=0x6b000fu;
 g_addr=(struct gfx_address){.node=0xffff,.context16=g_ctx,.fblock=0xd6,.inst=1};
 g_dst_app=34;
 g_dst_thread=7;
 g_fb=0xd6;
 g_app=107;
 g_thread=15;
 clock_ms=1000;
 route_gap=fail_unreg=unregisters=releases=removes=0;
 ns_reset_session();
 perm_generation=ns_token=8;
 perm_drained=1;
 nr_configured=nr_enabled=nr_selection_withdrawn=0;
 assert(nav_lease_begin(&ns_lease,ns_token,g_ctx,14));
 ns_lease.state=NAV_IDLE;
 assert(ns_owner_join());
 assert(cmoc_page_init(&owner_page,&ns_owner.owner));
 uint32_t *r=ns_owner.request.field;
 r[CMOC_F_GENERATION]=perm_generation;
 r[CMOC_F_CONTEXT]=g_ctx;
 r[CMOC_F_TOKEN]=r[CMOC_F_ALLOC_WORD]=ns_token;
 r[CMOC_F_INSTANCE]=ns_lease.local_instance;
 assert(ns_owner_new_request(CMOC_ACTION_BIND,CMOC_PREPARE));
 ns_owner.fault=1;
 control.tx_drained_generation=perm_generation;
 issue(drained,perm_generation);
}

static struct cmoc_record request(void){
 struct cmoc_record record={0};
 assert(cmoc_lane_read(&owner_page.request,&record));
 assert(record.field[CMOC_F_ACTION]==CMOC_ACTION_CANCEL_OWN);
 return record;
}

static void empty_prepare(void){
 start();
 issue(drained|AA_PERM_TX_UNKNOWN,perm_generation);
 assert(!ns_owner_cancel()&&!owner_page.request.sequence);
 issue(drained,perm_generation+1);
 assert(!ns_owner_cancel()&&!owner_page.request.sequence);
 issue(drained,perm_generation);
 --control.tx_drained_generation;
 assert(!ns_owner_cancel()&&!owner_page.request.sequence);
 ++control.tx_drained_generation;
 assert(!ns_owner_cancel()&&ns_owner_cancel_pending());
 struct cmoc_record reply=request();
 assert(reply.field[CMOC_F_FLAGS]==CMOC_PREPARE&&!reply.field[CMOC_F_OWNER_EPOCH]);
 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCELLED_EMPTY;
 reply.field[CMOC_F_FLAGS]|=CMOC_VALID;
 reply.field[CMOC_F_CONTEXT]^=1;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(!ns_owner_cancel()&&ns_owner_cancel_pending());
 reply.field[CMOC_F_CONTEXT]^=1;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 issue(drained|AA_PERM_SHUTDOWN,perm_generation);
 assert(ns_owner_cancel()==CMOC_STATE_CANCELLED_EMPTY);
 assert(ns_owner.fault);
 struct aa_perm_value stopping={0};
 assert(aa_perm_read(&control.command,&stopping));
 assert(!navsd_shutdown_ready(&stopping,0,1));
 nr_configured=nr_enabled=1;
 nav_native_init(&nr_state,91,g_ctx);
 nav_native_lease(&nr_state,ns_token,42,32);
 strcpy(nr_status_path,"cancel-status.bin");
 assert(navsd_cancel_cleanup());
 assert(!nr_enabled&&ns_bridge_retired&&!nr_state.flags&&!nr_state.token);
 assert(nr_state.sequence==1);
 unsigned char status[NAV_VIDEO_TIMED_BYTES];
 assert(nav_ram_read(nr_status_path,status,sizeof status)==sizeof status);
 assert(!unregisters&&!control.mutation[MUT_ALLOCATE].sequence);
 nr_selection_withdrawn=1;
 navsd_publish_cancelled();
 struct aa_perm_value clean={0};
 assert(aa_perm_read(&control.reply,&clean));
 assert(clean.generation==perm_generation&&clean.state==AA_PERM_CLEAN);
 assert(clean.detail==(AA_PERM_DETAIL_CANCELLED|AA_PERM_DETAIL_OPT_OUT));
 ++clock_ms;
 navsd_publish_cancelled();
 assert(aa_perm_read(&control.reply,&clean)&&clean.stamp_ms==clock_ms);
 assert(clean.detail==(AA_PERM_DETAIL_CANCELLED|AA_PERM_DETAIL_OPT_OUT));
 issue((drained&~AA_PERM_CANCEL_OWN)|AA_PERM_SHUTDOWN,perm_generation);
 assert(aa_perm_read(&control.command,&stopping));
 assert(navsd_shutdown_ready(&stopping,0,1));
 issue(drained&~AA_PERM_CANCEL_OWN,perm_generation);
 ++clock_ms;
 navsd_publish_cancelled();
 assert(aa_perm_read(&control.reply,&clean));
 assert(clean.generation==perm_generation&&clean.state==AA_PERM_CLEAN&&clean.stamp_ms==clock_ms);
 assert((clean.detail&AA_PERM_DETAIL_FLAGS)==AA_PERM_DETAIL_OPT_OUT);
 ++perm_generation;
 issue(drained,perm_generation);
 navsd_publish_cancelled();
 assert(aa_perm_read(&control.reply,&clean)&&clean.generation==perm_generation-1);
}

static void start_graph(void){
 start();
 ns_owner.graph=ns_owner.graph_bound=ns_ever_owned=1;
 ns_owner.epoch=4;
 ns_lease.state=NAV_OWNED;
 ns_lease.handle=90;
 ns_lease.label=42;
 ns_lease.width=32;
 ns_cm_lifecycle=(struct nav_cm_lifecycle){NAV_CM_LIVE,g_ctx,ns_token,29,0x801d,4,5,0};
 uint32_t *r=ns_owner.request.field;
 r[CMOC_F_HANDLE]=ns_lease.handle;
 r[CMOC_F_LABEL]=ns_lease.label;
 r[CMOC_F_WIDTH]=ns_lease.width;
 r[CMOC_F_CM_BUILD_TAG]=ns_cm_lifecycle.build_tag;
 r[CMOC_F_CM_REMOVE_TAG]=ns_cm_lifecycle.remove_tag;
 assert(ns_owner_new_request(CMOC_ACTION_SERVICE,CMOC_GRAPH));
}

static void lost_graph_reply(void){
 start_graph();
 g_registered=ns_cd_sent=ns_f0_sent=ns_cm_sent=1;
 struct req disconnect={.fn=0xccf};
 assert(d6_begin_method(&disconnect));
 struct release_record old={.generation=perm_generation,.context=g_ctx,.function=0xccf,
                            .tag=disconnect.pend.sender_handle,.state=DELIVERY_UNKNOWN};
 release_write(&control.mutation[MUT_DISCONNECT],old);
 d6_parked[D6_REGISTRATION].active=1;
 assert(!ns_owner_cancel()&&!ns_owner_cancel_pending());
 d6_parked[D6_REGISTRATION].active=0;
 d6_parked[D6_MAP].active=1;
 assert(!ns_owner_cancel()&&!ns_owner_cancel_pending());
 d6_parked[D6_MAP].active=0;
 d6_parked[D6_DISCONNECT].active=1;
 d6_parked_count=perm_d6_unsettled=1;
 assert(!ns_owner_cancel()&&ns_owner_cancel_pending());
 struct cmoc_record reply=request();
 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCEL_REMOVE;
 reply.field[CMOC_F_FLAGS]|=CMOC_VALID;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 clock_ms+=CMOC_TTL_MS+1;
 issue(drained,perm_generation);
 assert(!ns_owner_cancel()&&!removes);
 reply.field[CMOC_F_STAMP_MS]=clock_ms;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(ns_owner_cancel()==CMOC_STATE_CANCEL_REMOVE);
 navsd_cancel_remove();
 navsd_cancel_remove();
 assert(removes==1&&ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING);
 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCEL_RELEASE;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(ns_owner_cancel()==CMOC_STATE_CANCEL_RELEASE);
 navsd_cancel_release();
 navsd_cancel_release();
 assert(releases==1&&ns_lease.state==NAV_RELEASING);
 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCELLED_GRAPH;
 reply.field[CMOC_F_FLAGS]|=CMOC_SOURCE_RETIRED|CMOC_NATIVE_RELEASE;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(ns_owner_cancel()==CMOC_STATE_CANCELLED_GRAPH);
 route_gap=1;
 assert(!navsd_cancel_cleanup()&&unregisters==1);
 issue(drained,perm_generation);
 assert(navsd_cancel_cleanup()&&unregisters==4);
 assert(ns_lease.state==NAV_IDLE&&ns_cm_lifecycle.phase==NAV_CM_RETIRED);
 assert(!d6_parked_count&&!d6_parked[D6_DISCONNECT].active);
 struct release_record after={0};
 assert(release_read(&control.mutation[MUT_DISCONNECT],&after));
 assert(after.state==old.state&&after.tag==old.tag);
 assert(release_read(&control.mutation[MUT_RELEASE],&after));
 assert(after.state==DELIVERY_UNKNOWN&&after.tag==ns_token);
 assert(!navsd_cross_child_retire());

 /* A new leg uses the same process/context, but never the old wire tags. */
 uint32_t previous=perm_generation, previous_serial=ns_owner.serial;
 ns_reset_session();
 ns_token=++perm_generation;
 assert(ns_owner.serial==previous_serial&&!ns_owner.cancelled&&!ns_owner_cancel_pending());
 struct req successor={.fn=0xccf};
 assert(d6_begin_method(&successor));
 assert(successor.pend.sender_handle!=old.tag);
 U8 old_tag[]={old.tag>>8,old.tag,0,1};
 const struct gfx_view old_reply={.function=0xccf,.operation=13,.payload=old_tag,.payload_len=4};
 assert(!gfx_method_reply_matches(&successor.pend,&old_reply));

 assert(nav_lease_begin(&ns_lease,ns_token,g_ctx,14));
 ns_lease.state=NAV_RELEASING;
 ns_lease.handle=90;
 after.generation=perm_generation;
 after.tag=ns_token;
 release_write(&control.mutation[MUT_RELEASE],after);
 U8 old_release[28]={0};
 old_release[0]=21;
 old_release[3]=0xf0;
 old_release[4]=ns_lease.local_instance;
 old_release[5]=0x0f;
 old_release[6]=0x0b;
 old_release[7]=12;
 old_release[9]=7;
 ns_w16(old_release+22,ns_lease.handle);
 ns_w32(old_release+24,previous);
 assert(ns_lease_recv(34,old_release,sizeof old_release)==NAV_IGNORE);
 assert(ns_lease.state==NAV_RELEASING);
 ns_w32(old_release+24,ns_token);
 assert(ns_lease_recv(34,old_release,sizeof old_release)==NAV_RELEASED);
}

static void lost_cm_remove_reply(void){
 start_graph();
 issue(drained&~AA_PERM_CANCEL_OWN,perm_generation);
 ns_owner.fault=0;
 struct cmoc_record bound=ns_owner.request;
 bound.field[CMOC_F_STATE]=CMOC_STATE_BOUND;
 bound.field[CMOC_F_STAMP_MS]=clock_ms;
 bound.field[CMOC_F_FLAGS]=CMOC_GRAPH|CMOC_VALID;
 bound.field[CMOC_F_SLOT]=UINT32_MAX;
 assert(cmoc_lane_write(&owner_page.response,&bound));
 ns_cm_cleanup_step();
 assert(removes==1&&ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING);
 assert(!ns_owner.remove_seen);
 ns_owner.fault=1;

 issue(drained,perm_generation);
 assert(!ns_owner_cancel()&&ns_owner_cancel_pending());
 struct cmoc_record reply=request();
 assert(reply.field[CMOC_F_FLAGS]==(CMOC_GRAPH|CMOC_ALLOCATED));
 assert(reply.field[CMOC_F_CM_PHASE]==NAV_CM_REMOVE_PENDING);
 assert(reply.field[CMOC_F_CM_REMOVE_TAG]==ns_cm_lifecycle.remove_tag);
 reply.field[CMOC_F_FLAGS]|=CMOC_VALID;
 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCEL_REMOVE;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(!ns_owner_cancel()&&removes==1);
 navsd_cancel_remove();
 assert(removes==1&&ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING);

 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCEL_RELEASE;
 ++reply.field[CMOC_F_CM_REMOVE_TAG];
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(!ns_owner_cancel()&&!releases);
 --reply.field[CMOC_F_CM_REMOVE_TAG];
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(ns_owner_cancel()==CMOC_STATE_CANCEL_RELEASE);
 navsd_cancel_release();
 navsd_cancel_release();
 assert(releases==1&&removes==1);
 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCELLED_GRAPH;
 reply.field[CMOC_F_FLAGS]|=CMOC_SOURCE_RETIRED|CMOC_NATIVE_RELEASE;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(ns_owner_cancel()==CMOC_STATE_CANCELLED_GRAPH);
 assert(navsd_cancel_cleanup());
 assert(!ns_owner.remove_seen&&ns_cm_lifecycle.phase==NAV_CM_RETIRED);
}

static void lost_allocate_reply(int with_release_permission){
 start();
 ns_lease.state=NAV_WAIT_LATE;
 release_write(&control.mutation[MUT_ALLOCATE],(struct release_record){
  .generation=perm_generation,.context=g_ctx,.function=0xf0a,.tag=ns_token,
  .resource=(unsigned)ns_lease.local_instance<<16,.endpoint=0xffff0000u,.state=DELIVERY_UNKNOWN
 });
 assert(!ns_owner_cancel()&&!ns_owner_cancel_pending());
 ns_owner.epoch=4;
 assert(!ns_owner_cancel()&&ns_owner_cancel_pending());
 struct cmoc_record reply=request();
 uint32_t *r=reply.field;
 assert(r[CMOC_F_FLAGS]==(CMOC_PREPARE|CMOC_ALLOCATED)&&r[CMOC_F_OWNER_EPOCH]==4);
 assert(!r[CMOC_F_HANDLE]&&!r[CMOC_F_LABEL]&&!r[CMOC_F_WIDTH]&&!r[CMOC_F_CM_BUILD_TAG]);
 r[CMOC_F_FLAGS]|=CMOC_VALID;
 r[CMOC_F_HANDLE]=90;
 r[CMOC_F_LABEL]=42;
 r[CMOC_F_WIDTH]=32;
 if(with_release_permission){
  r[CMOC_F_STATE]=CMOC_STATE_CANCEL_RELEASE;
  r[CMOC_F_HANDLE]=0xffff;
  assert(cmoc_lane_write(&owner_page.response,&reply));
  assert(!ns_owner_cancel()&&!ns_owner.cancel_lease.width);
  r[CMOC_F_HANDLE]=90;
  assert(cmoc_lane_write(&owner_page.response,&reply));
  assert(ns_owner_cancel()==CMOC_STATE_CANCEL_RELEASE);
  navsd_cancel_release();
  navsd_cancel_release();
  assert(releases==1&&ns_lease.state==NAV_WAIT_LATE&&!ns_lease.handle&&!ns_ever_owned);
  struct release_record actual={0};
  assert(release_read(&control.mutation[MUT_RELEASE],&actual));
  assert(actual.state==DELIVERY_UNKNOWN&&actual.tag==ns_token);
  assert(actual.resource==((unsigned)ns_lease.local_instance<<16|90));
  struct cmoc_record refused=request();
  refused.field[CMOC_F_STATE]=CMOC_STATE_FAULT;
  refused.field[CMOC_F_ERROR]=CMOC_ERROR_CANCEL_OWN;
  refused.field[CMOC_F_FLAGS]=0;
  assert(cmoc_lane_write(&owner_page.response,&refused));
  assert(!ns_owner_cancel()&&ns_owner_cancel_pending()&&!ns_owner.cancel_refused);
  r[CMOC_F_STATE]=CMOC_STATE_CANCELLED_EMPTY;
  r[CMOC_F_FLAGS]|=CMOC_RELEASE_CONFIRMED;
  assert(cmoc_lane_write(&owner_page.response,&reply));
  assert(!ns_owner_cancel()); /* F0B wire ACK has yet to reach the client. */
  U8 ack[28]={0};
  ack[0]=21;
  ack[3]=0xf0;
  ack[4]=ns_lease.local_instance;
  ack[5]=0x0f;
  ack[6]=0x0b;
  ack[7]=12;
  ack[9]=7;
  ns_w16(ack+22,90);
  ns_w32(ack+24,ns_token);
  assert(ns_lease_recv(34,ack,sizeof ack)==NAV_IGNORE);
  assert(release_read(&control.mutation[MUT_RELEASE],&actual)&&actual.state==ACKED);
  assert(ns_lease.state==NAV_WAIT_LATE&&!ns_ever_owned);
  ++r[CMOC_F_LABEL];
  assert(cmoc_lane_write(&owner_page.response,&reply));
  assert(!ns_owner_cancel());
  --r[CMOC_F_LABEL];
 }else{
  r[CMOC_F_STATE]=CMOC_STATE_CANCELLED_EMPTY;
  r[CMOC_F_FLAGS]|=CMOC_NATIVE_RELEASE;
 }
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(ns_owner_cancel()==CMOC_STATE_CANCELLED_EMPTY);
 if(!with_release_permission)navsd_cancel_release();
 assert(navsd_cancel_cleanup());
 assert(ns_lease.state==NAV_IDLE&&!ns_ever_owned);
 struct release_record allocate={0};
 assert(release_read(&control.mutation[MUT_ALLOCATE],&allocate));
 assert(allocate.state==DELIVERY_UNKNOWN&&allocate.tag==ns_token);
 if(!with_release_permission)assert(!releases&&!control.mutation[MUT_RELEASE].sequence);
}

static void uncertain_unregister(void){
 start();
 assert(!ns_owner_cancel()&&ns_owner_cancel_pending());
 struct cmoc_record reply=request();
 reply.field[CMOC_F_STATE]=CMOC_STATE_CANCELLED_EMPTY;
 reply.field[CMOC_F_FLAGS]|=CMOC_VALID;
 assert(cmoc_lane_write(&owner_page.response,&reply));
 assert(ns_owner_cancel()==CMOC_STATE_CANCELLED_EMPTY);
 ns_cd_sent=1;
 fail_unreg=1;
 assert(!navsd_cancel_cleanup()&&unregisters==1);
 fail_unreg=0;
 assert(!navsd_cancel_cleanup()&&unregisters==1);
}

int main(void){
 empty_prepare();
 lost_allocate_reply(1);
 lost_allocate_reply(0);
 uncertain_unregister();
 lost_graph_reply();
 lost_cm_remove_reply();
 puts("PASS drained client cancellation, exact CM receipt, ordered F01 and unchanged remote ACK ledger");
}
