package aidnav;
import org.dsi.ifc.bap.DSIBAP;
import aidnav.guidance.GuidanceOutput;
import de.vw.mib.bap.marshalling.BAPService;
import de.vw.mib.bap.stream.BitStreamTransformer;
import de.vw.mib.bap.mqbab2.generated.navsd.NavSDMarshaller;
import de.vw.mib.bap.mqbab2.generated.navsd.serializer.*;
/** Experimental output transport. Ownership/HMI attachment are NOT implemented; NavEndpoint gates incoming requests. */
public final class NavWire implements AudioAttachmentPort {
 private DSIBAP dsi;
 private long serviceGeneration;
 private final NavHmiUnit owner;
 private final GuidanceOutput.Profile guidanceProfile;
 private final boolean compass;
 private int lastCompass=-1;
 private long compassPolledAt=-1;
 private int currentOperation=3,currentRg=0;
 private boolean currentVideo;
 private volatile int publishedRg=-1;
 /** Last fully returned local publication; no downstream acknowledgement implied. */
 public int publishedRg(){return publishedRg;}
 private final NavSDMarshaller marshal;
 public NavWire(final DSIBAP d) {
  this(d,GuidanceOutput.Profile.BASELINE);
 }
 NavWire(final DSIBAP d,GuidanceOutput.Profile profile) {
  this(d,profile,false);
 }
 NavWire(final DSIBAP d,GuidanceOutput.Profile profile,boolean compass) {
  this(d,profile,compass,null);
 }
 NavWire(final DSIBAP d,GuidanceOutput.Profile profile,boolean compass,NavHmiUnit owner) {
  if(d==null)throw new IllegalArgumentException("DSIBAP");
  dsi=d;
  this.owner=owner;
  guidanceProfile=profile;
  this.compass=compass;
  marshal=new NavSDMarshaller(new BAPService(){
   public void request(int f,int t,int r,int v){dsi.request(50,f,t,r,v);}
   public void requestVoid(int f,int r){dsi.requestVoid(50,f,r);}
   public void requestByteSequence(int f,int r,byte[] b){dsi.requestByteSequence(50,f,r,b);}
   public void requestError(int f,int e){dsi.requestError(50,f,e);}
  },new BitStreamTransformer());
 }
 void service(DSIBAP d){dsi=d;serviceGeneration++;publishedRg=-1;}
 private void checkStateService(long generation){
  if(serviceGeneration!=generation||dsi==null||owner!=null&&!owner.permitsWire(dsi))
   throw new IllegalStateException("wire_service_changed");
 }
 boolean hasCompass(){return compass;}
 public void hmi(int value){
  if(value<0||value>2)throw new IllegalArgumentException("HMI");
  checkStateService(serviceGeneration);
  dsi.setHMIState(50,value);
 }
 public void query(){dsi.getBAPState(50);}
 public void queryAudio(){dsi.getBAPState(49);}
 public void functionList(){
  checkStateService(serviceGeneration);
  FunctionList_Status s=new FunctionList_Status();
  s.fctBap_ConfigAvailable=true;s.fctFunctionListAvailable=true;
  // Built-in native function4 is advertised by both original NavSD lists.
  // Constant capability declaration; never toggle masks to force a restart.
  s.fctHeartBeatAvailable=true;
  // A real, stable source capability: service Get38 and publish the ordinary
  // no-information status, rather than leaving a mobile-navigation notice.
  // This declaration is never alternated or retried with a different mask.
  s.fctInfoStatesAvailable=true;
  s.fctCompassInfoAvailable=hasCompass();
  s.fctFsg_OperationStateAvailable=true;s.fctActiveRgTypeAvailable=true;s.fctFsg_SetupAvailable=true;
  guidanceProfile.extend(s);
  marshal.statusEntity(3,s);
 }
 /** Native VIP owns the built-in configuration. Its running AP validator
  * rejects function<8 (0x37), including DATA_CNF for BAP_Config. */
 public void initialize(){
  lastCompass=-1;
  compassPolledAt=-1;
  state(3,0,false);
 }
 void pollCompass(long now){
  if(!hasCompass()||(compassPolledAt>=0&&now-compassPolledAt<500))return;
  compassPolledAt=now;
  compassStatus(false);
 }
 private void compassStatus(boolean force){
  // Optional publication must not interrupt MAP or advance the heading cache on failure.
  try{lastCompass=NavCompass.publish(marshal,lastCompass,force);}
  catch(RuntimeException unavailable){}
  catch(LinkageError unavailable){}
 }
 NavSDMarshaller guidanceMarshaller(){return marshal;}
 private void operation(int v){FSG_OperationState_Status s=new FSG_OperationState_Status();s.op_State=v;marshal.statusEntity(15,s);}
 private void info(){InfoStates_Status s=new InfoStates_Status();s.states=0;marshal.statusEntity(38,s);}
 public void state(int op,int rg,boolean video){
  if((op!=0&&op!=3)||(rg!=0&&rg!=3&&(rg!=2||!hasCompass()))||
     (op==3&&(rg!=0||video)))throw new IllegalArgumentException("state");
  publishedRg=-1;
  long generation=serviceGeneration;
  checkStateService(generation);
  if(op==3){operation(op);checkStateService(generation);}
  info();checkStateService(generation);
  ActiveRgType_Status r=new ActiveRgType_Status();r.rgtype=rg;marshal.statusEntity(39,r);
  checkStateService(generation);
  FSG_Setup_Status s=new FSG_Setup_Status();s.functionSupport.activationDeactivationOfTheVideoNavigationSupported=video;marshal.statusEntity(53,s);
  checkStateService(generation);
  if(op==0){operation(op);checkStateService(generation);}
  currentOperation=op;currentRg=rg;currentVideo=video;publishedRg=rg;
 }
 /** Respond only after NavEndpoint has checked exclusive RUNNING ownership. */
 void error(int function){dsi.requestError(50,function,65);}
 void currentRg(){ActiveRgType_Status s=new ActiveRgType_Status();s.rgtype=currentRg;marshal.statusEntity(39,s);}
 void get(int function){
  if(function==15)operation(currentOperation);
  else if(function==16&&hasCompass())compassStatus(true);
  else if(function==38)info();
  else if(function==53){FSG_Setup_Status s=new FSG_Setup_Status();s.functionSupport.activationDeactivationOfTheVideoNavigationSupported=currentVideo;marshal.statusEntity(53,s);}
  else if(function==39)error(function);
  else throw new IllegalArgumentException("function");
 }
}
