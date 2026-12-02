/* Data-pointer-only observer. No I/O/allocation/wait in callbacks.
 * App dispatch and NS configured filter are OBSERVED ENTRY boundaries;
 * neither is interpreted as wire delivery. Static forwarding state is never
 * cleared/freed after publication, including after owned restoration. */
#include "egress_observer.h"
#if AIDNAV_ROUTE_DIAGNOSTICS
#include "route_observer.h"
#endif
static struct eg_io io;
static unsigned long app,orig_appvt,appfn,appshadow,ns_slot,nsfn;
static volatile unsigned app_owned,ns_owned,once,next,drops;
static struct eg_record records[EG_MAX];
static volatile unsigned published[EG_MAX];
static int rd(unsigned long a,unsigned long*v){return io.read(a,v,sizeof *v)==0;}
static int text(unsigned long a){return a>=0x100000ul&&a<0x244984ul;}
static int rw(unsigned long a){return a>=0x245984ul&&a<=0x26e000ul-sizeof(unsigned long);}
static unsigned be16(const unsigned char*p){return ((unsigned)p[0]<<8)|p[1];}
/* WS-046 diagnostic selection. stage1 = app-dispatch boundary (inbound
 * deliveries): keep the op's own Get plus any negative/processing replies
 * on fn=0x100; the proven 0x0c replies stay recorded only at stage2
 * (configured-filter send seam) where they prove egress happened. fb=3
 * requester traffic is unchanged on both stages. */
static int eg_select(unsigned stage,unsigned fb,unsigned fn,unsigned op){
 if(fb==3&&fn==0x200&&(op==6||op==9||op==13||op==0x0a))return 1;
 if(fb==0xcd&&fn==0x100){
  if(stage==1)return op==1||op==0x0a||op==0x0d||op==0x0f;
  return op==1||op==0x0a||op==0x0c||op==0x0d||op==0x0f;
 }
 return 0;
}
/* WS-046: bounded CM op-table snapshots around claimed send-seam events —
 * evidence for "Get/ProcessingAck send entry/exit with CM snapshot".
 * Reads use io.mem (direct mapped, no file I/O in callback) — never the
 * worker/install io.read adapter. Each half carries a validity flag; a
 * pair with either half failed is rejected (never published), and the
 * rejection is counted. Published snapshots always have bv==av==1.
 * Two budgets keep repeated ProcessingAck interims from starving the
 * decisive Get/negative/first-failure evidence; overflow is counted. */
static volatile unsigned cm_next_gen,cm_next_ack,cm_dropped,cm_err;
static volatile unsigned cm_published[EG_CM_MAX];
static struct cm_snap cm_snaps[EG_CM_MAX];
static unsigned cm_claim(unsigned seq,unsigned isack){
 volatile unsigned*ctr=isack?&cm_next_ack:&cm_next_gen;
 unsigned i=__sync_fetch_and_add(ctr,1u),cap=isack?EG_CM_ACK:EG_CM_GEN;
 if(i>=cap){__sync_fetch_and_add(&cm_dropped,1u);return EG_CM_MAX;}
 unsigned k=isack?EG_CM_GEN+i:i;
 cm_snaps[k].seq=seq;cm_snaps[k].ms=io.ms();
 cm_snaps[k].bv=io.mem(0x24bffcul,cm_snaps[k].before,42)==0;
 if(!cm_snaps[k].bv){cm_snaps[k].before[0]=0xff;__sync_fetch_and_add(&cm_err,1u);}
 return k;
}
static void cm_take(unsigned k){
 cm_snaps[k].av=io.mem(0x24bffcul,cm_snaps[k].after,42)==0;
 if(!cm_snaps[k].av){cm_snaps[k].after[0]=0xff;__sync_fetch_and_add(&cm_err,1u);}
}
static struct eg_record *claim(unsigned stage,unsigned link,unsigned fb,unsigned inst,unsigned fn,unsigned op,unsigned node,unsigned identity,const unsigned char*p,unsigned n,unsigned*idx){
 if(!eg_select(stage,fb,fn,op))return 0;
 unsigned k=__sync_fetch_and_add(&next,1u);if(k>=EG_MAX){__sync_fetch_and_add(&drops,1u);return 0;}
 struct eg_record*r=&records[k];r->sequence=k+1;r->ms=io.ms();r->stage=stage;r->link=link;r->fb=fb;r->inst=inst;r->fn=fn;r->op=op;r->length=n;r->result=0;r->node=node;r->identity=identity;
 for(unsigned j=0;j<32;j++)r->payload[j]=j<n?p[j]:0;
 *idx=k;return r;
}
static void commit(unsigned k){__sync_synchronize();__sync_lock_test_and_set(&published[k],1u);}
static void app_hook(unsigned long self,unsigned long link,unsigned long message){
 unsigned k=0;struct eg_record*r=0;
#if AIDNAV_ROUTE_DIAGNOSTICS
 unsigned route_slot=RO_MAX;
#endif
 /* Original app callback receives the live MostMessage owned by this call.
  * Read its header before forwarding, which may destroy the message. */
 if(message){const unsigned long*m=(const unsigned long*)message;const unsigned char*p=(const unsigned char*)m[3];unsigned n=(unsigned)(m[2]&0xffffu);
  if(p&&n>=21){unsigned plen=be16(p+8);if(plen==n-21){
#if AIDNAV_ROUTE_DIAGNOSTICS
   if(p[3]==0xd6u&&ro_selected(p[3],be16(p+5),p[7]))route_slot=ro_begin(1,io.ms(),be16(p+1),p[3],p[4],be16(p+5),p[7],((unsigned)p[16]<<24)|((unsigned)p[17]<<16)|((unsigned)p[18]<<8)|p[19],p+21,plen);
#endif
   r=claim(1,(unsigned)link,p[3],p[4],be16(p+5),p[7],be16(p+1),((unsigned)p[16]<<24)|((unsigned)p[17]<<16)|((unsigned)p[18]<<8)|p[19],p+21,plen,&k);}}}
 if(r)commit(k); /* complete entry before original can enqueue/destroy */
#if AIDNAV_ROUTE_DIAGNOSTICS
 ro_finish(route_slot,0); /* entry observation, not the app's return */
#endif
 ((void(*)(unsigned long,unsigned long,unsigned long))appfn)(self,link,message);
}
static unsigned ns_hook(unsigned long descriptor){
 unsigned k=0,c=EG_CM_MAX;struct eg_record*r=0;
#if AIDNAV_ROUTE_DIAGNOSTICS
 unsigned route_slot=RO_MAX;
#endif
 if(descriptor){const unsigned char*d=(const unsigned char*)descriptor;
  const unsigned char*p=*(const unsigned char*const*)d;
  unsigned n=*(const unsigned short*)(d+4),fn=*(const unsigned short*)(d+8);
  if(p&&n<=1048){
#if AIDNAV_ROUTE_DIAGNOSTICS
   if(d[10]==0xd6u&&ro_selected(d[10],fn,d[12]))route_slot=ro_begin(2,io.ms(),*(const unsigned short*)(d+6),d[10],d[11],fn,d[12],(unsigned)d[13]|((unsigned)d[14]<<8)|((unsigned)d[15]<<16)|((unsigned)d[16]<<24),p,n);
#endif
   r=claim(2,0,d[10],d[11],fn,d[12],*(const unsigned short*)(d+6),(unsigned)d[13]|((unsigned)d[14]<<8)|((unsigned)d[15]<<16)|((unsigned)d[16]<<24),p,n,&k);}}
 if(r&&((r->fn==0x100&&r->op!=0x0c)||(r->fn==0x200&&r->op==0x0a)))c=cm_claim(r->sequence,r->fn==0x200);
 unsigned result=nsfn?((unsigned(*)(unsigned long))nsfn)(descriptor):0u;
#if AIDNAV_ROUTE_DIAGNOSTICS
 ro_finish(route_slot,result); /* captured bytes survive original destruction */
#endif
 if(r){r->result=result;
  /* Reject the pair when either half failed: an invalid snapshot is
   * never published as evidence. Rejection is visibly counted via
   * cm_dropped; per-half failures via cm_err; bv/av stay 0 on the
   * unpublished slot so consumers can never read raw bytes as state. */
  if(c!=EG_CM_MAX){cm_take(c);
   if(cm_snaps[c].bv&&cm_snaps[c].av){__sync_synchronize();__sync_lock_test_and_set(&cm_published[c],1u);}
   else __sync_fetch_and_add(&cm_dropped,1u);}
  commit(k);}return result;
}
int eg_install(const struct eg_io*ops){
 unsigned long v,table;
 if(!ops||!ops->read||!ops->cas||!ops->ms||!ops->mem)return -1;
 if(__sync_lock_test_and_set(&once,1u))return -2;
 io=*ops;
 if(!rd(0x24c274ul,&app)||!app||(app&3ul)||!rd(app,&orig_appvt)||orig_appvt!=0x20d030ul||!rd(orig_appvt,&appfn)||appfn!=0x147c94ul)return -3;
 /* NS callback table may still be absent or not writable. Refuse safely;
  * never patch text, never clone an unknown-sized callback table. */
 if(!rd(0x24bfc8ul,&table)||(table&3ul)||!rw(table)||!rw(table+4)||!rd(table+4,&nsfn)||(nsfn&&!text(nsfn)))return -4;
 /* Validate the callback-time mapped reader covers the pinned CM ops
  * table endpoints (install context — a refusal here is honest, silent
  * bad reads later are not). */
 {unsigned char probe;
  if(io.mem(0x24bffcul,&probe,1)!=0||io.mem(0x24c025ul,&probe,1)!=0)return -7;}
 ns_slot=table+4;appshadow=(unsigned long)app_hook;
 /* Publish immutable forwarding state before either pointer is visible. */
 __sync_synchronize();
 if(!io.cas(ns_slot,nsfn,(unsigned long)ns_hook))return -5;
 ns_owned=1;
 if(!io.cas(app,orig_appvt,(unsigned long)&appshadow)){
  if(io.cas(ns_slot,(unsigned long)ns_hook,nsfn))ns_owned=0;
  return -6;
 }
 app_owned=1;return 0;
}
int eg_remove(void){int rc=0;
 if(app_owned){if(io.cas(app,(unsigned long)&appshadow,orig_appvt))app_owned=0;else rc|=1;}
 if(ns_owned){if(io.cas(ns_slot,(unsigned long)ns_hook,nsfn))ns_owned=0;else rc|=2;}
 return rc;
}
unsigned eg_count(void){unsigned n=__sync_fetch_and_add(&next,0u);return n<EG_MAX?n:EG_MAX;}
unsigned eg_dropped(void){return __sync_fetch_and_add(&drops,0u);}
int eg_get(unsigned k,struct eg_record*out){if(!out||k>=EG_MAX||!__sync_fetch_and_add(&published[k],0u))return 0;*out=records[k];return 1;}
unsigned eg_cm_count(void){unsigned a=__sync_fetch_and_add(&cm_next_ack,0u),g=__sync_fetch_and_add(&cm_next_gen,0u);return (a<EG_CM_ACK?a:EG_CM_ACK)+(g<EG_CM_GEN?g:EG_CM_GEN);}
unsigned eg_cm_dropped(void){return __sync_fetch_and_add(&cm_dropped,0u);}
unsigned eg_cm_err(void){return __sync_fetch_and_add(&cm_err,0u);}
/* Dense enumeration for consumers: index < used general claims maps to
 * slots 0..EG_CM_GEN-1; the following indices map into the ack region at
 * EG_CM_GEN+i. Without this remap a linear 0..count-1 scan misses every
 * ack snapshot. */
int eg_cm_get(unsigned k,struct cm_snap*out){
 if(!out)return 0;
 unsigned g=__sync_fetch_and_add(&cm_next_gen,0u);if(g>EG_CM_GEN)g=EG_CM_GEN;
 unsigned a=__sync_fetch_and_add(&cm_next_ack,0u);if(a>EG_CM_ACK)a=EG_CM_ACK;
 unsigned i;
 if(k<g)i=k;else if(k<g+a)i=EG_CM_GEN+(k-g);else return 0;
 if(!__sync_fetch_and_add(&cm_published[i],0u))return 0;
 *out=cm_snaps[i];return 1;
}
