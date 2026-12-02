#ifndef AIDNAV_ROUTE_WORKER_H
#define AIDNAV_ROUTE_WORKER_H
#include "route_observer.h"
#include "pair_snapshot.h"
#define RW_BUDGET_MS 40u
#define RW_LATE_MS 60000u
#define RW_STOP_BUDGET 1u
#define RW_STOP_GO 2u
#define RW_PHASE_CM 2u
struct rw_pair {
    struct ro_record trigger;
    struct pair_observed observed;
    uint32_t start_ms,end_ms,stop_reason,actual_reads,phase;
    struct ro_record phase_trigger;
    uint32_t phase_request;
};
struct rw_state {
    uint32_t next_lease,count,ignored,go_skips;
    struct rw_pair pairs[RO_LEASE_MAX];
    struct ro_record late_trigger;
    uint32_t late_pending;
    struct ro_record cm_request,cm_reply;
    uint32_t cm_request_valid,cm_pending,cm_done;
};
struct rw_io {
    pair_reader read;
    uint32_t (*ms)(void *);
    int (*go_live)(void *);
    void *ctx;
};
/* Worker context only. One candidate snapshot per poll, never during known
 * GO. The time budget is soft: one blocking read may overrun it. Every
 * overrun or observed GO discards snapshot fields and records the reason.
 * Trigger is an observed candidate F0A; native ownership is correlated
 * offline from raw payload/context/time, not inferred by this observer. */
void rw_reset(struct rw_state *);
void rw_poll(struct rw_state *,const struct rw_io *);
/* Worker-side copies of existing RX records only. A matched request/accept
 * selects an observation phase; it never grants TX or proves INIC success. */
void rw_note_cm(struct rw_state *,const struct ro_record *);
#endif
