#include "nav_lease.h"
static unsigned r16(const uint8_t*p){return ((unsigned)p[0]<<8)|p[1];}
static uint32_t r32(const uint8_t*p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static void w16(uint8_t*p,unsigned n){p[0]=n>>8;p[1]=n;}
static void w32(uint8_t*p,uint32_t n){p[0]=n>>24;p[1]=n>>16;p[2]=n>>8;p[3]=n;}
static size_t frame(uint8_t*out,size_t cap,uint32_t ctx,unsigned fb,unsigned inst,
 unsigned fn,unsigned op,const uint8_t*p,size_t n){
 if(!out||cap<21+n)return 0;
 for(size_t i=0;i<21+n;i++)out[i]=0;
 out[0]=21;out[1]=out[2]=255;out[3]=fb;out[4]=inst;
 w16(out+5,fn);out[7]=op;w16(out+8,n);out[12]=255;w32(out+16,ctx);
 for(size_t i=0;i<n;i++)out[21+i]=p[i];return 21+n;
}
int nav_lease_begin(struct nav_lease*l,uint32_t token,uint32_t ctx,uint8_t instance){
 if(!l||l->state!=NAV_IDLE||!token||!ctx||instance==255)return 0;
 struct nav_lease v={0};v.state=NAV_ALLOCATING;v.token=token;v.alloc_u32=token;v.context=ctx;v.local_instance=instance;*l=v;return 1;
}
void nav_lease_timeout(struct nav_lease*l){
 if(!l)return;
 if(l->state==NAV_ALLOCATING)l->state=NAV_WAIT_LATE;
 else if(l->state==NAV_RELEASING)l->state=NAV_RELEASE_UNCERTAIN;
}
void nav_lease_set_u32(struct nav_lease*l,uint32_t u32){
 if(l&&u32)l->alloc_u32=u32;
}
size_t nav_allocate_frame(const struct nav_lease*l,uint8_t*out,size_t cap){
 if(!l||l->state!=NAV_ALLOCATING)return 0;
 uint8_t p[5]={4,0,0,0,0};w32(p+1,l->alloc_u32);
 return frame(out,cap,l->context,240,l->local_instance,0xf0a,2,p,5);
}
size_t nav_release_frame(struct nav_lease*l,uint8_t*out,size_t cap){
 if(!l||l->state!=NAV_OWNED)return 0;
 uint8_t p[6];w16(p,l->handle);w32(p+2,l->alloc_u32);
 size_t n=frame(out,cap,l->context,240,l->local_instance,0xf0b,2,p,6);
 if(n)l->state=NAV_RELEASING;return n;
}
enum nav_event nav_lease_receive(struct nav_lease*l,unsigned source,const uint8_t*b,size_t n){
 if(!l||!b||source!=34||n<21||n-21!=r16(b+8)||b[3]!=240||b[7]!=12)return NAV_IGNORE;
 uint32_t ctx=r32(b+16);if(ctx&&ctx!=l->context)return NAV_IGNORE;
 unsigned fn=r16(b+5);const uint8_t*p=b+21;
 if(fn==0xf0a&&(l->state==NAV_ALLOCATING||l->state==NAV_WAIT_LATE)){
  if(n!=33||p[1]!=4||r32(p+4)!=l->alloc_u32)return NAV_IGNORE;
  l->status=p[0];l->late=l->state==NAV_WAIT_LATE;
  if(l->status){l->state=NAV_FAILED;return NAV_ALLOC_FAILED;}
  l->handle=r16(p+2);l->label=r16(p+8);l->width=r16(p+10);l->state=NAV_OWNED;
  return l->late?NAV_LATE_ALLOCATED:NAV_ALLOCATED;
 }
 if(fn==0xf0b&&(l->state==NAV_RELEASING||l->state==NAV_RELEASE_UNCERTAIN)){
  if(n!=28||r16(p+1)!=l->handle||r32(p+3)!=l->alloc_u32)return NAV_IGNORE;
  l->status=p[0];
  if(l->status){l->state=NAV_RELEASE_UNCERTAIN;return NAV_RELEASE_FAILED;}
  l->state=NAV_IDLE;return NAV_RELEASED;
 }
 return NAV_IGNORE;
}
size_t nav_cm_frame(uint32_t ctx,uint8_t*out,size_t cap){
 static const uint8_t p[]={0,0,0xcd,1,20,0xd6,1,20};
 if(!ctx)return 0;return frame(out,cap,ctx,3,1,0x200,6,p,sizeof p);
}
