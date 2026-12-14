/* A reset is a reason to stop, never an allocator or D6 acknowledgement.
 * Keep using the original generation, serial space and process binding. */
static void ns_owner_revoke(void)
{
 clear_own_go();
 ns_trace_admit(TRC_ADMIT_REVOKED);
 perm_session_abort=1;
}
/* A matching unsolicited F0E stops use of the old handle immediately.
 * It carries no outcome and never advances the release state. */
static void ns_owner_notice(unsigned source,const U8 *p,unsigned n)
{
 if(!perm_enabled || ns_owner.unsolicited || ns_lease.state!=NAV_OWNED ||
    !p || source!=34 || n!=27 || p[0]!=21 || p[1]!=0xff || p[2]!=0xf0 ||
    p[3]!=0xf0 || p[4]!=ns_lease.local_instance || p[5]!=15 || p[6]!=14 ||
    p[7]!=12 || p[8] || p[9]!=6 || p[10] || p[11])return;
 uint32_t ctx=(uint32_t)p[16]<<24|(uint32_t)p[17]<<16|(uint32_t)p[18]<<8|p[19];
 uint32_t word=(uint32_t)p[23]<<24|(uint32_t)p[24]<<16|(uint32_t)p[25]<<8|p[26];
 if((ctx&&ctx!=g_ctx) || word!=ns_lease.alloc_u32 ||
    ((unsigned)p[21]<<8|p[22])!=ns_lease.handle)return;
 ns_owner.unsolicited=1;
 ns_owner_revoke();
 slog("CM_NATIVE_REVOKED",ns_lease.handle,"generation",perm_generation);
}
static void ns_owner_late(void)
{
 /* Rechallenge the same owner. No permission is retained during a gap. */
 ns_owner_revoke();
 ns_owner.presence=0;
 gfx_pending_end(&d6_close_probe);
 uint32_t *r=ns_owner.request.field;
 if(ns_owner_new_request(r[CMOC_F_ACTION],r[CMOC_F_FLAGS])) (void)ns_owner_publish();
}
static unsigned ns_reset_response(const uint32_t *f)
{
 uint32_t *r=ns_owner.request.field;
 unsigned state=f[CMOC_F_STATE],flags=f[CMOC_F_FLAGS],action=r[CMOC_F_ACTION];
 if(!f[CMOC_F_ALLOC_VERSION] ||
    (ns_owner.allocation_version&&ns_owner.allocation_version!=f[CMOC_F_ALLOC_VERSION]) ||
    f[CMOC_F_RESET_EPOCH]<=f[CMOC_F_OWNER_EPOCH] || !f[CMOC_F_RESET_SERIAL] ||
    f[CMOC_F_RESET_EPOCH]<ns_owner.reset_epoch || f[CMOC_F_RESET_SERIAL]<ns_owner.reset_serial)
  return 0;
 if(state==CMOC_STATE_RESET_WAIT){
  if(flags)return 0;
  if(ns_owner.reset_serial!=f[CMOC_F_RESET_SERIAL]){
   if(f[CMOC_F_RESET_EPOCH]<=ns_owner.reset_epoch)return 0;
   ns_owner.allocation_version=f[CMOC_F_ALLOC_VERSION];
   ns_owner.reset_closed=0;
   /* Keep history of a completed automatic removal. It has no wire
    * Remove response. Never retain the authority of the old receipt. */
   if(ns_owner.confirmed && ns_owner.retired && ns_released && ns_lease.state==NAV_IDLE)
    ns_owner.terminal_before_reset=1;
   ns_owner.confirmed=0;
   ns_owner.reset_epoch=f[CMOC_F_RESET_EPOCH];
   ns_owner.reset_serial=f[CMOC_F_RESET_SERIAL];
   ns_owner.epoch=f[CMOC_F_OWNER_EPOCH];
   ns_owner.presence=0;
   d6_close_needs_presence=1;
   gfx_pending_end(&d6_close_probe);
   ns_owner_revoke();
   slog("CM_RESET_REVOKED",ns_owner.reset_serial,"epoch",ns_owner.reset_epoch);
  }
  return ns_owner.reset_epoch==f[CMOC_F_RESET_EPOCH];
 }
 if((state!=CMOC_STATE_RESET_CLEAR && state!=CMOC_STATE_RESET_CLOSED) ||
    action!=(state==CMOC_STATE_RESET_CLOSED?CMOC_ACTION_FINISH:CMOC_ACTION_RECONCILE) ||
    !ns_owner.reset_serial || ns_owner.reset_epoch!=f[CMOC_F_RESET_EPOCH] ||
    ns_owner.reset_serial!=f[CMOC_F_RESET_SERIAL] ||
    r[CMOC_F_RESET_EPOCH]!=ns_owner.reset_epoch || r[CMOC_F_RESET_SERIAL]!=ns_owner.reset_serial ||
    r[CMOC_F_PEER]!=f[CMOC_F_PEER] || f[CMOC_F_CM_PHASE]!=r[CMOC_F_CM_PHASE])return 0;
 unsigned method=(r[CMOC_F_FLAGS]&CMOC_RELEASE_CONFIRMED)?CMOC_RELEASE_CONFIRMED:
                 (r[CMOC_F_FLAGS]&CMOC_ALLOCATED)?CMOC_NATIVE_RELEASE:0;
 return flags==(CMOC_VALID|CMOC_SOURCE_RETIRED|method);
}
static int ns_reset_request(int finishing)
{
 if(!ns_owner.reset_serial || ns_owner.fault || !perm_cleanup_route() || perm_cleanup_unknown ||
    d6_parked_count || ns_pending_registration || ns_ctrl.pend!=SRC_PEND_NONE ||
    ns_ctrl.pend_replaced || ns_source_failures ||
    ns_cm_lifecycle.phase==NAV_CM_BUILD_PENDING ||
    ns_cm_lifecycle.phase==NAV_CM_REMOVE_PENDING ||
    ((ns_cm_lifecycle.phase==NAV_CM_REMOVE_FAILED || ns_cm_lifecycle.phase==NAV_CM_RETIRED) &&
     !ns_owner.remove_seen && !ns_owner.external && !ns_owner.confirmed &&
     !ns_owner.terminal_before_reset) ||
    ns_lease.state==NAV_ALLOCATING || ns_lease.state==NAV_WAIT_LATE ||
    ns_lease.state==NAV_RELEASING || ns_lease.state==NAV_RELEASE_UNCERTAIN)return 0;
 uint32_t *r=ns_owner.request.field;
 unsigned action=finishing?CMOC_ACTION_FINISH:CMOC_ACTION_RECONCILE;
 if(!ns_owner.graph && ns_cm_lifecycle.phase==NAV_CM_LIVE){
  ns_owner.graph=1;
  r[CMOC_F_CM_BUILD_TAG]=ns_cm_lifecycle.build_tag;
  r[CMOC_F_CM_REMOVE_TAG]=ns_cm_lifecycle.remove_tag;
 }
 unsigned flags=ns_owner.graph?CMOC_GRAPH:CMOC_PREPARE;
 if(ns_owner.remove_seen)flags|=CMOC_REMOVE_SEEN;
 if(ns_ever_owned){
  flags|=CMOC_ALLOCATED;
  if(ns_released&&!ns_owner.external)flags|=CMOC_RELEASE_CONFIRMED;
 }
 if(g_registered||ns_owner.d6_registered)flags|=CMOC_D6_REGISTERED;
 struct release_record conn;
 unsigned peer=0;
 if(release_read(&perm_control.page->mutation[MUT_CONNECT],&conn)&&
    conn.generation==perm_generation&&conn.state==ACKED&&conn.result==13u){
  if(!g_peer_ok || !g_peer_node || g_peer_node>=0xfff0u ||
     conn.endpoint!=((uint32_t)g_peer_node<<16|g_peer_handle))return 0;
  peer=conn.endpoint;
 }
 if(r[CMOC_F_ACTION]==action && r[CMOC_F_RESET_SERIAL]==ns_owner.reset_serial &&
    r[CMOC_F_RESET_EPOCH]==ns_owner.reset_epoch && r[CMOC_F_FLAGS]==flags &&
    r[CMOC_F_PEER]==peer && r[CMOC_F_CM_PHASE]==(unsigned)ns_cm_lifecycle.phase)return 1;
 r[CMOC_F_CM_PHASE]=ns_cm_lifecycle.phase;
 r[CMOC_F_ALLOC_VERSION]=ns_owner.allocation_version;
 r[CMOC_F_RESET_EPOCH]=ns_owner.reset_epoch;
 r[CMOC_F_RESET_SERIAL]=ns_owner.reset_serial;
 r[CMOC_F_PEER]=peer;
 if(ns_ever_owned){
  r[CMOC_F_HANDLE]=ns_lease.handle;r[CMOC_F_LABEL]=ns_lease.label;r[CMOC_F_WIDTH]=ns_lease.width;
 }
 ns_owner.d6_registered=!!(flags&CMOC_D6_REGISTERED);
 ns_owner.presence=0;
 gfx_pending_end(&d6_close_probe);
 if(!ns_owner_new_request(action,flags))return 0;
 (void)ns_owner_publish();
 return 0;
}
