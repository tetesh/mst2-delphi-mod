#include "gfx_reply.h"
int gfx_context(unsigned app,unsigned thread,uint32_t *out){if(!out||app==0||app>255||thread==0||thread>65535)return 0;*out=((uint32_t)app<<16)|thread;return 1;}
/* Per-function reply operation sets recovered from the original proxy
 * constructor registration table (helper 0x14a884, fn/r3=op):
 *   properties 0x321/0x400/0x402 (inst0): ops {12 Status, 15 Error-class}
 *   methods   0xCCE/0xCCF       (inst1): ops {9 error, 10 result, 13 ack}
 *   fblock    0x112                    : ops {13, 15}
 * A reply outside the registered set is a foreign/malformed envelope and
 * never matches a pending transaction. */
unsigned gfx_ops_for(uint16_t fn){
    switch(fn){
    case 0x321:                         return (1u<<12)|(1u<<15);
    case 0xcce: case 0xccf:             return (1u<<9)|(1u<<10)|(1u<<13);
    case 0x112:                         return (1u<<13)|(1u<<15);
    case 0xf00:                         return (1u<<12);   /* F0 register result */
    /* WS-039 PictureServer probes (fb=0xD8): A6 recovered the server reply
     * op as 0x0C (Status); Get error replies are op 15 — same {12,15} set
     * as the D6 properties. R1-4: only 0x500 (proven zero-arg contract) is
     * armed by the default probe; the other PS fns keep the narrower
     * evidence-backed set pending argument recovery. */
    case 0x11: case 0x400: case 0x402: case 0x403: case 0x404:
    case 0x405: case 0x406: case 0x500:
        return (1u<<12)|(1u<<15);
    default: return 0;
    }
}
int gfx_pending_begin(struct gfx_pending*p,unsigned app,unsigned thread,uint16_t f,uint16_t ops,uint8_t fb){
    uint32_t ctx;
    if(!p||p->active||!gfx_ops_for(f)||!ops||(ops&~gfx_ops_for(f))!=0)return 0;
    if(!gfx_context(app,thread,&ctx))return 0;
    p->context=ctx;p->function=f;p->operations=ops;p->active=1;p->fblock=fb;p->sender_handle=0;
    return 1;
}
/* Correlation = context (our SAL endpoint) + expected source app + function
 * + op set. Expected source is the app we sent to (34 production; the
 * isolated fixture stand substitutes its sink app). Node/handle are NOT
 * matcher gates — the original sends the factory-default address object
 * (node 0xFFFF, handle 0) and never resolves them from replies, so no
 * constant is correct here. Instead the session layer binds the peer
 * node/handle OBSERVED on the matched Connect ack and rejects later D6
 * replies from any other peer (gfx_client.c, NAV_FULL_IMAGE, WS-050
 * review P1). Reply node/handle are also logged for the physical record. */
int gfx_reply_matches(const struct gfx_pending*p,unsigned expected_source,
                      unsigned source,const uint8_t*b,size_t n){
    struct gfx_view v;
    if(!p||!p->active||source!=expected_source||!gfx_view(b,n,&v))return 0;
    if(v.operation>15)return 0;
    /* Expected fblock derives from the pending record: F0 management fns
     * answer on fblock 0xF0; anything else answers on the fblock the
     * pending was armed for (0xd6 Gfx default, 0xd8 PictureServer branch). */
    uint8_t efb = p->function >= 0xf00 ? 0xf0 : (p->fblock ? p->fblock : 0xd6);
    if(v.fblock != efb) return 0;
    /* Wire ctx: the owner response routes via the object's ctx field and
     * leaves the wire ctx bytes zeroed (owner-emulated F0/F00 reply) — so a
     * routed reply legitimately carries ctx==0. Replies that DO echo our ctx
     * are accepted as well; any other ctx is a foreign envelope. */
    if(v.context != p->context && v.context != 0) return 0;
    return v.function==p->function&&(p->operations&(1u<<v.operation))!=0;
}
void gfx_pending_end(struct gfx_pending*p){if(p){struct gfx_pending z={0};*p=z;}}
int gfx_method_reply_matches(const struct gfx_pending*p,const struct gfx_view*v){
    if(!p->sender_handle)return 1;
    if(v->inst!=1||v->payload_len<2)return 0;
    unsigned handle=((unsigned)v->payload[0]<<8)|v->payload[1];
    if(handle!=p->sender_handle)return 0;
    return v->operation==9?v->payload_len>=3:v->payload_len==2;
}
