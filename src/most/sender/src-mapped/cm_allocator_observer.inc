/* One allocator lease, armed before its F0A. This journal belongs to the
 * real allocator mutex, never the CM mutex. A nested dispatcher callback
 * may inspect it only on the owning thread in the same allocator frame.
 * The controller takes only trylocks while it holds the CM lock. */
#include <pthread.h>
#define CMOWN_MANAGER (*(volatile const uint32_t *)(uintptr_t)0x24c814u)
#define CMOWN_APP (*(volatile const uint32_t *)(uintptr_t)0x24c274u)
#define CMOWN_WORD(p) (*(volatile const uint32_t *)(uintptr_t)(p))

struct allocation_watch {
    uint32_t manager, app, epoch, instance, word, handle, label, width;
    uint32_t pair, first, second, serial, acquired, invalid, released;
    uint32_t lock_origin, attempted, success, first_handle, second_handle, connection, f0b_seen;
    uintptr_t frame;
};
static struct allocation_watch allocation;
/* These are the only fields observed without the allocator mutex. */
static uint32_t watching_manager, allocating_thread, allocator_unstable, pending_unlocks;
static uint32_t revoked_version;
static uint32_t observed(uint32_t *p) {return __atomic_load_n(p,__ATOMIC_ACQUIRE);}
static void publish_word(uint32_t *p,uint32_t v) {__atomic_store_n(p,v,__ATOMIC_RELEASE);}

static void *allocator_mutex(uint32_t manager)
{ return (void *)(uintptr_t)(manager+0x40u); }

/* Original read-only map::find under the existing manager lock. Its end
 * iterator is manager[1]. The node contains a uint16 key at +12 and the
 * pair at +16. No map insertion, erase, or teardown is performed here. */
static uint32_t lookup_pair(uint32_t manager,uint16_t key)
{
    uint32_t node=((uint32_t(*)(uint32_t,const uint16_t *))(uintptr_t)0x1793a8u)(manager,&key);
    if(node==CMOWN_WORD(manager+4u)) return 0;
    if(!node || (node&3u) || node>UINT32_MAX-44u ||
       *(volatile const uint16_t *)(uintptr_t)(node+12u)!=key) {
        allocation.invalid=1;
        return 0;
    }
    return node+16u;
}
static int same_pair(uint32_t pair)
{
    return pair && pair==allocation.pair && CMOWN_WORD(pair)==allocation.first &&
        CMOWN_WORD(pair+4u)==allocation.second && !CMOWN_WORD(pair+12u) &&
        READ8(pair+16u)==allocation.instance && CMOWN_WORD(pair+20u)==allocation.word &&
        *(volatile const uint16_t *)(uintptr_t)(pair+24u)==allocation.handle;
}

static void allocation_begin(const volatile uint32_t *sp,uint32_t lr)
{
    if(allocation.invalid) return;
    if(lr!=0x1ea130u || sp[7]!=0x148518u || allocation.frame) {
        allocation.invalid=1;return;
    }
    uint32_t origin=sp[11];
    if(origin==0x15423cu) {
        origin=sp[15];
        if(origin==0x1774d8u) {allocation.invalid=1;return;}
    } else if(origin!=0x1774d8u) {allocation.invalid=1;return;}
    switch(origin) {
    case 0x1772bcu: case 0x1773fcu: case 0x1774d8u:
    case 0x1779b8u: case 0x177cb0u: case 0x177db4u: break;
    default: allocation.invalid=1;return;
    }
    if(allocation.acquired && !allocation.released &&
       (!same_pair(lookup_pair(allocation.manager,(uint16_t)allocation.handle)) ||
        READ8(allocation.first+0x3eu)!=allocation.first_handle ||
        READ8(allocation.second+0x3eu)!=allocation.second_handle ||
        READ8(allocation.pair+8u)!=allocation.connection ||
        READ8(allocation.first+0x41u)!=1 || READ8(allocation.second+0x41u)!=1)) {
        allocation.invalid=1;return;
    }
    allocation.lock_origin=origin;
    allocation.attempted=allocation.success=0;
    allocation.frame=(uintptr_t)sp;
}

/* The F0E producer is reached only after all three calls returned. It
 * sends even on failure. Inspect those full return words in the pinned
 * caller frame and require the original pair, then wait for map erasure
 * on the matching allocator unlock. Each deeper read follows a checked
 * caller, never a speculative stack search. */
__attribute__((noinline))
static void allocation_dispatch(void *mutex,const volatile uint32_t *sp,uint32_t lr)
{
    uint32_t tid=observed(&allocating_thread);
    if(!tid || tid!=(uint32_t)(uintptr_t)pthread_self()) return;
    if((uintptr_t)mutex!=allocation.app+0x14cu || lr!=0x1ea130u ||
       !allocation.acquired || allocation.released || allocation.invalid) return;
    uint32_t origin=allocation.lock_origin;
    /* The direct 1774d8 branch scans for network pairs and skips
     * clearing when this pair exists. It can never certify our teardown. */
    unsigned delta=origin==0x1772bcu?624u:584u;
    if((origin!=0x1772bcu && origin!=0x1773fcu &&
        origin!=0x177db4u) || allocation.frame<(uintptr_t)sp ||
       allocation.frame-(uintptr_t)sp!=delta ||
       sp[7]!=0x148518u || sp[11]!=0x15423cu || sp[15]!=0x150404u ||
       sp[93]!=0x1ac410u || sp[109]!=0x1ad2e8u || sp[125]!=0x1ab16cu ||
       sp[141]!=0x1ab2bcu || sp[153]!=0x1784f0u ||
       sp[155]!=allocation.manager || sp[135]!=allocation.pair) return;
    if(origin==0x1772bcu) {
        if(sp[161]!=0x176810u || sp[171]!=0x1772c4u) return;
    } else if(sp[161]!=(origin==0x177db4u?0x177e84u:0x177458u)) return;
    if((origin==0x1773fcu && ((sp[172]>>8)&0xffu)!=allocation.connection) ||
       allocation.attempted || sp[147]!=allocation.pair ||
       (sp[137]>>16)!=0xf0eu || !same_pair(allocation.pair) ||
       sp[158]!=allocation.first || sp[159]!=allocation.second) {
        allocation.invalid=1;return;
    }
    allocation.attempted=1;
    if(origin!=0x177db4u) publish_word(&revoked_version,allocation.serial);
    /* These are local provider outcomes, not hardware acknowledgements.
     * The stock socket destroy also clears flags on some driver failures. */
    allocation.success=!sp[148] && !sp[149] && !sp[150] && !READ8(0x24c8f2u) &&
        !READ8(allocation.first+0x41u) && READ8(allocation.first+0x3eu)==0xff &&
        !READ8(allocation.second+0x41u) && READ8(allocation.second+0x3eu)==0xff;
}

static void allocation_created(const volatile uint32_t *frame)
{
    uint32_t request=frame[12];
    if(!request) {allocation.invalid=1;return;}
    /* A failed second allocation can destroy the shared source socket. */
    if(allocation.acquired && (allocation.lock_origin==0x1779b8u?frame[14]:frame[17])==allocation.first) {allocation.invalid=1;return;}
    if(frame[13]) return;
    uint16_t key=*(volatile const uint16_t *)(uintptr_t)(request+22u);
    if(allocation.acquired && key==allocation.handle) {allocation.invalid=1;return;}
    if(allocation.lock_origin!=0x1779b8u || CMOWN_WORD(request)!=0x210db8u ||
       READ8(request+8u)!=allocation.instance || CMOWN_WORD(request+24u)!=allocation.word)
        return;
    if(allocation.acquired ||
       *(volatile const uint16_t *)(uintptr_t)(request+20u)!=4u) {
        allocation.invalid=1;return;
    }
    allocation.first=frame[14];allocation.second=frame[15];
    allocation.handle=key;
    allocation.width=*(volatile const uint16_t *)(uintptr_t)(request+16u);
    allocation.label=*(volatile const uint16_t *)(uintptr_t)(request+18u);
    allocation.pair=lookup_pair(allocation.manager,key);
    if(!allocation.first || !allocation.second || !same_pair(allocation.pair)) {
        allocation.invalid=1;return;
    }
    allocation.first_handle=READ8(allocation.first+0x3eu);
    allocation.second_handle=READ8(allocation.second+0x3eu);
    allocation.connection=READ8(allocation.pair+8u);
    if(allocation.first!=0x24c734u || allocation.first==allocation.second ||
       allocation.first_handle==0xff || allocation.second_handle==0xff ||
       allocation.connection==0xff || READ8(allocation.first+0x41u)!=1 ||
       READ8(allocation.second+0x41u)!=1 ||
       *(volatile const uint16_t *)(uintptr_t)(allocation.first+56u)!=allocation.width ||
       *(volatile const uint16_t *)(uintptr_t)(allocation.second+58u)!=allocation.label) {
        allocation.invalid=1;return;
    }
    allocation.acquired=1;
}
static void allocation_end(const volatile uint32_t *sp,uint32_t lr)
{
    publish_word(&allocating_thread,0);
    uint32_t locked=allocation.lock_origin;
    if(allocation.invalid || lr!=0x1ea2b8u || sp[7]!=0x14853cu ||
       allocation.frame!=(uintptr_t)sp) {allocation.invalid=1;return;}
    allocation.frame=0;
    uint32_t exit_site=sp[11];
    if(locked!=0x1774d8u) {
        if(exit_site!=0x154268u) {allocation.invalid=1;return;}
        exit_site=sp[15];
    }
    if(!((locked==0x1772bcu && exit_site==0x1772d0u) ||
         (locked==0x1773fcu && exit_site==0x177464u) ||
         (locked==0x1774d8u && (exit_site==0x17750cu || exit_site==0x177540u)) ||
         (locked==0x1779b8u && exit_site==0x177ac4u) ||
         (locked==0x177cb0u && exit_site==0x177d24u) ||
         (locked==0x177db4u && exit_site==0x177f10u))) {
        allocation.invalid=1;return;
    }
    if(locked==0x1779b8u || locked==0x177cb0u) allocation_created(sp+16);
    if(allocation.invalid || !allocation.acquired) return;
    uint32_t pair=lookup_pair(allocation.manager,(uint16_t)allocation.handle);
    if(locked==0x177db4u) {
        /* F0B lookup itself compares only the handle. Authenticate the
         * original request, including the instance and echoed word. */
        uint32_t request=sp[28];
        if(!request || CMOWN_WORD(request)!=0x210da0u) {allocation.invalid=1;return;}
        if(*(volatile const uint16_t *)(uintptr_t)(request+16u)==allocation.handle) {
            if(allocation.f0b_seen || sp[29] || READ8(request+8u)!=allocation.instance ||
               CMOWN_WORD(request+20u)!=allocation.word ||
               (!allocation.attempted && allocation.released!=CMOC_NATIVE_RELEASE)) {
                allocation.invalid=1;return;
            }
            allocation.f0b_seen=1;
        } else if(allocation.attempted) {allocation.invalid=1;return;}
    }
    if(allocation.attempted) {
        if(pair || !allocation.success || allocation.released || exit_site==0x177540u)
            allocation.invalid=1;
        else allocation.released=locked==0x177db4u?CMOC_RELEASE_CONFIRMED:CMOC_NATIVE_RELEASE;
    } else if(allocation.released?pair!=0:!same_pair(pair)) {
        allocation.invalid=1;
        publish_word(&revoked_version,allocation.serial);
    }
}

/* Only a pre-armed exact native manager can affect the private journal.
 * Original threads never acquire another lock here. */
static void allocation_lock(void *mutex,const uint32_t *sp,uint32_t lr,int rc)
{
    uint32_t manager=observed(&watching_manager);
    if(!manager) return;
    if(mutex==allocator_mutex(manager)) {
        if(rc || manager!=CMOWN_MANAGER) publish_word(&allocator_unstable,1);
        else {
            allocation_begin(sp,lr);
            publish_word(&allocating_thread,(uint32_t)(uintptr_t)pthread_self());
        }
    } else if(!rc && observed(&allocating_thread)) allocation_dispatch(mutex,sp,lr);
}
static int allocation_unlock(void *mutex,const uint32_t *sp,uint32_t lr)
{
    uint32_t manager=observed(&watching_manager);
    if(!manager || mutex!=allocator_mutex(manager)) return 0;
    if(manager!=CMOWN_MANAGER || !observed(&allocating_thread) ||
       observed(&allocating_thread)!=(uint32_t)(uintptr_t)pthread_self()) publish_word(&allocator_unstable,1);
    else allocation_end(sp,lr);
    return 1;
}
