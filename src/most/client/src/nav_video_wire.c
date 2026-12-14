#include "nav_video_wire.h"
static void w32(unsigned char *b,uint32_t v){for(int i=3;i>=0;i--){b[i]=(unsigned char)v;v>>=8;}}
static void w16(unsigned char *b,unsigned v){b[0]=(unsigned char)(v>>8);b[1]=(unsigned char)v;}
static uint32_t checksum(const unsigned char *b,size_t n){
 uint32_t c=~(uint32_t)0;
 for(size_t i=0;i<n;i++){c^=b[i];for(unsigned k=0;k<8;k++)c=(c>>1)^((c&1)?UINT32_C(0xedb88320):0);}
 return ~c;
}
size_t nav_video_encode(unsigned char *out,size_t capacity,uint64_t nonce,uint32_t sequence,uint32_t lease,uint16_t label,uint16_t width,unsigned ttl,unsigned flags){
 if(!out||capacity<36||!nonce||!sequence||ttl<100||ttl>3000||(flags&~31u))return 0;
 if((flags&2)&&!(flags&1))return 0;
 if((flags&4)&&(flags&3)!=3)return 0;
 if((flags&16)&&!(flags&1))return 0;
 if((flags&8)&&!(flags&1))return 0;
 if(flags&1){if(!lease||!label||width!=32)return 0;}
 else if(lease||label||width)return 0;
 unsigned char b[36]={65,78,86,49};b[4]=(unsigned char)flags;
 for(int i=15;i>=8;i--){b[i]=(unsigned char)nonce;nonce>>=8;}
 w32(b+16,sequence);w32(b+20,lease);w16(b+24,label);w16(b+26,width);w16(b+28,ttl);w32(b+32,checksum(b,32));
 for(unsigned i=0;i<36;i++){out[i]=b[i];}
 return 36;
}
size_t nav_video_end(unsigned char *out,size_t capacity,uint64_t nonce,uint32_t sequence){
 /* ANV2 batch-end record: same frame shape as ANV1 but a different
  * record class — it is never a lease record and fails every lease
  * consumer's magic check on purpose. Only a batch-aware transport
  * treats it as the explicit end (close + slot cleanup). */
 if(!out||capacity<36||!nonce||!sequence)return 0;
 unsigned char b[36]={65,78,86,50};
 for(int i=15;i>=8;i--){b[i]=(unsigned char)nonce;nonce>>=8;}
 w32(b+16,sequence);w32(b+32,checksum(b,32));
 for(unsigned i=0;i<36;i++){out[i]=b[i];}
 return 36;
}
size_t nav_video_encode_timed(unsigned char *out,size_t capacity,uint64_t nonce,
 uint32_t serial,uint32_t token,uint16_t label,uint16_t width,unsigned flags,
 uint64_t sampled_ms,uint32_t epoch){
 if(capacity<NAV_VIDEO_TIMED_BYTES||sampled_ms>0x7fffffffffffffffULL-NAV_VIDEO_TIMED_TTL_MS||!epoch||
    !nav_video_encode(out,capacity,nonce,serial,token,label,width,NAV_VIDEO_TIMED_TTL_MS,flags))return 0;
 out[3]=51;
 w32(out+32,(uint32_t)(sampled_ms>>32));w32(out+36,(uint32_t)sampled_ms);
 w32(out+40,epoch);w32(out+44,checksum(out,44));
 return NAV_VIDEO_TIMED_BYTES;
}
size_t nav_video_end_timed(unsigned char *out,size_t capacity,uint64_t nonce,uint32_t sequence){
 if(capacity<NAV_VIDEO_TIMED_BYTES||!nav_video_end(out,capacity,nonce,sequence))return 0;
 for(unsigned i=32;i<44;i++)out[i]=0;
 w32(out+44,checksum(out,44));
 return NAV_VIDEO_TIMED_BYTES;
}
