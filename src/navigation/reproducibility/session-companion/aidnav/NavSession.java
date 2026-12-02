package aidnav;
import org.dsi.ifc.bap.DSIBAP;
import org.dsi.ifc.bap.DSIBAPListener;
/** Composable listener for the EXISTING HMI owner event loop. Does not register
 * itself, start a JVM/thread or take over global DSI routing. Clock must be
 * monotonic, all callbacks and state updates must execute on that same loop.
 * Transport-level errors withdraw the source. Byte-sequence inputs are ignored
 * because this bounded profile accepts no byte-sequence SetGet functions.
 */
public final class NavSession implements DSIBAPListener {
 public interface Clock {long now();}
 private final Clock clock;
 private final NavSource source;
 private final NavEndpoint endpoint;
 private final NavEndpoint.MapControl control;
 private volatile int selectedRg=-1;
 /* r4 (observability only): why the last selection intent ended as it did.
  * Never participates in readiness, selection or TX decisions. */
 private volatile String lastSelect="none";
 private boolean sourceAvailable,sourceStreaming,sourceCapable,sourceTemporary;
 public NavSession(DSIBAP d,NavEndpoint.MapControl c,Clock clock,long budget){
  if(clock==null)throw new IllegalArgumentException("clock");
  this.clock=clock;NavWire wire=new NavWire(d);source=new NavSource(wire,budget);
  if(c==null)throw new IllegalArgumentException("control");
  control=c;
  endpoint=new NavEndpoint(source,wire,new NavEndpoint.MapControl(){
   public boolean request(int type){return selectMap(type);}
  });
 }
 public boolean start(boolean existingOwner){
  boolean accepted=source.start(existingOwner,clock.now());
  if(accepted){selectedRg=-1;lastSelect="none";sourceAvailable=sourceStreaming=sourceCapable=sourceTemporary=false;}
  return accepted;
 }
 public void tick(){source.tick(clock.now());}
 public void stop(){source.stop(clock.now());}
 public String phase(){return source.phase();}
 public String reason(){return source.reason();}
 public String diagnostic(){return new StringBuffer(source.diagnostic()).append(" selectedRg=").append(selectedRg).append(" lastSelect=").append(lastSelect).toString();}
 /** Accepted local presentation intent, NOT proof of remote MAP/Connect.
  * Both the trial timer and SetGet must enter here on the owner thread.
  * The transport still validates its fresh nonce-bound source record.
  * This path never writes native stream flags, GO or TX admission. */
 boolean selectMap(int type){
  if(!source.phase().equals("RUNNING")||(type!=0&&type!=3&&type!=255)){lastSelect="denied_phase_or_type";return false;}
  if(type==3&&(!sourceAvailable||(!sourceCapable&&!sourceStreaming)||sourceTemporary)){lastSelect="denied_source_state";return false;}
  if(!control.request(type)){lastSelect="denied_transport";return false;}
  selectedRg=type==3?3:0;
  lastSelect=new StringBuffer("accepted:").append(type).toString();
  publishVideoState();
  return true;
 }
 private void publishVideoState(){
  // A selected presentation may precede stream establishment. With no
  // explicit choice, preserve the legacy observed-stream interpretation.
  boolean map=sourceAvailable&&(selectedRg==3||(selectedRg==-1&&sourceStreaming));
  source.sourceState(sourceAvailable,map?2:sourceAvailable?1:0,sourceTemporary,clock.now());
 }
 /** Inputs are observed completion states, never merely issued requests.
  * This adapter cannot itself establish their provenance or native ownership.
  */
 /** sourceCapable means the same live allocated source can accept map commands.
  * Capability announcement precedes active CM/MAP; do not infer it from allocation.
  */
 public void videoState(boolean allocated,boolean connected,boolean mapAccepted,boolean temporary,boolean sourceCapable){
  boolean streaming=allocated&&connected&&mapAccepted;
  boolean capable=allocated&&sourceCapable;
  sourceAvailable=streaming||capable;sourceStreaming=streaming;
  this.sourceCapable=capable;sourceTemporary=temporary;
  publishVideoState();
 }
 public void videoState(boolean allocated,boolean connected,boolean mapAccepted,boolean temporary){videoState(allocated,connected,mapAccepted,temporary,false);}
 public void bapStateStatus(int lcu,int state){if(lcu==49)source.audioState(lcu,state,clock.now());else source.nativeState(lcu,state,clock.now());}
 public void acknowledge(int lcu,int function,int type){source.acknowledge(lcu,function,type,clock.now());}
 public void indicationVoid(int lcu,int function,int type){endpoint.get(lcu,function,type,clock.now());}
 public void indication(int lcu,int function,int datatype,int type,int value){endpoint.setGet(lcu,function,datatype,type,value,clock.now());}
 public void indicationByteSequence(int a,int b,int c,byte[] d){}
 public void indicationError(int lcu,int function,int error){if(lcu==50)source.transportError(new StringBuffer("indication_error:").append(function).append(':').append(error).toString(),clock.now());}
 public void asyncException(int type,String text,int id){source.transportError(new StringBuffer("async_exception:").append(type).append(':').append(id).toString(),clock.now());}
}
