package aidnav;
import java.util.ArrayList;
import org.dsi.ifc.bap.DSIBAP;
import org.dsi.ifc.bap.DSIBAPListener;
import de.vw.mib.asl.api.bap.dispatcher.BAPDispatcher;
import de.vw.mib.asl.api.bap.lcu.BAPFunctionControlUnit;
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
 private boolean initialized,retired;
 private volatile boolean blocked;
 private volatile boolean readyForSource;
 private boolean trialAuto,trialCapable,trialRequested;private long trialAt=-1,trialDelay;
 private DSIBAP service;
 private NavSession session;
 private Timer timer;
 private NavVideoLease videoLease;
 private NavHmiUnit(BAPDispatcher d,NavEndpoint.MapControl c,NavSession.Clock k,long b){
  dispatcher=d;control=c;clock=k;budget=b;ownerThread=Thread.currentThread();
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
 private void block(){
  blocked=true;readyForSource=false;AudioNativeObserver.unbind(this);
  // Cleanup is best-effort; BLOCKED deliberately does not claim native reset.
  if(session!=null)try{session.stop();}catch(RuntimeException ignored){}
  if(timer!=null)try{timer.stop();}catch(RuntimeException ignored){}
 }
 public void initialize(){checkThread();initialized=true;}
 public boolean isInitialized(){return initialized;}
 public void setService(DSIBAP d){
  checkThread();if(!ours())return;
  if(session!=null){if(d!=service)block();return;}
  if(d==null)return;
  service=d;
  try{
   session=new NavSession(service,control,clock,budget);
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
 private boolean active(){checkThread();if(!ours()){readyForSource=false;return false;}return session!=null;}
 public boolean readyForSource(){return readyForSource;}
 public String diagnostic(){NavSession s=session;return s==null?phase():new StringBuffer(phase()).append(" ").append(s.diagnostic()).toString();}
 public void enableTrialAutoMap(long delay){checkThread();if(delay<1000||delay>10000)throw new IllegalArgumentException();trialAuto=true;trialDelay=delay;}
 private void settle(){
  /* Full-announcement experiment: negotiation at component1 is not
   * native RUNNING or successful presentation publication. Preserve
   * ANNOUNCED diagnostics without issuing source-ready pulses there. */
  String ph=session==null?"":session.phase();
  readyForSource=!blocked&&!retired&&session!=null&&ph.equals("RUNNING");
  if(trialAuto&&!trialRequested&&trialCapable&&readyForSource&&trialAt<0)trialAt=clock.now()+trialDelay;
  if(!trialCapable||!readyForSource)trialAt=-1;
  if(session.phase().equals("STOPPED")||session.phase().equals("UNCERTAIN")){
   AudioNativeObserver.unbind(this);
   if(timer!=null)try{timer.stop();}catch(RuntimeException failure){block();}
  }
 }
 /** nonce must come from a freshly armed source session, not a retained log. */
 public void bindVideoSession(long nonce){
  checkThread();if(!ours()||videoLease!=null)throw new IllegalStateException("video_session");
  videoLease=new NavVideoLease(nonce,new NavVideoLease.Output(){public void state(boolean a,boolean c,boolean m,boolean t,boolean capable){videoState(a,c,m,t,capable);}});
 }
 public boolean acceptVideo(byte[] record){return acceptVideoAt(record,clock.now());}
 public boolean acceptVideoAt(byte[] record,long receivedAt){
  if(!active()||videoLease==null||session.phase().equals("STOPPED")||session.phase().equals("UNCERTAIN"))return false;
  return videoLease.acceptAt(record,receivedAt,clock.now());
 }
 public void stop(){checkThread();readyForSource=false;AudioNativeObserver.unbind(this);if(blocked||retired)return;if(session==null){retired=true;return;}if(active()){session.stop();settle();}}
 public void videoState(boolean a,boolean c,boolean m,boolean t){videoState(a,c,m,t,false);}
 public void videoState(boolean a,boolean c,boolean m,boolean t,boolean capable){if(active()){trialCapable=a&&capable&&!t;session.videoState(a,c,m,t,capable);settle();}}
 public void timerFired(int info){
  if(!active())return;
  try{
   if(videoLease!=null)videoLease.tick(clock.now());
   session.tick();settle();
   if(trialAuto&&!trialRequested&&trialAt>=0&&clock.now()>=trialAt&&trialCapable&&readyForSource){trialRequested=true;control.request(3);}
   if(!blocked&&!session.phase().equals("STOPPED")&&!session.phase().equals("UNCERTAIN"))timer.retrigger(0);
  }catch(RuntimeException failure){block();}
 }
 /** Passive tap preserves the stock Audio49 registry owner and its callbacks. */
 public void state(int value){
  if(Thread.currentThread()!=ownerThread){lost();return;}
  if(active()){session.bapStateStatus(49,value);settle();}
 }
 public void lost(){
  AudioNativeObserver.unbind(this);readyForSource=false;
  if(Thread.currentThread()==ownerThread)block();else blocked=true;
 }
 public void bapStateStatus(int lcu,int state){if(active()){session.bapStateStatus(lcu,state);settle();}}
 public void acknowledge(int lcu,int function,int type){if(active()){session.acknowledge(lcu,function,type);settle();}}
 public void indicationVoid(int lcu,int function,int type){if(active()){session.indicationVoid(lcu,function,type);settle();}}
 public void indication(int lcu,int function,int datatype,int type,int value){if(active()){session.indication(lcu,function,datatype,type,value);settle();}}
 public void indicationByteSequence(int lcu,int function,int type,byte[] bytes){if(active())session.indicationByteSequence(lcu,function,type,bytes);}
 public void indicationError(int lcu,int function,int error){if(active()){session.indicationError(lcu,function,error);settle();}}
 public void asyncException(int type,String text,int id){if(active()){session.asyncException(type,text,id);settle();}}
 public void notifyTimer(int function,TimerNotifier notifier,int info){
  checkThread();if(function==0&&notifier==timer&&ours())notifier.timerFired(info);
 }
 public void allDataPoolValuesAreValid(){checkThread();}
 public void hmiDatapoolValueChanged(int a,int b){checkThread();}
 public void languageChange(int language){checkThread();}
 public void processHMIEvent(int a,int b){checkThread();}
 public void sendBAPStageOutputValue(int function){checkThread();}
 public void persistenceBecomeAvailable(int state){checkThread();}
 public void transmitData(int a,int b,Object value){checkThread();}
}
