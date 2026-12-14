#include "nav_native_state.h"
void nav_native_init(struct nav_native_state*s,uint64_t n,uint32_t c){s->nonce=n;s->context=c;s->sequence=s->token=s->label=s->width=s->flags=s->pending_cm=s->cm_sender=0;}
/* Caller binds the finite MAP/retire command consumer before invoking lease(). */
void nav_native_lease(struct nav_native_state*s,uint32_t t,uint16_t l,uint16_t w){
 nav_native_retire(s);if(!t||!l||w!=32)return;s->token=t;s->label=l;s->width=w;s->flags=17;
}
void nav_native_cm_begin(struct nav_native_state*s,uint16_t sender){s->flags&=~6u;s->cm_sender=sender;s->pending_cm=(s->flags&1)!=0&&sender!=0;}
int nav_native_cm(struct nav_native_state*s,unsigned source,uint32_t ctx,unsigned fb,unsigned inst,unsigned fn,unsigned op,const unsigned char*p,size_t n){
 if(!s->pending_cm||source!=34||(ctx!=s->context&&ctx!=0)||fb!=3||inst!=1||fn!=0x200||!p||n<2)return 0;
 unsigned sender=((unsigned)p[0]<<8)|p[1];if(sender!=s->cm_sender)return 0;
 // Original constructor135b14/135b2c registers body137f08 for0200/op13.
 // Final reply echoes senderHandle + CD/1:20 and D6/1:20 (8 bytes exact).
 if(op==13&&n==8&&p[2]==0xcd&&p[3]==1&&p[4]==20&&p[5]==0xd6&&p[6]==1&&p[7]==20){s->flags|=2;s->pending_cm=0;return 1;}
 if(op==9&&n>=3){s->flags&=~6u;s->pending_cm=0;return 1;}
 return 0;
}
void nav_native_map(struct nav_native_state*s,int matched){s->flags&=~4u;if(matched&&(s->flags&3)==3)s->flags|=4;}
void nav_native_retire(struct nav_native_state*s){s->token=s->label=s->width=s->flags=s->pending_cm=0;}
size_t nav_native_frame(struct nav_native_state*s,unsigned char*b,size_t n){
 if(!s->nonce||s->sequence==UINT32_MAX)return 0;
 return nav_video_encode(b,n,s->nonce,++s->sequence,s->token,s->label,s->width,500,s->flags);
}
size_t nav_native_sample_frame(struct nav_native_state*s,struct nav_native_observation*o,
 unsigned char*b,size_t n,uint64_t at){
 if(!s->nonce||s->sequence==UINT32_MAX||(o->seen&&at<o->at))return 0;
 unsigned f=s->flags;
 unsigned available=(f&1)&&!(f&8)&&((f&16)||(f&6)==6);
 uint32_t epoch=o->epoch;
 if(!o->seen||o->available!=available||at-o->at>=NAV_VIDEO_TIMED_TTL_MS||
    s->token!=o->token||s->label!=o->label||s->width!=o->width){
  if(epoch==UINT32_MAX)return 0;
  ++epoch;
 }
 size_t bytes=nav_video_encode_timed(b,n,s->nonce,s->sequence+1,s->token,s->label,s->width,f,at,epoch);
 if(bytes){
  ++s->sequence;o->epoch=epoch;o->at=at;o->token=s->token;o->label=s->label;
  o->width=s->width;o->available=available;o->seen=1;
 }
 return bytes;
}
