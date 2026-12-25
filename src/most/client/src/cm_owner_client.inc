/* One request writer on the SAL worker. Keep the mapping and monotonically
 * increasing request serial across clean generations of this child. */
#include "../../common/cm_owner_protocol.h"
#include "../../common/cm_owner_posix.h"
#include "../../common/process_identity.h"

static struct {
 struct cmoc_mapping map;
 struct cmoc_owner owner;
 uint64_t parent_start, child_start;
 struct cmoc_record request, cancel_request;
 struct nav_lease cancel_lease;
 uint32_t cancel_at;
 uint32_t serial, epoch, valid_at, last_event, last_event_epoch;
 uint32_t source, sink, slot, event, requester, tag, method;
 unsigned graph, graph_bound, retired, confirmed, fault, presence, remove_seen, disarmed;
 unsigned terminal_before_reset, close_pending, cancelled, cancel_refused;
 unsigned reset_epoch, reset_serial, allocation_version, external, d6_registered, reset_closed, unsolicited;
} ns_owner;

static void ns_owner_abort(unsigned reason){
 if(ns_owner.fault)return;
 ns_owner.fault=1;
 clear_own_go();
 ns_trace_admit(TRC_ADMIT_REVOKED);
 perm_session_abort=1;
 slog("CM_OWNER_CLIENT_FAULT",reason,"generation",perm_generation);
}

static uint64_t ns_owner_start(const uint32_t *low,const uint32_t *high){
 return (uint64_t)aa_perm_get(high)<<32 | aa_perm_get(low);
}

static int ns_owner_processes(void){
 struct aa_perm_page *page=perm_control.page;
 return aa_perm_matches(page,perm_boot,perm_parent)&&
        aa_perm_get(&page->child_pid)==perm_self&&
        (uint32_t)getpid()==perm_self&&(uint32_t)getppid()==perm_parent&&
        ns_owner_start(&page->parent_start_lo,&page->parent_start_hi)==ns_owner.parent_start&&
        ns_owner_start(&page->child_start_lo,&page->child_start_hi)==ns_owner.child_start&&
        process_identity_start(perm_parent)==ns_owner.parent_start&&
        process_identity_start(perm_self)==ns_owner.child_start;
}

static int ns_owner_join(void){
 struct aa_perm_page *page=perm_control.page;
 if(!page)return 0;
 if(ns_owner.map.page)return 1;
 ns_owner.parent_start=ns_owner_start(&page->parent_start_lo,&page->parent_start_hi);
 ns_owner.child_start=ns_owner_start(&page->child_start_lo,&page->child_start_hi);
 ns_owner.owner=(struct cmoc_owner){
  (uint32_t)perm_boot,(uint32_t)(perm_boot>>32),perm_parent,
  (uint32_t)ns_owner.parent_start,(uint32_t)(ns_owner.parent_start>>32)};
 return ns_owner.parent_start&&ns_owner.child_start&&ns_owner_processes()&&
        cmoc_map_join(&ns_owner.map,ppath(CMOC_PAGE_FILE),&ns_owner.owner);
}

static int ns_owner_new_request(unsigned action,unsigned flags){
 if(ns_owner.serial==UINT32_MAX){
  ns_owner_abort(CMOC_ERROR_EXHAUSTED);
  return 0;
 }
 uint32_t *f=ns_owner.request.field;
 f[CMOC_F_SERIAL]=++ns_owner.serial;
 f[CMOC_F_ACTION]=action;
 f[CMOC_F_FLAGS]=flags;
 if(ns_owner.remove_seen&&
    (action==CMOC_ACTION_SERVICE||action==CMOC_ACTION_RELEASED||action==CMOC_ACTION_CLOSE))
  f[CMOC_F_FLAGS]|=CMOC_REMOVE_SEEN;
 f[CMOC_F_OWNER_EPOCH]=ns_owner.epoch;
 ns_owner.valid_at=now_ms();
 return 1;
}

static int ns_owner_publish(void){
 uint32_t *f=ns_owner.request.field;
 f[CMOC_F_STAMP_MS]=now_ms();
 if(f[CMOC_F_ACTION]!=CMOC_ACTION_RECONCILE&&f[CMOC_F_ACTION]!=CMOC_ACTION_FINISH&&
    f[CMOC_F_ACTION]!=CMOC_ACTION_CLOSE)
  f[CMOC_F_CM_PHASE]=ns_cm_lifecycle.phase;
 if(!cmoc_lane_write(&ns_owner.map.page->request,&ns_owner.request)){
  ns_owner_abort(CMOC_ERROR_EXHAUSTED);
  return 0;
 }
 return 1;
}

/* Called only by nav_cm_receive's accepted Remove terminal path. */
static void ns_owner_cm_remove_terminal(void){
 if(ns_owner.remove_seen)return;
 ns_owner.remove_seen=1;
 uint32_t *f=ns_owner.request.field;
 unsigned action=f[CMOC_F_ACTION];
 if(!ns_owner.fault&&!ns_owner.cancel_at&&(action==CMOC_ACTION_SERVICE||action==CMOC_ACTION_RELEASED)&&
    ns_owner_new_request(action,f[CMOC_F_FLAGS])) (void)ns_owner_publish();
}

static int ns_owner_lease_same(void){
 const uint32_t *r=ns_owner.request.field;
 return r[CMOC_F_GENERATION]==perm_generation&&r[CMOC_F_CONTEXT]==g_ctx&&
        r[CMOC_F_TOKEN]==ns_token&&ns_lease.context==g_ctx&&ns_lease.token==ns_token&&
        r[CMOC_F_ALLOC_WORD]==ns_lease.alloc_u32&&r[CMOC_F_INSTANCE]==ns_lease.local_instance&&
        (!(r[CMOC_F_FLAGS]&CMOC_ALLOCATED)||(r[CMOC_F_HANDLE]==ns_lease.handle&&
          r[CMOC_F_LABEL]==ns_lease.label&&r[CMOC_F_WIDTH]==ns_lease.width))&&
        (!ns_owner.graph||(r[CMOC_F_HANDLE]==ns_lease.handle&&r[CMOC_F_LABEL]==ns_lease.label&&
         r[CMOC_F_WIDTH]==ns_lease.width&&r[CMOC_F_CM_BUILD_TAG]==ns_cm_lifecycle.build_tag&&
         r[CMOC_F_CM_REMOVE_TAG]==ns_cm_lifecycle.remove_tag&&
         ns_cm_lifecycle.context==g_ctx&&ns_cm_lifecycle.token==ns_token));
}

static int ns_owner_graph_response(const uint32_t *f){
 unsigned state=f[CMOC_F_STATE],flags=f[CMOC_F_FLAGS];
 unsigned method=flags&(CMOC_AUTOMATIC|CMOC_OWN_REMOVE);
 unsigned released=ns_owner.request.field[CMOC_F_ACTION]==CMOC_ACTION_RELEASED;
 uint32_t source=f[CMOC_F_SOURCE_INDEX],sink=f[CMOC_F_SINK_INDEX];
 uint32_t slot=f[CMOC_F_SLOT],event=f[CMOC_F_EVENT_SERIAL];
 uint32_t requester=f[CMOC_F_OP_REQUESTER],tag=f[CMOC_F_OP_TAG];
 if(!(flags&CMOC_GRAPH)||source>=10u||sink>=20u||
    (ns_owner.graph_bound&&(source!=ns_owner.source||sink!=ns_owner.sink)))return 0;
 if(state==CMOC_STATE_BOUND){
  if(flags!=(CMOC_GRAPH|CMOC_VALID)||ns_owner.event||event||
     slot!=UINT32_MAX||requester||tag)return 0;
 }else{
  if(!event||slot>=3u||(!ns_owner.event&&ns_owner.last_event_epoch==f[CMOC_F_OWNER_EPOCH]&&
     event<=ns_owner.last_event))return 0;
  if(method==CMOC_AUTOMATIC){
   if(requester!=0xffffu||tag!=0xffffu)return 0;
  }else if(method==CMOC_OWN_REMOVE){
   /* The native Remove can time out before F0B. The wire error does
    * not grant authority. The matching owner event still must prove it. */
   if((ns_cm_lifecycle.phase!=NAV_CM_REMOVE_PENDING&&ns_cm_lifecycle.phase!=NAV_CM_REMOVE_FAILED&&
       ns_cm_lifecycle.phase!=NAV_CM_RETIRED)||
      requester!=ns_cm_lifecycle.peer_node||tag!=ns_cm_lifecycle.remove_tag)return 0;
  }else return 0;
  if(ns_owner.event&&(event!=ns_owner.event||slot!=ns_owner.slot||method!=ns_owner.method||
     requester!=ns_owner.requester||tag!=ns_owner.tag))return 0;
  unsigned base=CMOC_GRAPH|CMOC_VALID|method;
  switch(state){
  case CMOC_STATE_REVOKE:
   if(method!=CMOC_AUTOMATIC||flags!=base||ns_owner.retired)return 0;
   break;
  case CMOC_STATE_RELEASE_OK:
   if(method!=CMOC_OWN_REMOVE||ns_owner.confirmed||
      (flags!=base&&(!released||flags!=(base|CMOC_RELEASE_CONFIRMED))))return 0;
   break;
  case CMOC_STATE_CM_RETIRED:
   if(flags!=(base|CMOC_SOURCE_RETIRED|(released?CMOC_RELEASE_CONFIRMED:0u))||
      (method==CMOC_OWN_REMOVE&&!released)||
      (method==CMOC_AUTOMATIC&&!ns_owner.remove_seen&&
       (ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING||
        ns_cm_lifecycle.phase==NAV_CM_REMOVE_FAILED)))return 0;
   ns_owner.retired=1;
   ns_owner.confirmed=released;
   break;
  default:return 0;
  }
  ns_owner.slot=slot;
  ns_owner.event=event;
  ns_owner.last_event=event;
  ns_owner.last_event_epoch=f[CMOC_F_OWNER_EPOCH];
  ns_owner.method=method;
  ns_owner.requester=requester;
  ns_owner.tag=tag;
 }
 ns_owner.graph_bound=1;
 ns_owner.source=source;
 ns_owner.sink=sink;
 if(method==CMOC_AUTOMATIC&&!perm_session_abort){
  clear_own_go();
  ns_trace_admit(TRC_ADMIT_REVOKED);
  perm_session_abort=1;
 }
 return 1;
}

#include "cm_reset_client.inc"

/* Only a current snapshot authorizes work. A torn snapshot or an
 * outstanding request transition confers no authority during that turn. */
static unsigned ns_owner_tick(void){
 uint32_t *r=ns_owner.request.field;
 unsigned action=r[CMOC_F_ACTION];
 if(!perm_enabled||!action||action==CMOC_ACTION_CLOSE||ns_owner.fault||ns_owner.cancel_at)return 0;
 if(ns_owner.disarmed)return CMOC_STATE_DISARMED;
 if(g_clock_bad||!ns_owner_processes()||
    !cmoc_map_current(&ns_owner.map,ppath(CMOC_PAGE_FILE),&ns_owner.owner)){
  ns_owner_abort(CMOC_ERROR_OWNER);
  return 0;
 }
 if(!ns_owner_lease_same()){
  ns_owner_abort(CMOC_ERROR_LEASE);
  return 0;
 }
 if(!ns_owner_publish())return 0;
 struct cmoc_record response;
 uint32_t *f=response.field;
 if(!cmoc_lane_read(&ns_owner.map.page->response,&response)||f[CMOC_F_SERIAL]<r[CMOC_F_SERIAL]){
  if(!aa_perm_fresh(now_ms(),ns_owner.valid_at,CMOC_TTL_MS))ns_owner_late();
  return 0;
 }
 if(f[CMOC_F_SERIAL]!=r[CMOC_F_SERIAL]||f[CMOC_F_ACTION]!=action||
    !cmoc_identity_same(&ns_owner.request,&response)||
    (!f[CMOC_F_OWNER_EPOCH]&&action!=CMOC_ACTION_DISARM)||
    (ns_owner.epoch&&f[CMOC_F_OWNER_EPOCH]!=ns_owner.epoch)){
  ns_owner_abort(CMOC_ERROR_EPOCH);
  return 0;
 }
 uint32_t now=now_ms();
 if(!aa_perm_fresh(now,f[CMOC_F_STAMP_MS],CMOC_TTL_MS)){
  ns_owner_late();
  return 0;
 }
 if(f[CMOC_F_STATE]==CMOC_STATE_FAULT||f[CMOC_F_ERROR]){
  ns_owner_abort(f[CMOC_F_ERROR]?f[CMOC_F_ERROR]:CMOC_ERROR_OPERATION);
  return 0;
 }
 if(f[CMOC_F_STATE]==CMOC_STATE_NATIVE_REVOKED){
  if(f[CMOC_F_FLAGS]||!f[CMOC_F_ALLOC_VERSION]||ns_owner.reset_serial||
     (ns_owner.allocation_version&&ns_owner.allocation_version!=f[CMOC_F_ALLOC_VERSION])){
   ns_owner_abort(CMOC_ERROR_MUTATION);return 0;
  }
  ns_owner.allocation_version=f[CMOC_F_ALLOC_VERSION];
  ns_owner.epoch=f[CMOC_F_OWNER_EPOCH];
  if(!ns_owner.unsolicited){ns_owner.unsolicited=1;ns_owner_revoke();}
  ns_owner.valid_at=now;
  return 0;
 }
 if(action==CMOC_ACTION_DISARM){
  if(f[CMOC_F_STATE]!=CMOC_STATE_DISARMED||f[CMOC_F_FLAGS]!=r[CMOC_F_FLAGS]||
     f[CMOC_F_OWNER_EPOCH]!=ns_owner.epoch||f[CMOC_F_CM_PHASE]!=r[CMOC_F_CM_PHASE]||
     f[CMOC_F_RESET_SERIAL]||f[CMOC_F_RESET_EPOCH]||f[CMOC_F_ALLOC_VERSION]){
   ns_owner_abort(CMOC_ERROR_MUTATION);
   return 0;
  }
  ns_owner.disarmed=1;
  return CMOC_STATE_DISARMED;
 }
 if(f[CMOC_F_STATE]==CMOC_STATE_RESET_WAIT || f[CMOC_F_STATE]==CMOC_STATE_RESET_CLEAR ||
    f[CMOC_F_STATE]==CMOC_STATE_RESET_CLOSED){
  if(!ns_reset_response(f)){ns_owner_abort(CMOC_ERROR_MUTATION);return 0;}
  ns_owner.valid_at=now;
  return f[CMOC_F_STATE];
 }
 if(ns_owner.reset_serial || f[CMOC_F_RESET_SERIAL] || f[CMOC_F_RESET_EPOCH]){
  ns_owner_abort(CMOC_ERROR_EPOCH);
  return 0;
 }
 if(f[CMOC_F_STATE]==CMOC_STATE_NONE&&!(f[CMOC_F_FLAGS]&CMOC_VALID)){
  if(!aa_perm_fresh(now,ns_owner.valid_at,CMOC_TTL_MS))ns_owner_abort(CMOC_ERROR_OPERATION);
  return 0;
 }
 if(ns_owner.graph){
  if(!ns_owner_graph_response(f)){
   ns_owner_abort(CMOC_ERROR_SOURCE);
   return 0;
  }
 }else if(f[CMOC_F_STATE]!=CMOC_STATE_BOUND||f[CMOC_F_FLAGS]!=(CMOC_PREPARE|CMOC_VALID)||
          f[CMOC_F_EVENT_SERIAL]){
  ns_owner_abort(CMOC_ERROR_OPERATION);
  return 0;
 }
 ns_owner.epoch=f[CMOC_F_OWNER_EPOCH];
 ns_owner.valid_at=now;
 return f[CMOC_F_STATE];
}

static int ns_owner_prepare(void){
 if(!ns_owner_join()){
  ns_owner_abort(CMOC_ERROR_HEADER);
  return 0;
 }
 uint32_t *f=ns_owner.request.field;
 f[CMOC_F_BOOT_LO]=ns_owner.owner.boot_lo;
 f[CMOC_F_BOOT_HI]=ns_owner.owner.boot_hi;
 f[CMOC_F_PARENT_PID]=perm_parent;
 f[CMOC_F_PARENT_START_LO]=(uint32_t)ns_owner.parent_start;
 f[CMOC_F_PARENT_START_HI]=(uint32_t)(ns_owner.parent_start>>32);
 f[CMOC_F_CHILD_PID]=perm_self;
 f[CMOC_F_CHILD_START_LO]=(uint32_t)ns_owner.child_start;
 f[CMOC_F_CHILD_START_HI]=(uint32_t)(ns_owner.child_start>>32);
 f[CMOC_F_GENERATION]=perm_generation;
 f[CMOC_F_CONTEXT]=g_ctx;
 f[CMOC_F_TOKEN]=ns_token;
 f[CMOC_F_ALLOC_WORD]=ns_lease.alloc_u32;
 f[CMOC_F_INSTANCE]=ns_lease.local_instance;
 if(!ns_owner_new_request(CMOC_ACTION_BIND,CMOC_PREPARE))return 0;
 unsigned started=now_ms();
 for(unsigned turn=0;turn<=CMOC_WAIT_MS/100u;++turn){
  if(ns_owner_tick()==CMOC_STATE_BOUND)return 1;
  if(ns_owner.reset_serial)return 0;
  if(ns_owner.fault||ns_leg_abort()||now_ms()-started>=CMOC_WAIT_MS)break;
  struct ns_ev event;
  ns_poll(100,&event);
 }
 /* A denied PREPARE submitted no F0A. Revoke this attempt, keeping an
  * unchanged process able to report a delayed first observation. */
 ns_owner_revoke();
 return 0;
}

static void ns_owner_bind_graph(void){
 if(!ns_owner.epoch||ns_owner.fault||ns_owner.reset_serial||ns_owner.cancel_at)return;
 uint32_t *f=ns_owner.request.field;
 if(!ns_owner.graph){
  if(ns_lease.state!=NAV_OWNED||ns_cm_lifecycle.phase!=NAV_CM_LIVE)return;
  f[CMOC_F_HANDLE]=ns_lease.handle;
  f[CMOC_F_LABEL]=ns_lease.label;
  f[CMOC_F_WIDTH]=ns_lease.width;
  f[CMOC_F_CM_BUILD_TAG]=ns_cm_lifecycle.build_tag;
  f[CMOC_F_CM_REMOVE_TAG]=ns_cm_lifecycle.remove_tag;
  ns_owner.graph=1;
  if(!ns_owner_new_request(CMOC_ACTION_BIND,CMOC_GRAPH))return;
 }
 if(f[CMOC_F_ACTION]==CMOC_ACTION_BIND&&ns_owner_tick()&&!ns_owner.reset_serial&&
    ns_owner_new_request(CMOC_ACTION_SERVICE,CMOC_GRAPH)) (void)ns_owner_publish();
}

static void ns_owner_service(void){
 ns_owner_bind_graph();
 (void)ns_owner_tick();
}

static int ns_owner_forward(void){
 return !ns_owner.unsolicited&&!ns_owner.reset_serial&&
        ns_owner.request.field[CMOC_F_ACTION]==CMOC_ACTION_SERVICE&&ns_owner.graph_bound&&
        ns_owner_tick()==CMOC_STATE_BOUND&&!ns_owner.event;
}

static int ns_owner_wait_graph(void){
 unsigned started=now_ms();
 for(unsigned turn=0;turn<=CMOC_WAIT_MS/100u;++turn){
  ns_owner_service();
  if(ns_owner_forward())return 1;
  if(ns_owner.fault||ns_leg_abort()||now_ms()-started>=CMOC_WAIT_MS||
     ns_lease.state!=NAV_OWNED||ns_cm_lifecycle.phase!=NAV_CM_LIVE)break;
  struct ns_ev event;
  ns_poll(100,&event);
 }
 return 0;
}

static int ns_owner_raw_deallocate(const U8 *p,unsigned n){
 return perm_enabled&&p&&n>=8&&p[3]==0xcd&&p[5]==1&&p[6]==2&&p[7]==6;
}

/* A native terminal may be late but must name the already submitted
 * mutation of this generation. PREPARE itself never submits allocation. */
static int ns_owner_allocator_reply(const U8 *p,unsigned n){
 if(!perm_enabled||!p||n<21||p[3]!=0xf0||p[5]!=0x0f||
    (p[6]!=0x0a&&p[6]!=0x0b))return 1;
 unsigned releasing=p[6]==0x0b;
 const struct release_lane *lane=&perm_control.page->mutation[releasing?MUT_RELEASE:MUT_ALLOCATE];
 struct release_record record;
 return release_read(lane,&record)&&record.generation==perm_generation&&
        record.context==g_ctx&&record.function==(0x0f00u|p[6])&&
        record.tag==ns_lease.alloc_u32&&
        (record.state==SUBMITTED||record.state==DELIVERY_UNKNOWN)&&
        (!releasing||p[4]==ns_lease.local_instance);
}

static int ns_owner_ccf_unsubmitted(void){
 const struct release_lane *lane=&perm_control.page->mutation[MUT_DISCONNECT];
 struct release_record record;
 return !aa_perm_get(&lane->sequence)||
        (release_read(lane,&record)&&
         (record.generation<perm_generation||
          (record.generation==perm_generation&&record.state==NOT_SUBMITTED)));
}

static int ns_owner_old_method(unsigned slot,unsigned function,int *positive){
 const struct release_lane *lane=&perm_control.page->mutation[slot];
 struct release_record record;
 *positive=0;
 if(!aa_perm_get(&lane->sequence))return 1;
 if(!release_read(lane,&record))return 0;
 if(record.generation!=perm_generation)return record.generation<perm_generation;
 if(record.context!=g_ctx||record.function!=function||!record.tag||record.state!=ACKED)return 0;
 *positive=record.result==13u;
 return *positive||(slot==MUT_CONNECT&&record.result==9u);
}

static int ns_owner_d6_quiet(void){
 int connected,disconnected;
 return !perm_d6_unsettled&&!perm_cleanup_unknown&&
        ns_owner_old_method(MUT_CONNECT,0xcce,&connected)&&
        ns_owner_old_method(MUT_DISCONNECT,0xccf,&disconnected)&&
        (!connected||disconnected);
}

/* An automatic event adds native retirement and current read-only
 * presence to the first outstanding CCF. */
static int ns_owner_before_ccf(int read_only){
 unsigned state=ns_owner_tick();
 if(ns_owner.reset_serial){
  int connected;
  if(!ns_owner.graph_bound || state!=CMOC_STATE_RESET_CLEAR || !ns_reset_request(0) ||
     !g_registered || !ns_owner_old_method(MUT_CONNECT,0xcceu,&connected) || !connected ||
     !ns_owner_ccf_unsubmitted() || !perm_cleanup_route())return 0;
 }else{
  if(!ns_owner.graph_bound||!state||ns_owner.unsolicited)return 0;
  if(!ns_owner.event)return state==CMOC_STATE_BOUND;
 if(ns_owner.method!=CMOC_AUTOMATIC||state!=CMOC_STATE_CM_RETIRED||ns_owner.confirmed)
  return 0;
 }
 if(!ns_owner.presence||(!d6_close_needs_presence&&
    now_ms()-d6_close_probe_at>=PROBE_WAIT_MS)){
  ns_owner.presence=1;
  d6_close_needs_presence=1;
  d6_close_probe_attempted=0;
  gfx_pending_end(&d6_close_probe);
 }
 return read_only||!d6_close_needs_presence;
}

static int ns_owner_release_allowed(void){
 if(!ns_owner_d6_quiet() || ns_owner.reset_serial || ns_owner.unsolicited)return 0;
 unsigned state=ns_owner_tick();
 if(!ns_owner.graph&&(ns_cm_lifecycle.phase==NAV_CM_NONE||
     ns_cm_lifecycle.phase==NAV_CM_BUILD_FAILED))return state==CMOC_STATE_BOUND;
 return (state==CMOC_STATE_CM_RETIRED&&ns_owner.method==CMOC_AUTOMATIC&&!ns_owner.confirmed)||
        (state==CMOC_STATE_RELEASE_OK&&ns_owner.method==CMOC_OWN_REMOVE);
}

static int ns_reset_ready(int finishing){
 if(!ns_owner.reset_serial || !ns_reset_request(finishing))return 0;
 unsigned state=ns_owner_tick();
 if(state==CMOC_STATE_RESET_CLEAR && d6_close_required && !d6_parked_count &&
    ns_owner_ccf_unsubmitted()){
  struct release_record conn;
  if(release_read(&perm_control.page->mutation[MUT_CONNECT],&conn)&&
     conn.generation==perm_generation&&conn.context==g_ctx&&conn.function==0xcceu&&
     conn.tag&&conn.state==ACKED&&conn.result==9u)
   d6_close_required=perm_d6_unsettled=0; /* No submitted Disconnect to cancel. */
 }
 if(!ns_owner_d6_quiet() || !perm_cleanup_route())return 0;
 if(finishing){
  if(state!=CMOC_STATE_RESET_CLOSED)return 0;
  ns_owner.reset_closed=1;
  if(ns_owner.graph)ns_owner.confirmed=1;
  return 1;
 }
 if(state!=CMOC_STATE_RESET_CLEAR)return 0;
 if(ns_lease.state==NAV_OWNED){
  /* The owner observed the stock destruction of this exact allocation.
   * MUT_RELEASE stays untouched. No F0B was sent on this path. */
  ns_owner.external=1;
  ns_released=1;
  ns_lease.state=NAV_IDLE;
  slog("CM_RESET_NATIVE_RELEASE",ns_lease.handle,"generation",perm_generation);
 }
 if(ns_owner.graph)ns_owner.retired=ns_owner.confirmed=1;
 if(ns_cm_lifecycle.phase==NAV_CM_LIVE||ns_cm_lifecycle.phase==NAV_CM_REMOVE_FAILED){
  ns_cm_lifecycle.phase=NAV_CM_RETIRED;
  (void)ns_reset_request(0);
  return 0;
 }
 return nav_cm_quiet(&ns_cm_lifecycle);
}

static void ns_owner_reconcile(void){
 if(ns_owner.reset_serial){(void)ns_reset_ready(0);return;}
 if(!perm_enabled||!ns_owner.graph||!ns_released||ns_lease.state!=NAV_IDLE||
    ns_owner.fault||!perm_cleanup_route())return;
 struct release_record released;
 if(!ns_owner.event||!ns_owner_d6_quiet()||
    !release_read(&perm_control.page->mutation[MUT_RELEASE],&released)||
    released.generation!=perm_generation||released.context!=g_ctx||released.function!=0xf0b||
    released.tag!=ns_lease.alloc_u32||released.state!=ACKED||released.result||
    released.resource!=((unsigned)ns_lease.local_instance<<16|ns_lease.handle))return;
 uint32_t *f=ns_owner.request.field;
 if(f[CMOC_F_ACTION]!=CMOC_ACTION_RELEASED){
  f[CMOC_F_EVENT_SERIAL]=ns_owner.event;
  f[CMOC_F_SLOT]=ns_owner.slot;
  f[CMOC_F_SOURCE_INDEX]=ns_owner.source;
  f[CMOC_F_SINK_INDEX]=ns_owner.sink;
  f[CMOC_F_OP_REQUESTER]=ns_owner.requester;
  f[CMOC_F_OP_TAG]=ns_owner.tag;
  if(!ns_owner_new_request(CMOC_ACTION_RELEASED,CMOC_GRAPH|ns_owner.method))return;
 }
 if(ns_owner_tick()==CMOC_STATE_CM_RETIRED&&ns_owner.confirmed&&
    (ns_cm_lifecycle.phase==NAV_CM_LIVE||ns_cm_lifecycle.phase==NAV_CM_RETIRED||
     ((ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING||ns_cm_lifecycle.phase==NAV_CM_REMOVE_FAILED)&&
      (ns_owner.method==CMOC_OWN_REMOVE||ns_owner.remove_seen)))){
  if(ns_cm_lifecycle.phase==NAV_CM_RETIRED)return;
  ns_cm_lifecycle.phase=NAV_CM_RETIRED;
  slog("CM_OWNER_RECONCILED",ns_owner.event,"generation",perm_generation);
 }
}

/* Do not leave an armed PREPARE across idle, even if a bounded wait
 * ended before its first positive response. No graph can be disarmed. */
static int ns_owner_disarm(void){
 uint32_t *r=ns_owner.request.field;
 if(!r[CMOC_F_ACTION]||ns_owner.graph||ns_owner.reset_serial||ns_owner.disarmed)return 1;
 if(!perm_cleanup_route()||ns_owner.fault||!ns_owner_d6_quiet())return 0;
 if(r[CMOC_F_ACTION]!=CMOC_ACTION_DISARM){
  unsigned flags=CMOC_PREPARE;
  if(ns_ever_owned){
   if(!ns_released||ns_lease.state!=NAV_IDLE)return 0;
   flags|=CMOC_ALLOCATED|CMOC_RELEASE_CONFIRMED;
   r[CMOC_F_HANDLE]=ns_lease.handle;r[CMOC_F_WIDTH]=ns_lease.width;r[CMOC_F_LABEL]=ns_lease.label;
  }
  if(!ns_owner_new_request(CMOC_ACTION_DISARM,flags))return 0;
 }
 return ns_owner_tick()==CMOC_STATE_DISARMED;
}

static int ns_owner_no_submission(unsigned slot){
 const struct release_lane *lane=&perm_control.page->mutation[slot];
 struct release_record old;
 return !aa_perm_get(&lane->sequence) ||
        (release_read(lane,&old) && (old.generation<perm_generation ||
         (old.generation==perm_generation && old.context==g_ctx && old.state==NOT_SUBMITTED)));
}

static unsigned ns_owner_cancel_flags(void){
 if(ns_pending_registration || d6_parked[D6_REGISTRATION].active || d6_parked[D6_MAP].active)
  return 0; /* The same route cannot disambiguate a later untagged result. */
 if(ns_owner.graph){
  if(!ns_owner.graph_bound)return 0;
  unsigned phase=ns_cm_lifecycle.phase;
  /* A pending Remove already carries this graph's exact old tag. CM
   * can observe its native terminal while the SAL reply is missing. */
  if(phase==NAV_CM_LIVE || phase==NAV_CM_REMOVE_PENDING)return CMOC_GRAPH|CMOC_ALLOCATED;
  if((phase==NAV_CM_RETIRED || phase==NAV_CM_REMOVE_FAILED) && ns_owner.remove_seen)
   return CMOC_GRAPH|CMOC_ALLOCATED|CMOC_REMOVE_SEEN;
  return 0;
 }
 if((ns_cm_lifecycle.phase!=NAV_CM_NONE && ns_cm_lifecycle.phase!=NAV_CM_BUILD_FAILED) ||
    !ns_owner_no_submission(MUT_CONNECT) || !ns_owner_no_submission(MUT_DISCONNECT) ||
    !ns_owner_no_submission(MUT_MAP) || !ns_owner_no_submission(MUT_RELEASE))return 0;
 if(!ns_ever_owned && ns_lease.state==NAV_IDLE && ns_owner_no_submission(MUT_ALLOCATE))return CMOC_PREPARE;
 struct release_record allocate;
 if(!release_read(&perm_control.page->mutation[MUT_ALLOCATE],&allocate) ||
    allocate.generation!=perm_generation || allocate.context!=g_ctx ||
    allocate.function!=0xf0a || allocate.tag!=ns_lease.alloc_u32 ||
    allocate.resource!=((unsigned)ns_lease.local_instance<<16) || allocate.endpoint!=0xffff0000u)return 0;
 if(!ns_ever_owned && ns_lease.state==NAV_FAILED && allocate.state==ACKED &&
    allocate.result && allocate.result==ns_lease.status)
  return CMOC_PREPARE;
 if(ns_owner.epoch &&
    (((ns_lease.state==NAV_WAIT_LATE || ns_lease.state==NAV_ALLOCATING) &&
      (allocate.state==SUBMITTED || allocate.state==DELIVERY_UNKNOWN)) ||
     (ns_lease.state==NAV_OWNED && allocate.state==ACKED && !allocate.result)))
  return CMOC_PREPARE|CMOC_ALLOCATED;
 return 0;
}

/* A native observation carries a release-only tuple. Keep it separate
 * from the lease FSM, whose F0A result may still arrive over SAL. */
static int ns_owner_cancel_tuple(const uint32_t *f){
 struct nav_lease *lease=&ns_owner.cancel_lease;
 if(f[CMOC_F_HANDLE]>=0xffffu || !f[CMOC_F_LABEL] ||
    f[CMOC_F_LABEL]>=0xffffu || f[CMOC_F_WIDTH]!=32u)return 0;
 if(ns_ever_owned && (f[CMOC_F_HANDLE]!=ns_lease.handle || f[CMOC_F_LABEL]!=ns_lease.label ||
                      f[CMOC_F_WIDTH]!=ns_lease.width))return 0;
 if(lease->width)return f[CMOC_F_HANDLE]==lease->handle && f[CMOC_F_LABEL]==lease->label &&
                       f[CMOC_F_WIDTH]==lease->width;
 *lease=ns_lease;
 lease->handle=(uint16_t)f[CMOC_F_HANDLE];
 lease->label=(uint16_t)f[CMOC_F_LABEL];
 lease->width=(uint16_t)f[CMOC_F_WIDTH];
 lease->state=f[CMOC_F_STATE]==CMOC_STATE_CANCEL_RELEASE ? NAV_OWNED : NAV_IDLE;
 return 1;
}

static int ns_owner_cancel_lease_reply(unsigned src,const U8 *p,unsigned n){
 struct nav_lease *lease=&ns_owner.cancel_lease;
 if(!ns_owner.cancel_at || !lease->width || !p || n<21 || p[5]!=0x0f || p[6]!=0x0b)return 0;
 enum nav_event event=nav_lease_receive(lease,src,p,n);
 if(event==NAV_RELEASED || event==NAV_RELEASE_FAILED)
  perm_ledger_ack(MUT_RELEASE,lease->alloc_u32,lease->status);
 return 1;
}

/* Preserve the old owner request for ordinary cleanup after an explicit
 * refusal. Only the exact release-only terminal can revoke local obligations.
 * The remote delivery ledger keeps its original observations. */
static unsigned ns_owner_cancel(void){
 if(ns_owner.cancelled)return ns_owner.cancelled;
 if(!perm_cancel_route() || ns_owner.cancel_refused || ns_owner.disarmed ||
    !ns_owner.request.field[CMOC_F_ACTION] || !ns_owner.map.page ||
    g_clock_bad || !ns_owner_processes() || !ns_owner_lease_same() ||
    !cmoc_map_current(&ns_owner.map,ppath(CMOC_PAGE_FILE),&ns_owner.owner))return 0;
 uint32_t *r=ns_owner.cancel_request.field;
 if(!ns_owner.cancel_at){
  unsigned flags=ns_owner_cancel_flags();
  unsigned now=now_ms();
  if(!flags || !now || ns_owner.serial==UINT32_MAX)return 0;
  ns_owner.cancel_request=(struct cmoc_record){0};
  unsigned last=flags&CMOC_GRAPH ? CMOC_F_CM_REMOVE_TAG : CMOC_F_INSTANCE;
  for(unsigned i=CMOC_F_BOOT_LO;i<=last;++i)r[i]=ns_owner.request.field[i];
  r[CMOC_F_SERIAL]=++ns_owner.serial;
  r[CMOC_F_ACTION]=CMOC_ACTION_CANCEL_OWN;
  r[CMOC_F_FLAGS]=flags;
  r[CMOC_F_OWNER_EPOCH]=ns_owner.epoch;
  r[CMOC_F_CM_PHASE]=ns_cm_lifecycle.phase;
  ns_owner.cancel_at=now;
  slog("CM_CANCEL_OWN_REQUEST",flags,"generation",perm_generation);
 }
 struct cmoc_record response;
 unsigned now=now_ms(), permission=0;
 if(cmoc_lane_read(&ns_owner.map.page->response,&response) &&
    response.field[CMOC_F_SERIAL]==r[CMOC_F_SERIAL]){
  const uint32_t *f=response.field;
  int allocation_only=r[CMOC_F_FLAGS]==(CMOC_PREPARE|CMOC_ALLOCATED);
  int native_tuple=allocation_only && !f[CMOC_F_ERROR] &&
                  (f[CMOC_F_STATE]==CMOC_STATE_CANCEL_RELEASE ||
                   f[CMOC_F_STATE]==CMOC_STATE_CANCELLED_EMPTY);
  for(unsigned i=0;i<CMOC_RECORD_WORDS;++i){
   if(i==CMOC_F_STAMP_MS || i==CMOC_F_FLAGS || i==CMOC_F_STATE || i==CMOC_F_ERROR)continue;
   if(native_tuple && i>=CMOC_F_HANDLE && i<=CMOC_F_WIDTH)continue;
   if(f[i]!=r[i])goto publish;
  }
  if(!aa_perm_fresh(f[CMOC_F_STAMP_MS],ns_owner.cancel_at,UINT32_MAX/2u) ||
     !aa_perm_fresh(now,f[CMOC_F_STAMP_MS],UINT32_MAX/2u))goto publish;
  unsigned flags=r[CMOC_F_FLAGS]|CMOC_VALID;
  if(f[CMOC_F_STATE]==CMOC_STATE_FAULT && f[CMOC_F_ERROR]==CMOC_ERROR_CANCEL_OWN && !f[CMOC_F_FLAGS]){
   /* A temporary release has no counterpart in the forward lease FSM.
    * Keep its delivery obligation even if CM refuses a subsequent poll. */
   if(ns_owner.cancel_lease.width && ns_owner.cancel_lease.state!=NAV_OWNED)goto publish;
   ns_owner.cancel_at=0;
   ns_owner.cancel_refused=1;
   (void)ns_owner_new_request(ns_owner.request.field[CMOC_F_ACTION],ns_owner.request.field[CMOC_F_FLAGS]);
   slog("CM_CANCEL_OWN_REFUSED",r[CMOC_F_SERIAL],"generation",perm_generation);
  }else if(!f[CMOC_F_ERROR]){
   if(r[CMOC_F_FLAGS]&CMOC_GRAPH){
    if((f[CMOC_F_STATE]==CMOC_STATE_CANCEL_RELEASE ||
        (f[CMOC_F_STATE]==CMOC_STATE_CANCEL_REMOVE && r[CMOC_F_CM_PHASE]==NAV_CM_LIVE)) &&
       f[CMOC_F_FLAGS]==flags && aa_perm_fresh(now,f[CMOC_F_STAMP_MS],CMOC_TTL_MS))
     permission=f[CMOC_F_STATE];
    flags|=CMOC_SOURCE_RETIRED;
    if(f[CMOC_F_STATE]==CMOC_STATE_CANCELLED_GRAPH &&
       (f[CMOC_F_FLAGS]==(flags|CMOC_NATIVE_RELEASE) ||
        f[CMOC_F_FLAGS]==(flags|CMOC_RELEASE_CONFIRMED)))ns_owner.cancelled=f[CMOC_F_STATE];
   }else if(allocation_only){
    if(f[CMOC_F_STATE]==CMOC_STATE_CANCEL_RELEASE && f[CMOC_F_FLAGS]==flags &&
       aa_perm_fresh(now,f[CMOC_F_STAMP_MS],CMOC_TTL_MS) && ns_owner_cancel_tuple(f))
     permission=CMOC_STATE_CANCEL_RELEASE;
    if(f[CMOC_F_STATE]==CMOC_STATE_CANCELLED_EMPTY &&
       (f[CMOC_F_FLAGS]==(flags|CMOC_NATIVE_RELEASE) ||
        (f[CMOC_F_FLAGS]==(flags|CMOC_RELEASE_CONFIRMED) &&
         ns_owner.cancel_lease.width && ns_owner.cancel_lease.state==NAV_IDLE)) &&
       ns_owner_cancel_tuple(f))ns_owner.cancelled=f[CMOC_F_STATE];
   }else if(f[CMOC_F_STATE]==CMOC_STATE_CANCELLED_EMPTY && f[CMOC_F_FLAGS]==flags)
    ns_owner.cancelled=f[CMOC_F_STATE];
  }
  if(ns_owner.cancelled||ns_owner.cancel_refused)return ns_owner.cancelled;
 }
publish:
 if(now && !g_clock_bad){
  r[CMOC_F_STAMP_MS]=now;
  if(!cmoc_lane_write(&ns_owner.map.page->request,&ns_owner.cancel_request)){
   ns_owner_abort(CMOC_ERROR_EXHAUSTED);
   return 0;
  }
 }
 return permission;
}

static int ns_owner_cancel_pending(void){return ns_owner.cancel_at!=0;}

static int ns_owner_clean(void){
 if(!perm_enabled)return 1;
 if(ns_owner.reset_serial)return ns_owner.reset_closed&&!ns_owner.fault&&perm_cleanup_route()&&
        ns_owner_tick()==CMOC_STATE_RESET_CLOSED;
 if(!ns_owner.graph)return !ns_owner.fault;
 return ns_owner_tick()==CMOC_STATE_CM_RETIRED&&ns_owner.confirmed&&
        ns_cm_lifecycle.phase==NAV_CM_RETIRED&&perm_cleanup_route();
}

static void ns_owner_close_leg(void){
 if(!ns_owner.graph||ns_owner.reset_closed||ns_owner.disarmed||ns_owner.close_pending)return;
 ns_owner.close_pending=1;
 if(!ns_owner.fault&&!ns_owner.reset_serial&&
    ns_owner_new_request(CMOC_ACTION_CLOSE,CMOC_GRAPH|ns_owner.method)){
  ns_owner.request.field[CMOC_F_CM_PHASE]=ns_cm_lifecycle.phase;
  (void)ns_owner_publish();
 }
}

/* CLEAN precedes CLOSE. Keep the old request and its resource keys while
 * parked. A terminal receipt retires bookkeeping only; no TX or other SAL
 * operation can derive live authority from it. */
static int ns_owner_close_ready(void){
 if(!ns_owner.close_pending)return 1;
 const uint32_t *r=ns_owner.request.field;
 if(ns_owner.fault||r[CMOC_F_ACTION]!=CMOC_ACTION_CLOSE)return 0;
 if(g_clock_bad||!ns_owner_processes()||
    !cmoc_map_current(&ns_owner.map,ppath(CMOC_PAGE_FILE),&ns_owner.owner)||
    !ns_owner_lease_same()){
  ns_owner_abort(CMOC_ERROR_OWNER);
  return 0;
 }
 struct cmoc_record response;
 if(cmoc_lane_read(&ns_owner.map.page->response,&response)&&
    response.field[CMOC_F_SERIAL]>=r[CMOC_F_SERIAL]){
  const uint32_t *f=response.field;
  for(unsigned i=0;i<CMOC_RECORD_WORDS;i++){
   if(i!=CMOC_F_STAMP_MS&&i!=CMOC_F_STATE&&i!=CMOC_F_FLAGS&&i!=CMOC_F_ERROR&&f[i]!=r[i]){
    ns_owner_abort(CMOC_ERROR_MUTATION);
    return 0;
   }
  }
  if(f[CMOC_F_ERROR]||f[CMOC_F_STATE]!=CMOC_STATE_NONE||f[CMOC_F_FLAGS]){
   ns_owner_abort(f[CMOC_F_ERROR]?f[CMOC_F_ERROR]:CMOC_ERROR_OPERATION);
   return 0;
  }
  /* The server never renews a completed CLOSE. The durable receipt may
   * outlive the 1800 ms live lease, but must follow this exact request. */
  uint32_t received=f[CMOC_F_STAMP_MS];
  if(!aa_perm_fresh(received,ns_owner.valid_at,UINT32_MAX/2u)||
     !aa_perm_fresh(now_ms(),received,UINT32_MAX/2u)){
   ns_owner_abort(CMOC_ERROR_EPOCH);
   return 0;
  }
  ns_owner.close_pending=0;
  return 1;
 }
 if(perm_cleanup_route())(void)ns_owner_publish();
 return 0;
}

static void ns_owner_reset(void){
 ns_owner.request=(struct cmoc_record){0};
 ns_owner.cancel_request=(struct cmoc_record){0};
 ns_owner.cancel_lease=(struct nav_lease){0};
 ns_owner.cancel_at=ns_owner.cancelled=ns_owner.cancel_refused=0;
 ns_owner.epoch=ns_owner.valid_at=0;
 ns_owner.source=ns_owner.sink=ns_owner.slot=ns_owner.event=0;
 ns_owner.requester=ns_owner.tag=ns_owner.method=0;
 ns_owner.graph=ns_owner.graph_bound=ns_owner.retired=ns_owner.confirmed=0;
 ns_owner.fault=ns_owner.presence=ns_owner.remove_seen=ns_owner.disarmed=0;
 ns_owner.terminal_before_reset=ns_owner.close_pending=0;
 ns_owner.reset_epoch=ns_owner.reset_serial=ns_owner.allocation_version=ns_owner.external=0;
 ns_owner.d6_registered=ns_owner.reset_closed=ns_owner.unsolicited=0;
}
