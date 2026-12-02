/* Offline prototype for the exact owner image. Pointer-only publication;
 * original callback is always called exactly once, including overflow and
 * retained-hook calls after removal. No callback I/O/allocation/wait.
 * Integration must preserve errno in read/time callbacks. */
#include "rx_observer.h"
static struct rx_io io;
static unsigned original,slot;
static volatile unsigned once,owned,next,drops,calls,read_errors;
static struct rx_record records[RX_MAX];
static volatile unsigned published[RX_MAX];
static struct rx_state initial;
static void snapshot(struct rx_state*s){
 unsigned short n=0;unsigned char gate=0;s->valid=0;s->node=0;s->gate=0;
 if(io.read(0x24becc,&n,2)==0){s->node=n;s->valid|=1;}
 if(io.read(0x26dda5,&gate,1)==0){s->gate=gate;s->valid|=2;}
 if(io.read(0x24bffc,s->ops,sizeof s->ops)==0)s->valid|=4;
 if(io.read(0x24c028,s->sources,sizeof s->sources)==0)s->valid|=8;
}
static unsigned hook(unsigned descriptor){
 __sync_fetch_and_add(&calls,1u);
 unsigned char d[20];unsigned k=RX_MAX;struct rx_record*r=0;
 if(owned&&descriptor&&io.read(descriptor,d,sizeof d)==0){
  unsigned fn=(unsigned)d[8]|((unsigned)d[9]<<8);
  /* WS-046 diagnostic: on fn=0x100 the proven op-0x0c class is dropped in
   * favour of the decisive classes — the op's own Get loopback (op=1) and
   * the negative/processing replies (op=0x0a/0x0d/0x0f) that feed the
   * original defer/error dispatch.  Sender node and payload byte0 are the
   * discriminating evidence. */
  if((d[10]==0xcd&&fn==0x100&&(d[12]==1||d[12]==0x0a||d[12]==0x0d||d[12]==0x0f))||(d[10]==3&&fn==0x200&&(d[12]==6||d[12]==9||d[12]==13))){
   k=__sync_fetch_and_add(&next,1u);
   if(k<RX_MAX){
    r=&records[k];r->sequence=k+1;r->ms=io.ms();r->node=(unsigned)d[6]|((unsigned)d[7]<<8);
    r->fb=d[10];r->inst=d[11];r->fn=fn;r->op=d[12];r->length=(unsigned)d[4]|((unsigned)d[5]<<8);
    unsigned p=(unsigned)d[0]|((unsigned)d[1]<<8)|((unsigned)d[2]<<16)|((unsigned)d[3]<<24);
    unsigned n=r->length<32?r->length:32;
    for(unsigned j=0;j<32;j++)r->payload[j]=0;
    if(n&&(!p||io.read(p,r->payload,n)!=0)){r=0;__sync_fetch_and_add(&read_errors,1u);__sync_fetch_and_add(&drops,1u);}
    if(r)snapshot(&r->before);
   }else __sync_fetch_and_add(&drops,1u);
  }
 }
 unsigned result=((unsigned(*)(unsigned))original)(descriptor);
 if(r){r->result=result;snapshot(&r->after);__sync_synchronize();__sync_lock_test_and_set(&published[k],1u);}
 return result;
}
int rx_install(const struct rx_io*ops){
 unsigned table=0,fn=0;
 if(!ops||!ops->read||!ops->cas||!ops->ms)return -1;
 if(__sync_lock_test_and_set(&once,1u))return -2;
 io=*ops;
 if(io.read(0x24bfc8,&table,4)!=0||table!=0x24b990)return -3;
 if(io.read(table+8,&fn,4)!=0||fn!=0x12152c)return -4;
 slot=table+8;original=fn;snapshot(&initial);__sync_synchronize();
 if(!io.cas(slot,fn,(unsigned)hook))return -5;
 owned=1;return 0;
}
int rx_remove(void){if(!owned)return 0;if(!io.cas(slot,(unsigned)hook,original))return -1;owned=0;return 0;}
unsigned rx_count(void){unsigned n=__sync_fetch_and_add(&next,0u);return n<RX_MAX?n:RX_MAX;}
unsigned rx_dropped(void){return __sync_fetch_and_add(&drops,0u);}
int rx_get(unsigned k,struct rx_record*out){if(!out||k>=RX_MAX||!__sync_fetch_and_add(&published[k],0u))return 0;*out=records[k];return 1;}

void rx_info(struct rx_info*out){if(!out)return;out->calls=__sync_fetch_and_add(&calls,0u);out->selected=__sync_fetch_and_add(&next,0u);out->dropped=rx_dropped();out->read_errors=__sync_fetch_and_add(&read_errors,0u);out->slot=slot;out->original=original;out->initial=initial;if(io.read)snapshot(&out->current);else out->current=(struct rx_state){0};}
