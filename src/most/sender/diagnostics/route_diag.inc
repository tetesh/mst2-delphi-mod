/* Included in aavideo worker translation unit after its checked reader and
 * formatting helpers. No native gfxclient or ready/admission change. */
#include "route_worker.h"
#include "rx_observer.h"
static struct rw_state route_state;
static int route_diag_read(void *ctx,uint32_t a,void *dst,unsigned n) {
    (void)ctx;if(g_clock_bad)return -1;return eg_rd(a,dst,n);
}
static uint32_t route_diag_ms(void *ctx){(void)ctx;return now_ms();}
static int route_diag_go(void *ctx){(void)ctx;return file_exists(F_GO);}
static const struct rw_io route_diag_io={route_diag_read,route_diag_ms,route_diag_go,0};
static void route_diag_start(void){ro_bind_clock(eg_time);rw_reset(&route_state);}
static void route_diag_poll(void) {
    if(eg_install_result==0 && !g_clock_bad){
        rw_poll(&route_state,&route_diag_io);
        /* Existing published RX copies only, at most RX_MAX. Re-scan
         * incomplete holes next iteration; do not block on a callback or
         * lose a later published accept behind an unreadable record. */
        for(unsigned i=0;i<rx_count();i++){
            struct rx_record r;if(!rx_get(i,&r))continue;
            struct ro_record phase={0};
            phase.seq=r.sequence;phase.ms=r.ms;phase.stage=4;phase.node=r.node;
            phase.fb=r.fb;phase.instance=r.inst;phase.function=r.fn;
            phase.operation=r.op;phase.length=r.length;phase.result=r.result;
            for(unsigned j=0;j<32u;j++)phase.payload[j]=r.payload[j];
            rw_note_cm(&route_state,&phase);
        }
    }
}
/* Every line is <=384 bytes by field construction; fixed ring budgets keep
 * this file below32KiB. A failed write stops the optional dump and records
 * failure without changing control/GO/restore behavior. */
#define RD_DEC(key,value) do{n+=scpy(b+n,key);n+=u2s(b+n,(unsigned)(value));}while(0)
#define RD_HEX(key,value) do{n+=scpy(b+n,key);n+=x2s(b+n,(unsigned)(value));}while(0)
static int route_diag_line(int fd,char *b,unsigned n) {
    if(n>=384u)return 0;b[n++]='\n';return write(fd,b,n)==(long)n;
}
static int route_diag_socket(int fd,const char *name,unsigned i,const struct pair_socket *s) {
    char b[384];unsigned n=0;n+=scpy(b+n,name);RD_DEC(" i=",i);
    RD_HEX(" ptr=",s->address);RD_HEX(" vt=",s->vtable);
    RD_HEX(" width=",s->width);RD_HEX(" label=",s->label);
    RD_HEX(" handle=",s->handle);RD_DEC(" created=",s->created);
    return route_diag_line(fd,b,n);
}
static void route_diag_dump(void) {
    int fd=open(ppath("route.txt"),Q_WRONLY|Q_CREAT|Q_TRUNC,0600);
    if(fd<0){log_line("route dump failed",1,0,0);return;}
    char b[384];unsigned n=0,ok=0,written=0,unpublished=0;
    n+=scpy(b+n,"ROUTE1 nonce=");n+=scpy(b+n,g_nonce);
    RD_HEX(" install=",eg_install_result);RD_DEC(" dump_ms=",now_ms());
    RD_DEC(" lease=",ro_count(RO_LEASE));RD_DEC(" lease_dropped=",ro_dropped(RO_LEASE));
    RD_DEC(" stream=",ro_count(RO_STREAM));RD_DEC(" stream_dropped=",ro_dropped(RO_STREAM));
    RD_DEC(" pairs=",route_state.count);RD_DEC(" ignored=",route_state.ignored);
    RD_DEC(" go_skips=",route_state.go_skips);
    if(!route_diag_line(fd,b,n))goto done;
    for(unsigned kind=0;kind<2u;kind++)for(unsigned i=0;i<ro_count(kind);i++) {
        struct ro_record r;n=0;
        if(!ro_get(kind,i,&r)) {
            n+=scpy(b+n,"route_unpublished");RD_DEC(" kind=",kind);RD_DEC(" i=",i);
            if(!route_diag_line(fd,b,n))goto done;unpublished++;continue;
        }
        n+=scpy(b+n,"route");RD_DEC(" seq=",r.seq);RD_DEC(" ms=",r.ms);
        RD_DEC(" stage=",r.stage);RD_HEX(" node=",r.node);RD_HEX(" fb=",r.fb);
        RD_DEC(" inst=",r.instance);RD_HEX(" fn=",r.function);RD_DEC(" op=",r.operation);
        RD_HEX(" identity=",r.identity);RD_HEX(" result=",r.result);
        RD_DEC(" len=",r.length);n+=scpy(b+n," data=");
        n+=b2h(b+n,r.payload,r.length<32u?r.length:32u);
        if(!route_diag_line(fd,b,n))goto done;written++;
    }
    for(unsigned i=0;i<route_state.count;i++) {
        const struct rw_pair *p=&route_state.pairs[i];const struct pair_observed *o=&p->observed;
        n=0;n+=scpy(b+n,"pair");RD_DEC(" i=",i);RD_DEC(" trigger=",p->trigger.seq);
        RD_DEC(" start=",p->start_ms);RD_DEC(" end=",p->end_ms);
        RD_DEC(" phase=",p->phase);
        RD_DEC(" elapsed=",p->end_ms-p->start_ms);RD_DEC(" stop=",p->stop_reason);
        RD_DEC(" actual_reads=",p->actual_reads);RD_DEC(" reads=",o->reads);
        RD_DEC(" status=",o->status);RD_HEX(" flags=",o->flags);
        RD_HEX(" connection=",o->connection_handle);RD_HEX(" lifecycle=",o->lifecycle);
        if(!route_diag_line(fd,b,n))goto done;
        if(p->phase==RW_PHASE_CM){
            const struct ro_record *r=&p->phase_trigger;n=0;n+=scpy(b+n,"phase_cm");
            RD_DEC(" i=",i);RD_DEC(" request_seq=",p->phase_request);RD_DEC(" seq=",r->seq);
            RD_DEC(" ms=",r->ms);RD_DEC(" stage=",r->stage);RD_HEX(" node=",r->node);
            RD_HEX(" fb=",r->fb);RD_DEC(" inst=",r->instance);RD_HEX(" fn=",r->function);
            RD_DEC(" op=",r->operation);RD_HEX(" result=",r->result);RD_DEC(" len=",r->length);
            n+=scpy(b+n," data=");n+=b2h(b+n,r->payload,r->length<32u?r->length:32u);
            if(!route_diag_line(fd,b,n))goto done;
        }
        n=0;n+=scpy(b+n,"tree");RD_DEC(" i=",i);RD_HEX(" manager=",o->manager);
        RD_HEX(" head=",o->head);RD_HEX(" root=",o->root);RD_HEX(" node=",o->node);
        RD_DEC(" key=",o->key);RD_DEC(" allocation_index=",o->allocation_index);
        if(!route_diag_line(fd,b,n))goto done;
        if(!route_diag_socket(fd,"source",i,&o->source) ||
           !route_diag_socket(fd,"network",i,&o->network))goto done;
    }
    n=0;n+=scpy(b+n,"ROUTE_COMPLETE");RD_DEC(" records=",written);
    RD_DEC(" unpublished=",unpublished);RD_DEC(" pairs=",route_state.count);
    if(!route_diag_line(fd,b,n))goto done;ok=1;
done:
    if(close(fd)!=0)ok=0;
    if(!ok)log_line("route dump failed",2,0,0);
}
#undef RD_DEC
#undef RD_HEX
