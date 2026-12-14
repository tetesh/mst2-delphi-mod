package aidnav;
/** Scoped experimental NavSD lifecycle. Call only on one owning HMI/event thread.
 * No thread, file I/O, global HMI flags or automatic install. Port failures are
 * failures, not proof of delivery. A missing cleanup acknowledgment is explicit.
 */
public final class NavSource {
 public interface Port {
  void hmi(int value);void query();void functionList();void initialize();
  void state(int operation,int rg,boolean video);
 }
 private final Port port;
 private final long budget,audioBudget,maxBudget;
 private static final long RECEIVER_RETRY_MS=5000, ANNOUNCEMENT_REFRESH_MS=15000, ACK_RETRY_MAX_MS=30000;
 private final boolean negotiateFirst,receiverRecovery;
 private final boolean compassFallback;
 private volatile String phase="STOPPED",reason="",journal="";
 // Observations only. These never participate in readiness or TX admission.
 private volatile boolean listAckSeen,nativeReadySeen;
 private volatile int stateSubmits,stateReturns;
 private long deadline,lastNow,lastTick,phaseGeneration;
 private boolean ackWaitNoted;
 private long mutationAt,mutationDelay;
 // HMI0/1/2 share one wire response. Fn3 has its own response shape.
 // Count every submission before calling the port, including uncertain throws.
 private long hmiPending,listPending,olderAcks;
 private boolean initializePending;
 private volatile long receiverRecoverySerial;
 private String receiverLossPending;
 private boolean available,temporary,published,audioBound,compass;
 private boolean receiverCleanupAllowed;
 private long nextAudioQuery,nextNativeQuery,nextResumeQuery,nextAnnouncement;
 private boolean resumeNativePending,resumeAudioPending;
 private int nativeQueriesLeft;
 private int mapState,lastOperation,lastRg;
 private boolean lastVideo;
 public NavSource(Port port,long budget) {this(port,budget,false);}
 NavSource(Port port,long budget,boolean persistent) {
  this(port,budget,persistent,false);
 }
 NavSource(Port port,long budget,boolean persistent,boolean compassFallback) {
  if(port==null||budget<=0||budget>60000)throw new IllegalArgumentException();
  this.port=port;this.budget=budget;
  this.compassFallback=compassFallback;
  negotiateFirst="true".equals(System.getProperty("aidnav.negotiateFirst"));
  receiverRecovery=persistent&&negotiateFirst;
  long audio=budget;
  String configured=System.getProperty("aidnav.audioWaitMs");
  if(negotiateFirst&&configured!=null){
   try{audio=Long.parseLong(configured);}catch(NumberFormatException invalid){throw new IllegalArgumentException("audio_wait");}
   if(audio<=0||audio>60000)throw new IllegalArgumentException("audio_wait");
  }
  audioBudget=audio;maxBudget=Math.max(Math.max(budget,audioBudget),receiverRecovery?ACK_RETRY_MAX_MS:0);
 }
 public String phase(){return phase;}
 public String reason(){return reason;}
 boolean awaitingReceiverCleanup(){
  return receiverCleanupAllowed&&phase.equals("STOP_ACK");
 }
 long receiverRecoverySerial(){return receiverRecoverySerial;}
 /** Immutable bounded snapshot for the RAM worker. Never performs file I/O. */
 public String diagnostic(){return new StringBuffer(phase).append(" reason=").append(reason).append(" listAckSeen=").append(listAckSeen).append(" nativeReadySeen=").append(nativeReadySeen).append(" stateSubmits=").append(stateSubmits).append(" stateReturns=").append(stateReturns).append(" trace=").append(journal).toString();}
 private void note(String event,long now){
  String line=new StringBuffer().append(now).append(':').append(phase).append(':').append(event).append(';').toString();
  String next=new StringBuffer(journal).append(line).toString();
  journal=next.length()>2048?next.substring(next.length()-2048):next;
 }
 public void transportError(String why,long now){
  if(receiverRecovery&&!time(now))return;
  if(why==null)why="native_error";if(why.length()>80)why=why.substring(0,80);
  note(why,now);fail(why,now);
 }
 private void enter(String next,long now){
  phaseGeneration++;
  note(new StringBuffer("enter_").append(next).toString(),now);phase=next;
  deadline=now+(next.equals("AUDIO_READY")?audioBudget:budget);ackWaitNoted=false;
  resumeNativePending=resumeAudioPending=false;
  if(receiverRecovery){
   olderAcks=next.equals("LIST_ACK")?listPending:hmiPending;
   mutationDelay=RECEIVER_RETRY_MS;
  }
 }
 private boolean awaitingStartupAck(){
  return phase.equals("RESET_ACK")||phase.equals("HMI1_ACK")||phase.equals("LIST_ACK")||phase.equals("HMI2_ACK");
 }
 public boolean start(boolean existingOwner,long now) {
  if(existingOwner||!phase.equals("STOPPED")||now<0||now>Long.MAX_VALUE-maxBudget)return false;
  listAckSeen=false;nativeReadySeen=false;stateSubmits=0;stateReturns=0;
  lastNow=lastTick=now;audioBound=false;published=false;reason="";journal="";available=false;temporary=false;mapState=0;
  compass=compassFallback;
  receiverCleanupAllowed=false;receiverLossPending=null;
  enter("RESET_ACK",now);
  if(receiverRecovery)submitMutation(now);
  else try{port.hmi(0);}catch(RuntimeException e){fail("transport_reset",now);}
  return !phase.equals("UNCERTAIN");
 }
 /** Monotonic owner clock. No asynchronous callback can extend a phase deadline. */
 private boolean time(long now) {
  if(phase.equals("STOPPED")||phase.equals("UNCERTAIN"))return false;
  if(now<lastNow||now>Long.MAX_VALUE-maxBudget){
   if(receiverRecovery)uncertain("clock",lastNow);else fail("clock",lastNow);
   return false;
  }
  lastNow=now;
  if(receiverRecovery&&(awaitingStartupAck()||awaitingReceiverCleanup())){
   // The current mutation may be repeated. Only real callbacks retire replies.
   if(now>=deadline&&!ackWaitNoted){
    String event=awaitingReceiverCleanup()?"receiver_cleanup_wait:sent_at=":"startup_wait:sent_at=";
    note(new StringBuffer(event).append(deadline-budget).toString(),now);
    ackWaitNoted=true;
   }
   return true;
  }
  /* Permanent Audio49 and Native50 discovery remain read-only while absent. */
  if(!phase.equals("RUNNING")&&!phase.equals("ANNOUNCED")&&
     !(receiverRecovery&&(phase.equals("AUDIO_READY")||phase.equals("LIST_READY")||phase.equals("WAIT_SERVICE")))&&now>=deadline){
   if(phase.equals("STOP_ACK")){phase="UNCERTAIN";reason="cleanup_no_ack";}
   else fail("phase_deadline",now);
   return false;
  }
  return true;
 }
 public void tick(long now){
  if(!time(now))return;
  boolean resumed=now-lastTick>=budget;
  lastTick=now;
  if(receiverRecovery&&phase.equals("RUNNING")){
   if(resumed||(!resumeNativePending&&!resumeAudioPending&&now>=nextResumeQuery)){
    // The AID can disappear while this timer continues to fire.
    resumeNativePending=resumeAudioPending=true;
    nextResumeQuery=now;
   }
   if((resumeNativePending||resumeAudioPending)&&now>=nextResumeQuery){
    nextResumeQuery=now+RECEIVER_RETRY_MS;
    if(resumeNativePending)try{port.query();}
    catch(RuntimeException failure){note("resume_native_probe_transport",now);}
    if(phase.equals("RUNNING")&&resumeAudioPending)try{((AudioAttachmentPort)port).queryAudio();}
    catch(RuntimeException failure){note("resume_audio_probe_transport",now);}
   }
   return;
  }
  if(receiverRecovery&&(awaitingStartupAck()||awaitingReceiverCleanup())){
   if(now>=mutationAt)submitMutation(now);
   return;
  }
  // Observe original VIP state from the owner loop; never issue a start command.
  // At most 60 fast queries. Keep slow, read-only discovery in permanent mode.
  // No status publication or source-ready pulse is permitted in ANNOUNCED.
  boolean nativeWait=phase.equals("ANNOUNCED")&&(nativeQueriesLeft>0||receiverRecovery)||
                     phase.equals("LIST_READY")&&receiverRecovery;
  if(nativeWait&&now>=nextNativeQuery)try{
   if(nativeQueriesLeft>0)nativeQueriesLeft--;
   nextNativeQuery=now+(nativeQueriesLeft>0?500:RECEIVER_RETRY_MS);port.query();
  }catch(RuntimeException failure){probeFailed("native_probe_transport",now);return;}
  if(phase.equals("AUDIO_READY")&&now>=nextAudioQuery)try{
   nextAudioQuery=now+(receiverRecovery&&now>=deadline?RECEIVER_RETRY_MS:Math.min(budget,500));
   ((AudioAttachmentPort)port).queryAudio();
  }catch(RuntimeException failure){probeFailed("audio_probe_transport",now);}
 }
 private void probeFailed(String why,long now){
  if(receiverRecovery)note(why,now);
  else fail(why,now);
 }
 private void submitHmi(int value){hmiPending++;port.hmi(value);}
 private void submitList(){
  if(receiverRecovery)listPending++;
  port.functionList();
 }
 private void submitMutation(long now){
  mutationAt=now+mutationDelay;
  mutationDelay=Math.min(ACK_RETRY_MAX_MS,mutationDelay*2);
  note(new StringBuffer("mutation_submit:hmi_pending=").append(hmiPending)
   .append(",list_pending=").append(listPending).append(",older_acks=").append(olderAcks).toString(),now);
  try{
   if(phase.equals("LIST_ACK"))submitList();
   else if(phase.equals("HMI1_ACK"))submitHmi(1);
   else if(phase.equals("HMI2_ACK")){
    if(initializePending){
     long initializing=phaseGeneration;
     port.initialize();
     if(phaseGeneration!=initializing||!phase.equals("HMI2_ACK"))return;
     initializePending=false;
    }
    submitHmi(2);
   }else if(phase.equals("RESET_ACK")||phase.equals("STOP_ACK"))submitHmi(0);
  }catch(RuntimeException failure){note("mutation_transport",now);}
 }
 private boolean currentAck(boolean hmi,long now){
  if(hmi){
   if(hmiPending==0)return false;
   hmiPending--;
   if(!phase.equals("RESET_ACK")&&!phase.equals("HMI1_ACK")&&!phase.equals("HMI2_ACK")&&
      !phase.equals("STOP_ACK"))return false;
  }else{
   if(listPending==0)return false;
   listPending--;
   if(!phase.equals("LIST_ACK"))return false;
  }
  // With at most one reply per submission on this exclusive attachment,
  // the first reply beyond the old debt has to belong to this phase.
  // Prior idempotent retries remain in the debt for later phases.
  if(olderAcks==0)return true;
  olderAcks--;
  if(awaitingStartupAck()||awaitingReceiverCleanup()){
   mutationAt=Math.min(mutationAt,now+RECEIVER_RETRY_MS);
   mutationDelay=RECEIVER_RETRY_MS;
  }
  return false;
 }
 private void refreshAnnouncement(long now,boolean answeredProbe){
  if(!receiverRecovery||!answeredProbe||!phase.equals("RUNNING")||resumeNativePending||
     resumeAudioPending||now<nextAnnouncement)return;
  nextAnnouncement=now+ANNOUNCEMENT_REFRESH_MS;
  long announcing=phaseGeneration;
  try{
   // Keep the same list and live tuple. This leaves MAP ownership and token intact.
   submitList();
   if(phaseGeneration==announcing&&phase.equals("RUNNING"))publish(true);
  }catch(RuntimeException failure){note("refresh_announcement_transport",now);}
 }
 void functionListRequested(){submitList();}
 void audioObserverLost(long now){if(time(now))note("audio_observer_lost",now);}
 void endpointTransportError(String why,long now){
  if(receiverRecovery)transportError(why,now);else stop(now);
 }
 private void waitForAudio(long now){
  if(!(port instanceof AudioAttachmentPort)){fail("audio_probe_unavailable",now);return;}
  enter("AUDIO_READY",now);nextAudioQuery=now+Math.min(budget,500);
  try{((AudioAttachmentPort)port).queryAudio();}
  catch(RuntimeException failure){probeFailed("audio_probe_transport",now);}
 }
 void serviceChanged(boolean available,long now){
  if(!receiverRecovery||!time(now))return;
  if(phase.equals("STOP_ACK")&&!receiverCleanupAllowed){uncertain("retired_service",now);return;}
  if(!phase.equals("WAIT_SERVICE"))receiverRecoverySerial++;
  // The dispatcher still owns this attachment. Carry old ACK debt across
  // service replacement, and never write another command to the old port.
  published=false;audioBound=false;receiverLossPending=null;
  reason="service_changed";receiverCleanupAllowed=true;
  enter(available?"STOP_ACK":"WAIT_SERVICE",now);
  if(available)submitMutation(now);
 }
 /** Raw native callback only, on the existing serialized owner event loop.
  * Java HSM RUNNING/isInitialized are deliberately not accepted as witnesses.
  */
 public void audioState(int lcu,int value,long now){
  if(!negotiateFirst||lcu!=49||!time(now))return;
  note(new StringBuffer("audio_").append(value).toString(),now);
  if(value!=0&&value!=1){fail("audio_state_invalid",now);return;}
  boolean answeredProbe=resumeAudioPending;
  resumeAudioPending=false;
  try{
   if(phase.equals("AUDIO_READY")&&value==1){
    audioBound=true;enter("HMI1_ACK",now);
    if(receiverRecovery)submitMutation(now);else port.hmi(1);
   }
   else if(audioBound&&value==0&&!phase.equals("STOP_ACK")){receiverLost("audio_ready_lost",now);}
   else if(value==1)refreshAnnouncement(now,answeredProbe);
  }catch(RuntimeException failure){fail("audio_probe_transport",now);}
 }
 public void acknowledge(int lcu,int function,int type,long now) {
  note(new StringBuffer("ack_").append(lcu).append('/').append(function).append('/').append(type).toString(),now);
  if(!time(now)||lcu!=50)return;
  boolean hmi=type==20&&(!receiverRecovery||function==0);
  boolean list=function==3&&type==0;
  if(receiverRecovery&&(!hmi&&!list||!currentAck(hmi,now)))return;
  try{
   if(receiverLossPending!=null){
    if(awaitingStartupAck()&&(phase.equals("LIST_ACK")?list:hmi)){
     // The startup mutation is now complete. Retire it before resetting;
     // an outstanding HMI1 or HMI2 ACK has the same shape as the HMI0 ACK.
     reason=receiverLossPending;receiverLossPending=null;
     receiverCleanupAllowed=true;
     cleanup(now);
    }
    return;
   }
   if(hmi){
    if(phase.equals("RESET_ACK")){
     if(negotiateFirst){waitForAudio(now);}
     else{enter("NATIVE_READY",now);port.query();}
    }
    else if(phase.equals("HMI1_ACK")){
     enter("LIST_ACK",now);
     if(receiverRecovery)submitMutation(now);else submitList();
    }
    else if(phase.equals("HMI2_ACK")){
     enter("RUNNING",now);lastTick=now;
     nextResumeQuery=now+RECEIVER_RETRY_MS;nextAnnouncement=now+ANNOUNCEMENT_REFRESH_MS;
     publish();
    }
    else if(phase.equals("STOP_ACK")){
     published=false;
     if(awaitingReceiverCleanup()){
      // HMI0 is acknowledged. Start from a fresh Audio49 query and require
      // the same FunctionList/native/HMI2 acknowledgments as initial attach.
      audioBound=false;available=false;temporary=false;mapState=0;
      compass=compassFallback;
      listAckSeen=false;nativeReadySeen=false;
      receiverCleanupAllowed=false;
      waitForAudio(now);
     }else phase="STOPPED";
    }
   }else if(list&&phase.equals("LIST_ACK")){
    listAckSeen=true;enter("LIST_READY",now);
    nativeQueriesLeft=0;nextNativeQuery=now+RECEIVER_RETRY_MS;
    try{port.query();}catch(RuntimeException failure){probeFailed("native_probe_transport",now);}
   }
  }catch(RuntimeException e){fail("transport_ack",now);}
 }
 public void nativeState(int lcu,int value,long now) {
  note(new StringBuffer("native_").append(lcu).append('/').append(value).toString(),now);
  if(!time(now)||lcu!=50)return;
  if(value!=0&&value!=1){fail("native_state_invalid",now);return;}
  boolean answeredProbe=resumeNativePending;
  resumeNativePending=false;
  if(value==1)nativeReadySeen=true;
  try{
   if(value==1&&phase.equals("NATIVE_READY")){enter("HMI1_ACK",now);port.hmi(1);}
   else if(value==1&&phase.equals("LIST_READY")){
    initialize(now);
   }else if(value==0&&phase.equals("LIST_READY")){
    /* An explicit not-started answer does not establish the persisted list,
     * its equality or a unique root cause. Do not publish statuses there.
     * Bounded read-only queries allow a late genuine lifecycle transition;
     * no F1 request, mask toggle or state injection is issued by this path. */
    note("announced_native50_0",now);enter("ANNOUNCED",now);
    nativeQueriesLeft=60;nextNativeQuery=now+500;
   }else if(value==1&&phase.equals("ANNOUNCED")){
    /* Late legitimate upgrade: identical to the LIST_READY branch —
     * initialize+HMI2 then WAIT for the acknowledgment (common
     * HMI2_ACK deadline/error handling). initialize() withdraws the
     * setup on the wire; reconcile the publication cache so the
     * post-ack publish() re-emits the live source instead of being
     * suppressed by a stale tuple. */
    published=false;initialize(now);
   }else if(value==0&&(phase.equals("RUNNING")||phase.equals("HMI2_ACK")||phase.equals("HMI1_ACK"))){
    receiverLost("native_ready_lost",now);
   }else if(value==1)refreshAnnouncement(now,answeredProbe);
  }catch(RuntimeException e){fail("transport_native",now);}
 }
 private void initialize(long now){
  enter("HMI2_ACK",now);
  if(receiverRecovery){initializePending=true;submitMutation(now);}
  else{port.initialize();port.hmi(2);}
 }
 /** mapState1 means map in ABT/RGI;2 means MOST_MAP, as original ActiveRgType. */
 public void sourceState(boolean available,int mapState,boolean temporary,long now) {
  sourceState(available,mapState,temporary,now,false);
 }
 void sourceState(boolean available,int mapState,boolean temporary,long now,boolean reassert) {
  sourceState(available,mapState,temporary,now,reassert,compassFallback&&(!available||mapState!=2||temporary));
 }
 void sourceState(boolean available,int mapState,boolean temporary,long now,boolean reassert,boolean compass) {
  if(!time(now)||phase.equals("STOP_ACK"))return;
  if(mapState<0||mapState>3){fail("map_state_invalid",now);return;}
  this.available=available;this.mapState=mapState;this.temporary=temporary;
  this.compass=compassFallback&&compass;
  /* ANNOUNCED is transport-readiness only: the native announcement is
   * complete but VIP component1 rejects status publications (0x35 on
   * original VIP). The live source tuple is RECORDED here and emitted
   * only after the common HMI2_ACK upgrade reaches RUNNING. */
  if(phase.equals("RUNNING"))try{
   if(reassert)published=false;
   publish();
  }catch(RuntimeException e){fail("transport_source",now);}
 }
 private void publish(){publish(false);}
 private void publish(boolean refresh) {
  int operation=available||compass?0:3;
  boolean video=available&&!temporary&&(mapState==1||mapState==2);
  int rg=video&&mapState==2?3:compass?2:0;
  if(refresh||!published||operation!=lastOperation||rg!=lastRg||video!=lastVideo){
   String tuple=new StringBuffer().append(operation).append('/').append(rg).append('/').append(video).toString();
   note(new StringBuffer("state_submit:").append(tuple).toString(),lastNow);
   long publishing=phaseGeneration;
   stateSubmits++;
   try{port.state(operation,rg,video);}
   catch(RuntimeException failure){
    if(phaseGeneration!=publishing||!phase.equals("RUNNING"))return;
    throw failure;
   }
   stateReturns++;
   if(phaseGeneration!=publishing||!phase.equals("RUNNING"))return;
   // A normal method return is local submission evidence, never wire delivery.
   note(new StringBuffer("state_returned:").append(tuple).toString(),lastNow);
   lastOperation=operation;lastRg=rg;lastVideo=video;published=true;
  }
 }
 private void receiverLost(String why,long now){
  if(receiverRecovery&&awaitingStartupAck()){
   if(receiverLossPending==null){
    receiverLossPending=why;
    note(new StringBuffer("receiver_loss_waiting_for_ack:").append(why).toString(),now);
   }
   return;
  }
  fail(why,now);
 }
 private void fail(String why,long now) {
  if(phase.equals("STOPPED")||phase.equals("UNCERTAIN"))return;
  if(phase.equals("STOP_ACK")||phase.equals("WAIT_SERVICE"))return;
  // No overlapping HMI1/HMI2 ACK can be mistaken for HMI0 in these phases.
  if(receiverRecovery&&awaitingStartupAck())return;
  receiverCleanupAllowed=receiverRecovery;
  reason=why;note(why,now);cleanup(now);
 }
 private void uncertain(String why,long now){
  receiverCleanupAllowed=false;receiverLossPending=null;reason=why;note(why,now);phase="UNCERTAIN";
 }
 private void cleanup(long now) {
  // An explicitly stopped native component can reject status writes.
  // Stop publication on the old owner before requesting HMI0.
  boolean canWithdraw=phase.equals("RUNNING")&&!(receiverRecovery&&"native_ready_lost".equals(reason));
  if(receiverCleanupAllowed)receiverRecoverySerial++;
  enter("STOP_ACK",now);
  long stopping=phaseGeneration;
  if(canWithdraw)try{port.state(3,0,false);}catch(RuntimeException ignored){}
  if(receiverRecovery){
   if(phaseGeneration==stopping&&phase.equals("STOP_ACK"))submitMutation(now);
  }
  else try{port.hmi(0);}catch(RuntimeException e){uncertain("cleanup_transport",now);}
 }
 public void stop(long now) {
  if(!time(now))return;
  receiverCleanupAllowed=false;
  if(phase.equals("WAIT_SERVICE")){phase="STOPPED";return;}
  if(phase.equals("STOP_ACK"))return;
  // Once the owner cancels an unresolved request, late callbacks cannot
  // resume negotiation or serve as the ACK for another HMI0.
  if(receiverRecovery&&awaitingStartupAck()){uncertain("stopped_by_owner",now);return;}
  reason="stopped_by_owner";cleanup(now);
 }
}
