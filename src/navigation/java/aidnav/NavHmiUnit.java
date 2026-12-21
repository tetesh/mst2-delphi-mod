package aidnav;
import java.util.ArrayList;
import org.dsi.ifc.bap.DSIBAP;
import org.dsi.ifc.bap.DSIBAPListener;
import de.vw.mib.asl.api.bap.dispatcher.BAPDispatcher;
import de.vw.mib.asl.api.bap.lcu.BAPFunctionControlUnit;
import de.vw.mib.asl.api.bap.lcu.BAPLogicalControlUnit;
import de.vw.mib.asl.api.bap.lcu.ControlUnitState;
import de.vw.mib.asl.api.bap.observer.BAPObserverRegistry;
import de.vw.mib.asl.api.bap.timer.Timer;
import de.vw.mib.asl.api.bap.timer.TimerNotifier;
/** Existing-dispatcher attachment prototype. attach MUST run on the serialized
 * hsmtask owning the real dispatcher; thread identity alone cannot prove that.
 * No global DSI listener, JVM, thread, file write or NAV-domain enable.
 * Original dispatcher has NO registry removal in uninitialize(): after stop we
 * retain an inert owner rather than overwrite it or claim unregister succeeded.
 */
public final class NavHmiUnit implements BAPFunctionControlUnit,ControlUnitState,TimerNotifier,AudioNativeObserver.Listener {
 private final BAPDispatcher dispatcher;
 private final NavEndpoint.MapControl control;
 private final NavSession.Clock clock;
 private final long budget;
 private final Thread ownerThread;
 private final boolean persistentTransport,permanentNegotiation;
 private boolean initialized,retired;
 private volatile boolean blocked;
 private volatile boolean readyForSource;
 private volatile long routeGuidanceSnapshot=-1;
 /** Atomic, read-only worker view. Mutations remain on the owning HMI loop. */
 public long routeGuidanceSnapshot(){return readyForSource()?routeGuidanceSnapshot:-1;}
 private boolean trialAuto,trialCapable,trialRequested;private long trialAt=-1,trialDelay;
 private boolean trialBySource,trialExplicitWithdraw,trialAwaitingObservation;
 private long trialSourceToken,trialRecoveryToken,trialWithdrawalAt=-1;
 private boolean applyingVideo,audioObserverNeedsBind;
 private volatile long receiverRecoverySeen;
 private long receiverSourceFloor;
 private DSIBAP service;
 private volatile NavSession session;
 private Timer timer;
 private NavVideoLease videoLease;
 private NavBootstrapTarget videoTarget;
 private NavHmiUnit(BAPDispatcher d,NavEndpoint.MapControl c,NavSession.Clock k,long b){
  dispatcher=d;control=c;clock=k;budget=b;ownerThread=Thread.currentThread();
  persistentTransport=c instanceof NavRamTransport&&((NavRamTransport)c).persistent();
  permanentNegotiation=persistentTransport&&
   "true".equals(System.getProperty("aidnav.negotiateFirst"));
 }
 public static NavHmiUnit attach(BAPDispatcher d,NavEndpoint.MapControl c,NavSession.Clock k,long budget)throws Exception {
  if(d==null||c==null||k==null||budget<=0||budget>60000)throw new IllegalArgumentException();
  // Synchronous lookup + registration is safe only on the actual dispatcher loop.
  if(d.getLogicalControlUnit(50)!=null)return null;
  NavHmiUnit unit=new NavHmiUnit(d,c,k,budget);
  if("true".equals(System.getProperty("aidnav.negotiateFirst"))&&!AudioNativeObserver.bind(unit,unit))throw new IllegalStateException("audio_observer_owned");
  ArrayList list=new ArrayList();list.add(unit);
  try{
   d.registerLogicalControlUnits(list,true);
   if(d.getLogicalControlUnit(50)!=unit)throw new IllegalStateException("owner_changed");
   return unit;
  }catch(Exception failure){unit.block();throw failure;}
 }
 private void checkThread(){if(Thread.currentThread()!=ownerThread)throw new IllegalStateException("wrong_HMI_thread");}
 private boolean ours(){return !blocked&&!retired&&dispatcher.getLogicalControlUnit(50)==this;}
 /** Called from the dispatcher registration path before its original put. */
 public static void beforeRegistryPut(int lcu,Object incoming,BAPDispatcher dispatcher){
  if(lcu!=50)return;
  try{
   BAPLogicalControlUnit old=dispatcher.getLogicalControlUnit(lcu);
   if(old!=incoming&&old instanceof NavHmiUnit)((NavHmiUnit)old).registryReplaced();
  }catch(Throwable failure){
   // A passive ownership notification must never interrupt registration.
  }
 }
 /** Stock BAPDispatcherTarget has one listener for the default DSIBAP instance. */
 public static void dispatcherServiceUnregistered(BAPDispatcher dispatcher,String name,int instance){
  if(instance!=0||!"org.dsi.ifc.bap.DSIBAP".equals(name))return;
  BAPLogicalControlUnit registered=dispatcher.getLogicalControlUnit(50);
  if(!(registered instanceof NavHmiUnit))return;
  NavHmiUnit unit=(NavHmiUnit)registered;
  if(unit.dispatcher!=dispatcher)return;
  if(Thread.currentThread()!=unit.ownerThread){unit.revokeOwner();return;}
  // The target keeps its DSIBAP proxy. Clearing our accepted service means
  // the next stock setService reopens the attachment even for that proxy.
  unit.setService(null);
 }
 boolean permitsWire(DSIBAP expected){return Thread.currentThread()==ownerThread&&service==expected&&ours();}
 private void revokeOwner(){
  blocked=true;readyForSource=false;routeGuidanceSnapshot=-1;AudioNativeObserver.unbind(this);
  if(persistentTransport)((NavRamTransport)control).revokeReadyThrough(0);
  NavSession current=session;
  if(current!=null)current.closeGuidanceInput();
 }
 private void stopOwnerTimer(){
  Timer oldTimer=timer;timer=null;
  if(oldTimer!=null)try{oldTimer.stop();}catch(RuntimeException ignored){}
 }
 private void registryReplaced(){
  revokeOwner();
  if(Thread.currentThread()==ownerThread)stopOwnerTimer();
 }
 private void block(){
  revokeOwner();
  // An observed owner/service/scheduler failure is not permission to mutate
  // the permanent session. Preserve the finite trial's best-effort cleanup.
  if(!permanentNegotiation&&session!=null)try{session.stop();}catch(RuntimeException ignored){}
  stopOwnerTimer();
 }
 public void initialize(){checkThread();initialized=true;}
 public boolean isInitialized(){return initialized;}
 public void setService(DSIBAP d){
  if(!ownerActive())return;
  if(session!=null){
   if(d==service)return;
   if(!permanentNegotiation){block();return;}
   readyForSource=false;routeGuidanceSnapshot=-1;service=d;
   rebindAudioObserver();
   session.serviceChanged(d);settle();
   return;
  }
  if(d==null)return;
  service=d;
  try{
   session=new NavSession(service,control,clock,budget,this);
   // Function0 is a local lifecycle timer route, NOT BAP Heartbeat function4.
   timer=dispatcher.createTimer(this,50,0,126,100);
   if(timer==null)throw new IllegalStateException("timer_missing");
   timer.retrigger(0);
   session.start(false);
   settle();
  }catch(RuntimeException failure){block();}
 }
 public DSIBAP getService(){return service;}
 public DSIBAPListener getServiceListener(){return this;}
 /** No stage observers in this source profile. External observer use is unsupported. */
 public BAPObserverRegistry getBapObserverRegistry(){return null;}
 public int getLogicalControlUnitID(){return 50;}
 public boolean isDisplayControlUnit(){return false;}
 public String getLogicalControlUnitName(){return "AA scoped NavSD";}
 public ControlUnitState getcurrentState(){return this;}
 public void activateTransition(){checkThread();}
 public String phase(){return blocked?"BLOCKED":retired?"STOPPED":session==null?"WAIT_SERVICE":session.phase();}
 private boolean ownerActive(){
  checkThread();
  if(ours())return true;
  if(permanentNegotiation&&!retired)block();
  else{readyForSource=false;routeGuidanceSnapshot=-1;}
  return false;
 }
 private boolean active(){return ownerActive()&&session!=null;}
 boolean ownsGuidance(){return ours();}
 public boolean readyForSource(){
  NavSession current=session;
  // The source can revoke RUNNING before a synchronous DSI cleanup returns.
  return !blocked&&readyForSource&&(!permanentNegotiation||current!=null&&
   current.receiverRecoverySerial()==receiverRecoverySeen&&current.phase().equals("RUNNING"));
 }
 public String diagnostic(){NavSession s=session;String base=s==null?phase():new StringBuffer(phase()).append(" ").append(s.diagnostic()).toString();return videoLease==null?base:new StringBuffer(base).append(" ").append(videoLease.diagnostic()).toString();}
 public void enableTrialAutoMap(long delay){checkThread();if(delay<1000||delay>10000)throw new IllegalArgumentException();trialAuto=true;trialDelay=delay;}
 private void settle(){
  /* Full-announcement experiment: negotiation at component1 is not
   * native RUNNING or successful presentation publication. Preserve
   * ANNOUNCED diagnostics without issuing source-ready pulses there. */
  if(session!=null)session.observeGuidanceOwner();
  String ph=session==null?"":session.phase();
  boolean running=!blocked&&!retired&&ph.equals("RUNNING");
  int rg=session==null?-1:session.publishedRg();
  long token=videoLease==null?0:videoLease.currentToken();
  long recovery=session.receiverRecoverySerial();
  if(recovery!=receiverRecoverySeen){
   receiverSourceFloor=((NavRamTransport)control).revokeReadyThrough(Math.max(trialSourceToken,token));
   trialCapable=false;trialRequested=false;trialAwaitingObservation=false;
   session.resetVideoSelection();
   receiverRecoverySeen=recovery;
  }
  if(!applyingVideo||!running){
   readyForSource=running&&(receiverSourceFloor==0||token>receiverSourceFloor);
  }
  routeGuidanceSnapshot=readyForSource&&(rg==0||(rg==3&&token!=0))?((long)rg<<32)|token:-1;
  /* The trial holdoff belongs to genuine RUNNING, not to a continuously
   * refreshed video lease. A valid source can expire briefly under owner-loop
   * jitter without starting another holdoff. Actual selection still requires
   * a fresh capable source at the moment the intent is attempted. */
  if(trialAuto&&!trialRequested&&running&&trialAt<0){
   long now=clock.now();if(now<0||now>Long.MAX_VALUE-trialDelay){block();return;}
   trialAt=now+trialDelay;
  }
  if(!running)trialAt=-1;
  if(session.phase().equals("STOPPED")||session.phase().equals("UNCERTAIN")){
   AudioNativeObserver.unbind(this);
   if(persistentTransport)((NavRamTransport)control).revokeReadyThrough(0);
   if(timer!=null)try{timer.stop();}catch(RuntimeException failure){block();}
  }
 }
 /** nonce must come from a freshly armed source session, not a retained log. */
 public void bindVideoSession(long nonce){
  checkThread();if(!ours()||videoLease!=null)throw new IllegalStateException("video_session");
  videoLease=new NavVideoLease(nonce,new NavVideoLease.Output(){public void state(boolean a,boolean c,boolean m,boolean t,boolean capable){videoState(a,c,m,t,capable);}});
  trialBySource=control instanceof NavRamTransport&&((NavRamTransport)control).persistent();
 }
 public boolean acceptVideo(byte[] record){return acceptVideoAt(record,clock.now());}
 public boolean acceptVideoAt(byte[] record,long receivedAt){
  return acceptVideoCoveredNow(record,receivedAt,receivedAt,false,clock.now());
 }
 boolean acceptVideoCoveredAt(byte[] record,long receivedAt,long coveredFrom,boolean breakBefore){
  if(!active()||videoLease==null||session.phase().equals("STOPPED")||session.phase().equals("UNCERTAIN"))return false;
  long now=clock.now();
  if(videoTarget!=null)videoTarget.observeHandoffFor(this,record,now);
  if(videoTarget!=null){int newer=videoTarget.acceptNewerVideoFor(this,record,now);if(newer>=0)return newer!=0;}
  return acceptVideoCoveredNow(record,receivedAt,coveredFrom,breakBefore,now);
 }
 void videoHandoffAt(long postedAt,long now){if(videoLease!=null)videoLease.handoffAt(postedAt,now);}
 boolean acceptVideoCoveredNow(byte[] record,long receivedAt,long coveredFrom,boolean breakBefore,long now){
  if(!active()||videoLease==null||session.phase().equals("STOPPED")||session.phase().equals("UNCERTAIN"))return false;
  if(!persistentTransport)return videoLease.acceptCoveredAt(record,receivedAt,coveredFrom,breakBefore,now);
  // A single valid observation can internally withdraw and replace its old
  // video state. Publish readiness only when that observation is fully applied.
  boolean accepted;
  applyingVideo=true;
  try{accepted=videoLease.acceptCoveredAt(record,receivedAt,coveredFrom,breakBefore,now);}
  finally{applyingVideo=false;settle();}
  if(accepted){
   ((NavRamTransport)control).receiverObservationApplied(record,receivedAt,clock.now());
   tryTrialAutoMap();
  }
  return accepted;
 }
 void tickVideoCoveredAt(byte[] record,long receivedAt,long coveredFrom,boolean breakBefore){
  if(!active()||videoLease==null||session.phase().equals("STOPPED")||session.phase().equals("UNCERTAIN"))return;
  videoLease.tickCoveredAt(record,receivedAt,coveredFrom,breakBefore,clock.now());
 }
 /** Bound only by the attaching target, on this unit's owning HMI thread. */
 void bindVideoTarget(NavBootstrapTarget target){
  checkThread();if(target==null||videoTarget!=null)throw new IllegalStateException("video_target");
  videoTarget=target;
 }
 boolean ownsVideoTarget(NavBootstrapTarget target){
  return videoTarget==target&&active()&&!session.phase().equals("STOPPED")&&!session.phase().equals("UNCERTAIN");
 }
 public void stop(){
  checkThread();routeGuidanceSnapshot=-1;readyForSource=false;AudioNativeObserver.unbind(this);
  if(blocked||retired)return;
  if(session==null){retired=true;return;}
  if(active()){
   if(persistentTransport)((NavRamTransport)control).revokeReadyThrough(0);
   session.closeGuidanceInput();session.stop();if(videoLease!=null)videoLease.stopped();settle();
  }
 }
 public void videoState(boolean a,boolean c,boolean m,boolean t){videoState(a,c,m,t,false);}
 public void videoState(boolean a,boolean c,boolean m,boolean t,boolean capable){
  if(!active())return;
  routeGuidanceSnapshot=-1;
  if(videoTarget!=null)videoTarget.videoAppliedFor(this);
  long token=videoLease==null?0:videoLease.currentToken();
  if(a&&receiverSourceFloor!=0&&token<=receiverSourceFloor){
   // Observations of the previous lease may still arrive while its native
   // owner drains. They cannot restore setup or queue selection after HMI0.
   a=c=m=t=capable=false;
  }
  trialCapable=a&&capable&&!t;
  if(trialBySource&&trialCapable){
   // The permanent lease token identifies the increasing control-leg generation.
   // A stale pulse or observation transition within that generation never
   // creates a second automatic intent. APR1 alone identifies a replug.
   if(token>trialSourceToken){trialSourceToken=token;trialRequested=false;}
   NavRamTransport ram=(NavRamTransport)control;
   long replugAt=ram.replugAtForSource(token);
   if(token>trialRecoveryToken&&replugAt>0){
    trialRecoveryToken=token;
    boolean replugAfterWithdrawal=trialExplicitWithdraw&&trialWithdrawalAt>=0&&trialWithdrawalAt<replugAt;
    boolean manualAlreadyRequested=!trialExplicitWithdraw&&ram.waitingForParkedMap();
    if(replugAfterWithdrawal||manualAlreadyRequested){
     cancelParkedMap();
     trialExplicitWithdraw=false;
     trialRequested=false;
    }
   }
   if(token==trialSourceToken)trialAwaitingObservation=false;
  }
  session.videoState(a,c,m,t,capable,trialBySource?token:0);settle();if(!applyingVideo)tryTrialAutoMap();
 }
 private void tryTrialAutoMap(){
  try{
   if(trialBySource&&((NavRamTransport)control).waitingForParkedMap()){
    if(trialCapable&&readyForSource&&videoLease.currentToken()==trialSourceToken&&
       ((NavRamTransport)control).parkedMapReady(trialSourceToken)&&session.selectMapForSource(trialSourceToken)){
     explicitMapQueued();
     settle();
    }
    return;
   }
   if(!trialAuto||trialRequested||trialAt<0||clock.now()<trialAt||!trialCapable||!readyForSource)return;
   if(trialBySource&&(trialExplicitWithdraw||trialAwaitingObservation||trialSourceToken==0||
       videoLease.currentToken()!=trialSourceToken))return;
   routeGuidanceSnapshot=-1;
   if(trialBySource){
    // A refused enqueue may be a torn or newer RAM snapshot. The next
    // accepted observation can retry, but timer ticks alone cannot.
    trialAwaitingObservation=true;
    if(session.selectMapForSource(trialSourceToken))trialRequested=true;
   }else{
    trialRequested=true;
    session.selectMap(3);
   }
   settle();
  }catch(RuntimeException failure){block();}
 }
 public void timerFired(int info){
  if(!active())return;
  try{
   rebindAudioObserver();
   if(videoTarget!=null)videoTarget.drainVideoFor(this);
   if(videoTarget!=null)videoTarget.tickVideoFor(this);
   else if(videoLease!=null)videoLease.tick(clock.now());
   routeGuidanceSnapshot=-1;session.tick();settle();
   session.tickGuidance();
   tryTrialAutoMap();
   if(!blocked&&!session.phase().equals("STOPPED")&&!session.phase().equals("UNCERTAIN"))timer.retrigger(0);
  }catch(RuntimeException failure){block();}
 }
 private void rebindAudioObserver(){
  if(audioObserverNeedsBind&&service!=null&&AudioNativeObserver.bind(this,this))audioObserverNeedsBind=false;
 }
 /** Passive tap preserves the stock Audio49 registry owner and its callbacks. */
 public void state(int value){
  if(Thread.currentThread()!=ownerThread){lost();return;}
  if(active()){routeGuidanceSnapshot=-1;session.bapStateStatus(49,value);settle();}
 }
 public void lost(){
  if(Thread.currentThread()!=ownerThread){revokeOwner();return;}
  if(!permanentNegotiation){block();return;}
  if(!active())return;
  audioObserverNeedsBind=true;
  // The passive hook also reports generic dispatcher exceptions. Only a
  // genuine Audio49 state callback establishes the loss of readiness.
  session.audioObserverLost();
 }
 public void bapStateStatus(int lcu,int state){if(active()){routeGuidanceSnapshot=-1;session.bapStateStatus(lcu,state);settle();}}
 public void acknowledge(int lcu,int function,int type){if(active()){routeGuidanceSnapshot=-1;session.acknowledge(lcu,function,type);settle();}}
 public void indicationVoid(int lcu,int function,int type){if(active()){routeGuidanceSnapshot=-1;session.indicationVoid(lcu,function,type);settle();}}
 /** Accepted Compass selection withdraws auto-MAP for this video session. */
 void compassSelected(){
  if(trialBySource){
   trialExplicitWithdraw=true;
   trialWithdrawalAt=clock.now();
  }
 }
 /** Only a real SetGet following an explicit withdrawal may wake a clean parked leg. */
 boolean parkExplicitMap(){
  if(!trialBySource)return false;
  boolean parked=((NavRamTransport)control).requestParkedMap();
  // The user selected MAP. A pending manual return is gated by the RAM
  // transport. Without a native withdrawal, allow the ordinary first source.
  trialExplicitWithdraw=false;
  return parked;
 }
 boolean cancelParkedMap(){
  return trialBySource&&((NavRamTransport)control).cancelParkedMap();
 }
 void explicitMapQueued(){
  if(!trialBySource)return;
  trialExplicitWithdraw=false;
  if(trialCapable&&trialSourceToken!=0&&videoLease.currentToken()==trialSourceToken)trialRequested=true;
 }
 public void indication(int lcu,int function,int datatype,int type,int value){
  if(!active())return;
  routeGuidanceSnapshot=-1;
  if(trialBySource&&session.phase().equals("RUNNING")&&lcu==50&&function==39&&datatype==0&&type==0){
   // RGI/release is an explicit choice for this HMI attachment. A later
   // explicit MAP restores automatic selection for future generations.
   if(value==0||value==255){
    trialExplicitWithdraw=true;
    trialWithdrawalAt=clock.now();
   }
  }
  session.indication(lcu,function,datatype,type,value);settle();
 }
 public void indicationByteSequence(int lcu,int function,int type,byte[] bytes){if(active())session.indicationByteSequence(lcu,function,type,bytes);}
 public void indicationError(int lcu,int function,int error){if(active()){routeGuidanceSnapshot=-1;session.indicationError(lcu,function,error);settle();}}
 public void asyncException(int type,String text,int id){if(active()){routeGuidanceSnapshot=-1;session.asyncException(type,text,id);settle();}}
 public void notifyTimer(int function,TimerNotifier notifier,int info){
  checkThread();if(function==0&&notifier!=null&&notifier==timer&&ownerActive())notifier.timerFired(info);
 }
 public void allDataPoolValuesAreValid(){checkThread();}
 public void hmiDatapoolValueChanged(int a,int b){checkThread();}
 public void languageChange(int language){checkThread();}
 public void processHMIEvent(int a,int b){checkThread();}
 public void sendBAPStageOutputValue(int function){checkThread();}
 public void persistenceBecomeAvailable(int state){checkThread();}
 public void transmitData(int a,int b,Object value){checkThread();}
}
