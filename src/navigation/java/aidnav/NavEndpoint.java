package aidnav;
/** Single owner-event-thread input boundary. No subscription or global routing takeover.
 * MapControl acceptance means queued, NOT that MAP/CM or AID already switched.
 * Only NavSource.sourceState may commit actual source availability to NavWire.
 */
public final class NavEndpoint {
 public interface MapControl { boolean request(int type); }
 private final NavSource source;
 private final NavWire wire;
 private final MapControl control;
 public NavEndpoint(NavSource s,NavWire w,MapControl c){
  if(s==null||w==null||c==null)throw new IllegalArgumentException();
  source=s;wire=w;control=c;
 }
 private boolean ready(int lcu,long now){
  source.tick(now);String phase=source.phase();
  return lcu==50&&(phase.equals("RUNNING")||phase.equals("ANNOUNCED"));
 }
 public boolean get(int lcu,int function,int type,long now){
  if(!ready(lcu,now)||type!=2)return false;
  if(function!=3&&function!=15&&function!=38&&function!=39&&function!=53&&
     (function!=16||!wire.hasCompass()))return false;
  /* ANNOUNCED is transport readiness, not status-response eligibility:
   * VIP component1 rejects fn15/39/53 status calls internally (0x35,
   * original CPU). Only the FunctionList exchange is wire-proven there
   * (physical r10 ACK). RUNNING keeps the genuine responses. */
  if(function!=3&&source.phase().equals("ANNOUNCED"))return false;
  try{
   if(function==3)source.functionListRequested();else wire.get(function);
   return true;
  }catch(RuntimeException failure){source.endpointTransportError("get_transport",now);return false;}
 }
 public boolean setGet(int lcu,int function,int datatype,int type,int value,long now){
  String result=setGetResult(lcu,function,datatype,type,value,now);
  return "accepted".equals(result)||"rejected".equals(result);
 }
 String setGetResult(int lcu,int function,int datatype,int type,int value,long now){
  if(!ready(lcu,now)||function!=39||type!=0)return "ignored";
  /* Same boundary: refuse silently in ANNOUNCED — requestError is itself
   * a component1-rejected call, so no error publication either. */
  if(source.phase().equals("ANNOUNCED"))return "ignored";
  try{
   boolean accepted=datatype==0&&(value==0||value==3||value==255||value==2&&wire.hasCompass())&&control.request(value);
   // Selection may synchronously withdraw RUNNING when its DSI publication
   // fails. In that case the original SetGet has no outstanding reply.
   if(!source.phase().equals("RUNNING"))return "transport_error";
   if(accepted)wire.currentRg();else wire.error(function);
   return accepted?"accepted":"rejected";
  }catch(RuntimeException failure){source.endpointTransportError("setget_transport",now);return "transport_error";}
 }
}
