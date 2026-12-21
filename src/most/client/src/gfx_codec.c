#include "gfx_codec.h"
static void w16(uint8_t*p,uint16_t v){p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static uint16_t r16(const uint8_t*p){return (uint16_t)(((uint16_t)p[0]<<8)|p[1]);}
/* WS-039: F0 registration payloads are per-target-fb profiles. The D6 entry
 * is the recovered byte-exact GfxStreamSink contract (kind3, collA=4 fns,
 * collB=7 fns); the D8 entry is the PictureServer client profile recovered
 * by static analysis of the HU-side STD2Plus ClusterServices binary
 * (analysis/A6 — same envelope mechanics, different fn collections).
 * Unknown fbs refuse to build: no invented registrations. */
#define REG_PL_MAX 64u
static size_t reg_payload(uint8_t fb, uint8_t*pl){
 static const uint8_t d6[27]={0x03,0xd6,0x01,0x08,
     0x01,0x11,0x01,0x12,0x0c,0xce,0x0c,0xcf,0x0e,
     0x00,0x00,0x00,0x01,0x00,0x11,0x01,0x10,0x03,0x21,0x04,0x00,0x04,0x02};
 /* D8 PictureServer client (fb=d8 inst1), per A6 (static analysis of the
  * HU-side STD2Plus ClusterServices binary — which physical ring node hosts
  * the provider is unproven): collA = notification-capable picture fns
  * {0x400, 0x403, 0x405}; collB = system prefix {0x0,0x1,0x11,0x110}
  * + every fn the server registers {0x400..0x406, 0x500, 0x501} — the
  * merged collection is the Route demux gate for replies back to our ctx,
  * so it must cover the full registered table even though only 0x500 is
  * actually called (R1-4). */
 static const uint8_t d8[]={0x03,0xd8,0x01,0x06,
     0x04,0x00,0x04,0x03,0x04,0x05,0x18,
     0x00,0x00,0x00,0x01,0x00,0x11,0x01,0x10,
     0x04,0x00,0x04,0x02,0x04,0x03,0x04,0x04,0x04,0x05,0x04,0x06,
     0x05,0x00,0x05,0x01};
 const uint8_t*s;size_t n;
 switch(fb){case 0xd6:s=d6;n=sizeof d6;break;
            case 0xd8:s=d8;n=sizeof d8;break;
            default:return 0;}
 for(size_t i=0;i<n;i++){pl[i]=s[i];}
 return n;
}
static size_t unreg_payload(uint8_t fb, uint8_t*pl){
 if(fb!=0xd6&&fb!=0xd8)return 0;
 pl[0]=0x03;pl[1]=fb;pl[2]=0x01;return 3;
}
size_t gfx_build(uint8_t*out,size_t cap,const struct gfx_address*x,enum gfx_command cmd,const struct gfx_args*a){
 uint16_t f;uint8_t op,fb,inst;size_t n;
 uint8_t pl[REG_PL_MAX];
 if(!out||!x)return 0;
 fb=x->fblock?x->fblock:0xd6;inst=x->inst?x->inst:1;
 switch(cmd){
 case GFX_LAYER:if(!a||a->a>3)return 0;f=0x321;op=2;n=1;break;
 case GFX_SYNC_GET:f=0x400;op=1;n=0;break;
 case GFX_RATE_GET:f=0x402;op=1;n=0;break;
 case GFX_CONNECT:if(!a)return 0;f=0xcce;op=6;n=6;break;
 case GFX_DISCONNECT:if(!a)return 0;f=0xccf;op=6;n=3;break;
 case GFX_PS_CALL:if(!a||!a->b||a->b!=1)return 0;
     /* R1-4: only 0x500 PictureServerAbilities has a PROVEN complete
      * zero-argument request contract (A6). Picture Gets carry
      * {string resourceId,u8,u8} whose serialization is unproven — an
      * incomplete request is refused here, not sent. Re-admission of other
      * fns requires argument recovery + a bounded native parser fixture. */
     if(a->a!=0x500)return 0;
     f=a->a;op=a->b;n=0;break;
 /* F0 block (WS-038): registration contract —
  * register F0/F00 op2 payload {3,fb,1,cntA,A,cntB,B}; unregister
  * F0/F01 op0 payload {3,fb,1} (no reply expected for kind=3). */
 case GFX_REGISTER:f=0xf00;op=2;n=reg_payload(fb,pl);if(!n)return 0;fb=0xf0;inst=0xff;break;
 case GFX_UNREGISTER:f=0xf01;op=0;n=unreg_payload(x->fblock?x->fblock:0xd6,pl);if(!n)return 0;fb=0xf0;inst=0xff;break;
 default:return 0;
 }
 if(cap<21+n)return 0;
 /* Snapshot caller metadata before touching output, allowing address overlap. */
 struct gfx_address saved=*x;struct gfx_args av={0,0,0,0};if(a)av=*a;x=&saved;a=&av;
 for(size_t i=0;i<21+n;i++)out[i]=0;
 out[0]=21;w16(out+1,x->node);out[3]=fb;out[4]=inst;w16(out+5,f);out[7]=op;w16(out+8,(uint16_t)n);w16(out+10,x->handle);out[12]=255;
 out[13]=x->flags13;out[14]=x->flags14;out[15]=x->flags15;out[16]=(uint8_t)(x->context16>>24);out[17]=(uint8_t)(x->context16>>16);out[18]=(uint8_t)(x->context16>>8);out[19]=(uint8_t)x->context16;out[20]=x->flags20;
 if(cmd==GFX_LAYER)out[21]=(uint8_t)a->a;
 else if(cmd==GFX_REGISTER||cmd==GFX_UNREGISTER)for(size_t i=0;i<n;i++)out[21+i]=pl[i];
 else if(cmd==GFX_CONNECT||cmd==GFX_DISCONNECT){w16(out+21,a->a);out[23]=a->b;if(cmd==GFX_CONNECT){w16(out+24,a->c);out[26]=a->d;}}
 return 21+n;
}
int gfx_view(const uint8_t*p,size_t n,struct gfx_view*v){
 /* Envelope structure only: 21-byte header + plen-consistent payload.
  * fblock/inst/byte0 are NOT validated here — F0 replies (fb=0xf0, inst=0xff,
  * byte0=0x00) are legitimate envelopes; the caller's pending gate decides. */
 if(!p||!v||n<21||n>21u+65535u||n-21!=r16(p+8))return 0;
 struct gfx_view tmp={r16(p+1),r16(p+5),r16(p+10),p[7],p+21,n-21,p[3],p[4],
                      ((uint32_t)p[16]<<24)|((uint32_t)p[17]<<16)|((uint32_t)p[18]<<8)|p[19]};
 *v=tmp;return 1;
}
