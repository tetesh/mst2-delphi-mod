/* Exact-image in-process CM observer. Only the two writable import slots are
 * redirected; native text, CM timers, readiness and integrity policy stay stock.
 * The CM and allocator journals each follow their original native mutex. */
#include "cm_owner_native.h"
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);

typedef int (*mutex_fn)(void *);
#define CM_BASE 0x24bffcu
#define CM_MUTEX ((void *)(uintptr_t)0x24cae8u)
#define GOT_LOCK ((volatile uint32_t *)(uintptr_t)0x245bdcu)
#define GOT_UNLOCK ((volatile uint32_t *)(uintptr_t)0x245da4u)
#define SOURCES 44u
#define SINKS 124u
#define READ8(a) (*(volatile const unsigned char *)(uintptr_t)(a))
#define FIELD(r,n) ((r)->field[CMOC_F_##n])

struct cmown_pin { uint32_t address, bytes, crc; };
#include "cm_owner_pins.h"
struct native_message {
    unsigned char *payload;
    uint16_t length, node, function;
    uint8_t fblock, instance, operation, routing;
    unsigned char extra[46];
};
_Static_assert(sizeof(void *)==4u, "native Most ABI requires 32-bit pointers");
_Static_assert(offsetof(struct native_message,length)==4u, "native length ABI");
_Static_assert(offsetof(struct native_message,node)==6u, "native node ABI");
_Static_assert(offsetof(struct native_message,function)==8u, "native FID ABI");
_Static_assert(offsetof(struct native_message,operation)==12u, "native op ABI");

struct removal {
    uint32_t serial, epoch, incarnation;
    uint16_t requester, tag;
    uint8_t slot, source, sink, done, ack_applied, invalid, retained_link;
    unsigned char key[8];
};
struct native_owner {
    mutex_fn lock, unlock, trylock;
    void *registry_held;
    struct cmown_diag_io diag;
    struct cmoc_record identity;
    unsigned char last[CMOWN_STATE_BYTES], before[CMOWN_STATE_BYTES];
    struct removal events[10];
    uint32_t incarnation[10], epoch, serial, origin;
    uint32_t installed, enabled, scope, bound, error, source, sink;
    uint32_t event, source_retired, released, local_slot;
    uint32_t registration_slots, watch_version, watch_epoch, reset_serial, reset_seen, reset_finished;
    struct cmoc_record watched;
    unsigned char reset_source[8], reset_sink[4];
    uint32_t old_source_index, old_sink_index;
    unsigned config_length, config_original_length, config_caller;
    unsigned char config_payload[256];
};
static struct native_owner owner;
#include "cm_allocator_observer.inc"

static uint16_t le16(const unsigned char *p)
{ return (uint16_t)((unsigned)p[0] | (unsigned)p[1]<<8); }
static void snapshot(unsigned char *out)
{ for(unsigned i=0;i<CMOWN_STATE_BYTES;i++) out[i]=READ8(CM_BASE+i); }
static unsigned char *src(unsigned char *p,unsigned n) { return p+SOURCES+n*8; }
static unsigned char *sink(unsigned char *p,unsigned n) { return p+SINKS+n*4; }
static int active(const unsigned char *p,unsigned slot) { return (p[slot*14+10]&0x3f)!=0; }
static int all_idle(const unsigned char *p)
{ for(unsigned i=0;i<3;i++) if(active(p,i)) return 0; return 1; }
static int no_links(const unsigned char *p,unsigned source)
{ for(unsigned i=0;i<20;i++) if(p[SINKS+i*4+3]==source) return 0; return 1; }
static int old_source(const unsigned char *p,const struct cmoc_record *id)
{
    return p[4]==0xcd && p[5]==1 && p[6]==20 &&
        le16(p)==FIELD(id,WIDTH) && le16(p+2)==FIELD(id,LABEL);
}
static int linked_d6(const unsigned char *p,unsigned source)
{ return p[0]==0xd6 && p[1]==1 && p[2]==20 && p[3]==source; }
static int cleared_source(const unsigned char *p)
{ return !p[4] && p[7]==0xff && !le16(p) && le16(p+2)==0xffff; }
static void fault(unsigned error)
{ if(!owner.error) owner.error=error; }
static int bump(uint32_t *value)
{ if(*value==UINT32_MAX) {fault(CMOC_ERROR_EXHAUSTED);return 0;} ++*value;return 1; }
static uint32_t checksum(uint32_t a,uint32_t n)
{
    uint32_t c=UINT32_MAX;
    for(uint32_t i=0;i<n;i++) {
        c^=READ8(a+i);
        for(unsigned j=0;j<8;j++) c=(c>>1)^((0u-(c&1u))&UINT32_C(0xedb88320));
    }
    return ~c;
}
static int pins_valid(void)
{
    for(unsigned i=0;i<sizeof cmown_pins/sizeof cmown_pins[0];i++)
        if(checksum(cmown_pins[i].address,cmown_pins[i].bytes)!=cmown_pins[i].crc) return 0;
    return 1;
}
/* F00 stores the envelope's context as the local kind-0 target (+12).
 * Registry guard 154210(object+58) locks object+5c. Try only: CM and
 * registry must never wait in reverse order. Retain the successful lock
 * through the CM mutation, not just through the membership snapshot. */
static enum cmown_result try_mutex(mutex_fn trylock, void *mutex)
{
    int rc=trylock(mutex);
    return !rc ? CMOWN_DONE : rc==EBUSY ? CMOWN_BUSY : CMOWN_REFUSED;
}
static enum cmown_result registry_lock(void)
{
    uint32_t app=*(volatile const uint32_t *)(uintptr_t)0x24c274u;
    if(!app || (app&3u) || app>UINT32_MAX-0x160u) return -1;
    uint32_t dispatcher=app+0xf0u;
    if(*(volatile const uint32_t *)(uintptr_t)dispatcher!=0x20e4e0u) return -1;
    void *mutex=(void *)(uintptr_t)(dispatcher+0x5cu);
    enum cmown_result result=try_mutex(owner.trylock,mutex);
    if(result==CMOWN_DONE) owner.registry_held=mutex;
    return result;
}
static enum cmown_result registration(const struct cmoc_record *id)
{
    int locked=registry_lock();
    if(locked!=1) return locked;
    uint32_t dispatcher=CMOWN_APP+0xf0u;
    uint32_t begin=*(volatile const uint32_t *)(uintptr_t)(dispatcher+8u);
    uint32_t end=*(volatile const uint32_t *)(uintptr_t)(dispatcher+12u);
    if((begin&3u) || end<begin || (end-begin)%68u || (end-begin)/68u>1024u ||
       (end!=begin && !begin)) return -1;
    unsigned matches=0;
    for(uint32_t p=begin;p<end;p+=68u) {
        if(*(volatile const uint32_t *)(uintptr_t)p==0u && READ8(p+4u)==0xcdu &&
           READ8(p+5u)==1u && *(volatile const uint32_t *)(uintptr_t)(p+8u)==1u) {
            if(*(volatile const uint32_t *)(uintptr_t)(p+12u)!=FIELD(id,CONTEXT) ||
               READ8(p+16u)!=1u) return -1;
            ++matches;
        }
    }
    return matches==1u?1:-1;
}
static enum cmown_result leave(enum cmown_result result)
{
    if(owner.registry_held) {
        if(owner.unlock(owner.registry_held)) {
            fault(CMOC_ERROR_NATIVE_UNSTABLE);
            publish_word(&allocator_unstable,1);
        }
        owner.registry_held=0;
    }
    if(owner.unlock(CM_MUTEX)) publish_word(&allocator_unstable,1);
    return observed(&allocator_unstable)?CMOWN_REFUSED:result;
}
#include "cm_reset_journal.inc"
static void journal(const unsigned char *before,const unsigned char *after,unsigned origin)
{
    int reset=origin==0x133fd8u;
    if(reset) {
        if(!bump(&owner.epoch) || !bump(&owner.reset_serial)) return;
        if(owner.watch_epoch) reset_journal(before,after);
        else if(owner.bound) fault(CMOC_ERROR_RESET);
        memset(owner.events,0,sizeof owner.events);
    } else if(owner.reset_seen && !owner.reset_finished &&
              !reset_graph_absent(after)) fault(CMOC_ERROR_MUTATION);
    for(unsigned i=0;i<10;i++) {
        if(memcmp(before+SOURCES+i*8,after+SOURCES+i*8,8)) {
            if(!bump(&owner.incarnation[i])) return;
            if(owner.bound && !reset && i==owner.source) fault(CMOC_ERROR_MUTATION);
        }
    }
    for(unsigned i=0;i<3;i++) {
        const unsigned char *a=after+i*14;
        unsigned source=a[11],target=a[12];
        if((a[10]&0x3f)==0x0f && (a[10]&0x40) && source<10 && target<20) {
            const unsigned char *s=after+SOURCES+source*8,*t=after+SINKS+target*4;
            struct removal *e=&owner.events[source];
            if(s[4]==0xcd && s[5]==1 && s[6]==20 && s[7]==0 &&
               t[1]==1 && t[2]==20 && (t[0]==0xfe || t[0]==0xd6) && t[3]==source) {
                int same=e->serial && !e->done && e->slot==i && e->epoch==owner.epoch &&
                    e->incarnation==owner.incarnation[source] && e->requester==le16(a+6) && e->tag==le16(a+4);
                if(!same) {
                    if(owner.bound && owner.event) fault(CMOC_ERROR_OPERATION);
                    if(!bump(&owner.serial)) return;
                    *e=(struct removal){.serial=owner.serial,.epoch=owner.epoch,
                        .incarnation=owner.incarnation[source],.requester=le16(a+6),.tag=le16(a+4),
                        .slot=(uint8_t)i,.source=(uint8_t)source,.sink=(uint8_t)target};
                    memcpy(e->key,s,8);
                }
            }
        }
    }
    for(unsigned s=0;s<10;s++) {
        struct removal *e=&owner.events[s];
        if(!e->serial || e->done || e->invalid) continue;
        const unsigned char *b=before+e->slot*14,*a=after+e->slot*14;
        if(!active(after,e->slot) && active(before,e->slot) &&
           b[11]==e->source && b[12]==e->sink && le16(b+4)==e->tag && le16(b+6)==e->requester) {
            const unsigned char *t=after+SINKS+e->sink*4;
            if(!t[0] && t[3]==0xff) e->done=1;
            else {
                e->invalid=1;
                e->retained_link=origin==0x13493cu && a[11]==0xff && a[12]==0xff &&
                    (b[10]==0x4fu || b[10]==0x50u) && linked_d6(t,e->source) &&
                    !memcmp(t,before+SINKS+e->sink*4,4) &&
                    e->incarnation==owner.incarnation[s] &&
                    !memcmp(e->key,after+SOURCES+s*8,8);
            }
        } else if(active(after,e->slot) &&
                  (a[11]!=e->source || a[12]!=e->sink || le16(a+4)!=e->tag || le16(a+6)!=e->requester)) {
            e->invalid=1;
        }
    }
    if(owner.bound && owner.event) {
        for(unsigned i=0;i<3;i++) if(active(after,i) && after[i*14+11]==owner.source) {
            const struct removal *e=&owner.events[owner.source];
            if(e->serial!=owner.event || i!=e->slot) fault(CMOC_ERROR_OPERATION);
        }
    }
    if(owner.diag.state && memcmp(before,after,CMOWN_STATE_BYTES))
        owner.diag.state(1,origin,owner.epoch,owner.serial,after);
    memcpy(owner.last,after,CMOWN_STATE_BYTES);
}

/* The ARM thunks preserve incoming SP/LR before a compiler prologue. Real
 * primitives are called through saved pointers, avoiding resolver recursion. */
__attribute__((used,noinline)) static int cmown_lock_impl(void *mutex,const uint32_t *sp,uint32_t lr)
{
    int rc=owner.lock(mutex);
    if(mutex!=CM_MUTEX) {
        if(observed(&owner.enabled)) allocation_lock(mutex,sp,lr,rc);
        return rc;
    }
    if(rc || !observed(&owner.enabled)) return rc;
    if(lr!=0x1ea130u || sp[7]!=0x148518u || sp[11]!=0x1a5e38u || sp[15]!=0x17390cu || owner.scope) {
        fault(CMOC_ERROR_NATIVE_PIN); return rc;
    }
    owner.scope=1; owner.origin=sp[19]; snapshot(owner.before);
    owner.config_length=0;
    if(owner.origin==0x1343a0u && owner.diag.config) {
        const unsigned char *payload=(const unsigned char *)(uintptr_t)sp[20];
        unsigned n=(sp[21]>>16)&0xffffu;
        if(payload && n) {
            owner.config_length=n>sizeof owner.config_payload?sizeof owner.config_payload:n;
            owner.config_original_length=n;
            owner.config_caller=sp[23];
            memcpy(owner.config_payload,payload,owner.config_length);
            owner.diag.config(0,owner.config_caller,owner.config_payload,n,owner.before);
        }
    }
    return rc;
}
__attribute__((used,noinline)) static int cmown_unlock_impl(void *mutex,const uint32_t *sp,uint32_t lr)
{
    if(mutex!=CM_MUTEX) {
        int tracked=observed(&owner.enabled) && allocation_unlock(mutex,sp,lr);
        if(tracked) __atomic_add_fetch(&pending_unlocks,1,__ATOMIC_RELEASE);
        int rc=owner.unlock(mutex);
        if(tracked) {
            if(rc) publish_word(&allocator_unstable,1);
            __atomic_sub_fetch(&pending_unlocks,1,__ATOMIC_RELEASE);
        }
        return rc;
    }
    if(observed(&owner.enabled)) {
        if(lr!=0x1ea2b8u || sp[7]!=0x14853cu || sp[11]!=0x1a5e80u || sp[15]!=0x173928u || !owner.scope) {
            fault(CMOC_ERROR_NATIVE_PIN);
        } else {
            unsigned char after[CMOWN_STATE_BYTES]; snapshot(after);
            journal(owner.before,after,owner.origin);
            if(owner.config_length && owner.diag.config)
                owner.diag.config(1,owner.config_caller,owner.config_payload,owner.config_original_length,after);
        }
        owner.scope=0;
    }
    int rc=owner.unlock(mutex);
    if(rc) publish_word(&allocator_unstable,1);
    return rc;
}
__attribute__((naked)) static void cmown_lock_entry(void)
{ __asm__ volatile("mov r1,sp\nmov r2,lr\nb cmown_lock_impl\n"); }
__attribute__((naked)) static void cmown_unlock_entry(void)
{ __asm__ volatile("mov r1,sp\nmov r2,lr\nb cmown_unlock_impl\n"); }

enum cmown_result cmown_install(const struct cmown_diag_io *diag)
{
    static mutex_fn lock, unlock, trylock;
    if(owner.installed) return cmown_installed()?CMOWN_DONE:CMOWN_REFUSED;
    if(!trylock) {
        if(!pins_valid()) return CMOWN_REFUSED;
        void *lib=dlopen("libc.so.3",0);
        if(!lib) return CMOWN_REFUSED;
        lock=(mutex_fn)dlsym(lib,"pthread_mutex_lock");
        unlock=(mutex_fn)dlsym(lib,"pthread_mutex_unlock");
        trylock=(mutex_fn)dlsym(lib,"pthread_mutex_trylock");
    }
    if(!lock || !unlock || !trylock) return CMOWN_REFUSED;
    enum cmown_result acquired=try_mutex(trylock,CM_MUTEX);
    if(acquired!=CMOWN_DONE) return acquired;
    /* Wait for the OEM's own lazy binding. Calling the stock lock wrapper
     * to force a resolution can block before the observer is installed. */
    if(*GOT_LOCK!=(uint32_t)(uintptr_t)lock || *GOT_UNLOCK!=(uint32_t)(uintptr_t)unlock)
        return unlock(CM_MUTEX)?CMOWN_REFUSED:CMOWN_WAITING;
    owner.lock=lock; owner.unlock=unlock;owner.trylock=trylock;owner.epoch=1;publish_word(&owner.enabled,1);
    if(diag) owner.diag=*diag;
    snapshot(owner.last);
    for(unsigned i=0;i<10;i++) owner.incarnation[i]=1;
    uint32_t expected=(uint32_t)(uintptr_t)unlock;
    int changed=__atomic_compare_exchange_n(GOT_UNLOCK,&expected,(uint32_t)(uintptr_t)cmown_unlock_entry,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);
    expected=(uint32_t)(uintptr_t)lock;
    if(!changed || !__atomic_compare_exchange_n(GOT_LOCK,&expected,(uint32_t)(uintptr_t)cmown_lock_entry,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)) {
        if(changed) {
            expected=(uint32_t)(uintptr_t)cmown_unlock_entry;
            (void)__atomic_compare_exchange_n(GOT_UNLOCK,&expected,(uint32_t)(uintptr_t)unlock,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);
        }
        publish_word(&owner.enabled,0);
        unlock(CM_MUTEX);
        return CMOWN_REFUSED;
    }
    owner.installed=1;
    return leave(CMOWN_DONE);
}
int cmown_installed(void)
{
    return owner.installed && observed(&owner.enabled) &&
        *GOT_LOCK==(uint32_t)(uintptr_t)cmown_lock_entry &&
        *GOT_UNLOCK==(uint32_t)(uintptr_t)cmown_unlock_entry;
}
static enum cmown_result enter(void)
{
    if(!cmown_installed()) return CMOWN_REFUSED;
    enum cmown_result acquired=try_mutex(owner.trylock,CM_MUTEX);
    if(acquired!=CMOWN_DONE) return acquired;
    if(observed(&allocator_unstable)) return leave(CMOWN_REFUSED);
    if(owner.bound && !owner.reset_seen && !(owner.source_retired && owner.released)) {
        enum cmown_result registered=registration(&owner.identity);
        if(registered==CMOWN_BUSY) return leave(CMOWN_BUSY);
        if(registered!=CMOWN_DONE) fault(CMOC_ERROR_OWNER);
    }
    unsigned char current[CMOWN_STATE_BYTES]; snapshot(current);
    /* Native CM tables must change through the observed critical sections.
     * NM/global diagnostic bytes have other owners and are refreshed only. */
    if(memcmp(current,owner.last,SINKS+20u*4u)) fault(CMOC_ERROR_NATIVE_UNSTABLE);
    memcpy(owner.last,current,sizeof current);
    return CMOWN_DONE;
}
static int native_ready(void)
{ return READ8(0x26dda5u)==1 && READ8(0x26ddabu)==1; }
#include "cm_reset_service.inc"
enum cmown_result cmown_prepare(uint32_t *epoch)
{
    if(!epoch) return CMOWN_REFUSED;
    enum cmown_result acquired=enter();
    if(acquired!=CMOWN_DONE) return acquired;
    enum cmown_result result=CMOWN_WAITING;
    if(owner.error) {result=CMOWN_REFUSED;goto done;}
    /* A new prepare cannot dispose of an old graph or an armed watch. */
    if(owner.bound || (owner.watch_epoch && !owner.reset_finished)) goto done;
    if(!native_ready() || !all_idle(owner.last)) goto done;
    for(unsigned i=0;i<10;i++) {
        const unsigned char *s=src(owner.last,i);
        if(s[4]==0xcd && s[5]==1 && s[6]==20 && s[7]!=0xff) {result=-1;goto done;}
    }
    owner.bound=owner.error=owner.event=owner.source_retired=owner.released=owner.local_slot=0;
    owner.watch_epoch=owner.reset_seen=owner.reset_finished=0;
    *epoch=owner.epoch;result=CMOWN_DONE;
 done: return leave(result);
}
enum cmown_result cmown_bind(const struct cmoc_record *id)
{
    if(!id) return CMOWN_REFUSED;
    enum cmown_result acquired=enter();
    if(acquired!=CMOWN_DONE) return acquired;
    enum cmown_result result=CMOWN_REFUSED;
    if(owner.bound) goto done;
    result=registration(id);
    if(result!=CMOWN_DONE) goto done;
    result=CMOWN_REFUSED;
    if(FIELD(id,OWNER_EPOCH)!=owner.epoch || owner.error || !same_watch(id) ||
       !FIELD(id,GENERATION) || !FIELD(id,CONTEXT) || !FIELD(id,TOKEN) ||
       !FIELD(id,ALLOC_WORD) || FIELD(id,INSTANCE)>254u || FIELD(id,HANDLE)>0xffffu ||
       !FIELD(id,LABEL) || FIELD(id,LABEL)>0xffffu || FIELD(id,WIDTH)!=32u ||
       !FIELD(id,CM_BUILD_TAG) || FIELD(id,CM_BUILD_TAG)>=0x8000u ||
       FIELD(id,CM_REMOVE_TAG)!=(FIELD(id,CM_BUILD_TAG)|0x8000u)) goto done;
    result=CMOWN_WAITING;
    if(!native_ready()) goto done;
    unsigned found=10,target=20;
    for(unsigned i=0;i<10;i++) if(old_source(src(owner.last,i),id) && src(owner.last,i)[7]==0) {
        if(found!=10) {result=CMOWN_REFUSED;goto done;}
        found=i;
    }
    if(found==10) goto done;
    for(unsigned i=0;i<20;i++) {
        const unsigned char *t=sink(owner.last,i);
        if(t[3]==found && (t[0]==0xd6 || t[0]==0xfe) && t[1]==1 && t[2]==20) {
            if(target!=20) {result=CMOWN_REFUSED;goto done;}
            target=i;
        } else if(t[3]==found) {result=CMOWN_REFUSED;goto done;}
    }
    struct removal *e=&owner.events[found];
    if(target==20 && e->serial && e->done && !e->invalid && e->epoch==owner.epoch &&
       e->incarnation==owner.incarnation[found] && old_source(e->key,id)) target=e->sink;
    if(target==20) goto done;
    owner.identity=*id;owner.source=found;owner.sink=target;owner.bound=1;
    owner.event=owner.source_retired=owner.released=owner.local_slot=0;result=CMOWN_DONE;
 done: return leave(result);
}
static enum cmown_result retire_source(unsigned char *state)
{
    if(!all_idle(state) || !no_links(state,owner.source) || state[217]) return CMOWN_WAITING;
    unsigned char *s=src(state,owner.source);
    if(!old_source(s,&owner.identity) || (s[7]!=0 && s[7]!=0xff)) return CMOWN_REFUSED;
    unsigned rc=((unsigned(*)(uint8_t))(uintptr_t)0x135dc0u)((uint8_t)owner.source);
    snapshot(state);
    if(rc!=0xffffu || !cleared_source(src(state,owner.source)) ||
       !all_idle(state) || !no_links(state,owner.source)) return CMOWN_REFUSED;
    if(!bump(&owner.incarnation[owner.source])) return CMOWN_REFUSED;
    memcpy(owner.last,state,CMOWN_STATE_BYTES);owner.source_retired=1;return CMOWN_DONE;
}

static int current_removal(const struct removal *e)
{
    return e->serial && e->epoch==owner.watch_epoch &&
           (e->incarnation==owner.incarnation[owner.source] ||
            (owner.source_retired && e->serial==owner.event));
}

static int own_tagged_removal(const struct removal *e,const struct cmoc_record *id)
{
    return current_removal(e) && e->requester==0x100u && e->tag==FIELD(id,CM_REMOVE_TAG) &&
           e->source==owner.source && e->sink==owner.sink && old_source(e->key,id) &&
           (!owner.event || e->serial==owner.event);
}

static enum cmown_result cancel_graph_source(const struct cmoc_record *id,int retire)
{
    const struct removal *e=&owner.events[owner.source];
    if(current_removal(e) && e->invalid)
        return e->retained_link && own_tagged_removal(e,id) ? CMOWN_WAITING : CMOWN_REFUSED;
    /* A pending tagged Remove can still reach native CM, even if a separate
     * automatic operation or reset has already removed this graph. */
    if(FIELD(id,CM_PHASE)==4u && !owner.local_slot && !own_tagged_removal(e,id))
        return CMOWN_WAITING;
    if(owner.reset_seen) {
        return reset_graph_absent(owner.last) &&
               (owner.source_retired || old_source(owner.reset_source,id)) ?
               CMOWN_DONE : CMOWN_REFUSED;
    }
    if(owner.epoch!=owner.watch_epoch) return CMOWN_REFUSED;
    if(!current_removal(e) || !e->done) return CMOWN_WAITING;
    if(e->source!=owner.source ||
       e->sink!=owner.sink || !old_source(e->key,id) ||
       (owner.local_slot && (e->slot!=owner.local_slot-1u || e->requester!=0xffffu ||
                             e->tag!=0xffffu)) ||
       (owner.event && e->serial!=owner.event) ||
       (e->requester!=0xffffu &&
        (e->requester!=0x100u || e->tag!=FIELD(id,CM_REMOVE_TAG))))
        return CMOWN_REFUSED;
    const unsigned char *t=sink(owner.last,owner.sink);
    if(t[0] || t[3]!=0xff || !no_links(owner.last,owner.source)) return CMOWN_REFUSED;
    for(unsigned i=0;i<3;i++)
        if(active(owner.last,i) && (owner.last[i*14+11]==owner.source ||
                                   owner.last[i*14+12]==owner.sink)) return CMOWN_WAITING;
    if(owner.source_retired)
        return cleared_source(src(owner.last,owner.source)) ? CMOWN_DONE : CMOWN_REFUSED;
    if(!retire)
        return old_source(src(owner.last,owner.source),id) ? CMOWN_DONE : CMOWN_REFUSED;
    return retire_source(owner.last);
}

static int idle_linked_graph(const struct cmoc_record *id)
{
    if(owner.reset_seen || owner.epoch!=owner.watch_epoch ||
       !native_ready() || owner.last[217] || owner.source_retired) return 0;
    const unsigned char *s=src(owner.last,owner.source),*t=sink(owner.last,owner.sink);
    if(!old_source(s,id) || s[7]!=0 || !linked_d6(t,owner.source)) return 0;
    for(unsigned i=0;i<20;i++)
        if(i!=owner.sink && sink(owner.last,i)[3]==owner.source) return 0;
    for(unsigned i=0;i<3;i++)
        if(active(owner.last,i) && (owner.last[i*14+11]==owner.source ||
                                   owner.last[i*14+12]==owner.sink)) return 0;
    return 1;
}

/* Stock source retirement has a linked-source branch. Its local requester
 * (FFFF) lets the stock timer detach this exact sink even if it is silent.
 * The old, tagged Remove must have reached its observed terminal first. */
static enum cmown_result cancel_graph_local_retire(const struct cmoc_record *id,int *wake)
{
    const struct removal *e=&owner.events[owner.source];
    if(owner.local_slot || !e->retained_link || !own_tagged_removal(e,id) ||
       memcmp(e->key,src(owner.last,owner.source),8) || !idle_linked_graph(id))
        return CMOWN_WAITING;
    unsigned slot=3;
    for(unsigned i=0;i<3;i++) {
        if(owner.last[i*14+11]==owner.source) return CMOWN_WAITING;
        if(slot==3 && !active(owner.last,i)) slot=i;
    }
    if(slot==3) return CMOWN_WAITING;
    unsigned rc=((unsigned(*)(uint8_t))(uintptr_t)0x135dc0u)((uint8_t)owner.source);
    unsigned char after[CMOWN_STATE_BYTES];
    snapshot(after);
    const unsigned char *op=after+slot*14;
    if(rc!=0xffffu || op[10]!=0x4cu || op[11]!=owner.source || op[12]!=owner.sink ||
       le16(op+4)!=0xffffu || le16(op+6)!=0xffffu ||
       memcmp(owner.last,after,slot*14u) ||
       memcmp(owner.last+(slot+1u)*14u,after+(slot+1u)*14u,SINKS+80u-(slot+1u)*14u)) {
        fault(CMOC_ERROR_NATIVE_UNSTABLE);
        return CMOWN_REFUSED;
    }
    memcpy(owner.last,after,sizeof after);
    owner.local_slot=slot+1u;
    owner.event=0;
    *wake=1;
    return CMOWN_WAITING;
}

enum cmown_result cmown_cancel_graph(const struct cmoc_record *id,
                                    int release_submitted, int release_acked,
                                    unsigned *permission)
{
    if(!id || !permission) return CMOWN_REFUSED;
    *permission=CMOC_STATE_NONE;
    enum cmown_result acquired=enter();
    if(acquired!=CMOWN_DONE) return acquired;
    enum cmown_result result=CMOWN_REFUSED;
    int wake=0, exact_allocator=0;
    uint32_t m=CMOWN_MANAGER;
    if(owner.error || owner.scope || !owner.bound || !same_watch(id) ||
       FIELD(id,OWNER_EPOCH)!=owner.watch_epoch || !cmoc_identity_same(id,&owner.identity) ||
       !manager_ready(m)) goto done;
    result=try_mutex(owner.trylock,allocator_mutex(m));
    if(result!=CMOWN_DONE) goto done;
    if(observed(&pending_unlocks)) result=CMOWN_WAITING;
    else if(observed(&allocator_unstable) || m!=CMOWN_MANAGER || allocation.manager!=m ||
            allocation.app!=CMOWN_APP || allocation.epoch!=owner.watch_epoch ||
            allocation.serial!=owner.watch_version || allocation.frame || allocation.invalid ||
            !allocation.acquired || allocation.instance!=FIELD(id,INSTANCE) ||
            allocation.word!=FIELD(id,ALLOC_WORD) || allocation.handle!=FIELD(id,HANDLE) ||
            allocation.label!=FIELD(id,LABEL) || allocation.width!=FIELD(id,WIDTH))
        result=CMOWN_REFUSED;
    else if(!allocation.released) {
        if(release_submitted) result=CMOWN_WAITING;
        else if(!same_pair(lookup_pair(m,(uint16_t)allocation.handle)) || allocation.invalid)
            result=CMOWN_REFUSED;
        else {
            exact_allocator=1;
            result=cancel_graph_source(id,0);
            if(result==CMOWN_DONE) *permission=CMOC_STATE_CANCEL_RELEASE;
            else if(result==CMOWN_WAITING && FIELD(id,CM_PHASE)==2u &&
                    !current_removal(&owner.events[owner.source]) && idle_linked_graph(id))
                *permission=CMOC_STATE_CANCEL_REMOVE;
            if(*permission) result=CMOWN_NOTICE;
        }
    } else if(release_submitted && !allocation.f0b_seen) result=CMOWN_WAITING;
    else if((allocation.f0b_seen && !release_submitted) ||
            (release_acked && !allocation.f0b_seen) ||
            lookup_pair(m,(uint16_t)allocation.handle) || allocation.invalid)
        result=CMOWN_REFUSED;
    else {
        exact_allocator=1;
        result=cancel_graph_source(id,1);
    }
    if(exact_allocator && result==CMOWN_WAITING)
        result=cancel_graph_local_retire(id,&wake);
    if(owner.unlock(allocator_mutex(m))) {
        publish_word(&allocator_unstable,1);
        result=CMOWN_REFUSED;
    }
    if(result==CMOWN_DONE) {
        owner.bound=0;
        owner.watch_epoch=owner.reset_seen=owner.reset_finished=0;
    }
 done:
    result=leave(result);
    /* Wake the original service only after dropping the three owner locks. */
    if(wake && result==CMOWN_WAITING)
        ((void(*)(uint16_t))(uintptr_t)0x13db6cu)(0x4000u);
    return result;
}

enum cmown_result cmown_service(const struct cmoc_record *request,int release_acked,struct cmoc_record *out)
{
    if(!request || !out) return CMOWN_REFUSED;
    enum cmown_result acquired=enter();
    if(acquired!=CMOWN_DONE) return acquired;
    *out=*request; FIELD(out,FLAGS)=0;FIELD(out,STATE)=CMOC_STATE_NONE;FIELD(out,ERROR)=0;
    if(owner.reset_seen && owner.bound && cmoc_identity_same(&owner.identity,request) &&
       FIELD(request,OWNER_EPOCH)==owner.watch_epoch) {
        reset_notice(out);goto done;
    }
    if(!owner.bound || !cmoc_identity_same(&owner.identity,request) ||
       FIELD(request,OWNER_EPOCH)!=owner.epoch) {fault(CMOC_ERROR_OWNER);goto done;}
    if(owner.error || native_revoked(out)) goto done;
    struct removal *e=&owner.events[owner.source];
    FIELD(out,SOURCE_INDEX)=owner.source;FIELD(out,SINK_INDEX)=owner.sink;
    FIELD(out,OWNER_EPOCH)=owner.epoch;FIELD(out,SLOT)=UINT32_MAX;
    if(!e->serial || e->epoch!=owner.epoch || !old_source(e->key,&owner.identity) ||
       (!owner.event && e->incarnation!=owner.incarnation[owner.source])) {
        FIELD(out,STATE)=CMOC_STATE_BOUND;FIELD(out,FLAGS)=CMOC_GRAPH|CMOC_VALID;goto done;
    }
    unsigned automatic=e->requester==0xffffu;
    unsigned own_remove=e->requester==0x0100u && e->tag==FIELD(request,CM_REMOVE_TAG) && (FIELD(request,CM_PHASE)==4u || FIELD(request,CM_PHASE)==5u || FIELD(request,CM_PHASE)==6u);
    if(e->invalid || (owner.event && owner.event!=e->serial)) {
        /* Ordinary SERVICE still reports a fault. Keep native recovery
         * available only for an observed terminal of this exact Remove. */
        if(e->retained_link && own_remove && own_tagged_removal(e,request)) {
            FIELD(out,STATE)=CMOC_STATE_FAULT;
            FIELD(out,ERROR)=CMOC_ERROR_OPERATION;
        } else fault(CMOC_ERROR_OPERATION);
        goto done;
    }
    owner.event=e->serial;
    if(!automatic && !own_remove) {fault(CMOC_ERROR_OPERATION);goto done;}
    FIELD(out,EVENT_SERIAL)=e->serial;FIELD(out,SLOT)=e->slot;
    FIELD(out,OP_REQUESTER)=e->requester;FIELD(out,OP_TAG)=e->tag;
    FIELD(out,FLAGS)=CMOC_GRAPH|CMOC_VALID|(automatic?CMOC_AUTOMATIC:CMOC_OWN_REMOVE);
    if(release_acked && (FIELD(request,EVENT_SERIAL)!=e->serial || FIELD(request,SLOT)!=e->slot ||
       FIELD(request,SOURCE_INDEX)!=e->source || FIELD(request,SINK_INDEX)!=e->sink ||
       FIELD(request,OP_REQUESTER)!=e->requester || FIELD(request,OP_TAG)!=e->tag ||
       (FIELD(request,FLAGS)&(CMOC_AUTOMATIC|CMOC_OWN_REMOVE))!=
           (automatic?CMOC_AUTOMATIC:CMOC_OWN_REMOVE))) {fault(CMOC_ERROR_OPERATION);goto done;}
    if(release_acked) owner.released=1;
    if(!e->done && owner.released && !e->ack_applied) {
        const unsigned char *op=owner.last+e->slot*14;
        if((op[10]&0x3f)!=0x0f || op[11]!=e->source || op[12]!=e->sink ||
           le16(op+4)!=e->tag || le16(op+6)!=e->requester ||
           !old_source(src(owner.last,e->source),&owner.identity)) {fault(CMOC_ERROR_OPERATION);goto done;}
        unsigned char body[3]={0,e->slot,20};
        struct native_message message={.payload=body,.length=3,.node=0x100,.function=0x102,.fblock=0xcd,.instance=1,.operation=13};
        unsigned accepted=((unsigned(*)(struct native_message*))(uintptr_t)0x13c528u)(&message);
        snapshot(owner.last);
        if(!accepted || (owner.last[e->slot*14+10]&0x3f)!=0x10 || src(owner.last,e->source)[7]!=0xff) {
            fault(CMOC_ERROR_OPERATION);goto done;
        }
        if(!bump(&owner.incarnation[e->source])) goto done;
        e->incarnation=owner.incarnation[e->source];e->ack_applied=1;
    }
    if(e->done) {
        if(!owner.source_retired) {
            enum cmown_result retired=retire_source(owner.last);
            if(retired==CMOWN_REFUSED) {fault(CMOC_ERROR_OPERATION);goto done;}
            if(retired==CMOWN_WAITING) {
                FIELD(out,STATE)=automatic?CMOC_STATE_REVOKE:CMOC_STATE_RELEASE_OK;
                goto released;
            }
        }
        /* An independently submitted local Remove may be queued behind the
         * automatic removal. Its actual correlated terminal must retire that
         * separate mutation before an automatic event can stand for it. */
        int queued_remove=automatic && (FIELD(request,CM_PHASE)==4u || FIELD(request,CM_PHASE)==6u) &&
                          !(FIELD(request,FLAGS)&CMOC_REMOVE_SEEN);
        if(queued_remove) FIELD(out,STATE)=CMOC_STATE_REVOKE;
        else if(own_remove && !owner.released) FIELD(out,STATE)=CMOC_STATE_RELEASE_OK;
        else {
            FIELD(out,STATE)=CMOC_STATE_CM_RETIRED;
            FIELD(out,FLAGS)|=CMOC_SOURCE_RETIRED;
        }
    } else FIELD(out,STATE)=automatic?CMOC_STATE_REVOKE:CMOC_STATE_RELEASE_OK;
 released:
    if(owner.released) FIELD(out,FLAGS)|=CMOC_RELEASE_CONFIRMED;
 done:
    if(owner.error) {FIELD(out,STATE)=CMOC_STATE_FAULT;FIELD(out,FLAGS)=0;FIELD(out,ERROR)=owner.error;}
    return leave(CMOWN_DONE);
}
enum cmown_result cmown_close(const struct cmoc_record *id)
{
    if(!id) return CMOWN_REFUSED;
    enum cmown_result acquired=enter();
    if(acquired!=CMOWN_DONE) return acquired;
    if(!owner.bound || owner.error || !owner.source_retired || !owner.released ||
       !owner.watch_epoch || FIELD(id,OWNER_EPOCH)!=owner.watch_epoch ||
       !cmoc_identity_same(id,&owner.identity)) return leave(CMOWN_REFUSED);
    /* Keep the previously accepted release proof. This barrier only
     * ensures no old allocator callback is still executing during CLOSE. */
    uint32_t manager=observed(&watching_manager);
    if(!manager || manager!=CMOWN_MANAGER) return leave(CMOWN_REFUSED);
    void *mutex=allocator_mutex(manager);
    enum cmown_result result=try_mutex(owner.trylock,mutex);
    if(result!=CMOWN_DONE) return leave(result);
    if(observed(&allocator_unstable) || manager!=CMOWN_MANAGER) result=CMOWN_REFUSED;
    else if(observed(&pending_unlocks)) result=CMOWN_WAITING;
    else {
        owner.bound=0;
        owner.watch_epoch=owner.reset_seen=owner.reset_finished=0;
    }
    if(owner.unlock(mutex)) {
        publish_word(&allocator_unstable,1);
        result=CMOWN_REFUSED;
    }
    return leave(result);
}
enum cmown_result cmown_deactivate(void)
{
    if(!owner.installed) return CMOWN_DONE;
    if(!observed(&owner.enabled)) return observed(&allocator_unstable)?CMOWN_REFUSED:CMOWN_DONE;
    if(!cmown_installed()) return CMOWN_REFUSED;
    enum cmown_result acquired=try_mutex(owner.trylock,CM_MUTEX);
    if(acquired!=CMOWN_DONE) return acquired;
    if(owner.bound || (owner.watch_epoch && !owner.reset_finished) ||
       observed(&allocator_unstable)) return leave(CMOWN_REFUSED);
    if(observed(&pending_unlocks)) return leave(CMOWN_BUSY);
    publish_word(&owner.enabled,0);
    /* Forwarding functions remain mapped for the lifetime of the preload.
     * Do not detach a thunk while another thread may be returning through it. */
    return leave(CMOWN_DONE);
}
