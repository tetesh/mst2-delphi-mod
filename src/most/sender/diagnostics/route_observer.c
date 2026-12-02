#include "route_observer.h"
static struct ro_record ro_records[RO_MAX];
static volatile unsigned ro_published[RO_MAX],ro_next[2],ro_drops[2],ro_sequence;
static unsigned (*ro_clock_ms)(void);
void ro_bind_clock(unsigned (*clock_ms)(void)){ro_clock_ms=clock_ms;}
unsigned ro_timestamp(void){return ro_clock_ms?ro_clock_ms():0u;}
int ro_selected(unsigned fb,unsigned fn,unsigned op) {
    return (fb==0xf0u && fn==0xf0au && op==12u) ||
           (fb==0xd6u && (fn==0x110u || fn==0x112u));
}
void ro_reset(void) {
    /* Caller must guarantee that callbacks have not been published yet. */
    ro_next[0]=ro_next[1]=ro_drops[0]=ro_drops[1]=ro_sequence=0;
    for(unsigned i=0;i<RO_MAX;i++)ro_published[i]=0;
}
unsigned ro_begin(unsigned stage,unsigned ms,unsigned node,unsigned fb,
                  unsigned instance,unsigned fn,unsigned op,unsigned identity,
                  const uint8_t *payload,unsigned length) {
    if(!ro_selected(fb,fn,op) || (length && !payload))return RO_MAX;
    unsigned kind=fb==0xf0u?RO_LEASE:RO_STREAM;
    unsigned cap=kind==RO_LEASE?RO_LEASE_MAX:RO_STREAM_MAX;
    unsigned i=__sync_fetch_and_add(&ro_next[kind],1u);
    if(i>=cap){__sync_fetch_and_add(&ro_drops[kind],1u);return RO_MAX;}
    unsigned slot=i+(kind==RO_LEASE?0u:RO_LEASE_MAX);
    struct ro_record *r=&ro_records[slot];
    r->seq=__sync_fetch_and_add(&ro_sequence,1u)+1u;
    r->ms=ms;r->stage=stage;r->node=node;r->fb=fb;r->instance=instance;
    r->function=fn;r->operation=op;r->identity=identity;r->length=length;r->result=0;
    for(unsigned j=0;j<32u;j++)r->payload[j]=j<length?payload[j]:0;
    return slot;
}
void ro_finish(unsigned slot,unsigned result) {
    if(slot>=RO_MAX)return;
    ro_records[slot].result=result;
    __sync_synchronize();__sync_lock_test_and_set(&ro_published[slot],1u);
}
unsigned ro_count(unsigned kind) {
    if(kind>RO_STREAM)return 0;
    unsigned n=__sync_fetch_and_add(&ro_next[kind],0u);
    unsigned cap=kind==RO_LEASE?RO_LEASE_MAX:RO_STREAM_MAX;
    return n<cap?n:cap;
}
unsigned ro_dropped(unsigned kind) {
    return kind<=RO_STREAM?__sync_fetch_and_add(&ro_drops[kind],0u):0;
}
int ro_get(unsigned kind,unsigned index,struct ro_record *out) {
    unsigned cap=kind==RO_LEASE?RO_LEASE_MAX:RO_STREAM_MAX;
    if(!out || kind>RO_STREAM || index>=cap)return 0;
    unsigned slot=index+(kind==RO_LEASE?0u:RO_LEASE_MAX);
    if(!__sync_fetch_and_add(&ro_published[slot],0u))return 0;
    *out=ro_records[slot];return 1;
}
