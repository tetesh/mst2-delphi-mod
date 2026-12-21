package aidnav;
import de.vw.mib.bap.mqbab2.common.api.APIFactory;
import de.vw.mib.bap.mqbab2.common.api.APIFactoryInterface;
import de.vw.mib.asl.framework.api.framework.ASLFrameworkAPI;
import de.vw.mib.asl.framework.api.framework.ASLFrameworkFactory;
import de.vw.mib.asl.framework.api.framework.Services;
import de.vw.mib.asl.framework.internal.framework.ServiceManager;
import de.vw.mib.genericevents.EventDispatcherHSM;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.timer.TimerManager;
/** Called after stock startBapTargets returns. Candidate is OFF by default.
 * "stand" is an explicit research opt-in, not an install/vehicle-ready mode.
 * No file logging or new JVM. Optional stand RAM transport owns one bounded worker.
 * Factory references are original HMI APIs.
 */
public final class NavStartupHook {
 private static boolean attempted;
 private static volatile boolean closed;
 private static volatile String state="OFF";
 private static Thread retryThread;
 private static TimerManager startingTimer;
 private static GenericEvents startingEvents;
 private static EventDispatcherHSM startingRouter;
 private static APIFactoryInterface startingApi;
 /* WS-051/052: volatile narrow startup subphase — pinpoints where an
  * inline startup call stalls or throws. In-memory only; published by
  * the existing RAM worker via phase(), no file I/O on the HMI thread. */
 private static volatile String sub;
 /** WS-052: per-call marker from inside queue()/gotEvent. Volatile write
  * only — safe on the HMI thread and from a partially constructed path. */
 static void mark(String s){sub=s;}
 /** WS-052 r5: one bounded volatile diagnostic across queue/BOOT/attach —
  * b/* and q/* markers must stay visible whether or not target exists. */
 static String withSub(String s){String m=sub;return m==null?s:new StringBuffer(s).append("/").append(m).toString();}
 private static volatile NavBootstrapTarget target;
 private static volatile NavRamTransport transport;
 private static final class StartupReadiness implements NavRamTransport.Readiness,NavRamTransport.Diagnostic,NavRamTransport.RouteGuidance{
  public long routeGuidanceSnapshot(){NavBootstrapTarget t=target;return t==null?-1:t.routeGuidanceSnapshot();}
  public boolean ready(){NavBootstrapTarget t=target;return t!=null&&t.readyForSource();}
  public String phase(){NavBootstrapTarget t=target;return t==null?NavStartupHook.phase():withSub(t.diagnostic());}
 }
 public static synchronized void afterStartup(){
  if(attempted||closed)return;
  try{
   if(!"stand".equals(System.getProperty("aidnav.bootstrap")))return;
   attempted=true;
   if(startIfLocalReady())startRetry();
  }catch(Throwable failure){blockStartup();}
 }
 private static Services localServices(){
  ASLFrameworkAPI framework=ASLFrameworkFactory.getASLFrameworkAPI();
  return framework==null?null:framework.getServices();
 }
 private static boolean waitLocal(){state="WAIT_LOCAL";return true;}
 private static boolean retireStartup(){state="STARTUP_RETIRED";return false;}
 /** Only missing local services are retried. Preflight before starting
  * the transport or registering a target. */
 private static synchronized boolean startIfLocalReady(){
  if(closed||target!=null)return false;
  try{
   state="STARTING";sub="timer";
   final TimerManager timer=ServiceManager.timerManager;
   if(startingTimer!=null&&timer!=startingTimer)return retireStartup();
   if(timer==null)return waitLocal();
   startingTimer=timer;
   sub="events";
   Services services=localServices();
   GenericEvents events=services==null?null:services.getGenericEvents();
   if(startingEvents!=null&&events!=startingEvents)return retireStartup();
   if(events==null)return waitLocal();
   startingEvents=events;
   sub="api";
   APIFactoryInterface api=APIFactory.getAPIFactory();
   if(startingApi!=null&&api!=startingApi)return retireStartup();
   if(api==null)return waitLocal();
   startingApi=api;
   sub="router";
   EventDispatcherHSM router=events.getEventDispatcher();
   if(startingRouter!=null&&router!=startingRouter)return retireStartup();
   if(router==null)return waitLocal();
   startingRouter=router;
   if(events.getEventFactory()==null)return waitLocal();
   String text=System.getProperty("aidnav.videoNonce");long nonce=text==null?0:Long.parseLong(text);
    sub="transport";
    String mode=System.getProperty("aidnav.transport");
    final NavSession.Clock clock;
    if(mode==null)clock=new NavSession.Clock(){public long now(){return timer.getSystemTimeMillis();}};
    else{
     if(!"ram".equals(mode)||nonce==0)throw new IllegalArgumentException("stand_transport");
     sub="monotonic";
     clock=new NavMonotonicClock("/extbin/apps/hmi/HMI/jar/aidnav-clock.so");
     sub="transport";
    }
   NavRamTransport ram=null;
   NavStallTrace.Session stalls=null;
   NavEndpoint.MapControl control=new NavEndpoint.MapControl(){public boolean request(int type){return false;}};
   if(mode!=null){
     ram=NavRamTransport.forSession(new java.io.File("/dev/shmem"),nonce,clock,new NavRamTransport.CoveredSink(){
     public boolean offer(byte[] record,long receivedAt){return offerVideoAt(record,receivedAt);}
     public boolean offerCovered(byte[] record,long receivedAt,long coveredFrom,boolean breakBefore){
      NavBootstrapTarget t=target;
      return transport!=null&&t!=null&&t.postVideoCoveredAt(record,receivedAt,coveredFrom,breakBefore);
     }
     });
     ram.requireNativeClock();
    /* Batch mode: the native profile matrix runs several bounded source
     * sessions under one nonce; the transport must outlive clean
     * per-profile withdrawals until the explicit ANV2 end record. Bound
     * covers the native 261 s batch supervisor budget plus start skew —
     * the marker is the real terminator, this is only the failsafe. */
    if("true".equals(System.getProperty("aidnav.permanent")))ram.configurePersistent(new StartupReadiness());
    else ram.configureSession(new StartupReadiness(),300000,true);
    try{stalls=NavStallTrace.forSession(new java.io.File("/dev/shmem"),nonce);ram.configureStallTrace(stalls);}
    catch(Throwable diagnosticFailure){stalls=null;}
    control=ram;
   }
   // Start may fail; never enqueue an attachment before its transport exists.
   transport=ram;if(ram!=null){ram.start();if(stalls!=null)try{stalls.startHeapSampler();}catch(Throwable diagnosticFailure){}}
   /* queue() performs only the original non-blocking primitives
    * (registerTarget, readback, event alloc, send — verified against the
    * shipped EventDispatcherImpl/Task/GenericEventPool bytecode). Whether
    * a dispatcher exists is decided inside the BOOT event on the normal
    * hsmtask path: reuse target 1190001, else the lazy
    * getBapDispatcher() path proven by the r4 physical run, else a
    * bounded REFUSED_DISPATCHER. NOTE: the earlier claim that the lazy
    * path provably deadlocked r2 is NOT established — r3 still froze at
    * STARTING/queue without it. The subphase markers now pinpoint the
    * exact failing call on hardware. */
   sub="queue";
   long startupBudget="true".equals(System.getProperty("aidnav.negotiateFirst"))?8000:2000;
   NavBootstrapTarget queued=NavBootstrapTarget.queue(events,api,control,clock,startupBudget,nonce,
       "true".equals(System.getProperty("aidnav.autoMap")),timer);
   if(stalls!=null)try{queued.configureStallTrace(stalls.producer(),stalls.owner());}catch(Throwable diagnosticFailure){}
   target=queued;
   sub=null;state="QUEUED";
  /* Terminal state is published BEFORE close/interrupt — the worker's
   * finally-write then records BLOCKED/<sub>, never a frozen marker. */
   return false;
  }catch(Throwable failure){blockStartup();return false;}
 }
 private static void blockStartup(){state="BLOCKED";attempted=true;closeTransport();}
 /** Called after BOOT releases the target monitor. The initial caller may
  * still be publishing the target under this lock. */
 static synchronized void retryRefused(NavBootstrapTarget refused){
  if(!closed&&target==refused)startRetry();
 }
 private static void startRetry(){
  if(retryThread!=null)return;
  try{
   retryThread=new Thread(new StartupRetry(),"aidnav-startup");
   retryThread.setDaemon(true);
   retryThread.start();
  }catch(Throwable unavailable){
   if(target==null)blockStartup();
  }
 }
 static boolean ownsRetryContext(GenericEvents events,TimerManager timer,APIFactoryInterface api){
  if(closed||ServiceManager.timerManager!=timer)return false;
  Services services=localServices();
  return services!=null&&services.getGenericEvents()==events&&APIFactory.getAPIFactory()==api;
 }
 static boolean configurationManagerAvailable(GenericEvents events){
  Services services=localServices();
  return services!=null&&services.getGenericEvents()==events&&services.getConfigurationManagerDiag()!=null;
 }
 private static boolean retryOnce(){
  if(closed)return false;
  NavBootstrapTarget current=target;
  if(current==null)return startIfLocalReady()||target!=null;
  current.retryBoot();
  return current.startupPending();
 }
 /** Early service waits and pre-attach refusals share this one worker.
  * It reads local services or posts BOOT. BAP stays on hsmtask. */
 private static final class StartupRetry implements Runnable{
  public void run(){
   long delay=250;
   try{
    while(!closed){
     Thread.sleep(delay);
     delay=Math.min(5000,delay*2);
     if(!retryOnce())return;
    }
   }catch(InterruptedException stopped){
    // Closed startup cannot reuse this worker or an outstanding BOOT.
   }
  }
 }
 public static String phase(){if(state.equals("BLOCKED"))return withSub(state);NavBootstrapTarget t=target;return t==null?withSub(state):withSub(t.phase());}
 /** Transport-worker entry; validation/copy/queue occurs before owner-loop updates. */
  public static boolean offerVideo(byte[] record){NavBootstrapTarget t=target;return t!=null&&transport==null&&t.postVideo(record);}
 public static boolean offerVideoAt(byte[] record,long receivedAt){
  // A capable source must also have a command transport attached in this JVM.
  if(record!=null&&record.length>4&&(record[4]&16)!=0&&transport==null)return false;
  NavBootstrapTarget t=target;return t!=null&&t.postVideoAt(record,receivedAt);
 }
 public static boolean transportAttached(){return transport!=null;}
 /** Nonblocking transport stop only; does not claim native release or BAP ACK. */
 public static synchronized void closeTransport(){
  closed=true;
  NavBootstrapTarget current=target;
  if(current!=null)current.cancelBootstrap();
  if(retryThread!=null&&retryThread!=Thread.currentThread())retryThread.interrupt();
  NavRamTransport ram=transport;transport=null;
  if(ram!=null)ram.close();
 }
}
