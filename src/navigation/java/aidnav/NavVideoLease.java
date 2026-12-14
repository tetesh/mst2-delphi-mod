package aidnav;
import java.util.zip.CRC32;
/** Bounded C-to-Java state record consumer. Caller must bind nonce to the actual
 * armed source session and invoke from the owning HMI loop. CRC detects damaged
 * records, not malicious peers. A valid record is a producer assertion, not proof
 * of physical CM/MAP completion. No filesystem, threads or native subscriptions.
 */
public final class NavVideoLease {
 private static final int TIMED_TTL_MS=1500;
 public interface Output {void state(boolean a,boolean c,boolean m,boolean t,boolean capable);}
 private final long nonce;private final Output out;
 private long lastTime,lastSequence,expires,lastToken,lastEpoch;
 private int lastFlags,lastLabel,lastWidth;
 private boolean clockSeen,live,blocked;
 /* Diagnostics observe the existing decisions only. Immutable publication lets
  * the RAM worker read them without entering the owner or performing HMI I/O.
  * Fixed fields and saturating counts retain one withdrawal and one rejection. */
 private long diagnosticNow,received=-1,coverageFrom=-1,inputSerial,inputAt=-1,inputFrom=-1,handoffMs=-1;
 private boolean inputBreak,stopObserved;
 private int withdrawals;
 private String withdrawal="reason=none",lastReject="none";private long rejectNow=-1;
 private volatile String diagnostic="lease[reason=none latestSerial=0 latestToken=0 lastReject=none]";
 /* Owner-only cache keys. Healthy unchanged-positive summaries may lag by
  * less than 1000ms of observed owner time. Exceptional/transition evidence
  * remains immediate. The worker still reads only the immutable volatile
  * String; no cross-thread mutable snapshot, monitor or clock is added. */
 private long diagnosticPublishedAt=-1,diagnosticPublishedToken,diagnosticPublishedRejectAt=-1;
 private long diagnosticPublishedCoverageFrom=-1,diagnosticMaxHandoff=-1;
 private boolean diagnosticPublishedLive;
 private int diagnosticPublishedFlags,diagnosticPublishedLabel,diagnosticPublishedWidth;
 private String diagnosticPublishedWithdrawal,diagnosticPublishedReject;
 private static boolean available(int flags){return (flags&1)!=0&&(flags&8)==0&&((flags&16)!=0||(flags&6)==6);}
 private void withdrawal(String why){
  if(!live||!available(lastFlags))return;
  if(withdrawals<9999)withdrawals++;
  withdrawal=new StringBuffer("reason=").append(why).append(" withdrawals=").append(withdrawals)
   .append(" eventNow=").append(diagnosticNow).append(" eventAge=").append(received<0?-1:diagnosticNow-received)
   .append(" eventSerial=").append(lastSequence).append(" eventToken=").append(lastToken).append(" eventExpiry=").append(expires)
   .append(" eventFrom=").append(coverageFrom).append(" inputSerial=").append(inputSerial).append(" inputAt=").append(inputAt)
   .append(" inputFrom=").append(inputFrom).append(" inputBreak=").append(inputBreak?1:0).append(" lastRejectAtEvent=").append(lastReject).toString();
 }
 private void publishDiagnostic(){
  if(live&&diagnosticPublishedLive&&available(lastFlags)&&!blocked&&!stopObserved&&
     diagnosticPublishedAt>=0&&diagnosticNow>=diagnosticPublishedAt&&diagnosticNow-diagnosticPublishedAt<1000&&
     lastToken==diagnosticPublishedToken&&lastFlags==diagnosticPublishedFlags&&
     lastLabel==diagnosticPublishedLabel&&lastWidth==diagnosticPublishedWidth&&
     (coverageFrom==received||coverageFrom==diagnosticPublishedCoverageFrom)&&handoffMs<=diagnosticMaxHandoff&&
     withdrawal==diagnosticPublishedWithdrawal&&lastReject==diagnosticPublishedReject&&rejectNow==diagnosticPublishedRejectAt)return;
  diagnostic=new StringBuffer("lease[").append(withdrawal).append(" latestSerial=").append(lastSequence).append(" latestToken=").append(lastToken)
   .append(" now=").append(diagnosticNow).append(" receivedAge=").append(received<0?-1:diagnosticNow-received)
   .append(" expiry=").append(expires).append(" coverageFrom=").append(coverageFrom).append(" handoffMs=").append(handoffMs)
   .append(" lastReject=").append(lastReject).append(" rejectNow=").append(rejectNow).append(']').toString();
  diagnosticPublishedAt=diagnosticNow;diagnosticPublishedToken=lastToken;diagnosticPublishedFlags=lastFlags;
  diagnosticPublishedLabel=lastLabel;diagnosticPublishedWidth=lastWidth;diagnosticPublishedWithdrawal=withdrawal;
  diagnosticPublishedReject=lastReject;diagnosticPublishedRejectAt=rejectNow;
  diagnosticPublishedLive=live;diagnosticPublishedCoverageFrom=coverageFrom;
  if(handoffMs>diagnosticMaxHandoff)diagnosticMaxHandoff=handoffMs;
 }
 /** Read-only bounded snapshot; no clock read and no lease mutation. */
 public String diagnostic(){return diagnostic;}
 /** Queue observation supplied by the target from clocks it already read. */
 void handoffAt(long postedAt,long now){handoffMs=postedAt>=0&&now>=postedAt?now-postedAt:-1;}
 /** The owner has explicitly stopped its source. Time is the last lease
  * observation, not a new stop timestamp; no output or expiry changes here. */
 void stopped(){
  /* Explicit owner stop is terminal for this bound lease. Late observations
   * during STOP_ACK cannot re-arm an owner stop event; a new attachment owns
   * a new NavVideoLease instance and its own initially clear latch. */
  if(stopObserved)return;
  stopObserved=true;withdrawal("explicit_stop");publishDiagnostic();
 }
 public NavVideoLease(long nonce,Output out){if(nonce==0||out==null)throw new IllegalArgumentException();this.nonce=nonce;this.out=out;}
 private static long u32(byte[] b,int off){long v=0;for(int i=0;i<4;i++)v=(v<<8)|(b[off+i]&255);return v;}
 private static int u16(byte[] b,int off){return ((b[off]&255)<<8)|(b[off+1]&255);}
 private void withdraw(String why){if(live){withdrawal(why);live=false;out.state(false,false,false,false,false);}}
 private boolean time(long now){return time(now,true);}
 private boolean time(long now,boolean expire){
  if(blocked)return false;
  if(now<0||(clockSeen&&now<lastTime)){blocked=true;withdraw("clock_rollback");return false;}
  clockSeen=true;lastTime=now;
  if(expire&&live&&now>=expires)withdraw("expiry");return true;
 }
 static long serial(byte[] b){return u32(b,16);}
 static boolean timed(byte[] b){return b.length==48&&b[3]==51;}
 static long observation(byte[] b){return (u32(b,32)<<32)|u32(b,36);}
 private static long epoch(byte[] b){return timed(b)?u32(b,40):0;}
 static int ttl(byte[] b){return u16(b,28);}
 static boolean validAnchor(byte[] b,long at,long now){
   return at>=0&&at<=now&&at<=Long.MAX_VALUE-ttl(b)&&now-at<ttl(b)&&
     (!timed(b)||observation(b)==at);
 }
 /** State which keeps this producer's graphics source available. */
 static boolean sourceAvailable(byte[] b){int f=b[4]&255;return (f&1)!=0&&(f&8)==0&&((f&16)!=0||(f&6)==6);}
 static boolean sameSource(byte[] a,byte[] b){return epoch(a)==epoch(b)&&u32(a,20)==u32(b,20)&&u16(a,24)==u16(b,24)&&u16(a,26)==u16(b,26);}
 /** Pure validation for bounded worker-side coalescing; never mutates a lease. */
 static boolean validRecord(byte[] b,long expectedNonce){
   if(b==null||(!timed(b)&&(b.length!=36||b[3]!=49)))return false;
   if(b[0]!=65||b[1]!=78||b[2]!=86||b[5]!=0||b[6]!=0||b[7]!=0||b[30]!=0||b[31]!=0)return false;
   CRC32 crc=new CRC32();int footer=b.length-4;crc.update(b,0,footer);if(crc.getValue()!=u32(b,footer))return false;
  long peer=(u32(b,8)<<32)|u32(b,12);
  if(peer!=expectedNonce||serial(b)==0)return false;
  int flags=b[4]&255,ttl=u16(b,28);
   if((flags&~31)!=0||ttl<100||ttl>3000)return false;
   if(timed(b)&&(ttl!=TIMED_TTL_MS||epoch(b)==0||observation(b)<0||observation(b)>Long.MAX_VALUE-TIMED_TTL_MS))return false;
  if((flags&2)!=0&&(flags&1)==0)return false;
  if((flags&4)!=0&&(flags&3)!=3)return false;
  if((flags&16)!=0&&(flags&1)==0)return false;
  if((flags&8)!=0&&(flags&1)==0)return false;
  long token=u32(b,20);int label=u16(b,24),width=u16(b,26);
  if((flags&1)!=0){if(token==0||label==0||width!=32)return false;}
  else if(token!=0||label!=0||width!=0)return false;
  return true;
 }
 public boolean accept(byte[] b,long now){return acceptAt(b,now,now);}
 public boolean acceptAt(byte[] b,long receivedAt,long now){
  return acceptCoveredAt(b,receivedAt,receivedAt,false,now);
 }
 /** Package-private handoff from the validated, bounded target slot. The
  * coverage start is evidence of observations, never a new expiry time. */
 boolean acceptCoveredAt(byte[] b,long receivedAt,long coveredFrom,boolean breakBefore,long now){
  diagnosticNow=now;
  boolean valid=validRecord(b,nonce);
  long serial=valid?serial(b):0;
  int flags=valid?b[4]&255:0,ttl=valid?u16(b,28):0;
   boolean regressive=valid&&timed(b)&&lastEpoch!=0&&
     (epoch(b)<lastEpoch||receivedAt<received);
   boolean fresh=valid&&!regressive&&serial>lastSequence&&validAnchor(b,receivedAt,now);
  inputSerial=serial;inputAt=receivedAt;inputFrom=coveredFrom;inputBreak=breakBefore;
   if(!fresh){lastReject=!valid?"invalid_record":serial<=lastSequence?"nonincreasing_serial":regressive?"regressive_sample":receivedAt<0?"negative_received":receivedAt>now?"future_received":timed(b)&&observation(b)!=receivedAt?"wrong_anchor":"expired_record";rejectNow=now;}
  boolean coverage=coveredFrom>=0&&coveredFrom<=receivedAt;
  boolean changed=fresh&&live&&(lastFlags&1)!=0&&(flags&1)!=0&&
    (lastEpoch!=epoch(b)||lastToken!=u32(b,20)||lastLabel!=u16(b,24)||lastWidth!=u16(b,26));
  /* A validated overlapping chain may bridge the old expiry when its
   * intermediate records were coalesced. The latest record must itself
   * still be fresh. Every clock check and actual expiry remains in force. */
   boolean continuous=fresh&&coverage&&!breakBefore&&!changed&&sourceAvailable(b)&&available(lastFlags)&&live&&
      (coveredFrom<=expires||lastEpoch!=0);
  if(!time(now,!continuous)||!fresh){publishDiagnostic();return false;}
  if(receivedAt>Long.MAX_VALUE-ttl){blocked=true;withdraw("clock_overflow");publishDiagnostic();return false;}
  if(breakBefore||changed)withdraw(changed?"identity_change":"continuity_break");
  if(!available(flags))withdrawal("producer_negative");
  lastSequence=serial;expires=receivedAt+ttl;live=true;received=receivedAt;coverageFrom=coveredFrom;
   lastFlags=flags;lastEpoch=epoch(b);lastToken=u32(b,20);lastLabel=u16(b,24);lastWidth=u16(b,26);
  publishDiagnostic();out.state((flags&1)!=0,(flags&2)!=0,(flags&4)!=0,(flags&8)!=0,(flags&16)!=0);return true;
 }
 /** A renewal may arrive during the previous BAP publication. Inspect it
  * without consuming it or advancing expiry/serial; the queued event still
  * owns its eventual delivery. Invalid, negative or broken chains cannot
  * postpone an actual expiry. */
 void tickCoveredAt(byte[] b,long receivedAt,long coveredFrom,boolean breakBefore,long now){
  diagnosticNow=now;boolean valid=validRecord(b,nonce);inputSerial=valid?serial(b):0;inputAt=receivedAt;inputFrom=coveredFrom;inputBreak=breakBefore;
  if(b!=null&&!valid){lastReject="invalid_record";rejectNow=now;}
  boolean covered=false;
   if(!breakBefore&&live&&valid&&available(lastFlags)&&sourceAvailable(b)&&serial(b)>lastSequence&&
      coveredFrom>=0&&coveredFrom<=receivedAt&&(coveredFrom<=expires||lastEpoch!=0)&&
      validAnchor(b,receivedAt,now)&&
      lastEpoch==epoch(b)&&(lastEpoch==0||receivedAt>=received)&&
      lastToken==u32(b,20)&&lastLabel==u16(b,24)&&lastWidth==u16(b,26))covered=true;
  time(now,!covered);publishDiagnostic();
 }
 /** Owner-thread observation only; never ticks or extends expiry. */
 public long currentToken(){return live&&!blocked?lastToken:0;}
 public void tick(long now){diagnosticNow=now;inputSerial=0;inputAt=-1;inputFrom=-1;inputBreak=false;time(now);publishDiagnostic();}
}
