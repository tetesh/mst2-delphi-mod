package aidnav;
import org.dsi.ifc.bap.DSIBAP;
import aidnav.guidance.GuidanceOutput;
import org.dsi.ifc.bap.DSIBAPListener;
/** Composable listener for the EXISTING HMI owner event loop. Does not register
 * itself, start a JVM/thread or take over global DSI routing. Clock must be
 * monotonic, all callbacks and state updates must execute on that same loop.
 * Transport-level errors withdraw the source. Byte-sequence inputs are ignored
 * because this bounded profile accepts no byte-sequence SetGet functions.
 */
public final class NavSession implements DSIBAPListener {
 // Replaced in the staged source only for the compass build.
 private static final boolean COMPASS_ENABLED=false;
 public interface Clock {long now();}
 private final Clock clock;
 private final NavHmiUnit owner;
 private final NavSource source;
 private final NavWire wire;
 private final NavGuidance guidance;
 public int publishedRg(){return wire.publishedRg();}
 private final NavEndpoint endpoint;
 private final NavEndpoint.MapControl control;
 private volatile int selectedRg=-1;
 /* r4 (observability only): why the last selection intent ended as it did.
  * Never participates in readiness, selection or TX decisions. */
 private volatile String lastSelect="none";
 private boolean sourceAvailable,sourceStreaming,sourceCapable,sourceTemporary;
 private long sourceToken,lastAcceptedMapToken;
 public NavSession(DSIBAP d,NavEndpoint.MapControl c,Clock clock,long budget){
  this(d,c,clock,budget,null);
 }
 NavSession(DSIBAP d,NavEndpoint.MapControl c,Clock clock,long budget,NavHmiUnit owner){
  if(clock==null)throw new IllegalArgumentException("clock");
  this.clock=clock;this.owner=owner;
  wire=new NavWire(d,owner==null?GuidanceOutput.Profile.BASELINE:GuidanceOutput.Profile.NATIVE_GUIDANCE,
   COMPASS_ENABLED&&owner!=null,owner);
  source=new NavSource(wire,budget,c instanceof NavRamTransport&&((NavRamTransport)c).persistent(),wire.hasCompass());
  if(c==null)throw new IllegalArgumentException("control");
  control=c;
  guidance=owner==null?null:new NavGuidance(owner,source,wire);
  endpoint=new NavEndpoint(source,wire,new NavEndpoint.MapControl(){
   public boolean request(int type){return selectExplicitMap(type);}
  });
 }
 public boolean start(boolean existingOwner){
  boolean accepted=source.start(existingOwner,clock.now());
  if(accepted)resetVideoSelection();
  return accepted;
 }
 public void tick(){
  long now=clock.now();
  source.tick(now);
  if(source.phase().equals("RUNNING"))wire.pollCompass(now);
 }
 void closeGuidanceInput(){
  if(guidance!=null)guidance.closeInput();
 }
 void tickGuidance(){
  if(guidance!=null)try{guidance.tick(clock.now());}catch(RuntimeException ignored){}
 }
 void observeGuidanceOwner(){
  if(guidance!=null)try{guidance.observeOwner();}catch(RuntimeException ignored){}
 }
 public void stop(){source.stop(clock.now());}
 public String phase(){return source.phase();}
 public String reason(){return source.reason();}
 long receiverRecoverySerial(){return source.receiverRecoverySerial();}
 void audioObserverLost(){source.audioObserverLost(clock.now());}
 void serviceChanged(DSIBAP next){
  wire.service(next);
  source.serviceChanged(next!=null,clock.now());
 }
 void resetVideoSelection(){
  selectedRg=-1;lastSelect="none";sourceAvailable=sourceStreaming=sourceCapable=sourceTemporary=false;
  sourceToken=0;
 }
 public String diagnostic(){String base=new StringBuffer(source.diagnostic()).append(" selectedRg=").append(selectedRg).append(" lastSelect=").append(lastSelect).toString();return guidance==null?base:new StringBuffer(base).append(" ").append(guidance.diagnostic()).toString();}
 /** Accepted local presentation intent, NOT proof of remote MAP/Connect.
  * Both the trial timer and SetGet must enter here on the owner thread.
  * The transport still validates its fresh nonce-bound source record.
  * This path never writes native stream flags, GO or TX admission. */
 boolean selectMap(int type){return selectMap(type,0);}
 boolean selectMapForSource(long token){
  return selectMap(3,token);
 }
 private boolean selectExplicitMap(int type){
  boolean cancelledReturn=false;
  if(owner!=null){
   if(type==3&&owner.parkExplicitMap()){
    lastSelect="waiting_parked_map";
    return true;
   }
   if(type!=3)cancelledReturn=owner.cancelParkedMap();
  }
  boolean accepted=selectMap(type);
  if(!accepted&&cancelledReturn&&!sourceAvailable&&(type==0||type==255)&&source.phase().equals("RUNNING")){
   selectedRg=0;
   lastSelect="parked_return_cancelled";
   publishVideoState(false);
   return true;
  }
  if(accepted&&type==3&&owner!=null)owner.explicitMapQueued();
  return accepted;
 }
 private boolean selectMap(int type,long token){
  boolean compass=type==2&&wire.hasCompass();
  if(!source.phase().equals("RUNNING")||(type!=0&&type!=3&&type!=255&&!compass)){lastSelect="denied_phase_or_type";return false;}
  if(type==3&&(!sourceAvailable||(!sourceCapable&&!sourceStreaming)||sourceTemporary)){lastSelect="denied_source_state";return false;}
  if(type==3&&token==0)token=sourceToken;
  if(!compass||sourceAvailable){
   int nativeType=compass?0:type;
   boolean queued=token==0?control.request(nativeType):((NavRamTransport)control).requestForSource(nativeType,token);
   if(!queued){lastSelect="denied_transport";return false;}
  }
  selectedRg=type==3||compass?type:0;
  if(compass&&owner!=null)owner.compassSelected();
  lastSelect=new StringBuffer("accepted:").append(type).toString();
  // A permanent resource leg has a new native generation/token. Its first
  // accepted MAP must physically submit the current tuple even if observation
  // of this leg already published the same RG3/Setup values. RAM queue
  // acceptance is local, and does not prove native or receiver completion.
  boolean reassert=type==3&&token>lastAcceptedMapToken;
  if(reassert)lastAcceptedMapToken=token;
  publishVideoState(reassert);
  return true;
 }
 private void publishVideoState(boolean reassert){
  // A selected presentation may precede stream establishment. With no
  // explicit choice, preserve the legacy observed-stream interpretation.
  boolean map=sourceAvailable&&(selectedRg==3||(selectedRg==-1&&sourceStreaming));
  boolean compass=wire.hasCompass()&&selectedRg!=0&&(!map||sourceTemporary);
  source.sourceState(sourceAvailable,map?2:sourceAvailable?1:0,sourceTemporary,clock.now(),reassert,compass);
 }
 /** Inputs are observed completion states, never merely issued requests.
  * This adapter cannot itself establish their provenance or native ownership.
  */
 /** sourceCapable means the same live allocated source can accept map commands.
  * Capability announcement precedes active CM/MAP; do not infer it from allocation.
  */
 public void videoState(boolean allocated,boolean connected,boolean mapAccepted,boolean temporary,boolean sourceCapable){
  videoState(allocated,connected,mapAccepted,temporary,sourceCapable,0);
 }
 void videoState(boolean allocated,boolean connected,boolean mapAccepted,boolean temporary,boolean sourceCapable,long token){
  boolean streaming=allocated&&connected&&mapAccepted;
  boolean capable=allocated&&sourceCapable;
  sourceAvailable=streaming||capable;sourceStreaming=streaming;
  this.sourceCapable=capable;sourceTemporary=temporary;
  sourceToken=sourceAvailable?token:0;
  publishVideoState(false);
 }
 public void videoState(boolean allocated,boolean connected,boolean mapAccepted,boolean temporary){videoState(allocated,connected,mapAccepted,temporary,false);}
 public void bapStateStatus(int lcu,int state){if(lcu==49)source.audioState(lcu,state,clock.now());else source.nativeState(lcu,state,clock.now());}
 public void acknowledge(int lcu,int function,int type){source.acknowledge(lcu,function,type,clock.now());}
 public void indicationVoid(int lcu,int function,int type){
  if(guidance!=null&&lcu==50&&type==2&&NavGuidance.ownsFunction(function)){
   try{guidance.get(function,clock.now());}catch(RuntimeException ignored){}
  }else endpoint.get(lcu,function,type,clock.now());
 }
 public void indication(int lcu,int function,int datatype,int type,int value){
  long now=clock.now();
  if(guidance==null||lcu!=50||function!=39||type!=0){
   endpoint.setGet(lcu,function,datatype,type,value,now);
   return;
  }
  long token=sourceToken;
  long call=guidance.selectionReceived(now,datatype,value,token);
  String result="interrupted";
  try{
   result=endpoint.setGetResult(lcu,function,datatype,type,value,now);
   if("accepted".equals(result)&&"waiting_parked_map".equals(lastSelect))result="waiting_parked_map";
  }finally{
   guidance.selectionResult(now,datatype,value,token,call,result);
  }
 }
 public void indicationByteSequence(int a,int b,int c,byte[] d){}
 public void indicationError(int lcu,int function,int error){
  if(lcu==50&&!(function==16&&wire.hasCompass())&&(guidance==null||!NavGuidance.ownsFunction(function)))
   source.transportError(new StringBuffer("indication_error:").append(function).append(':').append(error).toString(),clock.now());
 }
 public void asyncException(int type,String text,int id){source.transportError(new StringBuffer("async_exception:").append(type).append(':').append(id).toString(),clock.now());}
}
