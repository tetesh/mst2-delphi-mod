/* navsd probe R1-remediated — guest+SD native source-server probe.
 * Lease ownership is explicit (nav_lease): an alloc timeout NEVER drops
 * ownership silently — a late F0A is still honoured, released, and
 * reported as a distinct outcome. No retry while unresolved.
 *  - kind-0 CD/1 server reg + kind-3 F0 child + kind-3 CM client reg
 *    (fb=0x03 — reply demultiplexer for BuildConnection answers)
 *  - F0/F0A allocate -> CM03/0x200 -> bounded hold (logs ALL inbound
 *    with node/handle/payload bytes) -> F0/F0B release -> unreg
 *  - ns_abort: supervisor cleanup request — FSM exits through the
 *    release+unregister path instead of dying mid-lease.
 * Never emits go or video data. Bounded; always unregisters. */
#include "nav_lease.h"
#include "cm_lifecycle.h"
static struct nav_cm_lifecycle ns_cm_lifecycle;
static void ns_cm_cleanup_step(void);
static void ns_w16(U8*p,unsigned v){p[0]=v>>8;p[1]=v;}
static void ns_w32(U8*p,U v){p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;}
static unsigned ns_local_instance=255;
static volatile int ns_abort;      /* set by the supervisor thread */
static struct nav_lease ns_lease;
static U ns_token;
#include "trace_ring.h"
/* WS-042 Gate B: envelope-aware trace records. No allocation, no I/O —
 * the preallocated ring is drained only from the FSM drain path. */
static uint8_t ns_trace_bnd(const U8*p){
 if(p[3]==0xf0)return TRC_BND_LEASE;
 if(p[3]==0x03)return TRC_BND_CM;
 if(p[3]==0xd6)return TRC_BND_D6;
 return TRC_BND_SRC;
}
static void ns_trace(uint8_t bnd,uint8_t dir,const U8*p,unsigned n,uint8_t result){
 if(!p||n<21)return;
 struct trace_meta m;
 {unsigned char*b=(unsigned char*)&m;unsigned i;for(i=0;i<sizeof m;i++)b[i]=0;}
 m.ms=(uint32_t)now_ms();m.session=ns_token;m.boundary=bnd;m.direction=dir;
 m.node=(uint16_t)(((unsigned)p[1]<<8)|p[2]);m.fb=p[3];m.instance=p[4];
 m.function=(uint16_t)(((unsigned)p[5]<<8)|p[6]);m.operation=p[7];
 if(n>=23)m.sender_handle=(uint16_t)(((unsigned)p[21]<<8)|p[22]);
 /* local_context = the ENVELOPE context field (bytes 16-19 BE), not our
  * own g_ctx — an inbound record carries the peer's echo (or 0) and the
  * decoder correlates on what the wire actually said. */
 m.local_context=((U)p[16]<<24)|((U)p[17]<<16)|((U)p[18]<<8)|p[19];
 m.result=result;
 trace_put(&m,p,n);
}
/* admission/revocation/denial records — admission is a session
 * primitive, not a wire envelope; pure state record (no raw bytes).
 * kind: TRC_ADMIT_GRANTED / REVOKED (normal teardown) / DENIED (gate
 * refused) — only a DENIED record counts as a failure. */
/* bounded dump publication io (review P2): the temp file is committed
 * by rename only after a fully-written dump AND a clean close; a
 * failure keeps the prior file (renamed to .stale), drops the partial
 * temp and publishes an error marker with the failed stage. */
static int  ns_tio_open(const char*p){return g.open(p,Q_WRONLY|Q_CREAT|Q_TRUNC,0666);}
static long ns_tio_write(int fd,const void*p,unsigned n){return g.write(fd,p,n);}
static int  ns_tio_close(int fd){return g.close(fd);}
static int  ns_tio_rename(const char*a,const char*b){return g.rename(a,b);}
static int  ns_tio_unlink(const char*p){return g.unlink(p);}
static long ns_trace_write(void *context,const void *p,unsigned n){
 return ns_tio_write(*(int*)context,p,n);
}
static const struct trace_io NS_TIO={ns_tio_open,ns_tio_write,ns_tio_close,ns_tio_rename,ns_tio_unlink};

static void ns_trace_admit(unsigned kind){
 struct trace_meta m;
 {unsigned char*b=(unsigned char*)&m;unsigned i;for(i=0;i<sizeof m;i++)b[i]=0;}
 m.ms=(uint32_t)now_ms();m.session=ns_token;m.boundary=TRC_BND_ADMIT;
 m.direction=TRC_OUT;m.operation=(uint8_t)kind;m.local_context=g_ctx;
 trace_put(&m,0,0);
}
/* WS-041 review P2: correlated CM03 accept (op13 golden) is recorded in
 * a persistent counter — nr_state.flags&2 is transient (navram_retire
 * clears it) and op12 interim statuses must never report as accepts. */
static unsigned ns_cm_accepted;
/* WS-043 R1/R2/R4-review: per-profile session state.
 * ns_leg_end/ns_leg_expired — cooperative per-profile stop budget
 * (trial_profile.stop_ms), checked inside every forward-progress wait;
 * expiry behaves like abort for NEW work but never skips mandatory
 * ownership resolution (same bounded cleanup path as ns_abort).
 * ns_video_admitted — genuine D6/video admission for the CURRENT
 * profile only (CM accept alone is reported separately and never
 * stops the matrix). */
static const struct trial_profile *ns_profile;
static unsigned ns_leg_end;
#if defined(GFXC_HOST)
static unsigned ns_test_stop_ms;      /* host-harness budget cap (tests) */
void navfull_test_stop_ms(unsigned v){ns_test_stop_ms=v;}
#endif
static int       ns_leg_expired;
static unsigned  ns_video_admitted;
static unsigned perm_session_abort, perm_ready_before, perm_reference_floor;
static int ns_leg_abort(void){
 if(ns_abort || (perm_enabled && (perm_session_abort || perm_stopping())))return 1;
 if(ns_leg_end&&!ns_leg_expired&&
    (perm_enabled ? (int32_t)(now_ms()-ns_leg_end)>=0 : now_ms()>=ns_leg_end)){
  ns_leg_expired=1;
  slog("PROFILE leg expired",ns_profile?ns_profile->id:0,"stop_ms",
       ns_profile?ns_profile->stop_ms:0);}
 return ns_leg_expired;
}
#include "nav_ram_binding.inc"
#include "source_reply.h"
#include "cleanup_ack.h"
static struct cleanup_ack_proof ns_cd_ack;
static int ns_ever_owned,ns_released;
#ifndef NAV_PROGRESS
#define NAV_PROGRESS(stage,state) ((void)0)
#endif
static unsigned ns_source_replies,ns_source_failures,ns_source_unknown;
static unsigned ns_reply_serial,ns_source_requests;
static unsigned ns_cm_seen,ns_cm_err,ns_cm03_sent,ns_hmi_ready;
#ifndef AIDNAV_HMI_PROBE_WAIT_MS
#if defined(AIDNAV_ONESHOT) && AIDNAV_ONESHOT
#define AIDNAV_HMI_PROBE_WAIT_MS 60000u
#else
#define AIDNAV_HMI_PROBE_WAIT_MS 20000u
#endif
#endif
/* WS-041 review: two-phase source state. The recovered original contract
 * emits the CD Ack only from the completion path — the Allocate Ack waits
 * for a real socket, the Deallocate Ack waits for an actual release. */
static struct source_ctrl ns_ctrl;
static unsigned ns_ctrl_init_done;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
static int ns_owner_cancel_pending(void);
static int ns_owner_cancel_lease_reply(unsigned,const U8 *,unsigned);
#endif
static unsigned ns_bridge_retired;
static void ns_retire_bridge(void){
 if(navram_retire())ns_bridge_retired=1;
}

static unsigned ns_send_burst(U8*outs,size_t lens[SOURCE_REPLY_MAX],unsigned k,unsigned cd_completion){
 size_t off=0;unsigned sent=0;
 for(unsigned i=0;i<k;i++){
  int rc=g.sal_send(34,7,1435,outs+off,(U)lens[i]);
  ns_trace(ns_trace_bnd(outs+off),TRC_OUT,outs+off,(unsigned)lens[i],rc==1?0:1);
  if(rc==1)ns_source_replies++;else {
   ns_source_failures++;
   if(cd_completion&&k==1)cleanup_ack_uncertain(&ns_cd_ack,outs+off,lens[i]);
  }
  off+=lens[i];sent++;
 }
 return sent;
}
/* One source-service turn: refresh the live view from the lease FSM,
 * translate the real outcome into completion hints and emit deferred
 * completions. Runs on EVERY receive path AND on idle receive timeouts —
 * a pending Ack never waits for unrelated traffic (review P1-2).
 * Pending Allocate cancellation at the session bound (ns_abort): the
 * recovered AllocateResult(result!=0) completion emits op09 {hndl,0x41}
 * — the pending record never outlives the session, never fabricates a
 * socket. A late grant still resolves + releases via the cleanup leg. */
static void ns_source_tick(void){
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(ns_owner_cancel_pending())return;
#endif
 if(perm_enabled&&((uint32_t)getppid()!=perm_parent ||
                   (perm_cleanup_only&&!perm_cleanup_route())))return;
 if(!ns_ctrl_init_done){source_ctrl_init(&ns_ctrl);ns_ctrl_init_done=1;}
 ns_ctrl.live.owned=ns_lease.state==NAV_OWNED&&
                    (!perm_enabled||(!ns_lease.late&&!ns_leg_abort()));
 ns_ctrl.live.label=ns_lease.label;
 ns_ctrl.live.width=ns_lease.width;
 if(ns_lease.state==NAV_OWNED)ns_ctrl.handle=ns_lease.handle;
 if(ns_ctrl.pend==SRC_PEND_DEALLOC){
  if(ns_lease.state==NAV_IDLE)ns_ctrl.release_done=SRC_RELEASE_DONE;
  /* A timed-out permanent release can still complete in the bounded
   * late window. Only a correlated negative result latches status. */
  else if(ns_lease.state==NAV_RELEASE_UNCERTAIN&&(!perm_enabled||ns_lease.status))
   ns_ctrl.release_done=SRC_RELEASE_FAILED;
 }
 if(ns_ctrl.pend==SRC_PEND_ALLOC&&
    (ns_lease.state==NAV_FAILED||ns_abort||
     (perm_enabled&&(ns_lease.late||ns_leg_abort()))))ns_ctrl.alloc_failed=1;
 if(ns_ctrl.pend==SRC_PEND_NONE)return;
 U8 outs[40*SOURCE_REPLY_MAX];size_t lens[SOURCE_REPLY_MAX];
 unsigned cd_completion=perm_enabled&&ns_released&&
  cleanup_ack_ready(&ns_cd_ack,&ns_cm_lifecycle,&ns_lease,&ns_ctrl,perm_generation);
 unsigned k=source_flush_pending(&ns_ctrl,g_ctx,(U8)++ns_reply_serial,
                                 outs,sizeof outs,lens);
 if(k)ns_send_burst(outs,lens,k,cd_completion);
}
static void ns_serve(const U8*packet,unsigned n){
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(ns_owner_cancel_pending()||ns_owner_raw_deallocate(packet,n))return;
#endif
 if(perm_enabled&&(uint32_t)getppid()!=perm_parent)return;
 if(!ns_ctrl_init_done){source_ctrl_init(&ns_ctrl);ns_ctrl_init_done=1;}
 if(packet&&n>=21&&packet[3]==0xcd&&packet[7]==1&&++ns_source_requests<=3)
  slog("CD request marker",packet[0],"bytes",n);
 U8 outs[40*SOURCE_REPLY_MAX];size_t lens[SOURCE_REPLY_MAX];
 /* Deferred completions first — the caller already ran the lease FSM on
  * this packet, so a grant/confirmation lands here immediately. */
 ns_source_tick();
 ns_ctrl.closing=perm_enabled&&(perm_drained||ns_leg_abort());
 unsigned k=source_reply_burst(&ns_ctrl,g_ctx,(U8)++ns_reply_serial,packet,n,
                      outs,sizeof outs,lens);
 if(perm_enabled&&ns_ctrl.release_req&&nav_cm_deallocate(&ns_cm_lifecycle,packet,n)&&
    ns_ctrl.pend_hndl==((unsigned)packet[21]<<8|packet[22])&&
    ns_ctrl.pend_route[0]==packet[14]&&ns_ctrl.pend_route[1]==packet[15])
  cleanup_ack_arm(&ns_cd_ack,&ns_cm_lifecycle,&ns_lease,&ns_ctrl,perm_generation);
 if(perm_enabled&&ns_ctrl.release_req){
  ns_ctrl.release_req=0;
  if(!perm_session_abort){
   clear_own_go();
   ns_trace_admit(TRC_ADMIT_REVOKED);
   perm_session_abort=1;
  }
  /* A new request can produce only the legacy F0B. Permanent cleanup owns
   * release after parent TX drain and D6 Disconnect. The source request
   * stays pending for completion by the correlated lease result. */
  return;
 }
 if(k)ns_send_burst(outs,lens,k,0);
 else if(packet&&n>=8&&packet[3]==0xcd&&packet[7]<=8){
  ns_source_unknown++;
  if(ns_source_unknown<=3){
   slog("CD reject marker",packet[0],"instance",packet[4]);
   slog("CD reject bytes",n,"lease",ns_lease.state);
  }
  return;
 }
 if(ns_ctrl.release_req){
  ns_ctrl.release_req=0;
  /* P1-1: revoke TX admission BEFORE initiating release — the pump
   * gates on `go`, not our lease enum. The Deallocate Ack is emitted
   * ONLY after the F0B completion reports the real outcome; a
   * submitted release frame is not a completed release. */
  clear_own_go();
  ns_trace_admit(TRC_ADMIT_REVOKED);
  U8 rf[40];size_t rn=nav_release_frame(&ns_lease,rf,sizeof rf);
  if(rn){
   int rc=g.sal_send(34,7,1435,rf,(U)rn);
   ns_trace(ns_trace_bnd(rf),TRC_OUT,rf,(unsigned)rn,rc==1?0:1);
   if(rc!=1)ns_ctrl.release_done=SRC_RELEASE_FAILED;
  }else if(ns_lease.state==NAV_IDLE)
   ns_ctrl.release_done=SRC_RELEASE_DONE; /* idempotent: nothing held */
  /* RELEASING (ours or already in-flight) keeps the outcome pending —
   * the supervisor cleanup leg bounds the wait and the tick completes
   * the Ack. */
  if(ns_lease.state==NAV_RELEASING||ns_lease.state==NAV_RELEASE_UNCERTAIN)ns_abort=1;
  ns_source_tick();
 }
 if(ns_source_replies+ns_source_failures<=3)
  slog("CD source reply count",ns_source_replies,"send failures",ns_source_failures);
}

/* R5-review: ONE lease FSM on every receive path. Late F0A/F0B completions
 * arriving while the D6 sink leg waits must not be consumed untracked —
 * ownership materializing there is resolved+released after the probe.
 * Unguarded: ns_poll (lease path) uses it with or without NAV_FULL_IMAGE. */
static unsigned ns_pending_registration;
static int ns_cd_sent, ns_f0_sent, ns_cm_sent;
static enum nav_event ns_lease_recv(unsigned src,const U8*p,unsigned n){
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 ns_owner_notice(src,p,n);
 int removing=ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING;
#endif
 if(perm_enabled&&nav_cm_receive(&ns_cm_lifecycle,src,p,n)){
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(removing)ns_owner_cm_remove_terminal();
#endif
  slog("CM_LIFECYCLE",ns_cm_lifecycle.phase,"tag",ns_cm_lifecycle.remove_tag);
 }
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(!ns_owner_allocator_reply(p,n))return NAV_IGNORE;
 if(ns_owner_cancel_lease_reply(src,p,n))return NAV_IGNORE;
#endif
 enum nav_event e=nav_lease_receive(&ns_lease,src,p,n);
 if(ns_lease.state==NAV_OWNED)ns_ever_owned=1;
 if(e==NAV_RELEASED)ns_released=1;
 if(e==NAV_RELEASED||e==NAV_RELEASE_FAILED)
  perm_ledger_ack(MUT_RELEASE,ns_lease.alloc_u32,ns_lease.status);
 else if(e==NAV_ALLOCATED||e==NAV_LATE_ALLOCATED||e==NAV_ALLOC_FAILED)
  perm_ledger_ack(MUT_ALLOCATE,ns_lease.alloc_u32,ns_lease.status);
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(perm_enabled)ns_owner_bind_graph();
#endif
 return e;
}

struct ns_ev {unsigned reg_fb,reg_status;enum nav_event lease;};
static void ns_poll(unsigned slice,struct ns_ev*o);
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
#include "cm_owner_client.inc"
#endif
#if defined(NAV_FULL_IMAGE)
static unsigned ns_d6_cleanup;
static int navsd_abort_requested(void){return ns_leg_abort()!=0&&!ns_d6_cleanup;}
/* WS-050: 0 = live leg, 1 = host abort (ns_abort), 2 = profile stop_ms
 * expiry. Calls ns_leg_abort() first so a just-elapsed deadline latches
 * ns_leg_expired before the kind is read. */
static unsigned navsd_abort_kind(void){
 if(!ns_leg_abort())return 0;
 return (ns_abort||perm_session_abort||perm_stopping())?1:2;
}
/* WS-050: remaining per-profile stop budget for the admission decision.
 * 0xffffffff when no leg deadline is armed (non-batch/host contexts). */
static unsigned navsd_leg_remaining_ms(void){
 if(!ns_leg_end)return 0xffffffffu;
 unsigned n=now_ms();return n<ns_leg_end?ns_leg_end-n:0;
}
static void navsd_cleanup_mode(void){
 ns_d6_cleanup=1;
 if(perm_enabled)perm_cleanup_only=1;
 ns_retire_bridge();
}
static void navsd_cleanup_begin(void){
 navsd_cleanup_mode();
 if(perm_enabled)perm_wait_tx();
}
static int navsd_video_lease_valid(void){
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(perm_enabled&&!ns_owner_forward())return 0;
#endif
 return ns_lease.state==NAV_OWNED&&ns_lease.width==32&&ns_lease.label!=0;
}
static unsigned ns_cm_error_logged;
static int ns_image_done,ns_sink_exec;
static unsigned ns_sink_rc,ns_sink_matched,ns_sink_err;
static int navsd_cm_accepted(void){return (nr_state.flags&2)!=0;}
static int navsd_hmi_within(unsigned limit_ms){
 return nr_configured&&nr_enabled&&nr_hmi_ready&&nr_hmi_started&&!ns_abort&&
         (!perm_enabled||(nr_ready_serial!=perm_ready_before&&
          navram_current_reference(nr_ready_reference)))&&
         !g_clock_bad&&now_ms()-nr_hmi_at<=limit_ms;
}
static int navsd_hmi_confirmed(void){return navsd_hmi_within(NAVRAM_HMI_FRESH_MS);}
static int navsd_hmi_playing(void){return navsd_hmi_within(NAVRAM_HMI_PLAYING_MS);}
/* Silence can delay CONNECT while known HMI readiness, lease, CM,
 * selection and this leg are still intact. An explicit withdrawal is final. */
static int navsd_d6_lifecycle_valid(void){
 return !g_clock_bad&&!ns_leg_abort()&&nr_configured&&nr_enabled&&
        nr_hmi_ready&&nr_hmi_started&&navsd_video_lease_valid()&&
        navsd_cm_accepted()&&nr_requested&&navsd_selection_permitted();
}
static int navsd_d6_forward_allowed(void){
 return navsd_d6_lifecycle_valid()&&navsd_hmi_confirmed();
}
static int navsd_map_wait_allowed(void){
 return ns_d6_cleanup||navsd_d6_lifecycle_valid();
}
static void navsd_service_message(unsigned source,const U8*p,unsigned n){
 if(source!=34)return;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(ns_owner.cancelled)return;
#endif
 ns_trace(ns_trace_bnd(p),TRC_IN,p,n,0);
 if(perm_cleanup_only){
  ns_lease_recv(source,p,n);
  if(nav_cm_deallocate(&ns_cm_lifecycle,p,n)&&perm_cleanup_route())ns_serve(p,n);
  ns_source_tick();
  return;
 }
 navram_receive(source,p,n);
 /* persistent per-session flag — nr_state.flags&2 is retired by
  * navram_retire during release, the counter survives for reporting
  * and for the batch admission check. */
 if(navsd_cm_accepted())ns_cm_accepted=1;
 /* Lease transition BEFORE serving — a grant/release-confirmation in
  * THIS packet completes the pending request immediately (P1-2). */
 ns_lease_recv(source,p,n);
 ns_serve(p,n);
 struct gfx_view v;
 if(!ns_cm_error_logged&&gfx_view(p,n,&v)&&v.fblock==3&&v.function==0x200&&v.operation==9){
  char hb[192];env_line(hb,sizeof hb,"CM full error",&v,0,0);
  slog(hb,0xffffffffu,0,0);ns_cm_error_logged=1;
 }
}
static void ns_full_image(void){
 if(ns_image_done)return;ns_image_done=1;
 if(ns_leg_abort()){slog("VIDEO skipped: abort",ns_lease.state,0,0);return;}
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(perm_enabled&&!ns_owner_wait_graph()){
  slog("WAIT_CM_OWNER_GRAPH",ns_cm_lifecycle.phase,"generation",perm_generation);
  return;
 }
#endif
 /* WS-040: the sink-surface probe is independent of CD-lease ownership —
  * a refused/unresolved F0A allocation must not hide whether GfxStreamSink
  * answers at all. TX stays unreachable: admit_go requires a valid lease. */
 if(!navsd_video_lease_valid())
  slog("VIDEO no lease — control-only probe",ns_lease.state,0,0);
 ns_sink_exec=1;
 /* WS-041: the R9–R15 event-trigger model is a rejected guess — the
  * inspected NAV's 1496 ACK is hardcoded to app100/thread2 and this
  * owner Most has no TSAPIL adapter. Blind 1495/1498 sends are removed
  * from default execution; the session contract is CM op13-accepted
  * route + live lease + correlated D6 Connect, enforced inside
  * admit_go(). */
 g_addr.node=0xffff;g_addr.handle=0;g_addr.flags13=g_addr.flags14=g_addr.flags15=0;
 g_addr.context16=g_ctx;g_addr.flags20=0;g_addr.fblock=0xd6;g_addr.inst=1;
 g_fb=0xd6;g_admitted=0;
 unsigned matched=0,err=0;
 NAV_PROGRESS("VIDEO_NEGOTIATION",ns_lease.state);
 d6_control_leg(&matched,&err,0);
 /* WS-041: no post-leg admission path — the R11/R15 txprobe admitted the
  * pump on latched HISTORICAL ownership after the F0A release, which is
  * not a live session. Admission now exists only inside the leg: live
  * lease + CM op13 accept + correlated Connect, all enforced by
  * admit_go(). */
 clear_own_go();
 ns_sink_rc=(unsigned)g_rc;ns_sink_matched=matched;ns_sink_err=err;
 NAV_VIDEO_RESULT(g_rc,g_admitted,matched,err);
 /* R2-review: admission credited ONLY on genuine D6/video admission of
  * THIS profile — a bare CM accept with silent/refused D6 never stops
  * the matrix and is reported separately (cm_accepted in batch_result). */
 if(g_admitted)ns_video_admitted=1;
 slog("VIDEO control rc",g_rc,"admitted",g_admitted);
 slog("VIDEO matched",matched,"error op",err);
 NAV_PROGRESS("VIDEO_FINISHED",ns_lease.state);
}
#endif
static void perm_wait_tx(void){
 if(!perm_enabled||perm_drained)return;
 perm_drained=1;
 perm_publish(AA_PERM_REVOKED,g_rev);
 unsigned start=now_ms();
 for(unsigned i=0;i<41u&&!g_clock_bad;i++){
  struct aa_perm_value command;
  if(perm_command(&command)==AA_PERM_ALLOW&&command.generation==perm_generation&&
     aa_perm_drain_proven(command.state))return;
  if(now_ms()-start>=4000u)break;
  struct ns_ev drained;
  ns_poll(100,&drained);
 }
 slog("WAIT_TX_DRAIN",perm_generation,"timeout_ms",4000);
}
static int ns_send(unsigned fn,unsigned op,const U8*payload,unsigned n){
 U8 b[100]={0};if(n>sizeof b-21 ||
    (perm_enabled&&fn==0xf00&&(!perm_wait_forward()||ns_leg_abort())) ||
    (fn==0xf01&&!perm_cleanup_route()))return 0;
 b[0]=21;b[1]=b[2]=255;b[3]=240;b[4]=(fn==0xf0a||fn==0xf0b)?ns_local_instance:255;
 ns_w16(b+5,fn);b[7]=op;ns_w16(b+8,n);b[12]=255;ns_w32(b+16,g_ctx);
 for(unsigned i=0;i<n;i++)b[21+i]=payload[i];
 int rc=ns_mutating_send(34,7,1435,b,21+n);
 ns_trace(ns_trace_bnd(b),TRC_OUT,b,21+n,rc==1?0:1);
 slog("native send fn",fn,"rc",rc);
 /* A registration that entered transport retains the pending correlation. */
 return rc==1||(perm_enabled&&fn==0xf00);
}
/* one validated receive step: msg_view initialized before use, only
 * event 1435 from source 34 is decoded; every envelope feeds the lease
 * tracker so late completions are never dropped (R1-2/R1-5a). */
static void ns_poll(unsigned slice,struct ns_ev*o){
 o->reg_fb=0;o->reg_status=0;o->lease=NAV_IGNORE;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(ns_owner.cancelled){g.sal_recv(slice);return;}
#endif
 if(!perm_cleanup_only)navram_poll();
#if defined(NAV_FULL_IMAGE)
 else if(perm_enabled)d6_recheck_old_map();
#endif
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 ns_owner_service();
#endif
 void*m=perm_client_receive(slice);struct msg_view v={0,0,0,0};struct gfx_view ev;
 if(!m){ns_source_tick();return;} /* idle tick: pending completions never
                                  * wait for unrelated traffic (P1-2) */
 if(!msg_read(m,&v)){slog("recv unreadable msg",0,0,0);return;}
 if(v.event!=1435||v.source!=34){slog("non-daemon event",v.event,"src",v.source);return;}
 if(!gfx_view(v.payload,v.len,&ev))return;
 ns_trace(ns_trace_bnd(v.payload),TRC_IN,v.payload,v.len,0);
 if(!perm_cleanup_only){
  navram_receive(v.source,v.payload,v.len);
  ns_serve(v.payload,v.len);
 }else if(nav_cm_deallocate(&ns_cm_lifecycle,v.payload,v.len)&&perm_cleanup_route()){
  ns_serve(v.payload,v.len);
 }
 char hb[192];env_line(hb,sizeof hb,"native recv",&ev,0,0);slog(hb,0xffffffffu,"src",v.source);
 if(ev.context!=0&&ev.context!=g_ctx)return;
#if defined(NAV_FULL_IMAGE)
 d6_observe_availability(&ev);
 if(perm_cleanup_only)d6_observe_cleanup_presence(&ev,v.source,v.payload,v.len);
 if(d6_resolve_old(&ev,v.source,v.payload,v.len))return;
#endif
 if(ev.fblock==240&&ev.function==0xf09&&ev.operation==12&&ev.payload_len==1){
  slog("native foreign/local F09 instance",ev.inst,"position",ev.payload[0]);return;
 }
 if(ev.fblock==240&&ev.function==0xf00&&ev.operation==12&&ev.payload_len==4){
  if(!perm_enabled||
     (ev.payload[0]==0&&ev.payload[1]==0xcd&&ev.payload[2]==1)||
     (ev.payload[0]==3&&ev.payload[1]==0xf0&&ev.payload[2]==255)||
     (ev.payload[0]==3&&ev.payload[1]==0x03&&ev.payload[2]==1)){
   o->reg_fb=ev.payload[1];o->reg_status=ev.payload[3];
   perm_ledger_ack(reg_lane(o->reg_fb,0), ((unsigned)ev.payload[0]<<16)|
                   (o->reg_fb<<8)|ev.payload[2], o->reg_status);
   if(ns_pending_registration==o->reg_fb){
    ns_pending_registration=0;
    slog("OLD_REG_RESOLVED",o->reg_fb,"token",ns_token);
   }
  }
  /* Original CD F0 child @17efe0 adopts its OWN F00 assigned byte.
   * An unrelated F09 from a later client registration is not its identity. */
  if(ev.payload[0]==0&&ev.payload[1]==0xcd&&ev.payload[2]==1)
   ns_local_instance=ev.payload[3];
  return;
 }
 o->lease=ns_lease_recv(v.source,v.payload,v.len);
 ns_source_tick(); /* a grant/confirmation in this packet completes the
                    * pending request now — not on the next packet */
}
static int ns_wait_reg(U8 fb,unsigned ms,unsigned*status){
 unsigned start=now_ms();
 for(;;){struct ns_ev e;ns_poll(100,&e);
  if(e.reg_fb==fb){*status=e.reg_status;return 1;}
  /* A permanent F00 already submitted before the phone withdrew can
   * still arrive. Stop new registration sends, but consume this specific
   * completion before sending its unregister. */
  if((!perm_enabled&&ns_leg_abort())||g_clock_bad||now_ms()-start>=ms)return 0;}
}
static int ns_finish_registration(int sent,const U8 *request,unsigned size,unsigned *status)
{
 if(!sent)return 0;
 U8 fb=request[1];
 if(ns_wait_reg(fb,3000,status))return 1;
 if(!perm_enabled)return 0;
 /* Kind-3 upserts by the current context and same function block/instance;
  * completing a rearm does not create another local registration. */
 if(request[0]==3&&!g_clock_bad&&!ns_leg_abort()){
  slog("native kind-3 registration rearm",fb,"token",ns_token);
  if(ns_send(0xf00,2,request,size)&&ns_wait_reg(fb,3000,status))return 1;
 }
 /* A still unanswered request may have installed a local registration.
  * Record the exact old completion before polling to confirm driver drain. */
 ns_pending_registration=fb;
 perm_cleanup_only=1;
 perm_session_abort=1;
 NAV_PROGRESS("WAIT_OLD_REG",ns_lease.state);
 slog("WAIT_OLD_REG",fb,"token",ns_token);
 perm_wait_tx();
 return 0;
}
/* R3: one shared absolute cleanup deadline — armed the first time the
 * FSM observes ns_abort. Every mandatory wait (late-alloc window, both
 * release-ack windows) is clamped to it, including an abort that lands
 * inside a release wait already in progress. 28 s leaves headroom for
 * the 3 unregisters + drain inside the supervisor's 30 s grace. */
static unsigned ns_cleanup_end;
static int ns_abort_seen(void){
 /* Profile-leg expiry arms the same bounded cleanup window as a host
  * abort: ownership resolution stays mandatory and deadline-bounded. */
 int aborting=ns_leg_abort();
 if(aborting&&!ns_cleanup_end)ns_cleanup_end=now_ms()+27000;
 return aborting;
}
static enum nav_event ns_wait_lease_ms(unsigned ms,int abortable){
 /* R2-1: ns_abort stops NEW work, never ownership-resolution waits —
  * cleanup budgets always run to their own bound (clamped by R3). */
 unsigned start=now_ms();
 for(;;){struct ns_ev e;ns_poll(100,&e);
  if(e.lease!=NAV_IGNORE)return e.lease;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(ns_owner.epoch&&perm_cancel_route())return NAV_IGNORE;
#endif
  if(g_clock_bad||now_ms()-start>=ms)return NAV_IGNORE;
  if(ns_abort_seen()){
   if((int32_t)(now_ms()-ns_cleanup_end)>=0)return NAV_IGNORE;
   if(abortable)return NAV_IGNORE;
  }}
}
#define ns_wait_lease(ms) ns_wait_lease_ms((ms),0)
/* hold-window: log every inbound envelope with provenance fields.
 * count = daemon-routed envelopes only; remote contact is claimed only
 * for fb=0xcd/fb=3 records with node/handle evidence logged (R1-5a). */
static unsigned ns_hold(unsigned ms){
 unsigned start=now_ms(),count=0,cm_seen=0,cd_in=0,cm_error=0;
 for(;;){
  navram_poll();
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  ns_owner_service();
#endif
  if(ns_leg_abort()||g_clock_bad||now_ms()-start>=ms||(nr_enabled&&nr_requested&&(!nr_state.pending_cm||(nr_state.flags&2))))break;
  void*m=perm_client_receive(200);struct msg_view v={0,0,0,0};struct gfx_view ev;
  if(!m){ns_source_tick();continue;}
  if(!msg_read(m,&v)){slog("hold unreadable msg",0,0,0);continue;}
  if(v.event!=1435||v.source!=34){slog("hold non-daemon event",v.event,"src",v.source);continue;}
  if(!gfx_view(v.payload,v.len,&ev))continue;
  ns_trace(ns_trace_bnd(v.payload),TRC_IN,v.payload,v.len,0);
  navram_receive(v.source,v.payload,v.len);
  count++;
  ns_serve(v.payload,v.len);
  if(count<=4){
  slog("hold recv fb",ev.fblock,"fn",ev.function);
  slog("hold recv node",ev.node,"hdl",ev.handle);
  slog("hold recv op",ev.operation,"plen",ev.payload_len);
  if(ev.payload_len){
   unsigned p0=ev.payload[0],p1=ev.payload_len>1?ev.payload[1]:0;
   slog("hold recv p0",p0,"p1",p1);
  }
  }
  if(ev.fblock==3&&ev.function==0x200&&ev.operation==9&&!cm_error){
   cm_error=1;ns_cm_err=1;char hb[192];env_line(hb,sizeof hb,"CM full error",&ev,0,0);slog(hb,0xffffffffu,0,0);
  }
  enum nav_event le=ns_lease_recv(v.source,v.payload,v.len);
  ns_source_tick(); /* grant/confirmation in this packet completes now */
  if(le!=NAV_IGNORE)slog("hold lease event",le,0,0);
  /* WS-043: the real interim op on the wire is 10 (Processing) — the
   * b4 trace showed 25 op0a records while the old op12 counter saw 0.
   * Count BOTH candidate ops, tagged by the op byte for correlation.
   * A bare fb3/fn200 frame is still not proof of a BuildConnection
   * answer; node/handle/ctx are logged above for manual correlation. */
  if(ev.fblock==3&&ev.function==0x200&&(ev.operation==10||ev.operation==12))
   {cm_seen++;ns_cm_seen=cm_seen;slog("hold CM interim seen",cm_seen,"op",ev.operation);}
  if(ev.fblock==0xcd){cd_in++;if(cd_in<=3)slog("hold CD inbound fn",ev.function,"op",ev.operation);}
 }
 NAV_PROGRESS("HOLD_DONE",ns_lease.state);
 slog("source replies total",ns_source_replies,"failures",ns_source_failures);
 slog("source unsupported requests",ns_source_unknown,0,0);
 slog("hold done count",count,"cm",cm_seen);slog("hold cd inbound",cd_in,0,0);
 return count;
}
/* Submit at most once for the actual old lease. The receive path owns
 * completion, even when it arrives after the bounded session wait. */
static void ns_cm_cleanup_step(void){
 if(!perm_enabled||!perm_cleanup_route()||perm_d6_unsettled||perm_cleanup_unknown)return;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 ns_owner_bind_graph();
 if(ns_owner.unsolicited||ns_owner.reset_serial||!ns_owner_d6_quiet()||ns_owner_tick()!=CMOC_STATE_BOUND||
    !ns_owner.graph_bound||ns_owner.event)return;
#endif
 U8 frame[29];size_t size=nav_cm_remove(&ns_cm_lifecycle,frame,sizeof frame);
 if(!size)return;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 /* Give the submission its own SERVICE serial. An auto-retirement
  * response for the preceding SERVICE says nothing about this Remove. */
 if(!ns_owner_new_request(CMOC_ACTION_SERVICE,CMOC_GRAPH)||!ns_owner_publish()){
  ns_cm_lifecycle.phase=NAV_CM_LIVE;
  return;
 }
#endif
 int rc=ns_mutating_send(34,7,1435,frame,(U)size);
 ns_trace(TRC_BND_CM,TRC_OUT,frame,(unsigned)size,rc==1?0:1);
 slog("CM_REMOVE_SUBMITTED",ns_cm_lifecycle.remove_tag,"rc",rc);
}
static int ns_send_release(void){
 if(!perm_cleanup_route())return 0;
 if(perm_enabled){
  ns_cm_cleanup_step();
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(!ns_owner_release_allowed())return 0;
#else
  /* CM Remove waits for our CD Deallocate Ack, which itself waits for
   * F0B. Permit that dependency, but not an independent early release. */
  if(!nav_cm_quiet(&ns_cm_lifecycle)&&
     !(ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING&&ns_ctrl.pend==SRC_PEND_DEALLOC))return 0;
#endif
 }
#if defined(NAV_FULL_IMAGE)
 if(perm_enabled&&(perm_d6_unsettled||perm_cleanup_unknown))return 0;
#endif
 U8 f[40];size_t n=nav_release_frame(&ns_lease,f,sizeof f);
 if(!n)return 0;
 int rc=ns_mutating_send(34,7,1435,f,(U)n);
 ns_trace(ns_trace_bnd(f),TRC_OUT,f,(unsigned)n,rc==1?0:1);
 slog("native send fn",0xf0b,"rc",rc);
 return 1;
}
/* release-if-owned, bounded; returns final lease state */
static enum nav_lease_state ns_release(unsigned wait_ms,unsigned late_ms){
 if(perm_enabled)perm_cleanup_only=1;
 ns_retire_bridge();
 if(perm_enabled)perm_wait_tx();
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(ns_owner.epoch&&perm_cancel_route())return ns_lease.state;
#endif
 if(!ns_send_release()&&ns_lease.state!=NAV_RELEASING&&ns_lease.state!=NAV_RELEASE_UNCERTAIN)
  return ns_lease.state;
 /* an inbound Deallocate may already have the release in flight —
  * its F0B completion is still awaited here, bounded. */
 enum nav_event e=ns_wait_lease(wait_ms);
 if(e==NAV_IGNORE){
  /* R2-1: the late-ack window is cleanup — it runs under ns_abort too. */
  nav_lease_timeout(&ns_lease); /* RELEASING -> RELEASE_UNCERTAIN */
  slog("navsd release LATE_WAIT",ns_lease.state,0,0);
  e=ns_wait_lease(late_ms);
 }
 if(e==NAV_RELEASE_FAILED)return ns_lease.state;
 return ns_lease.state;
}
/* Keep the one submitted request and its registration alive across the
 * parent cleanup budget. An old grant is release-only, including after the
 * parent has entered delayed CLEAN. No replacement request is issued here. */
static int ns_lease_unresolved(void)
{
 return ns_lease.state==NAV_ALLOCATING||ns_lease.state==NAV_WAIT_LATE||
        ns_lease.state==NAV_RELEASING||ns_lease.state==NAV_RELEASE_UNCERTAIN;
}

static int ns_cleanup_pending(void)
{
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 if(perm_enabled&&ns_owner.reset_serial&&!ns_owner.reset_closed&&!ns_reset_ready(0))return 1;
 if(perm_enabled&&ns_owner.graph&&ns_released&&!ns_owner.confirmed)return 1;
#endif
 return ns_pending_registration || ns_lease_unresolved() ||
        ns_lease.state==NAV_OWNED || perm_d6_unsettled ||
        (perm_enabled&&!nav_cm_quiet(&ns_cm_lifecycle));
}

/* One receive slice per parent turn. Keep the same queue and registrations
 * while resolving old mutations. A bounded Get can only authorize first
 * close submission. This state can perform no allocation or Java work. */
static void ns_cleanup_step(int *outcome, int route)
{
 struct ns_ev event;
#if defined(NAV_FULL_IMAGE)
 if(!route){
  gfx_pending_end(&d6_close_probe);
  d6_close_probe_attempted=0;
  if(d6_close_required)d6_close_needs_presence=1;
 }
 else if(perm_cleanup_route())d6_resolve_saved_ack();
#endif
 ns_poll(100,&event);
 if(event.lease==NAV_RELEASED)*outcome=ns_lease.late?27:23;
 else if(event.lease==NAV_ALLOC_FAILED)*outcome=26;
 if(!route||!perm_cleanup_route())return;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 ns_owner_service();
 ns_owner_reconcile();
#endif
#if defined(NAV_FULL_IMAGE)
 if(d6_close_required)d6_cleanup_close_step();
#endif
 ns_cm_cleanup_step();
 if(ns_lease.state==NAV_OWNED){
  ns_send_release();
  if(ns_lease.state==NAV_RELEASING)*outcome=24;
 }
}

static int ns_in_batch;
static void ns_reset_session(void){
 /* per-attempt state — every flag a previous profile could leave
  * behind is cleared here; ns_abort (host abort) intentionally
  * persists, and the navram binding is re-established by the caller
  * (navram_init) since the previous retire cleared nr_enabled.
  * R1-review: stale `go` is revoked before any reuse — a leftover
  * grant file from an earlier profile can never re-admit this one.
  * nr_* transients are per-attempt too: a stale nr_requested or
  * pending_cm would otherwise skip the new profile's CM leg. */
 ns_local_instance=255;ns_token=0;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 ns_owner_reset();
#endif
 /* A new session is entered only after cleanup_pending is false. */
 if(nav_cm_quiet(&ns_cm_lifecycle))ns_cm_lifecycle=(struct nav_cm_lifecycle){0};
 ns_pending_registration=0;
 ns_bridge_retired=0;
 ns_cd_sent=ns_f0_sent=ns_cm_sent=0;
 ns_ever_owned=ns_released=0;ns_cm_accepted=0;
 ns_source_replies=ns_source_failures=ns_source_unknown=0;
 ns_cd_ack=(struct cleanup_ack_proof){0};
 ns_reply_serial=ns_source_requests=0;
 ns_cm_seen=ns_cm_err=ns_cm03_sent=0;
 ns_cm_error_logged=0;ns_d6_cleanup=0;
 ns_image_done=ns_sink_exec=0;ns_sink_rc=ns_sink_matched=ns_sink_err=0;
 ns_leg_end=0;ns_leg_expired=0;ns_cleanup_end=0;ns_video_admitted=0;
 if(perm_enabled){
  perm_session_abort=perm_cleanup_unknown=perm_drained=perm_d6_unsettled=perm_cleanup_only=0;
#if defined(NAV_FULL_IMAGE)
  d6_close_required=d6_parked_count=d6_close_needs_presence=d6_close_probe_attempted=0;
  d6_map_candidate_at=0;
  gfx_pending_end(&d6_close_probe);
  d6_notice_valid=0;
  for(unsigned slot=0;slot<D6_PENDING_COUNT;++slot)gfx_pending_end(&d6_parked[slot]);
#endif
  perm_playing_stamp=perm_rate_at=perm_view_epoch=0;
  g_registered=g_admitted=g_tx_active=0;
  rate_journal_reset();
  perm_ready_before=nr_ready_serial;
 }
 nr_requested=nr_emitted=nr_last=0;
 /* nr_hmi_* are NOT reset: the HMI liveness latch (nr_hmi_started +
  * last-seen timestamp) is batch-lifetime state — an HMI that stalls
  * mid-batch is a binding failure (navram_failed), not per-attempt
  * state. Resetting nr_hmi_at=0 while the latch stayed set would also
   * falsely trip the readiness watchdog on the next poll.
  * b2-review R1: transport monotonicity is per-NONCE, not per-attempt —
  * nr_state.sequence (via navram_init), nr_published (the `current`
  * bound for Java command references), nr_command/nr_ready_serial
  * (consumed Java serials) and the reference-age history all persist
  * across profiles. The Java producer never restarts its command/ready
  * counters; resetting ours would re-accept already-consumed commands
  * (replay) and reject every valid command whose reference outran a
  * restarted status sequence. */
 {struct nav_lease z={0};ns_lease=z;}
 source_ctrl_init(&ns_ctrl);ns_ctrl_init_done=1;
 clear_own_go();
 trace_reset();
}
static int navsd_setup(void){
 /* one-time app binding — runs ONCE for the whole batch (queue, navram
  * binding and the advisory HMI rendezvous are process-scope). */
 g_app=g.sal_app();g_thread=g.sal_thread();g_ctx=(g_app<<16)|g_thread;
 slog("FSM_ID",g_app,"thread",g_thread);
 if(!g_app||g_app>255||!g_thread){slog("FSM_BAD_ID",g_app,"thread",g_thread);result_write(20,20,0);return 20;}
 slog("QUEUE_BEGIN",15,0,0);
 int queue_ok=g.sal_queue(15,64,0,0);slog("QUEUE_RESULT",(unsigned)queue_ok,0,0);
 if(!queue_ok){result_write(20,20,0);return 20;}
 if(perm_enabled){
  nr_state.sequence=aa_perm_get(&perm_control.page->bridge_status_floor);
  nr_ready_serial=aa_perm_get(&perm_control.page->bridge_ready_floor);
  nr_command=aa_perm_get(&perm_control.page->bridge_command_floor);
 }
 navram_init();
 if(perm_enabled&&aa_perm_get(&perm_control.page->bridge_selection_withdrawn))
  nr_selection_withdrawn=1;
 slog("RAM_BIND",nr_configured,"enabled",nr_enabled);
 if(perm_enabled){
  if(!nr_enabled||(publish_private_endpoint&&!publish_private_endpoint()))return 20;
  return 0;
 }
 /* R8: the HMI rendezvous is advisory for measurement — the R7 physical run
  * showed the JVM may never reach ready during AA restarts while the native
  * surfaces (F0A/CM03/D6) still need answers. Bounded wait, then proceed
  * either way; the outcome is reported via hmi_ready in surfaces.txt and a
  * mid-session type-3 still flips nr_hmi_ready through navram_poll. The
  * binding is NOT retired on a miss — heartbeat/abort stay live. */
 ns_hmi_ready=navram_wait_hmi_bounded(AIDNAV_HMI_PROBE_WAIT_MS);
 if(!ns_hmi_ready)slog("HMI_NOT_READY measure anyway",nr_ready_serial,"bind",nr_enabled);
#if defined(AIDNAV_P2_INITIAL_WAIT_MS) && AIDNAV_P2_INITIAL_WAIT_MS
 /* Replace the former P1 interval without issuing registrations, allocation
  * or CM. Keep the genuine RAM heartbeat alive; this delay grants no state.
  * A fresh validated HMI pulse permits ending this advisory wait early.
  * It does not prove MOST/AID readiness: registration, allocation, CM, MAP,
  * Connect, Rate and final source/ready/ownership guards remain mandatory.
  * If no genuine pulse arrives, preserve the complete original fallback. */
 {
  unsigned begin=now_ms(),iterations=0;
  slog("P2 initial wait begin",AIDNAV_P2_INITIAL_WAIT_MS,0,0);
  while(!ns_abort&&!g_clock_bad&&now_ms()-begin<AIDNAV_P2_INITIAL_WAIT_MS &&
        iterations++<AIDNAV_P2_INITIAL_WAIT_MS/100u+16u){
   navram_poll();
   if(navsd_hmi_confirmed()){
    slog("P2 initial wait ready skip",now_ms()-begin,"ready_serial",nr_ready_serial);
    break;
   }
   if(ms_sleep(100)!=0){slog("P2 initial wait sleep failed",errno_get(),0,0);return 29;}
  }
  if(ns_abort||g_clock_bad||
     (now_ms()-begin<AIDNAV_P2_INITIAL_WAIT_MS&&!navsd_hmi_confirmed())){
   slog("P2 initial wait aborted",iterations,0,0);return 29;
  }
  slog("P2 initial wait end",now_ms()-begin,0,0);
 }
#endif
 /* publish the private replay endpoint when running under the preload —
  * standalone (no preload) runs keep working without it */
 if(publish_private_endpoint&&!publish_private_endpoint())
  slog("private endpoint publish FAILED",0,0,0);
 slog("NAVSD app",g_app,"thread",g_thread);
 return 0;
}
static int navsd_finish_session(int outcome);
static int navsd_session(void){
 slog("FSM_ENTER profile",(unsigned)(ns_profile?ns_profile->id:0),0,0);
 /* session-correlated token: marker prefix + per-session tick/ctx bits
  * (R1-2: no constant transaction token). The profile id is folded into
  * bits 8..11 so every batch attempt has a distinct session tag. */
 /* session-correlated token: marker prefix + per-session tick/ctx bits
  * (R1-2: no constant transaction token). In batch mode the per-profile
  * derivation goes through the SAME br_profile_nonce() helper the unit
  * matrix covers — production and its test contract cannot drift apart.
  * The AAVIDEO_SESSION/armed/HMI-RAM binding nonce is untouched: token
  * is the local session tag for lease/trace correlation only. */
 ns_token=0x6e730000u|(((U)now_ms()^g_ctx)&0xf0ffu);
 if(perm_enabled)ns_token=perm_generation;
 else if(ns_profile)ns_token=(U)br_profile_nonce(ns_token,ns_profile->kind);
 if(!ns_token)ns_token=1;
 {struct nav_lease z={0};ns_lease=z;}
 static const U8 cd[]={0,0xcd,1,4,1,1,1,2,34,0,0,0,1,0,17,1,0,1,22,
  2,16,2,17,2,18,2,19,2,20,2,21,2,22,2,23,2,24,2,25,3,0,3,1};
 static const U8 f0[]={3,0xf0,255,0,4,15,10,15,11};
 /* R2-2: exact original NAV CM03 client registration recovered from the
  * 0879 NAV CM ctor @0x13585c (cm-registration-cpu golden fixture) —
  * kind3 fb=3 inst1, collections: {0200,0201} + {0000,0001,0011}. */
 static const U8 cm[]={3,0x03,1,4,2,0,2,1,6,0,0,0,1,0,0x11};
 unsigned st=0;
 ns_cd_sent=ns_send(0xf00,2,cd,sizeof cd);
 int cd_ok=ns_finish_registration(ns_cd_sent,cd,sizeof cd,&st);
 slog("navsd cd registered",cd_ok,"notify",st);
 ns_f0_sent=ns_send(0xf00,2,f0,sizeof f0);
 int f0_ok=ns_finish_registration(ns_f0_sent,f0,sizeof f0,&st);
 slog("navsd f0 registered",f0_ok,"notify",st);
 ns_cm_sent=ns_send(0xf00,2,cm,sizeof cm);
 int cm_ok=ns_finish_registration(ns_cm_sent,cm,sizeof cm,&st);
 slog("navsd cm registered",cm_ok,"notify",st);
 {struct ns_ev d;unsigned t0=now_ms();while(now_ms()-t0<500&&!ns_leg_abort()){ns_poll(100,&d);}}
 int outcome=21;unsigned late=0;
#if defined(AIDNAV_ONESHOT) && AIDNAV_ONESHOT && !(defined(AIDNAV_CONTROL_MEASURE) && AIDNAV_CONTROL_MEASURE)
 if(!navsd_hmi_confirmed()){
  slog("HMI_NOT_READY_ABORT_NO_ALLOC",0,0,0);
  ns_abort=1;outcome=29;goto done;
 }
#endif
#if defined(NAV_FULL_IMAGE)
 if(perm_enabled&&cd_ok&&f0_ok&&cm_ok&&!ns_leg_abort()){
  /* CD queries can arrive while the D6 sink is still unavailable. Keep
   * checking D6 on a clean leg before creating any stream lease. */
  if(!d6_probe_presence()){
   NAV_PROGRESS("WAIT_D6_PRESENCE",ns_lease.state);
   goto done;
  }
 }
#endif
 if(cd_ok&&f0_ok&&ns_local_instance!=255&&(!perm_enabled||perm_wait_forward())&&!ns_leg_abort()){
  if(!nav_lease_begin(&ns_lease,ns_token,g_ctx,ns_local_instance)){outcome=20;goto done;}
  /* WS-043 profile variable: wire u32 = token (P1) or stock SourceNr
   * 0x14 (P2/P3) — single bounded field, everything else identical. */
  if(!perm_enabled)nav_lease_set_u32(&ns_lease,tp_alloc_u32(ns_profile,ns_token));
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(perm_enabled&&(!ns_owner_prepare()||perm_leg_command()!=AA_PERM_ALLOW)){
   ns_lease.state=NAV_IDLE; /* No F0A. Keep the PREPARE correlation until cleanup. */
   outcome=20;
   goto done;
  }
#endif
  U8 f[40];size_t n=nav_allocate_frame(&ns_lease,f,sizeof f);
  int sent=n&&(ns_mutating_send(34,7,1435,f,(U)n)==1);
  if(!n&&perm_enabled){
   ns_lease.state=NAV_IDLE; /* No F0A. Keep the PREPARE correlation until cleanup. */
   outcome=20;
   goto done;
  }
  if(n)ns_trace(ns_trace_bnd(f),TRC_OUT,f,(unsigned)n,sent?0:1);
  slog("native send fn",0xf0a,"rc",sent);
  /* initial alloc wait is abortable (new work), but on abort the lease
   * still resolves through the mandatory late window before cleanup. */
  enum nav_event e=sent?ns_wait_lease_ms(30000,1):NAV_IGNORE;
  if(e==NAV_IGNORE&&ns_lease.state==NAV_ALLOCATING){
   nav_lease_timeout(&ns_lease); /* ALLOCATING -> WAIT_LATE */
   slog("navsd alloc LATE_WAIT",ns_lease.state,0,0);
   e=ns_wait_lease(15000);      /* bounded late window, no retry */
   if(e==NAV_LATE_ALLOCATED)late=1;
  }
  if(e==NAV_LATE_ALLOCATED)late=1;
  if(e==NAV_ALLOC_FAILED){outcome=26;slog("navsd alloc failed status",ns_lease.status,0,0);}
  else if(ns_lease.state==NAV_OWNED){
   outcome=22;
   if(nr_enabled&&(!perm_enabled||(!late&&!ns_leg_abort()))){
    if(!navram_replug()||!navram_manual_ack()){
     slog("RAM_RECOVERY_BINDING_BLOCKED",perm_generation,0,0);
     perm_session_abort=1;
    }else{
     nr_owned_reference_floor=nr_state.sequence+1u;
     nav_native_lease(&nr_state,ns_lease.token,ns_lease.label,ns_lease.width);
     nr_emitted=0;navram_poll();if(!(nr_state.flags&1))ns_abort=1;
    }
   }
   NAV_PROGRESS("LEASE_OWNED",ns_lease.state);
   slog("navsd alloc status",ns_lease.status,"handle",ns_lease.handle);
   slog("navsd alloc label",ns_lease.label,"width",ns_lease.width);
   if(late)slog("navsd alloc LATE allocated",late,0,0);
   if(!ns_leg_abort()&&(!perm_enabled||!late)){
    /* R2-2: CM work is sent only if the full-profile CM registration was
     * accepted — an absent demux record would make any silence ambiguous.
     * The hold window is NOT gated on cm_ok. */
    if(cm_ok&&!nr_configured){
     char*cm_env=g.getenv("NAVSD_CM");
     if(!cm_env||cm_env[0]!='0'){
      U8 cf[40];size_t cn=nav_cm_frame(g_ctx,cf,sizeof cf);
      if(nr_enabled&&cn){uint16_t sender=(uint16_t)(ns_token^(uint32_t)nr_state.nonce);if(!sender)sender=1;
       nav_native_cm_begin(&nr_state,sender);cf[21]=sender>>8;cf[22]=sender;
      }
      if(perm_enabled&&cn&&!nav_cm_begin(&ns_cm_lifecycle,g_ctx,ns_token,
           (uint16_t)((unsigned)cf[21]<<8|cf[22]))){cn=0;perm_cleanup_unknown=1;}
      int crc=cn&&(g.sal_send(34,7,1435,cf,(U)cn)==1);if(crc)ns_cm03_sent=1;
      if(cn)ns_trace(TRC_BND_CM,TRC_OUT,cf,(unsigned)cn,crc?0:1);
      slog("native send fb",3,"fn",0x200);slog("native send rc",crc,0,0);
     }
    }
    unsigned cfg_hold=60000;{char*he=g.getenv("NAVSD_HOLD_MS");
     if(he&&he[0]){unsigned v=0,i=0;for(;he[i]>='0'&&he[i]<='9';i++)v=v*10+he[i]-'0';
      if(v>=5000&&v<=180000)cfg_hold=v;}}
    /* WS-043 profile variable: P1/P3 remove the advisory Java wait
     * (no recovered stock timer justifies it); P2 keeps it. */
    unsigned hold_ms=tp_hold_ms(ns_profile,cfg_hold);
    if(hold_ms!=cfg_hold)slog("navsd hold profile_ms",hold_ms,"cfg",cfg_hold);
#if defined(NAV_FULL_IMAGE)
    if(nr_configured){
     /* Before CM, announced capability is the only positive state. An
      * older command can be recovered here when the HMI still publishes
      * the chosen map for this exact owned lease. */
     nr_recover_selection=perm_enabled;
     ns_hold(hold_ms); // MAP comes after HMI has actually published navigation availability.
     nr_recover_selection=0;
     /* R8: CM03 is measured even without a Java request — the R7 physical
      * run proved the JVM can stay unready for the whole session while the
      * surface answer is still needed. The request only adds correlation. */
     if(cm_ok&&(!perm_enabled||perm_wait_forward())&&!ns_leg_abort()){
      if(!nr_requested)slog("CM03 unrequested measure",nr_enabled,0,0);
      U8 cf[40];size_t cn=nav_cm_frame(g_ctx,cf,sizeof cf);
      if(cn){
       if(nr_enabled){uint16_t sender=(uint16_t)(ns_token^(uint32_t)nr_state.nonce);if(!sender)sender=1;
        if(perm_enabled)sender=(uint16_t)perm_generation;
        nav_native_cm_begin(&nr_state,sender);cf[21]=sender>>8;cf[22]=sender;}
       if(perm_enabled&&!nav_cm_begin(&ns_cm_lifecycle,g_ctx,ns_token,
            (uint16_t)((unsigned)cf[21]<<8|cf[22]))){cn=0;perm_cleanup_unknown=1;}
       int crc2=cn&&g.sal_send(34,7,1435,cf,(U)cn)==1;
       ns_trace(TRC_BND_CM,TRC_OUT,cf,(unsigned)cn,crc2?0:1);
       if(crc2){ns_cm03_sent=1;ns_hold(5000);}
      }
      if(nr_enabled&&(nr_state.flags&2)&&!ns_leg_abort())ns_full_image();
     }
    }else{ns_hold(500);ns_full_image();}
#else
    ns_hold(hold_ms);
#endif
   }
   /* release is mandatory once owned — incl. after abort/late. The
    * shared cleanup deadline (R3) bounds the combined late-alloc +
    * release waits, even when abort lands inside this wait. */
   enum nav_lease_state fs=ns_release(30000,15000);
   if(fs==NAV_IDLE)outcome=late?27:23;
   else outcome=24;
   slog("navsd release final state",fs,"late",late);
  }else if(ns_lease.state==NAV_WAIT_LATE||ns_lease.state==NAV_ALLOCATING){
   outcome=28; /* ownership unresolved — reported, never retried */
   slog("navsd alloc UNRESOLVED",ns_lease.state,0,0);
  }
 }
done:;
#if defined(NAV_FULL_IMAGE)
 /* WS-040: measure the GfxStreamSink surface on EVERY path — including
  * alloc-refused/unresolved where the lease never became valid. Single-run
  * guarded; skipped on abort. */
 if(!perm_enabled)ns_full_image();
 /* R5-review: a late F0A/F0B can materialize DURING the sink probe (every
  * receive path now feeds the lease FSM via navsd_service_message). Any
  * ownership appearing in that window is resolved with a bounded release
  * before unregister — never left dangling outside the lease FSM. */
 if(ns_lease.state==NAV_OWNED){
  slog("navsd lease owned after sink probe — bounded release",ns_lease.state,0,0);
  enum nav_lease_state fs2=ns_release(30000,15000);
  if(outcome==28&&fs2==NAV_IDLE)outcome=27; /* late alloc materialized+released */
  else if(fs2!=NAV_IDLE&&outcome!=24)outcome=24;
  slog("navsd post-sink release final",fs2,0,0);
 }else if(ns_lease.state!=NAV_IDLE&&ns_lease.state!=NAV_FAILED)
  slog("navsd lease still unresolved post-sink",ns_lease.state,0,0);
#endif
 if(perm_enabled)return outcome;
 return navsd_finish_session(outcome);
}

/* Finalization owns unregister and the final report. On permanent shutdown
 * an unresolved ledger is preserved in the reported failure status. */
static int navsd_finish_session(int outcome){
 if(!perm_cleanup_route())return outcome;
#if defined(NAV_FULL_IMAGE)
 if(perm_enabled){
  if(d6_parked[D6_REGISTRATION].active)g_registered=1;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(g_registered)ns_owner.d6_registered=1;
#endif
  drop_registration_now();
 }
#endif
 /* Session bound (P1-2): a still-pending source request must not outlive
  * the teardown — bounded local cancellation invokes the recovered
  * failure completion (op09 {hndl,0x41}) once, while the CD registration
  * is still live. A late grant afterwards still resolves + releases in
  * the post-cleanup loop; no pending record leaks into the next session. */
 if(ns_ctrl.pend!=SRC_PEND_NONE){
  if(ns_ctrl.pend==SRC_PEND_ALLOC)ns_ctrl.alloc_failed=1;
  else if(ns_ctrl.release_done==SRC_RELEASE_PENDING)
   ns_ctrl.release_done=SRC_RELEASE_FAILED;
  ns_source_tick();
 }
 const U8 unreg_cm[]={3,0x03,1},unreg_f0[]={3,0xf0,255},unreg_cd[]={0,0xcd,1};
 if(ns_f0_sent&&!ns_send(0xf01,0,unreg_f0,3)&&perm_enabled)perm_cleanup_unknown=1;
 if(ns_cm_sent&&!ns_send(0xf01,0,unreg_cm,3)&&perm_enabled)perm_cleanup_unknown=1;
 if(ns_cd_sent&&!ns_send(0xf01,0,unreg_cd,3)&&perm_enabled)perm_cleanup_unknown=1;
 if(!perm_enabled){struct ns_ev d;unsigned t0=now_ms();while(now_ms()-t0<500&&!ns_abort){ns_poll(100,&d);}}
 /* R6-review: a late F0A can land in the post-cleanup drain above — the
  * lease would sit OWNED with no release. Bounded resolve loop: release
  * whatever is owned, drain briefly, repeat while NEW ownership appears;
  * ≤2 rounds (one outstanding alloc per session — a second round only
  * absorbs a pathological re-completion). F0B is a plain envelope send:
  * it does not need our just-removed route registrations. Runs under
  * abort too — release is cleanup, not new work. */
 for(unsigned r=0;!perm_enabled&&r<2&&ns_lease.state==NAV_OWNED;r++){
  slog("navsd lease owned post-cleanup — bounded release",r,0,0);
  enum nav_lease_state fs3=ns_release(12000,6000);
  if(outcome==28&&fs3==NAV_IDLE)outcome=27;
  else if(fs3!=NAV_IDLE&&outcome!=24)outcome=24;
  slog("navsd post-cleanup release final",fs3,0,0);
  {struct ns_ev d;unsigned t0=now_ms();while(now_ms()-t0<250){ns_poll(100,&d);}}
 }
 /* outcome 29 = abort requested AND lease fully resolved. An unresolved
  * lease keeps its honest failure code (24/28) — never labelled clean. */
 if(ns_abort&&(ns_lease.state==NAV_IDLE||ns_lease.state==NAV_FAILED))outcome=29;
 if(ns_lease.state==NAV_RELEASING||ns_lease.state==NAV_RELEASE_UNCERTAIN||
    ns_lease.state==NAV_WAIT_LATE||ns_lease.state==NAV_ALLOCATING)
  slog("navsd lease UNRESOLVED — recovery: rerun probe; owner re-reg may reclaim",ns_lease.state,0,0);
 /* WS-042 review P1-4: the terminal record and the serialized dump are
  * finalized AFTER the last bounded cleanup/drain and the FINAL outcome
  * — a late F0A/F0B, the post-cleanup release legs and outcome 24/27/29
  * adjustments are all already in the ring. Published atomically:
  * trace.part is committed by rename only after the complete dump was
  * written. Protocol cleanup stays ahead of the bulk SD write. */
 {struct trace_meta tm;
  {unsigned char*b=(unsigned char*)&tm;unsigned i;for(i=0;i<sizeof tm;i++)b[i]=0;}
  tm.ms=(uint32_t)now_ms();tm.session=ns_token;tm.boundary=TRC_BND_SRC;
  tm.direction=TRC_OUT;tm.local_context=g_ctx;tm.result=(uint8_t)outcome;
  trace_terminal(&tm,0,0);}
 {char tp_nm[48];unsigned tn=0;
  cat_str(tp_nm,sizeof tp_nm,&tn,"trace-p");
  cat_u(tp_nm,sizeof tp_nm,&tn,ns_profile?ns_profile->id:0);
  cat_str(tp_nm,sizeof tp_nm,&tn,".bin");tp_nm[tn]=0;
  char tp_part[56],tp_stale[56];tn=0;
  cat_str(tp_part,sizeof tp_part,&tn,"trace-p");
  cat_u(tp_part,sizeof tp_part,&tn,ns_profile?ns_profile->id:0);
  cat_str(tp_part,sizeof tp_part,&tn,".part");tp_part[tn]=0;tn=0;
  cat_str(tp_stale,sizeof tp_stale,&tn,"trace-p");
  cat_u(tp_stale,sizeof tp_stale,&tn,ns_profile?ns_profile->id:0);
  cat_str(tp_stale,sizeof tp_stale,&tn,".stale");tp_stale[tn]=0;
  /* per-profile publication-failure marker — the collector attributes a
   * missing trace-pN.bin to THIS profile (b2-review R3). */
  char tp_err[56];tn=0;
  cat_str(tp_err,sizeof tp_err,&tn,"trace-p");
  cat_u(tp_err,sizeof tp_err,&tn,ns_profile?ns_profile->id:0);
  cat_str(tp_err,sizeof tp_err,&tn,".err");tp_err[tn]=0;
  int prc;
  if(perm_enabled){
   aa_perm_retire_snapshot(ppath(tp_nm),ppath("trace.previous.bin"),TRC_DUMP_MAX);
   int fd=ns_tio_open(ppath(tp_nm));
   prc=fd<0?-1:trace_dump(&fd,ns_trace_write);
   if(fd>=0&&ns_tio_close(fd)!=0)prc=-3;
  }else{
   prc=trace_publish(ppath(tp_part),ppath(tp_nm),
                     ppath(tp_stale),ppath(tp_err),&NS_TIO);
  }
  if(prc)slog("trace publish fail",(unsigned)(-prc),0,0);}
 NAV_PROGRESS("FINAL",ns_lease.state);
 slog("NAVSD outcome",outcome,0,0);
#if defined(NAV_FULL_IMAGE)
 /* WS-040/R5-review: one-line per-surface summary for collect. Fields are
  * semantics-separated — lease_final is the FSM state at report time, NOT
  * the allocation result (a clean release ends IDLE); alloc_owned records
  * that F0A ever granted a lease, released that an owned lease returned
  * to IDLE. sink_attempt vs sink_exec distinguish "probe intended" from
  * "D6 leg actually ran" (abort can skip it). WS-041: vc_sent/vc_ack/
  * txstate/alloc_valid fields retired with the trigger machinery — the
  * session proof fields are cm03_accepted (correlated op13 only —
  * interim op12 statuses count under cm03_interim, errors under
  * cm03_err) and admitted (in video_result.txt). */
 {char sb[512];unsigned sn=0;
  cat_str(sb,sizeof sb,&sn,"lease_final=");cat_u(sb,sizeof sb,&sn,(unsigned)ns_lease.state);
  cat_str(sb,sizeof sb,&sn," alloc_owned=");cat_u(sb,sizeof sb,&sn,(unsigned)ns_ever_owned);
  cat_str(sb,sizeof sb,&sn," released=");cat_u(sb,sizeof sb,&sn,(unsigned)ns_released);
  cat_str(sb,sizeof sb,&sn," outcome=");cat_u(sb,sizeof sb,&sn,(unsigned)outcome);
  cat_str(sb,sizeof sb,&sn," cm03_interim=");cat_u(sb,sizeof sb,&sn,ns_cm_seen);
  cat_str(sb,sizeof sb,&sn," cm03_accepted=");cat_u(sb,sizeof sb,&sn,ns_cm_accepted);
  cat_str(sb,sizeof sb,&sn," cm03_err=");cat_u(sb,sizeof sb,&sn,ns_cm_err);
  cat_str(sb,sizeof sb,&sn," sink_attempt=");cat_u(sb,sizeof sb,&sn,(unsigned)ns_image_done);
  cat_str(sb,sizeof sb,&sn," sink_exec=");cat_u(sb,sizeof sb,&sn,(unsigned)ns_sink_exec);
  cat_str(sb,sizeof sb,&sn," sink_rc=");cat_u(sb,sizeof sb,&sn,ns_sink_rc);
  cat_str(sb,sizeof sb,&sn," sink_matched=");cat_u(sb,sizeof sb,&sn,ns_sink_matched);
  cat_str(sb,sizeof sb,&sn," sink_err=");cat_u(sb,sizeof sb,&sn,ns_sink_err);
  cat_str(sb,sizeof sb,&sn," hmi_ready=");cat_u(sb,sizeof sb,&sn,ns_hmi_ready);
  cat_str(sb,sizeof sb,&sn," cm03_sent=");cat_u(sb,sizeof sb,&sn,ns_cm03_sent);
  cat_str(sb,sizeof sb,&sn," cd_pend=");cat_u(sb,sizeof sb,&sn,ns_ctrl.pend);
  cat_str(sb,sizeof sb,&sn," cd_pend_repl=");cat_u(sb,sizeof sb,&sn,ns_ctrl.pend_replaced);
  /* WS-050 terminal summary — mirrors video_result.txt so collect sees
   * the rate gate + revocation + post-TX fields even without the D6
   * detail file. */
  cat_str(sb,sizeof sb,&sn," rate_first=");cat_u(sb,sizeof sb,&sn,g_rj.first);
  cat_str(sb,sizeof sb,&sn," rate_last=");cat_u(sb,sizeof sb,&sn,g_rj.last);
  cat_str(sb,sizeof sb,&sn," rate2_correlated=");cat_u(sb,sizeof sb,&sn,g_rj.seen2);
  cat_str(sb,sizeof sb,&sn," tx_terminal=");cat_str(sb,sizeof sb,&sn,tt_name(g_tx_terminal));
  cat_str(sb,sizeof sb,&sn," revocation=");cat_str(sb,sizeof sb,&sn,tt_name(g_rev));
  cat_ch(sb,sizeof sb,&sn,'\n');
  char sf_nm[48];unsigned sfn=0;
  cat_str(sf_nm,sizeof sf_nm,&sfn,"surfaces-p");
  cat_u(sf_nm,sizeof sf_nm,&sfn,ns_profile?ns_profile->id:0);
  cat_str(sf_nm,sizeof sf_nm,&sfn,".txt");sf_nm[sfn]=0;
  if(perm_enabled)aa_perm_retire_snapshot(ppath(sf_nm),ppath("surfaces.previous.txt"),512u);
  int sfd=g.open(ppath(sf_nm),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);
  if(sfd>=0){g.write(sfd,sb,sn);g.close(sfd);}
  /* surfaces.txt stays = last profile's summary (collect + harness
   * compatibility); per-profile records are in surfaces-p*.txt */
  sfd=g.open(ppath("surfaces.txt"),Q_WRONLY|Q_CREAT|Q_TRUNC,0666);
  if(sfd>=0){g.write(sfd,sb,sn);g.close(sfd);}}
#endif
 /* Session-concluded markers for the armed worker (SD run): clean
  * release (23) and late-allocated-but-released (27) are completed
  * probes; every other outcome is a bounded failure carrying the real
  * code in `matched` so collect can read it from ctrl_result.txt. */
 if(!ns_in_batch)
  result_write(outcome==23||outcome==27?GFXC_DONE:outcome,outcome,0);
 return outcome;
}
static void navsd_batch_report(unsigned idx,int admitted,unsigned oc){
 char b[224];unsigned n=0;
 cat_str(b,sizeof b,&n,"profile=");cat_u(b,sizeof b,&n,idx);
 cat_str(b,sizeof b,&n," name=");cat_str(b,sizeof b,&n,ns_profile?ns_profile->name:"?");
 cat_str(b,sizeof b,&n," outcome=");cat_u(b,sizeof b,&n,oc);
 cat_str(b,sizeof b,&n," lease=");cat_u(b,sizeof b,&n,(unsigned)ns_lease.state);
 cat_str(b,sizeof b,&n," cm_accepted=");cat_u(b,sizeof b,&n,ns_cm_accepted);
 cat_str(b,sizeof b,&n," admitted=");cat_u(b,sizeof b,&n,(unsigned)admitted);
 cat_str(b,sizeof b,&n," token=");cat_u(b,sizeof b,&n,ns_token);
 cat_ch(b,sizeof b,&n,'\n');
 int fd=g.open(ppath("batch_result.txt"),Q_WRONLY|Q_CREAT|Q_APPEND,0666);
 if(fd>=0){g.write(fd,b,n);g.close(fd);}
}
static int navsd_batch(void){
 int rc=navsd_setup();if(rc)return rc;
 ns_in_batch=1;
 /* single-profile pin for bring-up/tests; unset = full matrix */
 enum tp_kind only=TP_B_CAPS;
 {char*sp=g.getenv?g.getenv("NAVSD_PROFILE"):0;
  if(sp&&sp[0]=='p'&&sp[1]>='1'&&sp[1]<='3'&&!sp[2])
   only=(enum tp_kind)(sp[1]-'1');}
 int last=0,aborted=0;
 for(unsigned i=0;i<tp_count()&&!ns_abort;i++){
  if(only!=TP_B_CAPS){if(tp_at(i)!=only)continue;}
  ns_profile=tp_get(tp_at(i));
  if(!ns_profile)continue;                    /* OMITTED is never run */
  slog("BATCH profile",ns_profile->id,0,0);
  ns_reset_session();
  /* R1-review: re-establish the RAM/native binding per attempt — the
   * previous profile's navram_retire cleared nr_enabled, so without
   * this P2/P3 send CM with sender=0000 and can never be admitted.
   * AIDNAV_NONCE_HEX is the stable transport nonce (unchanged across
   * profiles); the per-profile session tag/correlation is derived
   * inside navsd_session via br_profile_nonce. */
  navram_init();
  slog("BATCH rebind enabled",nr_enabled,"stop_ms",ns_profile->stop_ms);
#if defined(GFXC_HOST)
  ns_leg_end=now_ms()+(ns_test_stop_ms?ns_test_stop_ms:ns_profile->stop_ms);
#else
  ns_leg_end=now_ms()+ns_profile->stop_ms;
#endif
  last=navsd_session();
  int unresolved=(last==24||last==28||
     !(ns_lease.state==NAV_IDLE||ns_lease.state==NAV_FAILED));
  navsd_batch_report(ns_profile->id-1,(int)ns_video_admitted,(unsigned)last);
  /* R2-review order: unresolved ownership aborts the whole batch even
   * when video was admitted — admission is never credited over a
   * leaked/uncertain lease. Stop only on genuine current-profile
   * D6 admission; a bare CM accept (D6 silent/refused) continues to
   * the next clean profile. */
  if(unresolved){
   aborted=1;slog("BATCH abort: unresolved lease",(unsigned)last,
                  "state",(unsigned)ns_lease.state);break;}
  if(ns_video_admitted){slog("BATCH admitted profile",ns_profile->id,0,0);break;}
 }
 int arc=aborted?-1:(ns_video_admitted?1:0);
 slog("BATCH done rc",arc<0?0:(unsigned)arc,"aborted",(unsigned)aborted);
 /* b2-review R1: explicit end for the Java transport — after the LAST
  * profile's mandatory cleanup the ANV2 marker tells the batch-mode
  * consumer it may close and clean the RAM slots. Runs on every batch
  * exit path (admission, refusal, unresolved lease, host abort). */
 navram_end();
 /* one result record for the WHOLE batch — per-profile detail lives in
  * batch_result.txt / surfaces-p*.txt / trace-p*.bin. */
 result_write(last==23||last==27?GFXC_DONE:last,(unsigned)last,0);
 return last;
}
static int navsd_cross_child_retire(void){
 if(!perm_cleanup_route())return 0;
 /* F01 is fire-and-forget. A submitted unregister is adequate to keep the
  * existing context on the same ordered SAL route, but cannot authorize a
  * replacement app107 process without the original registry barrier. */
 for(unsigned slot=MUT_UNREG_CD;slot<=MUT_UNREG_D6;slot++){
  const struct release_lane *lane=&perm_control.page->mutation[slot];
  if(!aa_perm_get(&lane->sequence))continue;
  struct release_record record;
  if(!release_read(lane,&record)||record.state!=NOT_SUBMITTED)return 0;
 }
 return 1;
}

static int navsd_parked_exit(enum aa_perm_phase phase, unsigned generation){
 if(!navsd_cross_child_retire())return 0;
 if(!navram_retire()||nr_state.sequence>=UINT32_MAX-1u)return 0;
 aa_perm_put(&perm_control.page->bridge_status_floor,nr_state.sequence);
 aa_perm_put(&perm_control.page->bridge_ready_floor,nr_ready_serial);
 aa_perm_put(&perm_control.page->bridge_command_floor,nr_command);
 aa_perm_put(&perm_control.page->bridge_selection_withdrawn,nr_selection_withdrawn);
 slog("PERMANENT_ENDPOINT_RETIRED",generation,"bridge_seq",nr_state.sequence);
 perm_publish(phase,AA_PERM_DETAIL_RETIRE_OK |
              (nr_selection_withdrawn ? AA_PERM_DETAIL_OPT_OUT : 0));
 return 1;
}

#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
/* The old graph is still the CM owner. A normal stock Remove can start
 * under its exact cancellation permission even with D6 still awaiting a
 * terminal. The immutable CM request stays in the cancellation lane. */
static void navsd_cancel_remove(void){
 if(ns_owner.cancelled||!ns_owner_cancel_pending()||
    ns_owner.cancel_request.field[CMOC_F_CM_PHASE]!=NAV_CM_LIVE||!perm_cancel_route())return;
 U8 frame[29];
 size_t n=nav_cm_remove(&ns_cm_lifecycle,frame,sizeof frame);
 if(!n)return;
 int rc=ns_mutating_send(34,7,1435,frame,(U)n);
 ns_trace(TRC_BND_CM,TRC_OUT,frame,(unsigned)n,rc==1?0:1);
 slog("CM_CANCEL_REMOVE_SUBMITTED",ns_cm_lifecycle.remove_tag,"rc",rc);
}

/* Only the current CM cancellation permission can bypass the old D6
 * reply gate. An uncertain F0B submission still consumes the one attempt. */
static void navsd_cancel_release(void){
 if(ns_owner.cancelled||!ns_owner_cancel_pending()||!perm_cancel_route()||
    !ns_owner_no_submission(MUT_RELEASE))return;
 struct nav_lease *lease=ns_owner.cancel_lease.width ? &ns_owner.cancel_lease : &ns_lease;
 U8 frame[40];
 size_t n=nav_release_frame(lease,frame,sizeof frame);
 if(!n)return;
 int rc=ns_mutating_send(34,7,1435,frame,(U)n);
 ns_trace(ns_trace_bnd(frame),TRC_OUT,frame,(unsigned)n,rc==1?0:1);
 slog("CM_CANCEL_RELEASE_SUBMITTED",lease->handle,"rc",rc);
}

/* F01 is ordered on the retained SAL context. An uncertain submission
 * cannot be replayed. A route gap before a submission permits its first
 * attempt when the exact old route returns. */
static int navsd_cancel_unregister(unsigned slot,const U8 *payload){
 if(!perm_cleanup_route())return 0;
 const struct release_lane *lane=&perm_control.page->mutation[slot];
 struct release_record old;
 if(aa_perm_get(&lane->sequence)){
  if(!release_read(lane,&old)||old.generation>perm_generation)return 0;
  if(old.generation==perm_generation){
   unsigned tag=(unsigned)payload[0]<<16|(unsigned)payload[1]<<8|payload[2];
   if(old.context!=g_ctx||old.function!=0xf01||old.tag!=tag)return 0;
   if(old.state!=NOT_SUBMITTED)return old.state==SUBMITTED&&old.result==1;
  }
 }
 if(slot==MUT_UNREG_D6)return ctrl_send(GFX_UNREGISTER,0)==0;
 return ns_send(0xf01,0,payload,3);
}

static int navsd_cancel_cleanup(void){
 if(!ns_owner.cancelled||!perm_cleanup_route())return 0;
 ns_retire_bridge();
 if(nr_configured&&!ns_bridge_retired)return 0;
 static const U8 d6[]={3,0xd6,1},f0[]={3,0xf0,255},cm[]={3,0x03,1},cd[]={0,0xcd,1};
 if((g_registered||ns_owner.d6_registered)&&!navsd_cancel_unregister(MUT_UNREG_D6,d6))return 0;
 if(ns_f0_sent&&!navsd_cancel_unregister(MUT_UNREG_F0,f0))return 0;
 if(ns_cm_sent&&!navsd_cancel_unregister(MUT_UNREG_CM,cm))return 0;
 if(ns_cd_sent&&!navsd_cancel_unregister(MUT_UNREG_CD,cd))return 0;
 if(!perm_cleanup_route())return 0;

 /* CM closed the old allocator/graph. Drop queued local work without
  * generating a CD method completion or modifying D6/F0A/F0B receipts. */
 ns_lease.state=NAV_IDLE;
 ns_cm_lifecycle.phase=NAV_CM_RETIRED;
 source_ctrl_init(&ns_ctrl);
 for(unsigned slot=0;slot<D6_PENDING_COUNT;++slot)d6_drop_parked(slot);
 gfx_pending_end(&d6_close_probe);
 gfx_pending_end(&d6_map_retry_probe);
 d6_close_required=d6_close_needs_presence=perm_d6_unsettled=0;
 d6_notice_valid=g_registered=g_admitted=g_tx_active=0;
 clear_own_go();
 slog("PERMANENT_OWN_SESSION_CANCELLED",ns_owner.cancelled,"generation",perm_generation);
 return 1;
}

static void navsd_publish_cancelled(void){
 struct aa_perm_value command;
 if(!ns_owner.cancelled||ns_owner.cancel_request.field[CMOC_F_GENERATION]!=perm_generation ||
    perm_orphan||perm_command(&command)!=AA_PERM_ALLOW||command.generation!=perm_generation ||
    !(command.state&AA_PERM_ROUTE)||!aa_perm_drain_proven(command.state))return;
 unsigned detail=command.state&AA_PERM_CANCEL_OWN ? AA_PERM_DETAIL_CANCELLED : 0;
 perm_publish(AA_PERM_CLEAN,detail |
              (nr_selection_withdrawn ? AA_PERM_DETAIL_OPT_OUT : 0));
}
#endif

static int navsd_shutdown_ready(const struct aa_perm_value *command,int closing,int cm_closed){
 if(!(command->state&AA_PERM_SHUTDOWN)||closing||!cm_closed)return 0;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
 /* Keep the child's receipt live until the same parent consumes it.
  * TERMINAL would replace the only publication proving this cleanup. */
 if((command->state&AA_PERM_CANCEL_OWN)&&ns_owner_cancel_pending()&&
    ns_owner.cancel_request.field[CMOC_F_GENERATION]==command->generation)return 0;
#endif
 return 1;
}

/* A staged manual return can be revoked before the client begins it.
 * Preserve the explicit opt-out from the old cleaned leg. The new leg
 * owns no resources and cannot establish a cross-child retirement proof. */
static unsigned navsd_empty_clean_detail(unsigned previous,unsigned generation){
 const struct aa_perm_page *page=perm_control.page;
 if(previous&&aa_perm_get(&page->park_cleaned_leg)==previous&&
    aa_perm_get(&page->park_new_leg)==generation&&aa_perm_get(&page->park_revision)){
  nr_selection_withdrawn=1;
  nr_requested=0;
  return 21u|AA_PERM_DETAIL_OPT_OUT;
 }
 return 21u;
}
static int navsd_permanent(void){
 int setup=navsd_setup();
 if(setup)return setup;
 ns_in_batch=1;
 ns_profile=tp_get(TP_P2_SOURCENR);
 unsigned lifetime_lost_at=now_ms(), last_clock=lifetime_lost_at, same_clock=0;
 unsigned last_generation=0, empty_clean_generation=0, empty_clean_detail=0;
 int quarantine=0, last=0, retire_ready=0, parent_shutdown=0, closing=0;
 int heartbeat_lost=0;
 for(;;){
  struct aa_perm_value command;
  unsigned tick=now_ms();
  if(tick!=last_clock)same_clock=0;
  last_clock=tick;
  if(++same_clock>2048u)g_clock_bad=1;
  if((uint32_t)getppid()!=perm_parent&&!perm_orphan){
   perm_orphan=perm_cleanup_only=perm_session_abort=1;
   clear_own_go();
   navram_retire();
   slog("ORPHAN_CARETAKER_RESTRICTED",perm_generation,"old_parent",perm_parent);
   aa_perm_preserve_snapshot(F_SESSION,ppath("session.first-failure.txt"),MAX_LOG*192u);
  }
  if(perm_orphan){
   /* Same registration and old ledger survive. No lower mutation can
    * cross a Most birth until its exact endpoint and lower fence are proven. */
   ns_cleanup_step(&last,0);
   (void)ms_sleep(100);
   continue;
  }
  if(ns_abort||g_clock_bad)break;
  if(perm_command(&command)!=AA_PERM_ALLOW){
   if(!heartbeat_lost&&now_ms()-lifetime_lost_at>=AA_PERM_PARENT_TTL_MS){
    heartbeat_lost=1;
    clear_own_go();
    navram_retire();
    slog("PARENT_HEARTBEAT_LOST",perm_generation,"parent",perm_parent);
   }
   if(closing
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
      && !ns_owner_cancel_pending()
#endif
     )ns_cleanup_step(&last,0);
   else g.sal_recv(100);
   continue;
  }
  lifetime_lost_at=now_ms();
  heartbeat_lost=0;
  int cm_closed=1;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(!closing)cm_closed=ns_owner_close_ready();
#endif
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if((closing||quarantine)&&command.generation==last_generation&&
     ((command.state&AA_PERM_CANCEL_OWN)||ns_owner_cancel_pending())){
   unsigned cancellation=ns_owner_cancel();
   if(cancellation==CMOC_STATE_CANCEL_REMOVE)navsd_cancel_remove();
   if(cancellation==CMOC_STATE_CANCEL_RELEASE)navsd_cancel_release();
   if(ns_owner.cancelled){
    if(!navsd_cancel_cleanup()){g.sal_recv(100);continue;}
    closing=quarantine=retire_ready=0;
    navsd_publish_cancelled();
    continue;
   }
   if(ns_owner_cancel_pending()){
    struct ns_ev old;
    ns_poll(100,&old); /* Genuine tagged replies can still settle while CM waits. */
    continue;
   }
  }
#endif
  if(navsd_shutdown_ready(&command,closing,cm_closed)){
   parent_shutdown=1;
   if(command.generation>=perm_generation)perm_generation=command.generation;
   break;
  }
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(!closing&&!quarantine&&ns_owner.cancelled&&command.generation==last_generation&&
     ns_owner.cancel_request.field[CMOC_F_GENERATION]==command.generation){
   navsd_publish_cancelled();
   g.sal_recv(100);
   continue;
  }
#endif
  if(closing){
   /* Keep draining old envelopes while this parent still names the same
    * leg. Progress is release-only and requires the owned route. */
   if(command.generation!=last_generation){
    perm_cleanup_unknown=1;
    ns_cleanup_step(&last,0);
    continue;
   }
   if(closing==1){
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    ns_owner_service();
#endif
    if(ns_cleanup_pending() || !perm_cleanup_route()){
     ns_cleanup_step(&last,command.state&AA_PERM_ROUTE);
     continue;
    }
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    if(!ns_owner_disarm()){
     ns_cleanup_step(&last,command.state&AA_PERM_ROUTE);
     continue;
    }
#endif
    if((last==24||last==28)&&ns_lease.state==NAV_IDLE&&ns_released)
     last=ns_lease.late?27:23;
    last=navsd_finish_session(last);
    closing=2; /* F01 is one-shot. Wait for registry removal on this route. */
   }
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
   ns_owner_service();
   if(ns_owner.reset_serial&&!ns_owner.fault&&!perm_cleanup_unknown&&!ns_reset_ready(1)){
    struct ns_ev old;
    ns_poll(100,&old);
    continue;
   }
#endif
   closing=0;
   /* NAV_FAILED follows only a correlated terminal refusal or release
    * failure. A refused F0A owns nothing; an unproven release blocks. */
   int lease_resolved=(ns_lease.state==NAV_IDLE&&(!ns_ever_owned||ns_released))||
                      (ns_lease.state==NAV_FAILED&&last==26);
   quarantine=g_clock_bad||ns_abort||perm_cleanup_unknown||ns_cleanup_pending()||!lease_resolved||
              last==24||last==28||ns_ctrl.pend!=SRC_PEND_NONE||ns_ctrl.pend_replaced||
              ns_source_failures>cleanup_ack_resolved(&ns_cd_ack,&ns_cm_lifecycle,
                &ns_lease,&ns_ctrl,perm_generation,ns_released,perm_cleanup_route());
   retire_ready=perm_cleanup_route()&&!quarantine;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
   unsigned cross_child_retire=!quarantine&&navsd_cross_child_retire();
   if(!quarantine&&!ns_owner_clean()){
    retire_ready=0;
    /* A reset, torn response or heartbeat gap can first become visible
     * on this final read. F01 is already submitted. Recheck only the
     * terminal proof on the same route, never replay the unregister. */
    if(!ns_owner.fault&&perm_cleanup_route()){
     struct ns_ev old;
     closing=2;
     ns_poll(100,&old);
     continue;
    }
    quarantine=1;
   }
#endif
   if(quarantine){
    slog("PERMANENT_CLEANUP_UNCERTAIN",perm_cleanup_unknown||perm_d6_unsettled,"lease",ns_lease.state);
    slog("PERMANENT_CLEANUP_D6",perm_d6_unsettled,"other",perm_cleanup_unknown);
    slog("PERMANENT_CLEANUP_ACK_SEND_FAILURES",ns_source_failures,"retire_eligible",retire_ready);
    aa_perm_preserve_snapshot(F_SESSION,ppath("session.first-failure.txt"),MAX_LOG*192u);
    aa_perm_preserve_snapshot(ppath("trace-p2.bin"),ppath("trace.first-failure.bin"),TRC_DUMP_MAX);
    perm_publish(AA_PERM_QUARANTINED,(unsigned)last |
       (nr_selection_withdrawn ? AA_PERM_DETAIL_OPT_OUT : 0));
   }else{
    perm_publish(AA_PERM_CLEAN,(unsigned)last |
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
       (cross_child_retire ? AA_PERM_DETAIL_RETIRE_OK : 0) |
#else
       (navsd_cross_child_retire() ? AA_PERM_DETAIL_RETIRE_OK : 0) |
#endif
       (nr_selection_withdrawn ? AA_PERM_DETAIL_OPT_OUT : 0));
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
    ns_owner_close_leg();
#endif
    g_admitted=0;
    navram_init();
   }
   continue;
  }
  if(retire_ready){
   /* Keep the Java bridge responsive while parked. Only reply
    * correlation floors and an explicit withdrawal may cross a process boundary. */
   navram_poll();
   if(ns_abort||g_clock_bad)retire_ready=0;
   else if(cm_closed&&command.generation==last_generation&&
           (command.state&~AA_PERM_ROUTE)==(AA_PERM_REVOKE|AA_PERM_TXDONE|AA_PERM_RETIRE)){
    if(navsd_parked_exit(AA_PERM_RETIRED,last_generation))return GFXC_DONE;
    quarantine=1;retire_ready=0;
   }
   if(command.generation==last_generation)
    perm_publish(quarantine ? AA_PERM_QUARANTINED : AA_PERM_CLEAN,(unsigned)last |
      (retire_ready && navsd_cross_child_retire() ? AA_PERM_DETAIL_RETIRE_OK : 0) |
      (nr_selection_withdrawn ? AA_PERM_DETAIL_OPT_OUT : 0));
  }
  if(!cm_closed){
   if(!retire_ready)navram_poll();
   g.sal_recv(100);
   continue;
  }
  if(!quarantine&&aa_perm_drain_proven(command.state)&&command.generation>last_generation){
   /* Phone bounced before this client ever began a control leg. */
   empty_clean_detail=navsd_empty_clean_detail(last_generation,command.generation);
   perm_generation=last_generation=empty_clean_generation=command.generation;
   retire_ready=0;
  }
  /* A slow parent can miss the first publication even when no native leg
   * began. Refresh this proof while it still requests the same drained leg.
   * Such an empty leg does not establish a right to replace the process. */
  if(!quarantine&&empty_clean_generation==command.generation&&empty_clean_generation&&
     aa_perm_drain_proven(command.state)&&perm_cleanup_route())
   perm_publish(AA_PERM_CLEAN,empty_clean_detail);
  if(quarantine||command.state!=AA_PERM_ROUTE||command.generation<=last_generation){
   if(!quarantine&&!retire_ready)navram_poll();
   g.sal_recv(100);
   continue;
  }
  /* CM and D6 have separate wire identifiers. Leave enough unused D6
   * SenderHandles for both methods and recovery cleanup in each leg. */
  if(command.generation>D6_MAX_TAG_GENERATION){
   quarantine=1;
   perm_publish(AA_PERM_QUARANTINED,D6_MAX_TAG_GENERATION);
   continue;
  }
  unsigned previous=last_generation;
  perm_generation=last_generation=command.generation;
  empty_clean_generation=0;
  retire_ready=0;
  aa_perm_retire_snapshot(F_SESSION,ppath("session.prev.txt"),MAX_LOG*192u);
  g_lines=0;
  ns_reset_session();
  navram_init();
  ns_hmi_ready=0;
  perm_reference_floor=nr_state.sequence+1u;
  if(!navram_manual_begin(previous)){
   slog("MANUAL_MAP_BEGIN_REFUSED",perm_generation,"old_leg",previous);
   nr_selection_withdrawn=1;perm_session_abort=1;
  }
  ns_leg_end=now_ms()+ns_profile->stop_ms;
  perm_publish(AA_PERM_NEGOTIATING,0);
  last=navsd_session();
  if(!perm_drained)perm_wait_tx();
  ns_retire_bridge();
  perm_cleanup_only=1;
  closing=1;
  if(ns_cleanup_pending()){
   NAV_PROGRESS("WAIT_CLEANUP",ns_lease.state);
   slog("WAIT_CLEANUP",last,"generation",perm_generation);
  }
 }
 if(closing){
  quarantine=1;
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  if(!ns_owner_cancel_pending()){
#endif
   if(ns_cleanup_pending())last=ns_lease.state==NAV_WAIT_LATE||
      ns_lease.state==NAV_ALLOCATING?28:24;
   if(closing==1&&!ns_cleanup_pending())navsd_finish_session(last);
#if defined(AIDNAV_CM_OWNER_RECOVERY) && AIDNAV_CM_OWNER_RECOVERY
  }
#endif
 }
 if(!parent_shutdown&&retire_ready&&!ns_abort&&!g_clock_bad&&
    (uint32_t)getppid()==perm_parent&&navsd_parked_exit(AA_PERM_TERMINAL,last_generation))
  return GFXC_DONE;
 navram_retire();
 if(!quarantine)navram_end();
 perm_publish(AA_PERM_TERMINAL,quarantine?24u:0u);
 return quarantine?24:GFXC_DONE;
}
static int nav_source_probe(void){return perm_enabled?navsd_permanent():navsd_batch();}
/* R4-review: supervisor deadline must cover the WHOLE batch, not one
 * legacy 170 s session. Batch worst case = sum(declared profile stop
 * budgets) + one bounded cleanup window (27 s) per profile + setup/
 * drain slack — floored at SESSION_DEAD_MS so a degenerate pinned
 * single-profile run never gets a shorter deadline than before. */
static unsigned navsd_supervisor_deadline_ms(void) __attribute__((unused));
static unsigned navsd_supervisor_deadline_ms(void){
 /* R2-review (b2): the budget must be a pure function of the profile
  * table + the same NAVSD_PROFILE pin navsd_batch reads — never of
  * WHEN the worker sets ns_in_batch. nav_source_probe always enters
  * navsd_batch in this build, so the matrix budget applies whenever
  * the supervisor samples, even while the worker is still in setup. */
 enum tp_kind only=TP_B_CAPS;
 {char*sp=g.getenv?g.getenv("NAVSD_PROFILE"):0;
  if(sp&&sp[0]=='p'&&sp[1]>='1'&&sp[1]<='3'&&!sp[2])
   only=(enum tp_kind)(sp[1]-'1');}
 unsigned dead=SESSION_DEAD_MS,s=30000u;
#if defined(AIDNAV_ONESHOT) && AIDNAV_ONESHOT
 /* Setup now includes the distinct native/Java startup rendezvous. */
 s+=AIDNAV_HMI_PROBE_WAIT_MS;
#endif
 for(unsigned i=0;i<tp_count();i++){
  if(only!=TP_B_CAPS&&tp_at(i)!=only)continue;
  const struct trial_profile*p=tp_get(tp_at(i));if(p)s+=p->stop_ms+27000u;
 }
 if(s>dead)dead=s;
 return dead;
}
