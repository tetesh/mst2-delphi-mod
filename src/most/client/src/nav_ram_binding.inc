/* Experimental finite-source binding. Default OFF unless an explicit session
 * nonce is supplied. Runs on source/SAL worker only, never the AA callback. */
#include "nav_native_state.h"
#include "nav_ram_wire.h"
#include "../../common/park_intent.h"
#ifndef AIDNAV_RAM_BASE
#define AIDNAV_RAM_BASE "/dev/shmem/aidnav-"
#endif
static struct nav_native_state nr_state;
#ifdef AIDNAV_NATIVE_AGE
static struct nav_native_observation nr_observation;
#endif
static unsigned nr_configured,nr_enabled,nr_requested,nr_emitted,nr_last,nr_published;
static uint32_t nr_command;
/* Route preference is not HMI/session liveness. A withdrawn selection keeps
 * the source owned, but forbids GO until a fresh accepted MAP request. */
static unsigned nr_selection_withdrawn;
static int navsd_selection_permitted(void){return !nr_configured||!nr_selection_withdrawn;}
static unsigned nr_history_sequence[6],nr_history_time[6];
static char nr_status_path[80],nr_command_path[80],nr_ready_path[80];
static char nr_rg_path[80],nr_replug_path[80];
static char nr_park_intent_path[80],nr_park_ack_path[80];
static uint32_t nr_manual_cleaned,nr_manual_revision;
static uint64_t nr_manual_ack_at;
static unsigned nr_recover_selection;
static uint32_t nr_owned_reference_floor;
static uint32_t nr_authority_floor,nr_authority_flags,nr_authority_token,nr_authority_epoch;
static uint32_t nr_ready_reference;
static unsigned nr_hmi_ready,nr_hmi_started,nr_hmi_at;static uint32_t nr_ready_serial;
enum { NAVRAM_HMI_FRESH_MS = 1000u, NAVRAM_HMI_PLAYING_MS = 2500u };
#if defined(AIDNAV_READY_DIAGNOSTICS) && AIDNAV_READY_DIAGNOSTICS
/* Bounded observations only; no file I/O until permission has been revoked. */
static struct nav_ram_read_observation nr_ready_io;
static unsigned nr_diag_write_gap,nr_diag_write_max;
static unsigned nr_diag_seen,nr_diag_poll_at,nr_diag_poll_gap,nr_diag_max_gap;
static unsigned nr_diag_reason,nr_diag_bytes,nr_diag_serial,nr_diag_reference,nr_diag_age,nr_diag_type;
static unsigned nr_diag_counts[10];
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
static unsigned nr_diag_reported_gap;
#endif
static unsigned navram_diag_u32(const unsigned char*b){return ((unsigned)b[0]<<24)|((unsigned)b[1]<<16)|((unsigned)b[2]<<8)|b[3];}
#endif
static void navram_ready_diagnostic(unsigned now){
#if defined(AIDNAV_READY_DIAGNOSTICS) && AIDNAV_READY_DIAGNOSTICS
 slog("READY_DIAG_READ",nr_diag_reason,"bytes",nr_diag_bytes);
 slog("READY_DIAG_IO",nr_ready_io.stage,"got",(unsigned)nr_ready_io.got);
 slog("READY_DIAG_SERIAL",nr_diag_serial,"accepted",nr_ready_serial);
 slog("READY_DIAG_REF",nr_diag_reference,"published",nr_published);
 slog("READY_DIAG_AGE",nr_diag_age,"hmi_age",now-nr_hmi_at);
 slog("SOURCE_DIAG_WRITE_GAP",nr_diag_write_gap,"max",nr_diag_write_max);
 slog("SOURCE_DIAG_SERIAL",nr_state.sequence,"published",nr_published);
 slog("SOURCE_DIAG_FLAGS",nr_state.flags,"enabled",nr_enabled);
 slog("READY_DIAG_POLL",nr_diag_max_gap,"last_gap",nr_diag_poll_gap);
 slog("READY_DIAG_TYPE",nr_diag_type,"io_errno",(unsigned)nr_ready_io.saved_errno);
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
 slog("CONTROL_LOOP_MAX_RECV",g_control_rx_max_ms,"max_outside_recv_ms",g_control_work_max_ms);
#endif
 for(unsigned i=0;i<10;i++)if(nr_diag_counts[i])slog("READY_DIAG_COUNT",i,"count",nr_diag_counts[i]);
#else
 (void)now;
#endif
}
#if defined(AIDNAV_CONTROL_MEASURE) && AIDNAV_CONTROL_MEASURE
/* A missing Java pulse is observational during bounded control negotiation.
 * Explicit ready-false revokes an accepted permanent MAP even before TX.
 * The silence watchdog and fresh-ready admission rule are unchanged. */
static unsigned nr_control_gap_logged;
static unsigned navram_hmi_watchdog_ms(void){
 /* A live leg can ride out a short Java worker stall. Admission and
  * explicit ready-false still apply their original strict checks. */
 if(perm_enabled&&g_admitted&&g_tx_active&&!g_paused)return NAVRAM_HMI_PLAYING_MS;
#if defined(AIDNAV_LAB_REDUCED_BOOTSTRAP) && AIDNAV_LAB_REDUCED_BOOTSTRAP && \
    defined(AIDNAV_ONESHOT) && AIDNAV_ONESHOT
 /* The finite LAB clip can ride out a short Java worker stall once admitted.
  * Keep the same deadline through normal TX completion/teardown and never
  * use it to admit or resume TX. Only a validated new pulse resets its age;
  * the source TTL, ANC1 reference age and explicit revocations stay strict. */
 if(!perm_enabled&&g_admitted&&!g_paused&&(g_tx_active||g_rev==TT_DONE))return NAVRAM_HMI_PLAYING_MS;
#endif
 return NAVRAM_HMI_FRESH_MS;
}
#endif
static void navram_init(void){
 char*text=g.getenv("AIDNAV_NONCE_HEX");uint64_t nonce=0;unsigned count=0;
 if(!text)return;nr_configured=1;
 if(!text[0])return;
 for(;text[count]&&count<16;count++){
  unsigned c=(unsigned char)text[count],v;
  if(c>='0'&&c<='9')v=c-'0';else if(c>='a'&&c<='f')v=c-'a'+10;else return;
  nonce=(nonce<<4)|v;
 }
 if(text[count]||!nonce||(nonce>>63))return;
 /* AIDNAV_RAM_BASE: compile-time override for host tests — production keeps
  * the real /dev/shmem path. Not a runtime knob. */
 const char*base=AIDNAV_RAM_BASE;unsigned n=0;
 for(;base[n];n++)nr_status_path[n]=base[n];
 char hex[16];unsigned z=0;uint64_t value=nonce;do{hex[z++]="0123456789abcdef"[(unsigned)value&15];value>>=4;}while(value);
 while(z)nr_status_path[n++]=hex[--z];nr_status_path[n++]='-';
 for(unsigned i=0;i<n;i++){
  nr_command_path[i]=nr_status_path[i];nr_ready_path[i]=nr_status_path[i];
  nr_rg_path[i]=nr_status_path[i];nr_replug_path[i]=nr_status_path[i];
 }
 const char*a="status.bin",*b="command.bin";
 for(unsigned i=0;a[i];i++)nr_status_path[n+i]=a[i];
 for(unsigned i=0;b[i];i++)nr_command_path[n+i]=b[i];
 for(unsigned i=0;"ready.bin"[i];i++)nr_ready_path[n+i]="ready.bin"[i];
 for(unsigned i=0;"rg-select.bin"[i];i++)nr_rg_path[n+i]="rg-select.bin"[i];
 for(unsigned i=0;"recovery.bin"[i];i++)nr_replug_path[n+i]="recovery.bin"[i];
 aa_park_path(nr_park_intent_path,base,nonce,"park-intent.bin");
 aa_park_path(nr_park_ack_path,base,nonce,"park-ack.bin");
 nr_manual_cleaned=nr_manual_revision=0;
 nr_manual_ack_at=0;
 /* b2-review R1: the status serial is transport identity, not per-attempt
  * state — the Java consumers (NavRamTransport.sequence,
  * NavBootstrapTarget.postedSequence, NavVideoLease.lastSequence) reject
  * any serial <= last seen for the WHOLE nonce lifetime. A per-profile
  * reset to 0 makes every later profile's records silently ignored.
  * Lease/CM fields still reset per attempt (fresh profile state); only
  * the monotonic serial survives the rebind. */
  {uint32_t keep=nr_state.sequence;
#ifdef AIDNAV_NATIVE_AGE
   /* Never bridge a rebind, even if the reader missed the withdrawal. */
   nr_observation.seen=0;
#endif
  if(nr_state.nonce!=nonce)nr_selection_withdrawn=0;
  nav_native_init(&nr_state,nonce,g_ctx);nr_state.sequence=keep;}
 nr_owned_reference_floor=nr_authority_floor=nr_ready_reference=0;
 nr_enabled=1;
}
/* A staged ticket permits negotiation only. Keep the prior selection
 * withdrawn until an ordinary, fresh owner MAP arrives for this lease. */
static int navram_manual_current(void)
{
 if(!nr_manual_revision||g_admitted)return 1;
 unsigned char record[AA_PARK_INTENT_BYTES];
 size_t n=nav_ram_read(nr_park_intent_path,record,sizeof record);
 struct aa_park_intent intent;
 uint64_t now=monotonic_ms();
 if(!g_clock_bad&&aa_park_decode_intent(&intent,record,n,nr_state.nonce,nr_manual_cleaned,now)&&
    intent.revision==nr_manual_revision&&intent.selection==3)return 1;
 if(!perm_session_abort)slog("MANUAL_MAP_INTENT_LOST",perm_generation,"revision",nr_manual_revision);
 nr_selection_withdrawn=1;nr_requested=0;perm_session_abort=1;clear_own_go();
 return 0;
}

static int navram_manual_begin(uint32_t previous)
{
 const struct aa_perm_page *page=perm_control.page;
 if(aa_perm_get(&page->park_new_leg)!=perm_generation)return 1;
 nr_manual_cleaned=aa_perm_get(&page->park_cleaned_leg);
 nr_manual_revision=aa_perm_get(&page->park_revision);
 return previous&&previous==nr_manual_cleaned&&nr_manual_revision&&
        nr_selection_withdrawn&&navram_manual_current();
}

static int navram_manual_publish_ack(void)
{
 const struct aa_perm_page *page=perm_control.page;
 if(perm_session_abort||ns_lease.state!=NAV_OWNED||ns_lease.token!=perm_generation||
    perm_leg_command()!=AA_PERM_ALLOW||
    aa_perm_get(&page->park_new_leg)!=perm_generation||
    aa_perm_get(&page->park_cleaned_leg)!=nr_manual_cleaned||
    aa_perm_get(&page->park_revision)!=nr_manual_revision)return 0;
 uint64_t now=monotonic_ms();
 if(g_clock_bad||!now)return 0;
 unsigned char record[AA_PARK_INTENT_BYTES];
 aa_park_ack(record,nr_state.nonce,nr_manual_cleaned,perm_generation,nr_manual_revision,
             ns_lease.token,now);
 if(!nav_ram_write(nr_park_ack_path,record,sizeof record))return 0;
 nr_manual_ack_at=now;
 return 1;
}

static int navram_manual_ack(void)
{
 if(!nr_manual_revision)return 1;
 return perm_wait_forward()&&navram_manual_current()&&navram_manual_publish_ack()&&
        navram_manual_current()&&perm_leg_command()==AA_PERM_ALLOW;
}

/* This runs after the intent check and before sampling positive ANV3.
 * Java can miss the first proof. Refresh only while that same explicit
 * request still awaits its ordinary MAP on the same live owned lease. */
static void navram_manual_refresh(void)
{
 if(!nr_manual_ack_at||!nr_manual_revision||nr_requested||g_admitted||
    (nr_state.flags&1)==0||nr_state.token!=ns_lease.token||
    nr_state.label!=ns_lease.label||nr_state.width!=ns_lease.width)return;
 uint64_t now=monotonic_ms();
 if(!g_clock_bad&&now>=nr_manual_ack_at&&now-nr_manual_ack_at>=250u)
  (void)navram_manual_publish_ack();
}

/* Publish recovery evidence before the corresponding owned lease. With
 * no explicit witness the ordinary negotiation has no replug authority. */
static int navram_replug(void)
{
#ifdef AIDNAV_NATIVE_AGE
 if(!perm_enabled||!nr_enabled)return 1;
 struct aa_perm_page *page=perm_control.page;
 uint32_t low_ms=aa_perm_get(&page->recovery_replug_ms);
 if(!low_ms||aa_perm_get(&page->recovery_generation)!=perm_generation)return 1;
 uint32_t before=aa_perm_get(&page->recovery_baseline), after=aa_perm_get(&page->recovery_binding);
 if(!before||after<=before||!perm_wait_forward())return 0;
 uint64_t now=monotonic_ms();
 uint32_t age=(uint32_t)now-low_ms;
 if(!now||age>120000u||age>=now||
    !aa_perm_matches(page,perm_boot,perm_parent)||aa_perm_get(&page->child_pid)!=perm_self||
    aa_perm_get(&page->recovery_generation)!=perm_generation||
    aa_perm_get(&page->recovery_replug_ms)!=low_ms||
    aa_perm_get(&page->recovery_baseline)!=before||
    aa_perm_get(&page->recovery_binding)!=after)return 0;
 unsigned char record[NAV_RAM_REPLUG_BYTES];
 nav_ram_replug_record(record,nr_state.nonce,perm_boot,perm_parent,perm_self,perm_generation,
                       before,after,now-age);
 if(!nav_ram_write(nr_replug_path,record,sizeof record)){
  slog("RAM_RECOVERY_BINDING_WRITE_FAIL",(unsigned)errno_get(),"leg",perm_generation);
  return 0;
 }
 slog("RAM_RECOVERY_BINDING",after,"leg",perm_generation);
#endif
 return 1;
}

/* b2-review R1: explicit batch end for the Java transport. The ANV2
 * record is NOT a lease record — it only tells a batch-mode consumer
 * that no further profile will publish, so it may close and clean slots
 * (per-profile withdrawals stay ANV1 and do not close it). Carries the
 * next monotonic serial: a stale/replayed end can never outrank records
 * of a still-live batch. No-op before any binding or without a nonce. */
static void navram_end(void){
#ifdef AIDNAV_NATIVE_AGE
 unsigned char b[NAV_VIDEO_TIMED_BYTES];size_t n=nav_video_end_timed(b,sizeof b,nr_state.nonce,
                                                                  nr_state.sequence+1);
#else
 unsigned char b[36];size_t n=nav_video_end(b,sizeof b,nr_state.nonce,
                                             nr_state.sequence+1);
#endif
 if(n&&!nav_ram_write(nr_status_path,b,n))
  slog("RAM_END_WRITE_FAILED",(unsigned)errno_get(),0,0);
}
static void navram_failed(void){
 nav_native_retire(&nr_state);nr_enabled=0;ns_abort=1;clear_own_go();
}
static uint32_t navram_reference(const unsigned char *record){
 return ((uint32_t)record[20]<<24)|((uint32_t)record[21]<<16)|
        ((uint32_t)record[22]<<8)|record[23];
}
static unsigned navram_emission_age(uint32_t reference,unsigned now){
 if(perm_enabled&&reference<perm_reference_floor)return 501;
 unsigned slot=reference%6;
 return reference&&nr_history_sequence[slot]==reference?now-nr_history_time[slot]:501;
}
static unsigned navram_reference_age(const unsigned char*record,unsigned now){
 return navram_emission_age(navram_reference(record),now);
}
/* Positive intent must reference an emission of the current native
 * authority. A recent withdrawal or a prior phase of this token cannot
 * renew it. A negative ready keeps its existing withdrawal semantics. */
static int navram_current_reference(uint32_t reference){
 return nr_authority_floor&&reference>=nr_authority_floor&&
        nr_state.flags==nr_authority_flags&&nr_state.token==nr_authority_token&&
        (nr_state.flags&17u)==17u&&nr_state.token&&ns_lease.state==NAV_OWNED&&
        ns_lease.token==nr_state.token&&ns_lease.label==nr_state.label&&
        ns_lease.width==nr_state.width;
}
static void navram_note_authority(uint32_t epoch){
 if(nr_authority_floor&&nr_authority_flags==nr_state.flags&&
    nr_authority_token==nr_state.token&&nr_authority_epoch==epoch)return;
 nr_authority_floor=nr_state.sequence;nr_authority_flags=nr_state.flags;
 nr_authority_token=nr_state.token;nr_authority_epoch=epoch;
}
/* Read the ready slot after the command. A withdrawal that replaced the
 * ready pulse between the two initial reads cannot authorize MAP. */
static int navram_map_ready(uint32_t map_reference){
 unsigned char ready[32];
 size_t n=nav_ram_read(nr_ready_path,ready,sizeof ready);
 unsigned now=now_ms(),type;
 uint32_t serial=nr_ready_serial ? nr_ready_serial-1u : 0;
 return !g_clock_bad&&navram_current_reference(map_reference)&&
        navram_emission_age(map_reference,now)<=500u&&
        nav_ram_command(ready,n,nr_state.nonce,nr_published,
                        n==sizeof ready ? navram_reference_age(ready,now) : 501u,&serial,&type)&&
        type==3&&navram_reference(ready)>=map_reference&&
        navram_current_reference(navram_reference(ready));
}
static void navram_poll(void){
 if(!nr_enabled||!navram_manual_current())return;
 navram_manual_refresh();
#ifdef AIDNAV_NATIVE_AGE
 uint64_t sampled_at=monotonic_ms();
 unsigned now=(unsigned)sampled_at;unsigned char record[NAV_VIDEO_TIMED_BYTES];
#else
 unsigned now=now_ms();unsigned char record[36];
#endif
#if defined(AIDNAV_READY_DIAGNOSTICS) && AIDNAV_READY_DIAGNOSTICS
 nr_diag_poll_gap=nr_diag_seen?now-nr_diag_poll_at:0;
 if(nr_diag_poll_gap>nr_diag_max_gap)nr_diag_max_gap=nr_diag_poll_gap;
 nr_diag_poll_at=now;nr_diag_seen=1;
#ifdef AIDNAV_GFX_CONTROL_PRIORITY
 if (g_tx_active && nr_diag_poll_gap >= 250u && nr_diag_poll_gap > nr_diag_reported_gap) {
  nr_diag_reported_gap=nr_diag_poll_gap;
  slog("CONTROL_LOOP_GAP",nr_diag_poll_gap,"last_recv_ms",g_control_rx_ms);
  slog("CONTROL_LOOP_MAX_RECV",g_control_rx_max_ms,"max_outside_recv_ms",g_control_work_max_ms);
 }
#endif
#endif
 if(g_clock_bad){navram_failed();return;}
 if(!nr_emitted||now-nr_last>=100){
#if defined(AIDNAV_READY_DIAGNOSTICS) && AIDNAV_READY_DIAGNOSTICS
  nr_diag_write_gap=nr_emitted?now-nr_last:0;
  if(nr_diag_write_gap>nr_diag_write_max)nr_diag_write_max=nr_diag_write_gap;
#endif
#ifdef AIDNAV_NATIVE_AGE
   /* Observe the actual finite-source owner, not merely the last wire
    * flags. This thread also owns all lease mutations. Timestamp before
    * validating that authority; a delayed publication keeps its old age. */
   if((nr_state.flags&1)&&(ns_abort||ns_lease.state!=NAV_OWNED||
       ns_lease.token!=nr_state.token||ns_lease.label!=nr_state.label||
       ns_lease.width!=nr_state.width))nav_native_retire(&nr_state);
   size_t n=nav_native_sample_frame(&nr_state,&nr_observation,record,sizeof record,sampled_at);
#else
   size_t n=nav_native_frame(&nr_state,record,sizeof record);
#endif
  if(!n||!nav_ram_write(nr_status_path,record,n)){slog("RAM_WRITE_FAILED",(unsigned)errno_get(),0,0);navram_failed();return;}
#ifdef AIDNAV_NATIVE_AGE
  navram_note_authority(nr_observation.epoch);
#else
  navram_note_authority(0);
#endif
  nr_last=now;nr_emitted=1;nr_published=nr_state.sequence;
  unsigned slot=nr_published%6;nr_history_sequence[slot]=nr_published;nr_history_time[slot]=now;
 }
 unsigned ready_type;size_t ready_n;
#if defined(AIDNAV_READY_DIAGNOSTICS) && AIDNAV_READY_DIAGNOSTICS
 ready_n=nav_ram_read_observed(nr_ready_path,record,32,&nr_ready_io);
#else
 ready_n=nav_ram_read(nr_ready_path,record,32);
#endif
 unsigned ready_now=now_ms();
#if defined(AIDNAV_READY_DIAGNOSTICS) && AIDNAV_READY_DIAGNOSTICS
 nr_diag_bytes=(unsigned)ready_n;nr_diag_serial=nr_diag_reference=0;nr_diag_age=501;nr_diag_type=256;
 if(ready_n==32){
  nr_diag_serial=navram_diag_u32(record+16);nr_diag_reference=navram_diag_u32(record+20);
  nr_diag_age=navram_reference_age(record,ready_now);nr_diag_type=record[4];
  nr_diag_reason=record[4]==255?9:nav_ram_command_reason(record,ready_n,nr_state.nonce,nr_published,nr_diag_age,nr_ready_serial);
 }else nr_diag_reason=1;
 if(nr_diag_counts[nr_diag_reason]!=~0u)nr_diag_counts[nr_diag_reason]++;
#endif
 uint32_t ready_serial=nr_ready_serial;
 if(ready_n==32&&record[4]!=255&&
    nav_ram_command(record,ready_n,nr_state.nonce,nr_published,navram_reference_age(record,ready_now),&ready_serial,&ready_type)&&
    (!perm_enabled||ready_type!=3||navram_current_reference(navram_reference(record)))){
  nr_ready_serial=ready_serial;nr_ready_reference=navram_reference(record);
  nr_hmi_ready=ready_type==3;nr_hmi_at=ready_now;
#if defined(AIDNAV_CONTROL_MEASURE) && AIDNAV_CONTROL_MEASURE
  if(nr_hmi_ready){nr_hmi_started=1;nr_control_gap_logged=0;}
  /* Java publishes explicit false only against a withdrawn, observed
   * positive lease. A receiver can lose that lease before requesting MAP.
   * Never rotate an unowned attempt or use an earlier token's reference. */
  uint32_t ready_ref=nr_ready_reference;
  int withdrawn=perm_enabled&&!ready_type&&nr_owned_reference_floor&&
                ready_ref>=nr_owned_reference_floor&&(nr_state.flags&1)&&
                nr_state.token&&ns_lease.state==NAV_OWNED&&ns_lease.token==nr_state.token&&
                ns_lease.label==nr_state.label&&ns_lease.width==nr_state.width;
  if(!nr_hmi_ready&&((nr_hmi_started&&g_admitted)||(perm_enabled&&nr_requested)||withdrawn)){slog("RAM_ABORT_HMI_FALSE",nr_ready_serial,"reference_age",navram_reference_age(record,ready_now));if(perm_enabled){perm_session_abort=1;clear_own_go();}
   else navram_failed();navram_ready_diagnostic(ready_now);return;}
#else
  if(nr_hmi_started&&!nr_hmi_ready){slog("RAM_ABORT_HMI_FALSE",nr_ready_serial,"reference_age",navram_reference_age(record,ready_now));if(perm_enabled){perm_session_abort=1;clear_own_go();}
   else navram_failed();navram_ready_diagnostic(ready_now);return;}
#endif
 }
#if defined(AIDNAV_CONTROL_MEASURE) && AIDNAV_CONTROL_MEASURE
 if(nr_hmi_started&&ready_now-nr_hmi_at>navram_hmi_watchdog_ms()){
  if(g_admitted&&!(perm_enabled&&g_paused)){slog("RAM_ABORT_HMI_TIMEOUT",ready_now-nr_hmi_at,"ready_serial",nr_ready_serial);if(perm_enabled){perm_session_abort=1;clear_own_go();}
   else navram_failed();navram_ready_diagnostic(ready_now);return;}
  if(!nr_control_gap_logged){nr_control_gap_logged=1;slog("CONTROL_MEASURE_READY_GAP",ready_now-nr_hmi_at,"ready_serial",nr_ready_serial);}
 }
#else
 if(nr_hmi_started&&!(perm_enabled&&g_paused)&&ready_now-nr_hmi_at>NAVRAM_HMI_FRESH_MS){slog("RAM_ABORT_HMI_TIMEOUT",ready_now-nr_hmi_at,"ready_serial",nr_ready_serial);if(perm_enabled){perm_session_abort=1;clear_own_go();}
   else navram_failed();navram_ready_diagnostic(ready_now);return;}
#endif
 size_t n=nav_ram_read(nr_command_path,record,32);unsigned type,age=501;
 // Age belongs to the referenced emission, not a newly refreshed heartbeat.
 // Re-read time AFTER I/O so a blocked read cannot renew an old command.
 unsigned consumed=now_ms();if(g_clock_bad){navram_failed();return;}
 if(n==32)age=navram_reference_age(record,consumed);
 uint32_t command_serial=nr_command;
 if(n&&nav_ram_command(record,n,nr_state.nonce,nr_published,age,&command_serial,&type)){
  if(type==3&&(nr_state.flags&1)){
   if(perm_enabled&&!navram_map_ready(navram_reference(record)))return;
   nr_command=command_serial;nr_requested=1;nr_selection_withdrawn=0;
   slog("RAM_SELECTION_MAP",nr_command,0,0);
  }
  else if(type==0||type==255){
   /* Stock ActiveRgType SetGet updates selection/status; it does not stop
    * NavSD. Honour a non-video selection immediately without treating it
    * as transport death. Lease/CM teardown remains owned by the finite FSM. */
   nr_command=command_serial;nr_requested=0;nr_selection_withdrawn=1;clear_own_go();
   if(perm_enabled&&(nr_state.flags&1)&&ns_lease.state==NAV_OWNED)perm_session_abort=1;
   slog("RAM_SELECTION_WITHDRAW",type,"command_serial",nr_command);
  }else if(!perm_enabled)nr_command=command_serial;
 }else if(nr_recover_selection&&!nr_manual_revision&&!nr_requested&&!nr_selection_withdrawn&&nr_state.flags==17u&&
          ns_lease.state==NAV_OWNED&&ns_lease.token==nr_state.token&&!ns_leg_abort()){
  uint32_t request_serial,request_ref;
  if(!nav_ram_missed_map(record,n,nr_state.nonce,nr_owned_reference_floor,nr_published,
                        nr_command,&request_serial,&request_ref))return;
  unsigned char witness[32];
  size_t witness_n=nav_ram_read(nr_rg_path,witness,sizeof witness);
  consumed=now_ms();
  if(g_clock_bad){navram_failed();return;}
  if(witness_n==sizeof witness&&!ns_leg_abort()&&
     nav_ram_map_witness(witness,witness_n,nr_state.nonce,nr_state.token,request_ref,
                         nr_published,navram_reference_age(witness,consumed))&&
     navram_current_reference(request_ref)&&navram_map_ready(navram_reference(witness))){
   nr_command=request_serial;nr_requested=1;
   slog("RAM_SELECTION_MAP_RECOVERED",nr_command,"reference",request_ref);
  }
 }
}
static void navram_receive(unsigned source,const U8*p,unsigned n){
 if(!nr_enabled)return;struct gfx_view v;if(!gfx_view(p,n,&v))return;
 if(nav_native_cm(&nr_state,source,v.context,v.fblock,v.inst,v.function,v.operation,v.payload,v.payload_len)){
  /* WS-042: the CM TERMINAL result (accept or error) is a trace record —
   * the refusal must survive rotation. */
  ns_trace(TRC_BND_CM,TRC_IN,p,n,(nr_state.flags&2)?0:1);
  /* Terminal op13 accept (or terminal op9 error) consumed — persist the
   * ACCEPTED outcome separately from interim op12 statuses before any
   * retire can clear the transient flags. */
  if(nr_state.flags&2)ns_cm_accepted++;
  navram_poll();
 }
}
static int navram_retire(void){
 if(nr_manual_revision&&!g_admitted)nr_selection_withdrawn=1;
 if(nr_enabled){
#ifdef AIDNAV_NATIVE_AGE
 uint64_t at=monotonic_ms();
 nav_native_retire(&nr_state);unsigned char b[NAV_VIDEO_TIMED_BYTES];
 size_t n=g_clock_bad?0:nav_native_sample_frame(&nr_state,&nr_observation,b,sizeof b,at);
#else
 nav_native_retire(&nr_state);unsigned char b[36];size_t n=nav_native_frame(&nr_state,b,sizeof b);
#endif
 nr_enabled=0;
 return n&&nav_ram_write(nr_status_path,b,n);
}return 0;}
#ifndef AIDNAV_READY_WAIT_MS
#define AIDNAV_READY_WAIT_MS 90000u
#endif
/* R8 bounded variant: same protocol, caller-supplied deadline, and a miss
 * does NOT retire the binding — the caller proceeds with measurement and
 * the heartbeat/abort/late-ready channel stays alive for the session.
 * Returns 1 only on a genuine type-3 ready record. */
static int navram_wait_hmi_bounded(unsigned ms){
 if(!nr_configured)return 1;if(!nr_enabled)return 0;
 unsigned start=now_ms(),reported=0;slog("HMI_WAIT_BEGIN",ms,0,0);while(!ns_abort&&!g_clock_bad&&now_ms()-start<ms){
  navram_poll();if(!nr_enabled)return 0;
  if(nr_hmi_ready){slog("HMI_READY",nr_published,0,0);nr_hmi_started=1;return 1;}
  if(now_ms()-start>=reported+10000){reported=now_ms()-start;slog("HMI_WAIT",reported,"ready_serial",nr_ready_serial);}
  g.sal_recv(100);
 }
 return 0;
}
