package aidnav;
import java.io.*;
import java.util.zip.CRC32;
/** One RAM status reader and two bounded, independent output lanes.
 * request() queues an intent; it never reports that MAP has actually switched.
 * Caller must use a private RAM directory and a fresh shared nonce per session.
 * QNX filesystem/J9 runtime compatibility remains a separate test gate.
 */
public final class NavRamTransport implements NavEndpoint.MapControl,Runnable {
 public interface Sink{boolean offer(byte[] b,long receivedAt);}
 public interface CoveredSink extends Sink{
  boolean offerCovered(byte[] b,long receivedAt,long coveredFrom,boolean breakBefore);
 }
 public interface Readiness{boolean ready();}
 /** Optional immutable owner snapshot; high32 RG0/3, low32 actual source token, -1 unknown. */
 public interface RouteGuidance{long routeGuidanceSnapshot();}
 public interface Diagnostic{String phase();}
 private final File status,command,readyFile,rgFile,recoveryFile;private final long nonce;
 private final NavParkedMap parkedMap;
 private final NavPhaseWriter phaseWriter;
 private final NavSession.Clock clock;private final Sink sink;
 private NavStallTrace.Session stallSession;private NavStallTrace stallWorker;
 /** Optional diagnostic observer. Configure before start or deterministic polling. */
 public synchronized void configureStallTrace(NavStallTrace.Session session){
  if(worker!=null||poller!=null)throw new IllegalStateException("already_started");
  stallSession=session;stallWorker=session==null?null:session.worker();
 }
 private void trace(int stage,long source,long auxiliary){
  NavStallTrace lane=stallWorker;if(lane!=null)try{lane.mark(stage,source,sequence,commandSequence,auxiliary);}catch(Throwable ignored){}
 }
 private long tracedClock(int site){trace(2,-1,site);long now=clock.now();trace(3,now,site);return now;}
 private volatile long sequence,commandSequence;
 private volatile long receiverReadyFloor;
 private volatile Applied applied;
 private long sourceBoundary,intentVersion;
 private long highestObservedToken;
 private long seenAt,lastTime,observedAt,lastNativeAt=-1,lastEpoch;
 private int ttl,flags,pending=-1;
 private boolean withdrawalIssued;
 private long withdrawalToken, withdrawalAt;
 private int withdrawalType=-1;
 private boolean seen,closed,observed,clockSeen,finite,hadPositive,batch,timedOnly,cleanOnClose;
 private long rgSequence,rgSourceToken;private boolean rgStatusValid;private int rgIoFailures;
 private long diagnosticReadAt=-1,workerReadGap=-1,maxWorkerReadGap,workerRejectAt=-1;private String workerLastReject="none";
 private Readiness readiness;private long readySequence,sessionStart=-1,maxSession;private Thread worker,poller;
 private static final int PERIOD_MS=50,OUTPUT_MS=100,VIDEO_LIMIT=8;
 private static final class Video {
  final byte[] bytes;final long at,readAt,serial,coveredFrom;
  final boolean breakBefore;
  Video(byte[] b,long a,long r,long s){this(b,a,r,s,a,false);}
  Video(byte[] b,long a,long r,long s,long from,boolean broken){
   bytes=b;at=a;readAt=r;serial=s;coveredFrom=from;breakBefore=broken;
  }
 }
 private static final class Snapshot {
  final long serial,readAt,seenAt,token,epoch,boundary;
  final int ttl,flags;
  final boolean seen,valid,quiet;
  Snapshot(long s,long r,long a,long t,int l,int f,boolean h,boolean v,boolean q,long e,long b){
   serial=s;readAt=r;seenAt=a;token=t;ttl=l;flags=f;seen=h;valid=v;quiet=q;epoch=e;boundary=b;
  }
  boolean fresh(long now){return seen&&now>=seenAt&&now-seenAt<ttl;}
 }
 private static final class Applied {
  final long serial,boundary,expires;
  Applied(long s,long b,long e){serial=s;boundary=b;expires=e;}
 }
 private Snapshot publication;
 private long checkedRecoveryToken,recoveryToken,recoveryAt=-1;
 private final Video[] video=new Video[VIDEO_LIMIT];
 private int videoHead,videoCount,videoMerged,videoResynced;
 /* Observational MAP-only transition counters. A normal request return means
  * queued, not written or accepted by native. No pulse/status counters enter
  * the phase marker, so an idle live transport creates no diagnostic churn. */
 private int mapQueued,mapWritten,mapDropped;
 private String mapLastDrop="none";
 private long mapLastWrittenSerial,mapLastWrittenReference;private int mapLastWrittenType=-1;
 private static int mapCount(int value){return value<9999?value+1:9999;}
 /* Every caller already owns this transport monitor. Preserve the original
  * pending-slot removal and attach a reason only when a MAP was removed. */
 private void cancelPending(String why){
  if(pending==3){mapDropped=mapCount(mapDropped);mapLastDrop=why;}
  pending=-1;
 }
 private String phaseWithMap(String phase){
   if(phase==null)return phase;
   boolean sourceDiagnostic=phase.indexOf(" lease[")>=0;
   int q,w,d,type,io,merged,resynced;long serial,ref,read,gap,max,rejected,source,token;String drop,reject;
   Applied proof;
   synchronized(this){
    q=mapQueued;w=mapWritten;d=mapDropped;type=mapLastWrittenType;io=rgIoFailures;
    serial=mapLastWrittenSerial;ref=mapLastWrittenReference;read=diagnosticReadAt;
    gap=workerReadGap;max=maxWorkerReadGap;rejected=workerRejectAt;source=sequence;token=rgSourceToken;
    drop=mapLastDrop;reject=workerLastReject;
    merged=videoMerged;resynced=videoResynced;proof=applied;
   }
   int phaseIo=phaseWriter.failures();
   if(q==0&&io==0&&phaseIo==0&&!sourceDiagnostic)return phase.length()>4096?phase.substring(0,4096):phase;
   String suffix=q==0?"":new StringBuffer(" ramMap[q=").append(q).append(" w=").append(w).append(" d=").append(d).append(" lastDrop=").append(drop).append(" lastCmd=").append(type).append('/').append(serial).append('/').append(ref).append(']').toString();
   if(phaseIo>0)suffix=new StringBuffer(suffix).append(" phaseIoFailures=").append(phaseIo).toString();
   if(io>0)suffix=new StringBuffer(suffix).append(" ramRg[io=").append(io).append(']').toString();
   if(sourceDiagnostic)suffix=new StringBuffer(suffix).append(" hmiApply[serial=").append(proof==null?0:proof.serial)
     .append(" expires=").append(proof==null?0:proof.expires).append(" merged=").append(merged)
     .append(" resynced=").append(resynced).append(']').toString();
   if(sourceDiagnostic)suffix=new StringBuffer(suffix).append(" ramSource[workerReadGap=").append(gap).append(" maxWorkerReadGap=").append(max).append(" lastReject=").append(reject).append(" rejectAt=").append(rejected).append(" serial=").append(source).append(" token=").append(token).append(" readNow=").append(read).append(']').toString();
   if(sourceDiagnostic&&persistent())suffix=new StringBuffer(suffix).append(parkedMap.diagnostic()).toString();
  int prefix=4096-suffix.length();
  return new StringBuffer(phase.length()>prefix?phase.substring(0,prefix):phase).append(suffix).toString();
 }
 public static NavRamTransport forSession(File d,long n,NavSession.Clock c,Sink s){return new NavRamTransport(d,n,c,s,new StringBuffer("aidnav-").append(Long.toHexString(n)).append("-").toString());}
 public NavRamTransport(File d,long n,NavSession.Clock c,Sink s){this(d,n,c,s,"");}
 private NavRamTransport(File d,long n,NavSession.Clock c,Sink s,String prefix){
  if(d==null||n==0||c==null||s==null)throw new IllegalArgumentException();
  status=new File(d,new StringBuffer(prefix).append("status.bin").toString());command=new File(d,new StringBuffer(prefix).append("command.bin").toString());readyFile=new File(d,new StringBuffer(prefix).append("ready.bin").toString());rgFile=new File(d,new StringBuffer(prefix).append("rg-select.bin").toString());nonce=n;clock=c;sink=s;
  phaseWriter=new NavPhaseWriter(this,c,new File(d,new StringBuffer(prefix).append("phase.txt").toString()));
  parkedMap=new NavParkedMap(d,prefix,n);
  recoveryFile=new File(d,new StringBuffer(prefix).append("recovery.bin").toString());
 }
 /** Enable only with a clock sourced from the same CLOCK_MONOTONIC ABI as ANV3. */
 public synchronized void requireNativeClock(){
  if(worker!=null||poller!=null)throw new IllegalStateException("already_started");
  timedOnly=true;
 }
 /** Must be set before worker/poller starts. */
 public synchronized void configureSession(Readiness r,long maxMs){configureSession(r,maxMs,false);}
 /** Batch mode keeps the transport alive across clean per-profile
  * withdrawals: a delivered non-positive ANV1 record still forwards the
  * withdraw state to the lease but never closes the transport — only the
  * explicit ANV2 batch-end record, maxSession expiry or close() ends it.
  * The producer keeps one monotonic serial for the whole nonce lifetime,
  * so per-profile sequence resets are neither needed nor tolerated.
  * Readiness pulses also continue across the inter-profile gap — the
  * pulse reports HMI readiness, which outlives any single lease. */
 public synchronized void configureSession(Readiness r,long maxMs,boolean forBatch){
  if(r==null||maxMs<1000||maxMs>300000||worker!=null||poller!=null)throw new IllegalArgumentException();
  readiness=r;maxSession=maxMs;finite=true;batch=forBatch;
 }
 /** The installed persistent controller owns the lifetime, not a test timer.
  * Ordinary source withdrawals still flow to the owner. Explicit ANV2, clock,
  * native freshness and close() retain their existing stop behavior. */
 public synchronized void configurePersistent(Readiness r){
  if(r==null||worker!=null||poller!=null)throw new IllegalArgumentException();
  readiness=r;maxSession=0;finite=false;batch=true;
 }
 synchronized boolean persistent(){return batch&&!finite;}
 /** Owner-loop boundary. Keep readiness tied to the current RAM publication
  * even when the video callback for that publication has not yet run. */
 synchronized long revokeReadyThrough(long token){
  receiverReadyFloor=Math.max(receiverReadyFloor,Math.max(highestObservedToken,token));
  applied=null;
  parkedMap.withdraw();
  if(pending==3)cancelPending("receiver_loss");
  return receiverReadyFloor;
 }
 /** An HMI timer or a new producer heartbeat alone cannot renew this proof. */
 synchronized void receiverObservationApplied(byte[] record,long at,long now){
  Snapshot current=publication;
  if(closed||current==null||!current.valid||!current.fresh(now)||!NavVideoLease.sourceAvailable(record)||
     !NavVideoLease.validAnchor(record,at,now)||current.token<=receiverReadyFloor)return;
  long serial=NavVideoLease.serial(record),epoch=NavVideoLease.timed(record)?u32(record,40):0;
  if(serial<current.boundary||serial>current.serial||epoch!=current.epoch||
     u32(record,20)!=current.token||(record[4]&255)!=current.flags||
     (applied!=null&&serial<=applied.serial))return;
  applied=new Applied(serial,current.boundary,at+NavVideoLease.ttl(record));
 }
 /* The nonce-scoped phase is evidence, not a live transport slot. Keep the
  * last published diagnostic after ANV2, withdrawal or session expiry. */
 private void cleanSlots(){status.delete();command.delete();readyFile.delete();rgFile.delete();recoveryFile.delete();}
 /** Fixed-size in-place replacement: opening must not truncate a live slot.
  * CRC/nonce/reference checks still reject partial or stale bytes. No append,
  * no fallback that removes the existing slot, no I/O on the HMI caller. */
 static void writeSlot(File destination,byte[] record)throws IOException{
  RandomAccessFile out=new RandomAccessFile(destination,"rw");try{
   long size=out.length();if(size!=0&&size!=record.length)throw new IOException("ram_slot_size");
   out.seek(0);out.write(record);
  }finally{out.close();}
 }
 private boolean readerTime(long now){
   if(now<0||(clockSeen&&now<lastTime)){stopLocked("clock",false,false);return false;}
   clockSeen=true;lastTime=now;return true;
 }
 /** Single pending intent, latest wins. No filesystem or native call here. */
 public boolean request(int type){return requestForSource(type,0);}
 /** A user's reselect must wait for CLEAN once a withdrawal has left Java. */
 synchronized boolean requestParkedMap(){
  if(closed||!timedOnly||!batch||finite)return false;
  if(!withdrawalIssued&&!parkedMap.hasRequest()){
   if(pending==0||pending==255)cancelPending("user_reselect_before_withdraw");
   return false;
  }
  Snapshot s=publication;
  if(s!=null&&parkedMap.queuedFor(s.token)){
   // The same choice cannot discard a MAP whose current status is torn.
   return !s.valid||!s.fresh(clock.now());
  }
  if(!parkedMap.request())return false;
  if(pending==3)cancelPending("parked_reselect");
  return true;
 }
 synchronized boolean cancelParkedMap(){
  boolean hadRequest=parkedMap.hasRequest();
  if(hadRequest&&pending==3)cancelPending("park_return_cancel");
  parkedMap.withdraw();
  return hadRequest;
 }
 boolean waitingForParkedMap(){return parkedMap.awaiting();}
 boolean parkedMapReady(long token){return parkedMap.readyForMap(token);}
 /** Automatic selection is scoped to the owner-validated positive token. */
 boolean requestForSource(int type,long token){
   if(type!=0&&type!=3&&type!=255)return false;
   synchronized(this){
   Snapshot s=publication;
   long now=clock.now();
   if(closed||s==null)return false;
   if(batch&&!finite&&type!=3){
    if(pending==3)cancelPending("user_withdraw");
    // Keep an explicit withdrawal for the known leg even if its status
    // slot is temporarily unreadable. A new leg retires the intent.
    if(s.token==0)return false;
    pending=type;++intentVersion;return true;
   }
   if(!s.fresh(now)||(s.flags&17)!=17)return false;
   if(token!=0&&(!s.valid||s.token!=token))return false;
   if(type==3&&batch&&!finite&&(!s.valid||s.token<=receiverReadyFloor))return false;
   if(type==3&&parkedMap.awaiting()&&!parkedMap.readyForMap(s.token))return false;
  if(pending==3){mapDropped=mapCount(mapDropped);mapLastDrop="superseded";}
   pending=type;++intentVersion;
   if(type==3){
    mapQueued=mapCount(mapQueued);
    parkedMap.queued(s.token);
   }
   return true;
   }
 }
 private static byte[] readStatus(File f)throws IOException{
   if(!f.isFile())return null;
   FileInputStream in=new FileInputStream(f);try{
    byte[] b=new byte[49];int off=0;while(off<b.length){int n=in.read(b,off,b.length-off);if(n<=0)break;off+=n;}
    if(off!=36&&off!=48)return null;
    byte[] record=new byte[off];System.arraycopy(b,0,record,0,off);return record;
  }finally{in.close();}
 }
 private static long u32(byte[] b,int off){long v=0;for(int i=0;i<4;i++)v=(v<<8)|(b[off+i]&255);return v;}
 private long readRecovery(long token,long anchor,long now){
  byte[] record=new byte[52];
  try{
   DataInputStream in=new DataInputStream(new FileInputStream(recoveryFile));
   try{in.readFully(record);if(in.read()!=-1)return -1;}finally{in.close();}
  }catch(IOException unavailable){return -1;}
  CRC32 crc=new CRC32();crc.update(record,0,48);
  long at=(u32(record,40)<<32)|u32(record,44);
  if(u32(record,0)!=0x41505231L||((u32(record,4)<<32)|u32(record,8))!=nonce||
     (u32(record,12)|u32(record,16))==0||u32(record,20)==0||u32(record,24)==0||
     u32(record,20)==u32(record,24)||u32(record,28)!=token||u32(record,32)==0||
     u32(record,36)<=u32(record,32)||crc.getValue()!=u32(record,48)||
     at<=0||at>anchor||at>now||now-at>120000L)return -1;
  return at;
 }
 /* Called on the HMI owner. Only a matching live observation published by
  * the RAM poller can carry the replug instant. No HMI-thread file I/O. */
 synchronized long replugAtForSource(long token){
  Snapshot s=publication;
  return timedOnly&&!closed&&token==recoveryToken&&s!=null&&s.valid&&s.token==token&&
    (s.flags&17)==17&&s.fresh(clock.now())?recoveryAt:-1;
 }
 private static void w32(byte[] b,int p,long n){for(int i=3;i>=0;i--){b[p+i]=(byte)n;n>>>=8;}}
 private byte[] encodeCommand(long serial,long reference,int type){
  byte[] b=new byte[32];b[0]=65;b[1]=78;b[2]=67;b[3]=49;b[4]=(byte)type;
  w32(b,8,nonce>>>32);w32(b,12,nonce);w32(b,16,serial);w32(b,20,reference);
  CRC32 crc=new CRC32();crc.update(b,0,28);w32(b,28,crc.getValue());return b;
 }
 private boolean validEnd(byte[] b){
  if(!batch||b==null||b[0]!=65||b[1]!=78||b[2]!=86||b[3]!=50||
     (timedOnly&&b.length!=48)||((u32(b,8)<<32)|u32(b,12))!=nonce||NavVideoLease.serial(b)==0)return false;
  for(int i=4;i<8;i++)if(b[i]!=0)return false;
  for(int i=20;i<b.length-4;i++)if(b[i]!=0)return false;
  CRC32 c=new CRC32();c.update(b,0,b.length-4);return c.getValue()==u32(b,b.length-4);
 }
 private void clearVideo(){
  while(videoCount>0)takeVideo();
 }
 private Video takeVideo(){
  if(videoCount==0)return null;
  Video next=video[videoHead];video[videoHead]=null;videoHead=(videoHead+1)%VIDEO_LIMIT;videoCount--;return next;
 }
 private void appendVideo(Video next){
  if(batch&&!finite&&sink instanceof CoveredSink&&NavVideoLease.timed(next.bytes)&&videoCount>0){
   int tail=(videoHead+videoCount-1)%VIDEO_LIMIT;
   Video prior=video[tail];
   if(prior.bytes[4]==next.bytes[4]&&NavVideoLease.sourceAvailable(next.bytes)&&
      NavVideoLease.sameSource(prior.bytes,next.bytes)&&next.at>=prior.at&&
      next.at-prior.at<NavVideoLease.ttl(prior.bytes)){
    video[tail]=new Video(next.bytes,next.at,next.readAt,next.serial,prior.coveredFrom,prior.breakBefore);
    videoMerged=mapCount(videoMerged);
    return;
   }
  }
  if(videoCount==VIDEO_LIMIT){
   workerLastReject="video_overflow";workerRejectAt=next.readAt;
   if(!batch||finite||!(sink instanceof CoveredSink)){
    stopLocked("video_overflow",false,false);return;
   }
   clearVideo();
   invalidateProof(next.serial);
   videoResynced=mapCount(videoResynced);
   phaseWriter.request();
   next=new Video(next.bytes,next.at,next.readAt,next.serial,next.at,true);
  }
  video[(videoHead+videoCount)%VIDEO_LIMIT]=next;videoCount++;
 }
 private void stopLocked(String reason,boolean clean,boolean keepVideo){
  if(!closed){closed=true;cancelPending(reason);}
  if(clean)cleanOnClose=true;
  if(!keepVideo)clearVideo();
  notifyAll();
 }
 private synchronized boolean stopped(){return closed;}
 private synchronized Snapshot latest(){return closed?null:publication;}
 private synchronized void fail(String why){if(!closed)stopLocked(why,false,false);}

 /** The production reader never executes any output; the same boundaries are
  * callable in deterministic stand mode, with no worker threads created. */
 void readOnce(){
  trace(1,-1,0);try{
   long readAt=tracedClock(1);boolean positiveAtEntry;
   synchronized(this){
    if(closed)return;
    positiveAtEntry=seen&&(flags&1)!=0;
    if(poller==null)poller=Thread.currentThread();else if(poller!=Thread.currentThread())throw new IllegalStateException("different_poller");
    if(!readerTime(readAt))return;
    workerReadGap=diagnosticReadAt<0?-1:readAt-diagnosticReadAt;
    if(workerReadGap>maxWorkerReadGap)maxWorkerReadGap=workerReadGap;diagnosticReadAt=readAt;
    if(sessionStart<0)sessionStart=readAt;
    if(finite&&readAt-sessionStart>=maxSession){stopLocked("session_end",true,false);return;}
   }
   byte[] b=null;boolean io=false;
   trace(4,readAt,0);try{b=readStatus(status);}catch(FileNotFoundException missing){}catch(IOException failure){io=true;}
   finally{trace(5,readAt,io?-1:(b==null?0:b.length));}
   boolean end=validEnd(b);
   boolean timed=b!=null&&NavVideoLease.timed(b);
   boolean valid=NavVideoLease.validRecord(b,nonce)&&(!timedOnly||timed);
   long serial=end||valid?NavVideoLease.serial(b):0;
   long now=(valid&&serial>sequence)||end?tracedClock(3):readAt;
   long observedRecovery=-1, recoveryCandidate=0;
   if(valid&&timed&&timedOnly&&serial>sequence&&(b[4]&17)==17){
    long token=u32(b,20),anchor=NavVideoLease.observation(b);
    if(token>checkedRecoveryToken&&anchor>=lastNativeAt&&u32(b,40)>=lastEpoch&&
       NavVideoLease.validAnchor(b,anchor,now)){
     recoveryCandidate=token;observedRecovery=readRecovery(token,anchor,now);
    }
   }
   synchronized(this){
    if(closed||!readerTime(now))return;
    if(end&&serial>sequence&&(!timedOnly&&lastEpoch==0||b.length==48)){
     /* ANV2 may overwrite the final withdrawal. Discard queued positives
      * and forward only this terminal negative, under the end serial. */
     byte[] w=new byte[36];System.arraycopy(b,0,w,0,32);
     w[3]=49;w[28]=1;w[29]=(byte)244;
     CRC32 c=new CRC32();c.update(w,0,32);w32(w,32,c.getValue());
     sequence=serial;clearVideo();appendVideo(new Video(w,now,readAt,serial));
     stopLocked("batch_end",true,true);return;
    }
    rgStatusValid=false;
    if(valid&&(lastEpoch==0||timed)){
     if(serial==sequence&&seen&&flags==(b[4]&255)&&u32(b,20)==rgSourceToken&&
        (!timed||(lastNativeAt==NavVideoLease.observation(b)&&lastEpoch==u32(b,40))))rgStatusValid=true;
     if(serial<sequence){workerLastReject="old_serial";workerRejectAt=readAt;}
     if(serial>sequence){
      int advertised=NavVideoLease.ttl(b);boolean positive=(b[4]&1)!=0;
      long gap=now-observedAt,anchor=timed?NavVideoLease.observation(b):(positive?observedAt:readAt);
      long epoch=timed?u32(b,40):0,token=u32(b,20);
      boolean timedValid=!timed||NavVideoLease.validAnchor(b,anchor,now)&&
        anchor>=lastNativeAt&&epoch>=lastEpoch;
      boolean proven=timed?timedValid:!positive||(observed&&gap>=0&&gap<=advertised-100);
      sequence=serial;observedAt=readAt;observed=true;
      if(proven){
       if(recoveryCandidate==token){
        checkedRecoveryToken=token;
        if(observedRecovery>0){recoveryToken=token;recoveryAt=observedRecovery;}
       }
       if(!seen||epoch!=lastEpoch||rgSourceToken!=token){
        invalidateAuthority("source_boundary",serial);
       }else if(flags!=(b[4]&255)||(timed&&anchor-lastNativeAt>=ttl)){
        invalidateProof(serial);
       }
       parkedMap.lostSource(token);
       if(positive){
        // A new ordinary lease can follow an unrelated loss before the
        // previous withdrawal reached the client. A manual lease cannot
        // start until Java has bound and published its CLEAN ticket.
        if(withdrawalIssued&&token>withdrawalToken&&!parkedMap.bound()){
         withdrawalIssued=false;withdrawalToken=0;withdrawalType=-1;
         parkedMap.withdraw();
        }
        if(token>highestObservedToken)highestObservedToken=token;
       }
       lastEpoch=epoch;lastNativeAt=timed?anchor:-1;
       seenAt=anchor;seen=true;ttl=advertised;flags=b[4]&255;rgSourceToken=token;rgStatusValid=true;
       appendVideo(new Video(b,anchor,readAt,serial));
      }else reject(timed?"unproven_native_age":"unproven_positive",now);
     }
    }else reject(io?"status_io":"invalid_status",readAt);
    publication=new Snapshot(sequence,readAt,seenAt,rgSourceToken,ttl,flags,seen,rgStatusValid,
       !positiveAtEntry&&(!seen||(flags&1)==0),lastEpoch,sourceBoundary);
    notifyAll();
   }
  }finally{trace(18,-1,0);}
 }
 private void reject(String why,long at){
  workerLastReject=why;workerRejectAt=at;flags=0;invalidateProof(sequence);
  // A torn or temporarily unreadable slot cannot apply a MAP. A new
  // valid status will either confirm the same leg or cancel its intent.
  if(!batch||finite)cancelPending(why);
 }
 private void invalidateAuthority(String why,long serial){
  invalidateProof(serial);cancelPending(why);
 }
 private void invalidateProof(long serial){
  applied=null;sourceBoundary=serial;
 }
 private void post(Video v){
  boolean delivered=false;
  trace(6,v.at,0);try{
   delivered=sink instanceof CoveredSink?((CoveredSink)sink).offerCovered(v.bytes,v.at,v.coveredFrom,v.breakBefore):
      sink.offer(v.bytes,v.at);
  }finally{trace(7,v.at,delivered?1:0);}
  synchronized(this){
   if(closed)return;
   if(!delivered){
    if(sequence==v.serial){reject("consumer_reject",v.readAt);
     publication=new Snapshot(sequence,v.readAt,seenAt,rgSourceToken,ttl,flags,seen,false,false,lastEpoch,sourceBoundary);notifyAll();}
   }else if(finite&&!batch){
    if((v.bytes[4]&1)!=0)hadPositive=true;
    else if(hadPositive)stopLocked("source_end",true,false);
   }
  }
 }
 void postOnce(){Video v;synchronized(this){v=takeVideo();}if(v!=null)post(v);}
 private void videoLoop(){
  try{
   for(;;){
    Video v;synchronized(this){while(videoCount==0&&!closed)wait();v=takeVideo();}
    if(v==null)return;
    post(v);
   }
  }catch(InterruptedException ex){fail("video_interrupt");}catch(RuntimeException ex){fail("video_failure");}
 }
 /** -1 means there is insufficient evidence to update ready.bin. In recovery
  * a new positive observation awaiting its callback is not an HMI withdrawal. */
 private int readinessType(Snapshot s,long now){
  if(readiness==null||!s.seen||now<s.seenAt||!batch&&!s.fresh(now))return -1;
  if(batch&&!finite){
   if(!s.valid||!s.fresh(now)||(s.flags&1)==0)return -1;
   // A permanent ready0 explicitly withdraws a prior positive lease.
   // Silence during initial attach, source expiry or staged recovery leaves
   // the native waiter in control of its own deadline.
   if(s.token<=receiverReadyFloor)return 0;
   Applied proof=applied;
   if(proof==null||proof.boundary!=s.boundary||now>=proof.expires||
      !readiness.ready())return -1;
   return 3;
  }
  return readiness.ready()?3:0;
 }
 private boolean writeReadiness(Snapshot s,int type){
  if(readySequence==0xffffffffL){fail("ready_limit");return false;}
  try{writeSlot(readyFile,encodeCommand(++readySequence,s.serial,type));}
  catch(IOException failure){fail("ready_io");return false;}
  return true;
 }
 private boolean mapIsReady(Snapshot s,long now){return s.valid&&s.fresh(now)&&readinessType(s,now)==3;}
 private boolean mapStillReady(Snapshot claimed,long now,long version){
  Snapshot current=publication;
  return !closed&&pending==3&&intentVersion==version&&current!=null&&
     current.boundary==claimed.boundary&&claimed.fresh(now)&&mapIsReady(current,now);
 }
 private void publish(Snapshot s,boolean heartbeat){
  long now=tracedClock(4);int intent=-1;long serial=0,version=0;boolean pairMap=false;
  if(heartbeat&&timedOnly&&persistent()){
   Snapshot parkSource=latest();
   if(parkSource==null)return;
   long token=parkSource.valid&&parkSource.fresh(now)?parkSource.token:0;
   parkedMap.publish(token,parkSource.seenAt,clock);
   now=clock.now();
  }
  synchronized(this){
   if(closed)return;
   s=publication; // latest complete snapshot at the point of claiming a MAP
   boolean permanent=batch&&!finite;
   boolean retryWithdraw=permanent&&pending<0&&withdrawalType>=0&&withdrawalToken==s.token&&
       s.valid&&now-withdrawalAt>=250;
   if((pending>=0||retryWithdraw)&&s.fresh(now)&&(s.flags&17)==17){
    pairMap=permanent&&pending==3;
    if(!pairMap||mapIsReady(s,now)){
     intent=retryWithdraw?withdrawalType:pending;version=intentVersion;
     if(!pairMap){
      if(commandSequence==0xffffffffL){stopLocked("command_limit",false,false);return;}
      serial=++commandSequence;pending=-1;
      if(permanent){
       withdrawalIssued=true;withdrawalToken=s.token;withdrawalAt=now;withdrawalType=intent;
      }
     }
    }
   }
  }
  if(pairMap&&intent==3){
   // A prior ready0 may still be in the separate slot. Publish a current
   // ready3 before exposing MAP, even when the heartbeat is not due.
   now=clock.now();
   synchronized(this){if(!mapStillReady(s,now,version))intent=-1;}
   if(intent==3){
    if(!writeReadiness(s,3))return;
    now=clock.now();
    synchronized(this){
     if(!mapStillReady(s,now,version)){
      intent=-1;
     }else{
      if(commandSequence==0xffffffffL){stopLocked("command_limit",false,false);return;}
      serial=++commandSequence;pending=-1;
      withdrawalIssued=parkedMap.queuedFor(s.token);
      withdrawalToken=withdrawalIssued?s.token:0;withdrawalType=-1;
     }
    }
   }
  }
  if(intent>=0){
   try{
    trace(8,s.readAt,intent);try{writeSlot(command,encodeCommand(serial,s.serial,intent));}finally{trace(9,s.readAt,intent);}
    synchronized(this){if(intent==3)mapWritten=mapCount(mapWritten);mapLastWrittenType=intent;mapLastWrittenSerial=serial;mapLastWrittenReference=s.serial;}
   }catch(IOException failure){
    synchronized(this){if(intent==3){mapDropped=mapCount(mapDropped);mapLastDrop="command_io";}stopLocked("command_io",false,false);}
    return;
   }
  }
  if(!heartbeat||stopped())return;
  long outputReadAt=s.readAt;
  trace(10,outputReadAt,0);try{
   now=tracedClock(5);
   s=latest();if(s==null)return;
   int type=readinessType(s,now);
   if(type>=0&&!writeReadiness(s,type))return;
  }finally{trace(11,outputReadAt,0);}
  if(stopped())return;
  trace(12,s.readAt,0);try{publishRouteGuidance(s);}finally{trace(13,s.readAt,0);}
  if(s.quiet&&!stopped()){
   trace(19,s.readAt,0);phaseWriter.request();
  }
 }
 /** Output lane only. RG cannot grant freshness or infer RG3 from readiness. */
 private void publishRouteGuidance(Snapshot s){
   if(rgSequence==0xffffffffL){synchronized(this){stopLocked("rg_limit",true,false);}return;}
  long snapshot=readiness instanceof RouteGuidance?((RouteGuidance)readiness).routeGuidanceSnapshot():-1;
  long now=tracedClock(6);
  s=latest();if(s==null)return;
  int type=(int)(snapshot>>>32);long token=snapshot&0xffffffffL;
  boolean known=snapshot!=-1&&(type==0||type==3)&&s.valid&&s.fresh(now);
  if(token!=0&&token!=s.token)known=false;
  if(type==3&&(token==0||(s.flags&1)==0||(s.flags&8)!=0||((s.flags&16)==0&&(s.flags&6)!=6)||
     (persistent()&&!mapIsReady(s,now))))known=false;
  if(!known){type=255;token=0;}
  byte[] record=encodeCommand(++rgSequence,s.serial,type);record[2]=71;w32(record,24,token);
  CRC32 crc=new CRC32();crc.update(record,0,28);w32(record,28,crc.getValue());
  try{writeSlot(rgFile,record);}catch(IOException failure){
   synchronized(this){rgIoFailures=mapCount(rgIoFailures);}
   rgFile.delete();
  }
 }
 String phaseSnapshot(){
  return readiness instanceof Diagnostic ? phaseWithMap(((Diagnostic)readiness).phase()) : null;
 }
 void publishOnce(){Snapshot s;synchronized(this){s=publication;}if(s!=null){publish(s,true);if(s.quiet)phaseWriter.poll();}}
 public void pollOnce(){
  synchronized(this){if(worker!=null)throw new IllegalStateException("reader_running");}
  readOnce();postOnce();publishOnce();
  if(cleanOnClose)cleanSlots();
 }
 private void outputLoop(){
  Snapshot previous=null;long next=-1;
  try{for(;;){
   Snapshot s;
   synchronized(this){
    while(!closed&&(publication==null||publication==previous))wait();
    if(closed)return;
    s=publication;
   }
   long now=clock.now();
   boolean heartbeat=now>=next;
   if(heartbeat)next=now+OUTPUT_MS;
   publish(s,heartbeat);previous=s;
  }}catch(InterruptedException ex){fail("output_interrupt");}catch(RuntimeException ex){fail("output_failure");}
  finally{
   phaseWriter.finish();
   parkedMap.close();
   if(cleanOnClose)cleanSlots();else rgFile.delete();
   if(stallSession!=null)try{stallSession.finish();}catch(Throwable ignored){}
  }
 }
 private static Thread daemon(Runnable task,String name){
  Thread t=new Thread(task,name);t.setDaemon(true);return t;
 }
 public synchronized void start(){
  if(closed||worker!=null||poller!=null)throw new IllegalStateException("already_started");
  worker=daemon(this,"aidnav-ram");
  try{
   daemon(new Runnable(){public void run(){videoLoop();}},"aidnav-video-post").start();
   daemon(new Runnable(){public void run(){outputLoop();}},"aidnav-ram-publish").start();
   worker.start();
   if(readiness instanceof Diagnostic)phaseWriter.start();
  }catch(RuntimeException failure){phaseWriter.finish();stopLocked("start_failure",false,false);throw failure;}
 }
 /** Advance to the next future grid point, never burst to catch up. */
 static long nextDeadline(long due,long now){
  return now+(PERIOD_MS-(now-due)%PERIOD_MS);
 }
 public void run(){
  try{
   long due=clock.now();
   while(!stopped()){
    long now=clock.now();
    if(now<0||now>Long.MAX_VALUE-PERIOD_MS){fail("clock");break;}
    if(now<due){
     trace(14,-1,due-now);try{Thread.sleep(due-now);}finally{trace(15,-1,due-now);}
     continue;
    }
    readOnce();due=nextDeadline(due,now);
    /* If this read itself crossed its next deadline, skip missed grid points
     * rather than running a second poll immediately after the slow call. */
    now=clock.now();
    if(now>=due&&now<=Long.MAX_VALUE-PERIOD_MS)due=nextDeadline(due,now);
   }
  }catch(InterruptedException ex){fail("worker_interrupt");}catch(RuntimeException ex){fail("worker_failure");}
  finally{trace(16,-1,0);fail("worker_end");trace(17,-1,0);}
 }
 /** Nonblocking owner-loop shutdown request; no file or owner work here. */
 public synchronized void close(){if(!closed)stopLocked("close",false,false);if(worker!=null)worker.interrupt();}
}
