package aidnav;
import de.vw.mib.bap.mqbab2.common.api.APIFactory;
import de.vw.mib.bap.mqbab2.common.api.APIFactoryInterface;
import de.vw.mib.asl.framework.api.framework.ASLFrameworkFactory;
import de.vw.mib.asl.framework.internal.framework.ServiceManager;
import de.vw.mib.genericevents.GenericEvents;
import de.vw.mib.timer.TimerManager;
/** Called after stock startBapTargets returns. Candidate is OFF by default.
 * "stand" is an explicit research opt-in, not an install/vehicle-ready mode.
 * No file logging or new JVM. Optional stand RAM transport owns one bounded worker.
 * Factory references are original HMI APIs.
 */
public final class NavStartupHook {
 private static boolean attempted;
 private static volatile String state="OFF";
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
  if(attempted)return;
  try{
   if(!"stand".equals(System.getProperty("aidnav.bootstrap")))return;
   attempted=true;state="STARTING";sub="timer";
   final TimerManager timer=ServiceManager.timerManager;
   if(timer==null)throw new IllegalStateException("timer_unavailable");
   sub="events";
   GenericEvents events=ASLFrameworkFactory.getASLFrameworkAPI().getServices().getGenericEvents();
   sub="api";
   APIFactoryInterface api=APIFactory.getAPIFactory();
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
     ram=NavRamTransport.forSession(new java.io.File("/dev/shmem"),nonce,clock,new NavRamTransport.Sink(){
     public boolean offer(byte[] record,long receivedAt){return offerVideoAt(record,receivedAt);}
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
   NavBootstrapTarget queued=NavBootstrapTarget.queue(events,api,control,clock,startupBudget,nonce,"true".equals(System.getProperty("aidnav.autoMap")));
   if(stalls!=null)try{queued.configureStallTrace(stalls.producer(),stalls.owner());}catch(Throwable diagnosticFailure){}
   target=queued;
   sub=null;state="QUEUED";
  /* Terminal state is published BEFORE close/interrupt — the worker's
   * finally-write then records BLOCKED/<sub>, never a frozen marker. */
  }catch(Throwable failure){state="BLOCKED";attempted=true;closeTransport();}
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
 public static void closeTransport(){NavRamTransport ram=transport;transport=null;if(ram!=null)ram.close();}
}
