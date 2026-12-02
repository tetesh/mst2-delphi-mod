/* Local CPU candidate only. Original diagnostic logger and status-to-string
 * calls are omitted. Functional dispatch, persistence, replies and guarded
 * executor/result paths are retained and tested separately. Own attempted word
 * resides inside the original function range, not an unowned data gap.
 * AP installation, cache coherence, quiescence and physical behavior remain
 * unverified. Reset only this owned attempt word as part of a defined boot
 * install; this file does not implement that loader contract.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
#define B(a) (*(volatile u8 *)(a))
#define W(a) (*(volatile u32 *)(a))
#define CALL(a,t) ((t)(a))
typedef u32 (*F0)(void);
typedef u32 (*F1)(u32);
typedef u32 (*F2)(u32,u32);
typedef u32 (*F4)(u32,u32,u32,u32);
typedef u32 (*F5)(u32,u32,u32,u32,u32);
typedef void (*Log)(u32,u32,u32,const char*,u32,const char*,...);
extern __typeof__(*(Log)0) original_80132725;
extern __typeof__(*(void(*)(u32,u32,u32,u32,void*,u32))0) original_800ed7b9;
extern __typeof__(*(F0)0) original_800e8829;
extern __typeof__(*(F1)0) original_8012b529;
extern __typeof__(*(F0)0) original_800ffdef;
extern __typeof__(*(F0)0) original_800ffd31;
extern __typeof__(*(F1)0) original_80103597;
extern __typeof__(*(F1)0) original_801035b7;
extern __typeof__(*(void(*)(void*,u32))0) original_800f87a1;
extern __typeof__(*(F2)0) original_800f85ff;
extern __typeof__(*(F0)0) original_801255b5;
extern __typeof__(*(void(*)(u32*,const u8*,u32))0) original_800f85b9;
extern __typeof__(*(void(*)(u32,void*,const void*,u32))0) original_800ccf0f;
extern __typeof__(*(void(*)(void))0) original_800a3f73;
extern __typeof__(*(void(*)(void))0) original_800a3f79;
extern __typeof__(*(F4)0) original_80103607;
extern __typeof__(*(F4)0) original_8010363f;
extern __typeof__(*(F5)0) original_801036c1;
extern __typeof__(*(F1)0) original_8008de1d;
#define LOG original_80132725
#define PREFIX ((const char*)0x800a4154u)
#define REPLY original_800ed7b9

#ifndef OMIT_EXTENSION
__attribute__((section(".attempt"))) volatile u32 attempted;
__attribute__((noinline)) static void samefull(u32 lo,u32 hi) {
    u32 p,c,rc;
    if (lo!=0x03000400u || hi!=0x38016f00u ||
        W(0x80416bc8u)!=lo || W(0x80416bccu)!=hi ||
        B(0x804167d0u)!=50u || (B(0x804167d2u)&63u)!=1u) return;
    if (original_800e8829()!=1u) return;
    p=original_8012b529(50u);
    if (!p || !(c=W(p+28u)) || B(c)!=1u) return;
    if (original_800ffdef()!=1u || original_800ffd31()!=1u ||
        B(0x8042b481u)!=1u || (B(0x80415a2au)&63u)!=3u) return;
    if(attempted) return;
    attempted=1;
    rc=original_801035b7(50u);
    if(!rc) rc=original_80103597(50u);
    original_800f87a1((void*)0x804167d0u,rc?0u:3u);
}
#endif

__attribute__((section(".entry"))) void compact_fn3(u32 function,u32 op,u32 event,const u8* payload,u16 length) {
    u8 status;
    u32 log_line, format, rc, stored_ptr, words[2]={0,0};
    u8 ack=11;
    if(event==9) original_800f85ff(50u,function);
    if(function==3) {
        if(length!=8) {
            
            return;
        }
        stored_ptr=original_801255b5();
        original_800f85b9(words,payload,8);
        
        if(words[0]!=W(stored_ptr+40u) || words[1]!=W(stored_ptr+44u)) {
            
            original_800ccf0f(22,(void*)(stored_ptr+40u),words,8);
            original_800a3f73();
            original_800a3f79();
        }
#ifndef OMIT_EXTENSION
        else samefull(words[0],words[1]);
#endif
        REPLY(6,50,3,0,&ack,1);
        return;
    }
    switch(op) {
    case 0:
        status=original_80103607(50,function,event,payload[0]);
        log_line=1027;format=0x800a4238u;break;
    case 1:
        status=original_8010363f(50,function,event,((const volatile u8 *)payload)[0]+((u32)((const volatile u8 *)payload)[1]<<8));
        log_line=1037;format=0x800a41f8u;break;
    case 3:
        status=original_801036c1(50,function,event,(u32)payload,length);
        log_line=1045;format=0x800a41b0u;break;
    default:
        return;
    }
    if(!status) return;

    
    if(op!=3u) return;
    if(B(0x8042b481u)) REPLY(5,50,function,status,&status,1);
}
