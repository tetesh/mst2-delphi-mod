#include "route_worker.h"
static void rw_clear(void *p,unsigned n) {
    uint8_t *b=p;for(unsigned i=0;i<n;i++)b[i]=0;
}
static unsigned rw_be16(const uint8_t *p) {return ((unsigned)p[0]<<8)|p[1];}
static uint32_t rw_be32(const uint8_t *p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static int rw_after(uint32_t a,uint32_t b){return a-b<0x80000000u;}
void rw_note_cm(struct rw_state *state,const struct ro_record *r){
    if(!state||!r||!state->late_trigger.seq||state->cm_done||state->cm_pending)return;
    uint32_t token=rw_be32(state->late_trigger.payload+4);
    if(!token||token>255u||r->fb!=3u||r->instance!=1u||r->function!=0x200u||r->length!=8u||
       !rw_after(r->ms,state->late_trigger.ms)||r->payload[2]!=0xcdu||r->payload[3]!=1u||
       r->payload[4]!=token||r->payload[5]!=0xd6u||r->payload[6]!=1u||r->payload[7]!=20u)return;
    if(r->operation==6u){
        if(!state->cm_request_valid||r->seq>state->cm_request.seq){state->cm_request=*r;state->cm_request_valid=1;}
    }else if(r->operation==13u&&state->cm_request_valid&&r->seq>state->cm_request.seq&&
             r->node==state->cm_request.node&&rw_after(r->ms,state->cm_request.ms)){
        for(unsigned i=0;i<8u;i++)if(r->payload[i]!=state->cm_request.payload[i])return;
        state->cm_reply=*r;state->cm_pending=1;
    }
}
struct rw_read_state {
    const struct rw_io *io;
    struct rw_pair *pair;
};
static int rw_checked_read(void *ctx,uint32_t address,void *dst,unsigned n) {
    struct rw_read_state *r=ctx;
    if(r->io->ms(r->io->ctx)-r->pair->start_ms>=RW_BUDGET_MS)
        r->pair->stop_reason|=RW_STOP_BUDGET;
    if(r->io->go_live(r->io->ctx))r->pair->stop_reason|=RW_STOP_GO;
    if(r->pair->stop_reason)return -1;
    r->pair->actual_reads++;
    return r->io->read(r->io->ctx,address,dst,n);
}
void rw_reset(struct rw_state *state) {
    if(state)rw_clear(state,sizeof *state);
}
static void rw_take(struct rw_state *state,const struct rw_io *io,
                    const struct ro_record *trigger,unsigned phase) {
    struct rw_pair *p=&state->pairs[state->count++];
    rw_clear(p,sizeof *p);p->trigger=*trigger;p->phase=phase;
    if(phase==RW_PHASE_CM){p->phase_trigger=state->cm_reply;p->phase_request=state->cm_request.seq;}
    p->start_ms=io->ms(io->ctx);
    struct rw_read_state r={io,p};
    pair_snapshot(rw_checked_read,&r,(uint16_t)rw_be16(trigger->payload+2),
                  (uint16_t)rw_be16(trigger->payload+8),
                  (uint16_t)rw_be16(trigger->payload+10),&p->observed);
    p->end_ms=io->ms(io->ctx);
    if(p->end_ms-p->start_ms>=RW_BUDGET_MS)p->stop_reason|=RW_STOP_BUDGET;
    if(io->go_live(io->ctx))p->stop_reason|=RW_STOP_GO;
    if(p->stop_reason) {
        unsigned reads=p->observed.reads;
        rw_clear(&p->observed,sizeof p->observed);
        p->observed.status=PAIR_READ_ERROR;p->observed.reads=reads;
    }
}
void rw_poll(struct rw_state *state,const struct rw_io *io) {
    if(!state || !io || !io->read || !io->ms || !io->go_live)return;
    if(io->go_live(io->ctx)){state->go_skips++;return;}
    while(state->next_lease<ro_count(RO_LEASE) && state->count<RO_LEASE_MAX) {
        struct ro_record trigger;
        if(!ro_get(RO_LEASE,state->next_lease,&trigger))return;
        state->next_lease++;
        if(trigger.length!=12 || trigger.payload[0]!=0 || trigger.payload[1]!=4) {
            state->ignored++;continue;
        }
        /* The assigned instance is dynamic (physical r13 used15).
         * Keep raw provenance; this is a candidate, not an owner verdict. */
        state->late_trigger=trigger;state->late_pending=1;
        state->cm_request_valid=state->cm_pending=state->cm_done=0;
        rw_take(state,io,&trigger,0);
        return; /* at most one snapshot in each existing worker iteration */
    }
    if(state->cm_pending&&state->count<RO_LEASE_MAX){
        rw_take(state,io,&state->late_trigger,RW_PHASE_CM);
        state->cm_pending=state->late_pending=0;state->cm_done=1;
        return;
    }
    if(state->late_pending && state->count<RO_LEASE_MAX &&
       io->ms(io->ctx)-state->late_trigger.ms>=RW_LATE_MS) {
        state->late_pending=0;
        rw_take(state,io,&state->late_trigger,1);
    }
}
