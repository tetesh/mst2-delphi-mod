package aidnav;
import de.vw.mib.genericevents.*;
import de.vw.mib.asl.api.bap.dispatcher.BAPDispatcher;
import de.vw.mib.bap.mqbab2.common.api.APIFactoryInterface;
import de.vw.mib.bap.mqbab2.common.api.configuration.ConfigurationService;
import de.vw.mib.timer.TimerManager;
/** Queue-only entry into an EXISTING hsmtask. Caller must supply initialized
 * original HMI services. No task/thread/JVM creation, global replacement or I/O.
 * Construction registers a dynamic private target; it does not attach NavSD.
 * WS-052: queue() performs ONLY the original non-blocking primitives —
 * registerTarget, readback, event allocation, send (all verified against the
 * shipped EventDispatcherImpl/Task/GenericEventPool bytecode: offer-based,
 * allocating pool, short monitors). Whether a BAP dispatcher exists is decided
 * inside the BOOT event on the normal hsmtask event path: reuse the registered
 * target 1190001, else the proven lazy getBapDispatcher() path, else a bounded
 * refusal. Each step publishes a volatile subphase through NavStartupHook so a
 * future stall shows the exact call, not a coarse marker.
 */
public final class NavBootstrapTarget implements Target {
 static final int BAP_TARGET=1190001;private static final int BOOT=100901,VIDEO=100902;
 private final GenericEvents events;
 private final EventDispatcherHSM router;
 private final TimerManager startupTimer;
 private final APIFactoryInterface api;
 private final NavEndpoint.MapControl control;
 private final NavSession.Clock clock;
 private final long budget;
 private Object ticket=new Object();
 private volatile boolean bootstrapCanceled;
 private int targetId;
 private long videoNonce,pendingAt,pendingFrom,postedSequence,pendingPostedAt;
 private byte[] pendingVideo;
 private boolean videoQueued,trialAuto,pendingBreak;
 private Object videoTicket;
 /* Retain coverage while a detached observation is awaiting application.
  * The HMI owner alone applies records; workers only append observations. */
 private byte[] inFlightVideo;
 private long inFlightAt,inFlightFrom,inFlightPostedAt;
 private boolean inFlightBreak,pendingInheritedBreak;
 /* Configured before source publication. Each lane owns only its private trace
  * monitor and never calls this target back. Diagnostic failures are fail-open. */
 private volatile NavStallTrace producerTrace,ownerTrace;
 public void configureStallTrace(NavStallTrace producer,NavStallTrace owner){producerTrace=producer;ownerTrace=owner;}
 private static void trace(NavStallTrace lane,int stage,long source,byte[] record,long reference,long auxiliary){
   if(lane!=null)try{lane.mark(stage,source,record==null||record.length<20?0:NavVideoLease.serial(record),reference,auxiliary);}catch(Throwable ignored){}
 }
 private volatile String state="QUEUED";
 private volatile NavHmiUnit unit;
 private NavBootstrapTarget(GenericEvents e,EventDispatcherHSM r,APIFactoryInterface a,NavEndpoint.MapControl m,NavSession.Clock k,long b,TimerManager timer){
  events=e;router=r;api=a;control=m;clock=k;budget=b;startupTimer=timer;
 }
 public static NavBootstrapTarget queue(GenericEvents e,APIFactoryInterface a,NavEndpoint.MapControl m,NavSession.Clock k,long b)throws Exception {return queue(e,a,m,k,b,0);}
 public static NavBootstrapTarget queue(GenericEvents e,APIFactoryInterface a,NavEndpoint.MapControl m,NavSession.Clock k,long b,long nonce)throws Exception {return queue(e,a,m,k,b,nonce,false);}
 public static NavBootstrapTarget queue(GenericEvents e,APIFactoryInterface a,NavEndpoint.MapControl m,NavSession.Clock k,long b,long nonce,boolean auto)throws Exception {
  return queue(e,a,m,k,b,nonce,auto,null);
 }
 static NavBootstrapTarget queue(GenericEvents e,APIFactoryInterface a,NavEndpoint.MapControl m,NavSession.Clock k,long b,long nonce,boolean auto,TimerManager timer)throws Exception {
  if(e==null||a==null||m==null||k==null||b<=0||b>60000)throw new IllegalArgumentException();
  NavStartupHook.mark("q/dispatch");
  EventDispatcherHSM router=e.getEventDispatcher();
  if(router==null)throw new IllegalStateException("no_router");
  NavStartupHook.mark("q/ctor");
  NavBootstrapTarget t=new NavBootstrapTarget(e,router,a,m,k,b,timer);t.videoNonce=nonce;t.trialAuto=auto;
  synchronized(t){boolean sent=false;try{
  NavStartupHook.mark("q/register");
  int id=router.registerTarget(t,"hsmtask");
  NavStartupHook.mark("q/readback");
  if(t.targetId!=id||router.getTarget(id)!=t||!"hsmtask".equals(router.getTaskId(id)))throw new IllegalStateException("bootstrap_route");
  NavStartupHook.mark("q/event");
  NavStartupHook.mark("q/send");
  t.sendBoot();sent=true;NavStartupHook.mark("q/return");return t;
  }finally{if(!sent)t.blockBoot();}}
 }
 private void sendBoot() throws Exception{
  EventGeneric event=events.getEventFactory().newEvent(targetId,targetId,BOOT);
  event.setObject(0,ticket);
  router.send(event);
 }
 private void blockBoot(){
  ticket=null;state="BLOCKED";
  if(unit!=null)try{unit.stop();}catch(RuntimeException ignored){}
 }
 private boolean retryable(){return "REFUSED_CONFIG_SERVICE".equals(state);}
 boolean startupPending(){
  return !bootstrapCanceled&&(retryable()||"QUEUED".equals(state)||"RETRY_QUEUED".equals(state));
 }
 void cancelBootstrap(){bootstrapCanceled=true;}
 private boolean routeOwned(){
  return events.getEventDispatcher()==router&&router.getTarget(targetId)==this&&
      "hsmtask".equals(router.getTaskId(targetId));
 }
 private boolean retryContext(){
  return !bootstrapCanceled&&(startupTimer==null||
      NavStartupHook.ownsRetryContext(events,startupTimer,api))&&routeOwned();
 }
 synchronized void retryBoot(){
  if(!startupPending())return;
  try{
   if(!retryContext()){ticket=null;state="STARTUP_RETIRED";return;}
   if(!retryable())return;
   ticket=new Object();state="RETRY_QUEUED";
   sendBoot();
  }catch(Throwable uncertain){blockBoot();}
 }
 /** Entry for a bounded transport worker. Never calls NavSD on this thread. */
  public boolean postVideo(byte[] b){return postVideoAt(b,clock.now());}
 /** Preserve transport observation time through queue delays. */
  public boolean postVideoAt(byte[] b,long receivedAt){
   return postVideoCoveredAt(b,receivedAt,receivedAt,false);
  }
  boolean postVideoCoveredAt(byte[] b,long receivedAt,long coveredFrom,boolean breakBefore){
   trace(producerTrace,20,receivedAt,b,0,0);
   if(bootstrapCanceled||videoNonce==0||!state.equals("ATTACHED")||b==null||(b.length!=36&&b.length!=48))return false;
   byte[] copy=(byte[])b.clone();
   long now=clock.now();
   if(coveredFrom<0||coveredFrom>receivedAt||!NavVideoLease.validRecord(copy,videoNonce)||
      !NavVideoLease.validAnchor(copy,receivedAt,now))return false;
   Object notify;long coverage;boolean broken;
   synchronized(this){
   if(bootstrapCanceled||!state.equals("ATTACHED")||NavVideoLease.serial(copy)<=postedSequence)return false;
  byte[] prior=pendingVideo==null?inFlightVideo:pendingVideo;
  long priorAt=pendingVideo==null?inFlightAt:pendingAt;
  long priorFrom=pendingVideo==null?inFlightFrom:pendingFrom;
  boolean priorBreak=pendingVideo==null?inFlightBreak:pendingBreak;
  boolean inherited=pendingVideo==null?priorBreak:pendingInheritedBreak;
  pendingFrom=coveredFrom;pendingBreak=breakBefore;pendingInheritedBreak=false;
  if(prior!=null&&!breakBefore){
    boolean overlaps=receivedAt>=priorAt&&(receivedAt-priorAt<=NavVideoLease.ttl(prior)||NavVideoLease.timed(copy));
    if(!overlaps||!NavVideoLease.sourceAvailable(prior)||!NavVideoLease.sourceAvailable(copy)||!NavVideoLease.sameSource(prior,copy)){
    pendingBreak=true;
   }else{
    pendingFrom=priorFrom;pendingBreak=priorBreak;pendingInheritedBreak=inherited;
   }
   }
   postedSequence=NavVideoLease.serial(copy);pendingVideo=copy;pendingAt=receivedAt;pendingPostedAt=now;
   coverage=pendingFrom;broken=pendingBreak;
   notify=videoQueued?null:new Object();
   if(notify!=null){videoQueued=true;videoTicket=notify;}
   }
   if(notify==null){trace(producerTrace,21,receivedAt,copy,coverage,broken?1:0);return true;}
   /* Publish the slot before potentially blocking event-pool/dispatcher calls.
    * The owner's own timer can drain it while the notification is in flight. */
   try{
    trace(producerTrace,22,receivedAt,copy,coverage,0);
    EventGeneric e=events.getEventFactory().newEvent(targetId,targetId,VIDEO);
    trace(producerTrace,23,receivedAt,copy,coverage,0);
    e.setObject(0,notify);
    trace(producerTrace,24,receivedAt,copy,coverage,0);
    events.getEventDispatcher().send(e);
    trace(producerTrace,25,receivedAt,copy,coverage,0);return true;
   }
   catch(Exception failure){
    trace(producerTrace,26,receivedAt,copy,coverage,0);
    synchronized(this){
     if(videoTicket==notify){
      videoTicket=null;videoQueued=false;
     }
    }
    // The slot belongs to the owner timer even if its wake-up failed.
    // A previously consumed or newer slot must not be revoked by this send.
    return true;
   }
 }
 public GenericEvents getMainObject(){return events;}
 public int getTargetId(){return targetId;}
 public void setTargetId(int id){if(id<=0||(targetId!=0&&targetId!=id))throw new IllegalStateException("target_id");targetId=id;}
 /** VIDEO slot ownership is short-lived. The RAM producer must not wait
  * for NavSD/BAP work on the HMI owner thread. BOOT retains its original
  * whole-operation monitor so an uncertain queue send cannot attach early. */
 public void gotEvent(EventGeneric event){
  if(event!=null&&event.getReceiverEventId()==VIDEO){gotVideoEvent(event);return;}
  gotBootEvent(event);
  if(retryable())NavStartupHook.retryRefused(this);
 }
 private void gotVideoEvent(EventGeneric event){
  trace(ownerTrace,27,-1,null,0,0);
  if(event.getReceiverTargetId()!=targetId||event.getSenderTargetId()!=targetId)return;
  try{
    if(!event.contains(0))return;
    Object notification=event.getObject(0);
    if(notification!=null)drainVideoFor(unit,notification);
  }catch(Exception failure){trace(ownerTrace,37,-1,null,0,0);state="BLOCKED";}
 }
 /** The owner may consume an already available record before checking expiry.
  * A timer leaves the queued notification outstanding: a concurrent newer
  * offer still belongs to that event and does not create another event. */
  void drainVideoFor(NavHmiUnit expectedUnit){drainVideoFor(expectedUnit,null);}
  private void drainVideoFor(NavHmiUnit expectedUnit,Object notification){
   trace(ownerTrace,28,-1,null,0,notification==null?0:1);
  if(expectedUnit==null||!expectedUnit.ownsVideoTarget(this))return;
  byte[] record;long receivedAt,coveredFrom;boolean breakBefore;
  synchronized(this){
    if(!state.equals("ATTACHED")||unit!=expectedUnit||inFlightVideo!=null||
       (notification!=null&&notification!=videoTicket))return;
   record=pendingVideo;receivedAt=pendingAt;coveredFrom=pendingFrom;breakBefore=pendingBreak;
   pendingVideo=null;pendingFrom=0;pendingBreak=false;pendingInheritedBreak=false;
   inFlightVideo=record;inFlightAt=receivedAt;inFlightFrom=coveredFrom;inFlightBreak=breakBefore;inFlightPostedAt=pendingPostedAt;
    if(notification!=null){videoQueued=false;videoTicket=null;}
  }
  // Revalidation and BAP publication must never hold the target monitor.
  boolean completed=false;
  try{
   if(record!=null){trace(ownerTrace,29,receivedAt,record,coveredFrom,breakBefore?1:0);expectedUnit.acceptVideoCoveredAt(record,receivedAt,coveredFrom,breakBefore);completed=true;}
  }finally{
   if(record!=null)trace(ownerTrace,30,receivedAt,record,coveredFrom,completed?1:0);
   synchronized(this){inFlightVideo=null;inFlightAt=0;inFlightFrom=0;inFlightBreak=false;inFlightPostedAt=0;}
  }
 }
 /** Called after the owner's clock observation, before lease application.
  * Prefer a newer queued observation and its complete coverage chain. -1
  * means no replacement; 0/1 is the actual lease consumer's result. */
 int acceptNewerVideoFor(NavHmiUnit expectedUnit,byte[] detached,long now){
  if(expectedUnit==null||!expectedUnit.ownsVideoTarget(this))return -1;
  byte[] record;long receivedAt,coveredFrom;boolean breakBefore;
  synchronized(this){
   if(!state.equals("ATTACHED")||unit!=expectedUnit||inFlightVideo!=detached||pendingVideo==null||pendingAt>now)return -1;
   record=pendingVideo;receivedAt=pendingAt;coveredFrom=pendingFrom;breakBefore=pendingBreak;
   pendingVideo=null;pendingFrom=0;pendingBreak=false;pendingInheritedBreak=false;
   inFlightVideo=record;inFlightAt=receivedAt;inFlightFrom=coveredFrom;inFlightBreak=breakBefore;inFlightPostedAt=pendingPostedAt;
  }
  observeHandoffFor(expectedUnit,record,now);
  trace(ownerTrace,31,now,record,coveredFrom,breakBefore?1:0);
  boolean completed=false;
  try{boolean accepted=expectedUnit.acceptVideoCoveredNow(record,receivedAt,coveredFrom,breakBefore,now);completed=true;return accepted?1:0;}
  finally{trace(ownerTrace,32,now,record,coveredFrom,completed?1:0);}
 }
 /** Diagnostic-only queue latency from the existing worker and owner clock
  * observations. Never changes slot ownership, coverage or acceptance. */
 void observeHandoffFor(NavHmiUnit expectedUnit,byte[] record,long now){
  long postedAt;
  synchronized(this){if(unit!=expectedUnit||inFlightVideo!=record||record==null)return;postedAt=inFlightPostedAt;}
  trace(ownerTrace,33,now,record,postedAt,0);
  expectedUnit.videoHandoffAt(postedAt,now);
 }
 /** A lease output has applied the delivery's barrier. Renewals queued
  * during BAP publication must not inherit that same barrier a second time.
  * A new gap/negative/identity break in the pending chain remains intact. */
 void videoAppliedFor(NavHmiUnit expectedUnit){
  if(expectedUnit==null||!expectedUnit.ownsVideoTarget(this))return;
  synchronized(this){
   if(unit!=expectedUnit||inFlightVideo==null)return;
   trace(ownerTrace,34,-1,inFlightVideo,inFlightFrom,0);
   inFlightBreak=false;
   if(pendingInheritedBreak){pendingBreak=false;pendingInheritedBreak=false;}
  }
 }
 /** Bounded post-publication peek; leave notification and slot ownership
  * intact. The unit reads the clock after the monitor is released, so a
  * stale-at-delivery observation cannot prolong readiness. */
 void tickVideoFor(NavHmiUnit expectedUnit){
  if(expectedUnit==null||!expectedUnit.ownsVideoTarget(this))return;
  byte[] record;long receivedAt,coveredFrom;boolean breakBefore;
  synchronized(this){
   if(!state.equals("ATTACHED")||unit!=expectedUnit)return;
   record=pendingVideo;receivedAt=pendingAt;coveredFrom=pendingFrom;breakBefore=pendingBreak;
  }
  trace(ownerTrace,35,receivedAt,record,coveredFrom,breakBefore?1:0);
  boolean completed=false;
  try{expectedUnit.tickVideoCoveredAt(record,receivedAt,coveredFrom,breakBefore);completed=true;}
  finally{trace(ownerTrace,36,receivedAt,record,coveredFrom,completed?1:0);}
 }
 private synchronized void gotBootEvent(EventGeneric event){
  if(event==null||event.getReceiverTargetId()!=targetId||event.getSenderTargetId()!=targetId||event.getReceiverEventId()!=BOOT)return;
  try{
   if(ticket==null||!event.contains(0)||event.getObject(0)!=ticket)return;
   boolean retry="RETRY_QUEUED".equals(state);
   if(!retry&&!"QUEUED".equals(state))return;
   ticket=null;
   if(!retryContext()){state="STARTUP_RETIRED";return;}
   NavStartupHook.mark("b/route");
   if(!routeOwned()){state="REFUSED_ROUTE";return;}
   // Check for a known missing local prerequisite before the lazy dispatcher
   // can register a route or start the attachment.
   NavStartupHook.mark("b/config");
   if(startupTimer!=null&&!NavStartupHook.configurationManagerAvailable(events)){state="REFUSED_CONFIG_SERVICE";return;}
   ConfigurationService c=api.getConfigurationService();
   if(c==null){state="REFUSED_CONFIG_SERVICE";return;}
   if(c.isNavigationFeatureSelected()||c.isNARVariantSelected()||c.isExboxFeatureSelected()){state="REFUSED_CONFIG";return;}
   // Reuse the already-registered dispatcher; else the proven lazy path.
   // After the factory call the routed target is READ AGAIN: initialize()
   // may have registered or replaced 1190001. Attach only to the
   // currently routed, hsmtask-verified object — never to a stale
   // pre-factory reference, and never to a factory object the router
   // still places on a foreign task (that is a bounded refusal, not a
   // bypass). r5 physical showed a lumped REFUSED_DISPATCHER; the
   // predicates stay split: NULL (factory exception boundary) vs ROUTE
   // (routed identity/task check after the call).
   NavStartupHook.mark("b/dispatcher");
   Object dispatcher=router.getTarget(BAP_TARGET);
   if(!(dispatcher instanceof BAPDispatcher)||!"hsmtask".equals(router.getTaskId(BAP_TARGET))){
    if(dispatcher!=null){state="REFUSED_DISPATCHER_ROUTE";return;}
    NavStartupHook.mark("b/dispatcher-lazy");
    BAPDispatcher created=api.getBapDispatcher();
    if(created==null){state="REFUSED_DISPATCHER_NULL";return;}
    dispatcher=router.getTarget(BAP_TARGET);
    if(!(dispatcher instanceof BAPDispatcher)||!"hsmtask".equals(router.getTaskId(BAP_TARGET))){state="REFUSED_DISPATCHER_ROUTE";return;}
    NavStartupHook.mark(dispatcher==created?"b/dispatcher-direct":"b/dispatcher-reuse");
   }
   if(!retryContext()){state="STARTUP_RETIRED";return;}
   if(router.getTarget(BAP_TARGET)!=dispatcher||!"hsmtask".equals(router.getTaskId(BAP_TARGET))){state="REFUSED_DISPATCHER_ROUTE";return;}
   state="ATTACHING";
   unit=NavHmiUnit.attach((BAPDispatcher)dispatcher,control,clock,budget);
   if(unit!=null&&videoNonce!=0)unit.bindVideoSession(videoNonce);
   if(unit!=null&&videoNonce!=0)unit.bindVideoTarget(this);
   if(unit!=null&&trialAuto)unit.enableTrialAutoMap(2000);
   state=unit==null?"REFUSED_OWNER":"ATTACHED";
   /* Clear the marker only on the successful terminal; refusals keep the
    * last b/* subphase so a stall is pinpointed on disk. */
   if(unit!=null)NavStartupHook.mark(null);else NavStartupHook.mark("b/done");
  }catch(Throwable failure){blockBoot();}
 }
 public String diagnostic(){NavHmiUnit u=unit;return u==null?state:new StringBuffer(state).append(" ").append(u.diagnostic()).toString();}
 /** Read-only cross-thread forwarding of the owned unit atomic snapshot. */
 public long routeGuidanceSnapshot(){NavHmiUnit u=unit;return !bootstrapCanceled&&state.equals("ATTACHED")&&u!=null?u.routeGuidanceSnapshot():-1;}
 public boolean readyForSource(){NavHmiUnit u=unit;return !bootstrapCanceled&&state.equals("ATTACHED")&&u!=null&&u.readyForSource();}
 public String phase(){if(state.equals("BLOCKED"))return state;NavHmiUnit u=unit;return u==null?state:u.phase();}
}
