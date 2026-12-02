package aidnav;
import java.io.*;
/** Optional bounded observation. Never supplies protocol time or decisions.
 * Arrays are preallocated; only primitive stores and freeze use the private
 * monitor. Terminal export observes the monitor handoff, then performs I/O
 * outside that monitor. Wall-clock anomalies are observations, not GC proof.
 */
public final class NavStallTrace {
 private final Object monitor=new Object();
 private final int capacity;
 private final long[] records,incidents;
 private int count,next,incidentCount,incidentNext;
 private long total,incidentTotal,errorCount,lastError;
 private boolean frozen;
 public NavStallTrace(int capacity){
  if(capacity<1||capacity>65536)throw new IllegalArgumentException("stall_capacity");
  this.capacity=capacity;records=new long[capacity*7];incidents=new long[32*14];
 }
 /** Diagnostic wall read occurs before acquiring the ring monitor. */
 public void mark(int stage,long source,long serial,long reference,long auxiliary){
  try{commit(stage,System.currentTimeMillis(),source,serial,reference,auxiliary);}
  catch(Throwable failure){error(1);}
 }
 private void commit(int stage,long wall,long source,long serial,long reference,long auxiliary){
  synchronized(monitor){
   if(frozen)return;
   int previous=((next+capacity-1)%capacity)*7;
   long delta=total==0?0:wall-records[previous+2];
   int position=next*7;
   /* Preserve both endpoints before overwriting a capacity-one main ring. */
   boolean incident=total>0&&(delta>400||delta<0);
   int pair=incidentNext*14;
   if(incident)for(int i=0;i<7;i++)incidents[pair+i]=records[previous+i];
   records[position]=++total;records[position+1]=stage;records[position+2]=wall;
   records[position+3]=source;records[position+4]=serial;records[position+5]=reference;records[position+6]=auxiliary;
   if(incident){
    for(int i=0;i<7;i++)incidents[pair+7+i]=records[position+i];
    incidentTotal++;if(incidentCount<32)incidentCount++;incidentNext=(incidentNext+1)%32;
   }
   if(count<capacity)count++;next=(next+1)%capacity;
  }
 }
 private void error(int code){
  synchronized(monitor){if(!frozen){errorCount++;lastError=code;}}
 }
 public void freeze(){synchronized(monitor){frozen=true;}}
 /** Caller must freeze before export; no file or formatting work holds monitor. */
 public void writeTo(File destination,long nonce,int lane)throws IOException{
  boolean stable;synchronized(monitor){stable=frozen;}
  if(!stable)throw new IOException("stall_not_frozen");
  DataOutputStream out=new DataOutputStream(new FileOutputStream(destination));
  try{
   out.writeInt(0x53544c31);out.writeInt(1);out.writeInt(7);out.writeInt(112);
   out.writeLong(capacity);out.writeLong(count);out.writeLong(total);out.writeLong(total-count);out.writeLong(nonce);
   out.writeLong(32);out.writeLong(incidentCount);out.writeLong(incidentTotal);out.writeLong(incidentTotal-incidentCount);
   out.writeLong(errorCount);out.writeLong(lastError);out.writeLong(lane);
   for(int i=0;i<count;i++){int p=((next+capacity-count+i)%capacity)*7;for(int k=0;k<7;k++)out.writeLong(records[p+k]);}
   for(int i=0;i<incidentCount;i++){int p=((incidentNext+32-incidentCount+i)%32)*14;for(int k=0;k<14;k++)out.writeLong(incidents[p+k]);}
  }finally{out.close();}
 }
 /** Default off. Allocation/property failures never prevent the real session. */
 public static Session forSession(File directory,long nonce){
  try{if(!"true".equals(System.getProperty("aidnav.stallTrace")))return null;return new Session(directory,nonce);}
  catch(Throwable failure){return null;}
 }
 public static final class Session implements Runnable {
  private final File directory;private final long nonce;
  private final NavStallTrace worker=new NavStallTrace(1024),producer=new NavStallTrace(256),owner=new NavStallTrace(256),heap=new NavStallTrace(64);
  private Thread sampler;private volatile boolean stop;private boolean finished;
  private Session(File d,long n){if(d==null||n==0)throw new IllegalArgumentException("stall_session");directory=d;nonce=n;}
  public NavStallTrace worker(){return worker;} public NavStallTrace producer(){return producer;} public NavStallTrace owner(){return owner;}
  /** Separate daemon; Runtime getters never execute on heartbeat/owner threads. */
  public synchronized void startHeapSampler(){
   if(stop||finished||sampler!=null)return;
   try{sampler=new Thread(this,"aidnav-heap");sampler.setDaemon(true);sampler.start();}
   catch(Throwable failure){worker.error(2);}
  }
  public void run(){
   long sample=0;
   try{while(!stop){
    sample++;heap.mark(40,-1,sample,-1,0);
    try{
     Runtime runtime=Runtime.getRuntime();
     heap.mark(41,-1,sample,-1,0);long free=runtime.freeMemory();heap.mark(42,-1,sample,-1,free);
     heap.mark(43,-1,sample,-1,0);long total=runtime.totalMemory();heap.mark(44,-1,sample,-1,total);
     heap.mark(45,-1,sample,-1,0);long max=runtime.maxMemory();heap.mark(46,-1,sample,-1,max);
    }catch(Throwable failure){heap.error(3);heap.mark(47,-1,sample,-1,3);}
    heap.mark(48,-1,sample,-1,0);
    /* An unsolicited interrupt must not accelerate Runtime sampling. Require
     * one completed sleep; finish() sets stop before interrupting this loop. */
    boolean slept=false;while(!stop&&!slept)try{Thread.sleep(1000);slept=true;}catch(InterruptedException ignored){}
   }}catch(Throwable failure){heap.error(4);}
  }
  /** At most 100ms joining the sampler. A stuck getter cannot hold ring monitor.
   * Bounded file sizes do not impose a wall-time bound on filesystem I/O.
   */
  public synchronized void finish(){
   if(finished)return;finished=true;stop=true;
   if(sampler!=null&&sampler!=Thread.currentThread()){
    try{sampler.interrupt();sampler.join(100);}catch(InterruptedException interrupted){Thread.currentThread().interrupt();}catch(Throwable failure){heap.error(5);}
   }
   worker.freeze();producer.freeze();owner.freeze();heap.freeze();
   export(worker,"worker",1);export(producer,"producer",2);export(owner,"owner",3);export(heap,"heap",4);
  }
  private void export(NavStallTrace lane,String name,int id){
   try{lane.writeTo(new File(directory,new StringBuffer("aidnav-").append(Long.toHexString(nonce)).append("-stall-").append(name).append(".bin").toString()),nonce,id);}
   catch(Throwable failure){/* No file fallback, logging or transport callback. */}
  }
 }
}
