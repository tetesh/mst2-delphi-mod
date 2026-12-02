#include "source_reply.h"
/* One packet into `out` using the recovered envelope contract: marker21,
 * dest = `node`, routing bytes14/15 = `routing`, context = local SAL
 * identity, serial supplied by caller. Returns 0 when cap is short. */
static size_t env_write(uint8_t*out,size_t cap,uint16_t node,uint8_t fb,
 uint8_t inst,uint16_t fn,uint8_t op,const uint8_t*routing,
 uint32_t ctx,uint8_t serial,const uint8_t*p,size_t z){
 uint8_t b[34]={21,0,0,0,0,0,0,0,0,0,0,0,255,0,0,0,0,0,0,0,0};
 if(cap<21+z||z>sizeof b-21)return 0;
 b[1]=node>>8;b[2]=node&0xff;b[3]=fb;b[4]=inst;b[5]=fn>>8;b[6]=fn&0xff;
 b[7]=op;b[8]=z>>8;b[9]=z;
 b[14]=routing[0];b[15]=routing[1];
 b[16]=ctx>>24;b[17]=ctx>>16;b[18]=ctx>>8;b[19]=ctx;b[20]=serial;
 for(size_t i=0;i<z;i++)b[21+i]=p[i];
 for(size_t i=0;i<21+z;i++)out[i]=b[i];
 return 21+z;
}
/* F0 function-status publish (original impl fn0f0a/0f0b): the same
 * 21-byte envelope with dest ffff, fb f0 inst ff, op2, routing/ctx/serial
 * all zero — payload starts at byte 21 (fixture goldens). */
static size_t env_f0(uint8_t*out,size_t cap,uint16_t fn,const uint8_t*p,size_t z){
 static const uint8_t rt0[2]={0,0};
 return env_write(out,cap,0xffff,0xf0,0xff,fn,2,rt0,0,0,p,z);
}
void source_ctrl_init(struct source_ctrl*c){
 uint8_t*b=(uint8_t*)c;for(size_t i=0;i<sizeof *c;i++)b[i]=0;
}
void source_caps_set(struct source_ctrl*c,uint8_t mask){
 c->caps_mask=mask;c->caps_valid=1;
}
/* The four function-status broadcasts appended to every CapGet reply —
 * fixture-captured order 0211/0218/0215/0210, op12, dest ffff, serial 0,
 * stock zeroed records (6,3,6,6 bytes). */
static unsigned capget_bcasts(uint32_t ctx,uint8_t*outs,size_t cap,
 size_t used,size_t lens[SOURCE_REPLY_MAX],unsigned k){
 static const uint8_t z6[6]={0},z3[3]={0};
 static const struct{uint16_t fn;const uint8_t*p;size_t z;}bc[4]={
  {0x211,z6,6},{0x218,z3,3},{0x215,z6,6},{0x210,z6,6}};
 static const uint8_t rt0[2]={0,0};
 for(unsigned i=0;i<4;i++){
  size_t z=env_write(outs+used,cap-used,0xffff,0xcd,1,bc[i].fn,12,rt0,ctx,0,bc[i].p,bc[i].z);
  if(!z)break;lens[k++]=z;used+=z;
 }
 return k;
}
static int live_socket(const struct source_ctrl*c){
 return c->live.owned&&c->live.width==32&&c->live.label!=0;
}
static size_t alloc_ack(uint8_t*out,size_t cap,const struct source_ctrl*c,
 uint16_t node,const uint8_t*route,uint16_t hndl,uint32_t ctx,uint8_t serial){
 uint8_t p[7]={hndl>>8,hndl&0xff,20,0,(uint8_t)c->live.width,
              (uint8_t)(c->live.label>>8),(uint8_t)c->live.label};
 return env_write(out,cap,node,0xcd,1,0x101,13,route,ctx,serial,p,7);
}
unsigned source_reply_burst(struct source_ctrl*c,uint32_t ctx,uint8_t serial,
 const uint8_t*r,size_t n,uint8_t*outs,size_t cap,size_t lens[SOURCE_REPLY_MAX]){
 if(!lens)return 0;
 unsigned k=0;size_t used=0;
 if(!c||!ctx||!r||!outs||n<21||(r[0]!=0&&r[0]!=21)||r[3]!=0xcd||r[4]!=1)
  return 0;
 size_t pn=((size_t)r[8]<<8)|r[9];
 if(pn!=n-21)return 0;
 unsigned fn=((unsigned)r[5]<<8)|r[6],op=r[7];
 uint16_t node=((uint16_t)r[1]<<8)|r[2];
 const uint8_t*routing=r+14;
 if(fn==0x301&&op==1){
  /* Capabilities_Get (impl 0x11a3a8): impl+99 valid -> positive branch
   * op12 carrying the impl+98 mask; otherwise negative op15 {0x41}. */
  uint8_t p[1]={c->caps_valid?c->caps_mask:(uint8_t)0x41};
  size_t z=env_write(outs,cap,node,0xcd,1,0x301,
                   c->caps_valid?12:15,routing,ctx,serial,p,1);
  if(!z)return 0;lens[k++]=z;used+=z;
  return capget_bcasts(ctx,outs,cap,used,lens,k);
 }
 if(fn==0x300&&op==1){
  /* Wire Capabilities_Set is get-shaped in the original (handlers
   * 0x1463f0/0x147020 dispatch to read-only impl slots; the real setter
   * 0x11907c sits at impl_vt+0xbc unreachable on the wire). Cold state
   * -> negative op15 {0x41} echoing fn 0300, single packet. Never emit
   * a fabricated positive here. */
  uint8_t p[1]={0x41};
  size_t z=env_write(outs,cap,node,0xcd,1,0x300,15,routing,ctx,serial,p,1);
  if(z)lens[k++]=z;return k;
 }
 if(op!=1&&!(op==6&&(fn==0x101||fn==0x102)))return 0;
 if(fn==0x100&&op==1&&pn==1){
  uint8_t p[13],o=12;size_t z=source_info_payload(&c->live,r[21],p,sizeof p,&o);
  if(!z)return 0;
  z=env_write(outs,cap,node,0xcd,1,0x100,o,routing,ctx,serial,p,z);
  if(z){lens[k++]=z;}return k;
 }
 if(fn==0x116&&op==1&&pn==0){
  uint8_t p[3];size_t z=source_stream_info_payload(p,sizeof p);
  if(!z)return 0;
  z=env_write(outs,cap,node,0xcd,1,0x116,12,routing,ctx,serial,p,z);
  if(z){lens[k++]=z;}return k;
 }
 if((fn==0x101||fn==0x102)&&op==6&&pn==3){
  uint16_t hndl=((uint16_t)r[21]<<8)|r[22];
  if(r[23]!=20){ /* request-time error {hndl,0x07} — fixture golden */
   uint8_t p[3]={r[21],r[22],0x07};
   size_t z=env_write(outs,cap,node,0xcd,1,fn,9,routing,ctx,serial,p,3);
   if(z)lens[k++]=z;return k;
  }
  if(c->closing&&(fn==0x101||c->pend==SRC_PEND_DEALLOC)){
   if(fn==0x102&&c->pend_node==node&&c->pend_hndl==hndl&&
      c->pend_route[0]==routing[0]&&c->pend_route[1]==routing[1]){
    c->release_req=1;
    return 0; /* Identical retry shares the pending completion. */
   }
   uint8_t p[3]={r[21],r[22],0x41};
   size_t z=env_write(outs,cap,node,0xcd,1,fn,9,routing,ctx,serial,p,3);
   if(z)lens[k++]=z;
   return k;
  }
  if(fn==0x101){
   /* This finite client preallocates its lease before BuildConnection.
    * The peer's CD Allocate therefore binds to that confirmed lease.
    * A second F0A can fail and destroy the shared source of the first
    * active pair; do not start another owner operation for a live lease.
    * With no live lease retain the original deferred allocation path. */
   if(live_socket(c)){
    size_t z=alloc_ack(outs,cap,c,node,routing,hndl,ctx,serial);
    if(z)lens[k++]=z;
    return k;
   }
   uint8_t p[5]={4,0,0,0,20};
   size_t z=env_f0(outs,cap,0xf0a,p,5);
   if(!z)return 0;lens[k++]=z;used+=z;
   if(c->pend!=SRC_PEND_NONE)c->pend_replaced++;
   c->pend=SRC_PEND_ALLOC;c->alloc_failed=0;
   c->pend_node=node;c->pend_hndl=hndl;
   c->pend_route[0]=routing[0];c->pend_route[1]=routing[1];
   return k;
  }
  /* Deallocate: publish fn0f0b {currentHandle,0000,0014} and mark the
   * release required. The Ack is emitted ONLY after the caller reports
   * the real lease outcome via release_done — a submitted release frame
   * is not a completed release. */
  uint8_t p[6]={c->handle>>8,c->handle&0xff,0,0,0,20};
  size_t z=env_f0(outs,cap,0xf0b,p,6);
  if(!z)return 0;lens[k++]=z;
  if(c->pend!=SRC_PEND_NONE)c->pend_replaced++;
  c->pend=SRC_PEND_DEALLOC;c->release_req=1;
  c->release_done=SRC_RELEASE_PENDING;
  c->pend_node=node;c->pend_hndl=hndl;
  c->pend_route[0]=routing[0];c->pend_route[1]=routing[1];
  return k;
 }
 return 0;
}
unsigned source_flush_pending(struct source_ctrl*c,uint32_t ctx,uint8_t serial,
 uint8_t*outs,size_t cap,size_t lens[SOURCE_REPLY_MAX]){
 if(!lens||!c||!outs)return 0;
 /* Completion failure (AllocateResult/DeallocateResult result!=0):
  * op09 {hndl,0x41} — distinct from the request-time 0x07. */
 if(c->pend==SRC_PEND_ALLOC&&c->alloc_failed){
  uint8_t p[3]={c->pend_hndl>>8,c->pend_hndl&0xff,0x41};
  size_t z=env_write(outs,cap,c->pend_node,0xcd,1,0x101,9,
                     c->pend_route,ctx,serial,p,3);
  if(z){c->pend=SRC_PEND_NONE;lens[0]=z;return 1;}
  return 0;
 }
 if(c->pend==SRC_PEND_DEALLOC&&c->release_done==SRC_RELEASE_FAILED){
  uint8_t p[3]={c->pend_hndl>>8,c->pend_hndl&0xff,0x41};
  size_t z=env_write(outs,cap,c->pend_node,0xcd,1,0x102,9,
                     c->pend_route,ctx,serial,p,3);
  if(z){c->pend=SRC_PEND_NONE;lens[0]=z;return 1;}
  return 0;
 }
 if(c->pend==SRC_PEND_ALLOC&&live_socket(c)){
  size_t z=alloc_ack(outs,cap,c,c->pend_node,c->pend_route,c->pend_hndl,ctx,serial);
  if(z){c->pend=SRC_PEND_NONE;lens[0]=z;return 1;}
 }
 if(c->pend==SRC_PEND_DEALLOC&&c->release_done==SRC_RELEASE_DONE){
  uint8_t p[3]={c->pend_hndl>>8,c->pend_hndl&0xff,20};
  size_t z=env_write(outs,cap,c->pend_node,0xcd,1,0x102,13,
                     c->pend_route,ctx,serial,p,3);
  if(z){c->pend=SRC_PEND_NONE;lens[0]=z;return 1;}
 }
 return 0;
}
size_t source_reply(struct source_ctrl*c,uint32_t ctx,uint8_t serial,
 const uint8_t*r,size_t n,uint8_t*out,size_t cap){
 size_t lens[SOURCE_REPLY_MAX];
 if(source_reply_burst(c,ctx,serial,r,n,out,cap,lens)!=1)return 0;
 return lens[0];
}
