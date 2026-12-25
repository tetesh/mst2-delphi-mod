/* Single-worker bridge between the SAL mutation journal and the native CM
 * owner. A child request is a correlation key, never proof of completion. */
#include "cm_owner_native.h"
#include "cm_owner_posix.h"
#include "cm_owner_proc.h"

static struct {
    struct cmoc_mapping map;
    struct cmoc_owner owner;
    struct cmoc_record staged, prepared, graph, previous, cancel_request, cancel_terminal;
    uint32_t epoch, serial, graph_bound, prepared_valid, retired, failed;
    uint32_t staged_epoch, staged_slots, staged_coid, staged_binding, next_child_epoch;
    unsigned tick_at, coid, binding, reset_active, reset_closed, registrations;
    unsigned cancel_state, cancel_refused_serial, proc_started;
} cm_runtime;

static void permanent_revoke(struct permanent_runtime *, unsigned);

static int cm_runtime_pending(enum cmown_result result)
{
    return result==CMOWN_BUSY || result==CMOWN_WAITING;
}

static enum cmown_result cm_runtime_start(void)
{
    enum cmown_result installed=cmown_install(0);
    if(cm_runtime_pending(installed)) return CMOWN_BUSY;
    if(installed!=CMOWN_DONE) return CMOWN_REFUSED;
    cm_runtime.owner = (struct cmoc_owner){(uint32_t)g_perm_boot,
        (uint32_t)(g_perm_boot >> 32), g_perm_pid, (uint32_t)g_perm_parent_start,
        (uint32_t)(g_perm_parent_start >> 32)};
    /* Retain a successfully created mapping while a failed observer thread
     * creation is retried. No client has started and no CM request exists. */
    if (!cm_runtime.map.page &&
        !cmoc_map_create(&cm_runtime.map, ppath(CMOC_PAGE_FILE), &cm_runtime.owner))
        return CMOWN_WAITING;
    if (!cmoc_map_current(&cm_runtime.map, ppath(CMOC_PAGE_FILE), &cm_runtime.owner))
        return CMOWN_WAITING;
    if (!cm_runtime.proc_started) {
        if (!cm_proc_start()) return CMOWN_WAITING;
        cm_runtime.proc_started = 1;
    }
    return CMOWN_DONE;
}

static int cm_runtime_close_pending(void)
{
    return cm_runtime.staged_epoch ||
           ((cm_runtime.prepared_valid || cm_runtime.graph_bound) && !cm_runtime.reset_closed);
}

static int cm_runtime_record(const struct cmoc_record *request, unsigned slot,
                             unsigned function, unsigned tag, unsigned result,
                             struct release_record *out)
{
    struct release_record r;
    if (!release_read(&g_perm_map.page->mutation[slot], &r) ||
        r.generation != request->field[CMOC_F_GENERATION] ||
        r.context != request->field[CMOC_F_CONTEXT] || r.function != function ||
        r.tag != tag || r.state != ACKED || r.result != result) return 0;
    if (out) *out = r;
    return 1;
}

static int cm_runtime_not_submitted(const struct cmoc_record *r, unsigned slot)
{
    const struct release_lane *lane = &g_perm_map.page->mutation[slot];
    struct release_record old;
    return !aa_perm_get(&lane->sequence) || (release_read(lane, &old) &&
        (old.generation < r->field[CMOC_F_GENERATION] ||
         (old.generation == r->field[CMOC_F_GENERATION] && old.state == NOT_SUBMITTED)));
}

static int cm_runtime_prefix_same(const struct cmoc_record *a, const struct cmoc_record *b)
{
    for (unsigned i = CMOC_F_BOOT_LO; i <= CMOC_F_INSTANCE; ++i)
        if (a->field[i] != b->field[i]) return 0;
    return 1;
}

/* The successful registration is retained through the source lifetime.
 * Unregistration is permitted only after the native source is retired and
 * the exact allocator release is acknowledged. Raw registry snapshots are
 * deliberately not used as authority. */
static int cm_runtime_registration(const struct cmoc_record *r)
{
    return cm_runtime_record(r, MUT_REG_CD, 0xf00u, 0xcd01u,
                              r->field[CMOC_F_INSTANCE], 0) &&
        (cm_runtime_not_submitted(r, MUT_UNREG_CD) || cm_runtime.retired);
}

static int cm_runtime_lease(const struct cmoc_record *r, int releasing)
{
    struct release_record allocation, release;
    if (!cm_runtime_registration(r) || !cm_runtime_record(r, MUT_ALLOCATE,
        0xf0au, r->field[CMOC_F_ALLOC_WORD], 0, &allocation) ||
        allocation.resource != r->field[CMOC_F_INSTANCE] << 16 ||
        allocation.endpoint != 0xffff0000u) return 0;
    if (!releasing) return 1;
    return cm_runtime_record(r, MUT_RELEASE, 0xf0bu,
        r->field[CMOC_F_ALLOC_WORD], 0, &release) &&
        release.resource == ((r->field[CMOC_F_INSTANCE] << 16) | r->field[CMOC_F_HANDLE]) &&
        release.endpoint == 0xffff0000u;
}

static int cm_runtime_process_key(const struct cmoc_record *r, struct cm_proc_key *key)
{
    const uint32_t *f = r->field;
    uint64_t child_start = (uint64_t)f[CMOC_F_CHILD_START_HI] << 32 |
                          f[CMOC_F_CHILD_START_LO];
    if (f[CMOC_F_BOOT_LO] != cm_runtime.owner.boot_lo ||
        f[CMOC_F_BOOT_HI] != cm_runtime.owner.boot_hi ||
        f[CMOC_F_PARENT_PID] != g_perm_pid ||
        f[CMOC_F_PARENT_START_LO] != (uint32_t)g_perm_parent_start ||
        f[CMOC_F_PARENT_START_HI] != (uint32_t)(g_perm_parent_start >> 32) ||
        !f[CMOC_F_CHILD_PID] || f[CMOC_F_CHILD_PID] != (unsigned)endpoint_client_pid ||
        f[CMOC_F_CHILD_PID] != aa_perm_get(&g_perm_map.page->child_pid) || !child_start ||
        child_start != ((uint64_t)aa_perm_get(&g_perm_map.page->child_start_hi) << 32 |
                        aa_perm_get(&g_perm_map.page->child_start_lo))) return 0;
    *key = (struct cm_proc_key){
        .boot = g_perm_boot, .generation = f[CMOC_F_GENERATION],
        .parent_pid = g_perm_pid, .parent_start = g_perm_parent_start,
        .child_pid = f[CMOC_F_CHILD_PID], .child_start = child_start,
    };
    return 1;
}

static int cm_runtime_empty_prepared(const struct cmoc_record *r)
{
    struct release_record a;
    if (r->field[CMOC_F_CM_PHASE] != 0u && r->field[CMOC_F_CM_PHASE] != 3u) return 0;
    if (cm_runtime_not_submitted(r, MUT_ALLOCATE)) return 1;
    return release_read(&g_perm_map.page->mutation[MUT_ALLOCATE], &a) &&
        a.generation == r->field[CMOC_F_GENERATION] && a.context == r->field[CMOC_F_CONTEXT] &&
        a.function == 0xf0au && a.tag == r->field[CMOC_F_ALLOC_WORD] && a.state == ACKED && a.result;
}

static int cm_runtime_cancel_confirmed(uint32_t generation)
{
    return cm_runtime.cancel_state && !cm_runtime.failed && !cm_runtime_close_pending() &&
           cm_runtime.cancel_request.field[CMOC_F_GENERATION]==generation &&
           cm_runtime.coid==(unsigned)direct_coid && cm_runtime.binding==direct_binding.new_coid;
}

static int cm_runtime_cancel_tx(const struct permanent_runtime *rt)
{
    unsigned flags=rt->command.state;
    return aa_perm_drain_proven(flags) && (flags&AA_PERM_ROUTE) && (flags&AA_PERM_CANCEL_OWN) &&
           rt->tx.fd<0 && !rt->stream.prepared.active && !rt->tx_io_pending &&
           !rt->tx_error && !g_clock_bad && (!rt->tx_attempted || !(rd32(A_BUSY)&1u)) &&
           aa_perm_get(&g_perm_map.page->tx_drained_generation)==rt->command.generation &&
           aa_perm_get(&g_perm_map.page->tx_drained_id)==rt->tx_id;
}

static int cm_runtime_cancel_empty_ledger(const struct cmoc_record *r)
{
    const uint32_t *f=r->field;
    if(f[CMOC_F_FLAGS]!=CMOC_PREPARE || f[CMOC_F_HANDLE] || f[CMOC_F_LABEL] ||
       f[CMOC_F_WIDTH] || f[CMOC_F_CM_BUILD_TAG] || f[CMOC_F_CM_REMOVE_TAG] ||
       !cm_runtime_empty_prepared(r) || !cm_runtime_not_submitted(r,MUT_RELEASE) ||
       !cm_runtime_not_submitted(r,MUT_CONNECT) || !cm_runtime_not_submitted(r,MUT_DISCONNECT) ||
       !cm_runtime_not_submitted(r,MUT_MAP)) return 0;
    if(cm_runtime_not_submitted(r,MUT_ALLOCATE)) return 1;
    struct release_record refused;
    return release_read(&g_perm_map.page->mutation[MUT_ALLOCATE],&refused) &&
           refused.generation==f[CMOC_F_GENERATION] && refused.context==f[CMOC_F_CONTEXT] &&
           refused.function==0xf0au && refused.tag==f[CMOC_F_ALLOC_WORD] &&
           refused.state==ACKED && refused.result && refused.resource==f[CMOC_F_INSTANCE]<<16 &&
           refused.endpoint==0xffff0000u;
}

static enum cmown_result cm_runtime_cancel_f0b(const struct cmoc_record *request,
                                              uint32_t *submitted_handle,int *acked)
{
    const uint32_t *f=request->field;
    *submitted_handle=UINT32_MAX;
    *acked=0;
    if(cm_runtime_not_submitted(request,MUT_RELEASE)) return CMOWN_DONE;
    struct release_record r;
    if(!release_read(&g_perm_map.page->mutation[MUT_RELEASE],&r) ||
       r.state==SUBMITTING) return CMOWN_WAITING;
    if(r.generation!=f[CMOC_F_GENERATION] || r.context!=f[CMOC_F_CONTEXT] ||
       r.function!=0xf0bu || r.tag!=f[CMOC_F_ALLOC_WORD] ||
       (r.resource>>16)!=f[CMOC_F_INSTANCE] || r.endpoint!=0xffff0000u ||
       (r.state!=SUBMITTED && r.state!=DELIVERY_UNKNOWN && (r.state!=ACKED || r.result)))
        return CMOWN_REFUSED;
    *submitted_handle=r.resource&0xffffu;
    *acked=r.state==ACKED;
    return CMOWN_DONE;
}

static enum cmown_result cm_runtime_cancel_allocation(const struct cmoc_record *request,
                                                     struct cmoc_record *response)
{
    const uint32_t *f=request->field;
    if(!cm_runtime.prepared_valid || cm_runtime.graph_bound ||
       f[CMOC_F_OWNER_EPOCH]!=cm_runtime.epoch || f[CMOC_F_HANDLE] ||
       f[CMOC_F_LABEL] || f[CMOC_F_WIDTH] || f[CMOC_F_CM_BUILD_TAG] || f[CMOC_F_CM_REMOVE_TAG] ||
       (f[CMOC_F_CM_PHASE]!=0u && f[CMOC_F_CM_PHASE]!=3u) ||
       !cm_runtime_not_submitted(request,MUT_CONNECT) ||
       !cm_runtime_not_submitted(request,MUT_DISCONNECT) ||
       !cm_runtime_not_submitted(request,MUT_MAP) ||
       cm_runtime_not_submitted(request,MUT_ALLOCATE) || !cm_runtime_registration(request))
        return CMOWN_REFUSED;
    struct release_record a;
    if(!release_read(&g_perm_map.page->mutation[MUT_ALLOCATE],&a) ||
       a.state==SUBMITTING) return CMOWN_WAITING;
    if(a.generation!=f[CMOC_F_GENERATION] || a.context!=f[CMOC_F_CONTEXT] ||
       a.function!=0xf0au || a.tag!=f[CMOC_F_ALLOC_WORD] ||
       a.resource!=f[CMOC_F_INSTANCE]<<16 || a.endpoint!=0xffff0000u ||
       (a.state!=SUBMITTED && a.state!=DELIVERY_UNKNOWN && (a.state!=ACKED || a.result)))
        return CMOWN_REFUSED;
    uint32_t submitted_handle;
    int acked;
    enum cmown_result result=cm_runtime_cancel_f0b(request,&submitted_handle,&acked);
    if(result!=CMOWN_DONE) return result;
    result=cmown_cancel_allocation(request,submitted_handle,response);
    if(result==CMOWN_NOTICE) {
        response->field[CMOC_F_STATE]=CMOC_STATE_CANCEL_RELEASE;
        response->field[CMOC_F_FLAGS]=f[CMOC_F_FLAGS]|CMOC_VALID;
    } else if(result==CMOWN_DONE) {
        response->field[CMOC_F_STATE]=CMOC_STATE_CANCELLED_EMPTY;
        response->field[CMOC_F_FLAGS]=f[CMOC_F_FLAGS]|CMOC_VALID|
                                      (acked ? CMOC_RELEASE_CONFIRMED : CMOC_NATIVE_RELEASE);
    }
    return result;
}

static enum cmown_result cm_runtime_cancel_graph(const struct cmoc_record *request,
                                                struct cmoc_record *response)
{
    const uint32_t *f=request->field;
    const unsigned graph=CMOC_GRAPH|CMOC_ALLOCATED;
    if(!cm_runtime.graph_bound || f[CMOC_F_OWNER_EPOCH]!=cm_runtime.epoch ||
       !cmoc_identity_same(request,&cm_runtime.graph) ||
       (f[CMOC_F_FLAGS]!=graph && f[CMOC_F_FLAGS]!=(graph|CMOC_REMOVE_SEEN)) ||
       (f[CMOC_F_CM_PHASE]==4u && f[CMOC_F_FLAGS]!=graph) ||
       (f[CMOC_F_CM_PHASE]!=2u && f[CMOC_F_CM_PHASE]!=4u &&
                                 ((f[CMOC_F_CM_PHASE]!=5u && f[CMOC_F_CM_PHASE]!=6u) ||
                                  !(f[CMOC_F_FLAGS]&CMOC_REMOVE_SEEN))) ||
       !cm_runtime_lease(request,0)) return CMOWN_REFUSED;
    uint32_t submitted_handle;
    int acked;
    enum cmown_result result=cm_runtime_cancel_f0b(request,&submitted_handle,&acked);
    if(result!=CMOWN_DONE) return result;
    int submitted=submitted_handle!=UINT32_MAX;
    if(submitted && submitted_handle!=f[CMOC_F_HANDLE]) return CMOWN_REFUSED;
    unsigned permission=CMOC_STATE_NONE;
    result=cmown_cancel_graph(request,submitted,acked,&permission);
    if(result==CMOWN_NOTICE && !submitted &&
       (permission==CMOC_STATE_CANCEL_RELEASE ||
        (permission==CMOC_STATE_CANCEL_REMOVE && f[CMOC_F_CM_PHASE]==2u))) {
        response->field[CMOC_F_STATE]=permission;
        response->field[CMOC_F_FLAGS]=f[CMOC_F_FLAGS]|CMOC_VALID;
        return result;
    }
    if(result!=CMOWN_DONE) return result==CMOWN_NOTICE ? CMOWN_REFUSED : result;
    response->field[CMOC_F_STATE]=CMOC_STATE_CANCELLED_GRAPH;
    response->field[CMOC_F_FLAGS]=f[CMOC_F_FLAGS]|CMOC_VALID|CMOC_SOURCE_RETIRED|
                                  (acked ? CMOC_RELEASE_CONFIRMED : CMOC_NATIVE_RELEASE);
    return CMOWN_DONE;
}

static enum cmown_result cm_runtime_cancel(const struct cmoc_record *request,
                                          struct cmoc_record *response)
{
    const uint32_t *f=request->field;
    if(cm_runtime.cancel_state &&
       cm_runtime.cancel_request.field[CMOC_F_GENERATION]==f[CMOC_F_GENERATION]) {
        for(unsigned i=0;i<CMOC_RECORD_WORDS;i++)
            if(i!=CMOC_F_SERIAL && i!=CMOC_F_STAMP_MS &&
               f[i]!=cm_runtime.cancel_request.field[i]) return CMOWN_REFUSED;
        if(cm_runtime.coid!=(uint32_t)direct_coid ||
           cm_runtime.binding!=direct_binding.new_coid) return CMOWN_REFUSED;
        *response=cm_runtime.cancel_terminal;
        response->field[CMOC_F_SERIAL]=f[CMOC_F_SERIAL];
        return CMOWN_DONE;
    }
    if(f[CMOC_F_STATE] || f[CMOC_F_ERROR] || f[CMOC_F_RESET_EPOCH] ||
       f[CMOC_F_RESET_SERIAL] || f[CMOC_F_PEER] || f[CMOC_F_ALLOC_VERSION]) return CMOWN_REFUSED;
    for(unsigned i=CMOC_F_EVENT_SERIAL;i<=CMOC_F_OP_TAG;i++)
        if(f[i]) return CMOWN_REFUSED;
    uint32_t expected_epoch=cm_runtime.prepared_valid ? cm_runtime.epoch : cm_runtime.staged_epoch;
    if(f[CMOC_F_OWNER_EPOCH] && f[CMOC_F_OWNER_EPOCH]!=expected_epoch) return CMOWN_REFUSED;
    if(!cm_runtime.graph_bound && cm_runtime_cancel_empty_ledger(request)) {
        enum cmown_result result=cmown_cancel_empty(request,expected_epoch,cm_runtime.prepared_valid);
        if(result!=CMOWN_DONE) return result;
        response->field[CMOC_F_STATE]=CMOC_STATE_CANCELLED_EMPTY;
        response->field[CMOC_F_FLAGS]=CMOC_VALID|CMOC_PREPARE;
    } else {
        enum cmown_result result = f[CMOC_F_FLAGS]==(CMOC_PREPARE|CMOC_ALLOCATED) ?
            cm_runtime_cancel_allocation(request,response) : cm_runtime_cancel_graph(request,response);
        if(result!=CMOWN_DONE) return result;
    }
    response->field[CMOC_F_OWNER_EPOCH]=f[CMOC_F_OWNER_EPOCH];
    cm_runtime.prepared_valid=cm_runtime.graph_bound=cm_runtime.staged_epoch=0;
    cm_runtime.reset_active=cm_runtime.reset_closed=cm_runtime.failed=0;
    cm_runtime.retired=1;
    cm_runtime.coid=(uint32_t)direct_coid;
    cm_runtime.binding=direct_binding.new_coid;
    cm_runtime.cancel_request=*request;
    cm_runtime.cancel_terminal=*response;
    cm_runtime.cancel_state=response->field[CMOC_F_STATE];
    return CMOWN_DONE;
}

#include "cm_reset_runtime.inc"

static enum cmown_result cm_runtime_prepare(const struct cmoc_record *request)
{
    uint32_t slots=registration_slots(request);
    if(cm_runtime.staged_epoch) {
        if(!cm_runtime_prefix_same(request,&cm_runtime.staged) || slots!=cm_runtime.staged_slots ||
           cm_runtime.staged_coid!=(uint32_t)direct_coid ||
           cm_runtime.staged_binding!=direct_binding.new_coid) return CMOWN_REFUSED;
    } else {
        uint32_t epoch=0;
        enum cmown_result prepared=cmown_prepare(&epoch);
        if(prepared!=CMOWN_DONE) return prepared;
        if(!epoch) return CMOWN_REFUSED;
        cm_runtime.staged_epoch=epoch;
        cm_runtime.staged=*request;
        cm_runtime.staged_slots=slots;
        cm_runtime.staged_coid=(uint32_t)direct_coid;
        cm_runtime.staged_binding=direct_binding.new_coid;
    }
    enum cmown_result armed=cmown_watch(request,cm_runtime.staged_epoch,slots);
    if(armed!=CMOWN_DONE) return armed;
    cm_runtime.prepared=*request;
    cm_runtime.registrations=slots;
    cm_runtime.coid=cm_runtime.staged_coid;
    cm_runtime.binding=cm_runtime.staged_binding;
    cm_runtime.epoch=cm_runtime.staged_epoch;
    cm_runtime.staged_epoch=0;
    cm_runtime.reset_active=cm_runtime.reset_closed=0;
    cm_runtime.prepared_valid=1;
    cm_runtime.graph_bound=cm_runtime.retired=0;
    cm_runtime.cancel_state=cm_runtime.cancel_refused_serial=0;
    return CMOWN_DONE;
}

static int cm_runtime_close_same(const struct cmoc_record *request)
{
    const struct cmoc_record *previous=&cm_runtime.previous;
    if(previous->field[CMOC_F_ACTION]!=CMOC_ACTION_RELEASED ||
       !cmoc_identity_same(request,previous) || !cmoc_identity_same(request,&cm_runtime.graph) ||
       request->field[CMOC_F_SERIAL]<=cm_runtime.serial) return 0;
    for(unsigned i=CMOC_F_OWNER_EPOCH;i<=CMOC_F_FLAGS;++i)
        if(request->field[i]!=previous->field[i]) return 0;
    return 1;
}

static void cm_runtime_tick(struct permanent_runtime *runtime, unsigned loop_now)
{
    if (!cm_runtime.map.page || loop_now - cm_runtime.tick_at < AA_PERM_TICK_MS) return;
    cm_runtime.tick_at = loop_now;
    struct cmoc_record request, response;
    if (!cmoc_lane_read(&cm_runtime.map.page->request, &request)) return;
    /* A request can be published after the controller sampled its loop clock. */
    const unsigned now = now_ms();
    const uint32_t *f = request.field;
    unsigned action = f[CMOC_F_ACTION], error = 0;
    if(cm_runtime.cancel_state && action!=CMOC_ACTION_CANCEL_OWN &&
       f[CMOC_F_GENERATION]<=cm_runtime.cancel_request.field[CMOC_F_GENERATION]) return;
    /* The controller retains the old generation until its CLOSE barrier.
     * Records already superseded by a new generation confer no authority. */
    if (f[CMOC_F_GENERATION] < runtime->command.generation &&
        (!cm_runtime.prepared_valid || action == CMOC_ACTION_CLOSE || action == CMOC_ACTION_FINISH ||
         action == CMOC_ACTION_DISARM || action == CMOC_ACTION_CANCEL_OWN)) return;
    /* A completed reset may leave the exact retired record visible.
     * An earlier SERVICE cannot take its place. */
    if(f[CMOC_F_GENERATION]<runtime->command.generation && cm_runtime.retired &&
       action==CMOC_ACTION_RELEASED && f[CMOC_F_SERIAL]==cm_runtime.serial &&
       cm_runtime.previous.field[CMOC_F_ACTION]==CMOC_ACTION_RELEASED) {
        unsigned same=1;
        for(unsigned i=0;i<CMOC_RECORD_WORDS;i++)
            if(i!=CMOC_F_STAMP_MS && i!=CMOC_F_CM_PHASE &&
               f[i]!=cm_runtime.previous.field[i]) same=0;
        if(same)return;
    }
    if (action == CMOC_ACTION_CLOSE && !cm_runtime.prepared_valid &&
        f[CMOC_F_SERIAL] == cm_runtime.serial &&
        cm_runtime.previous.field[CMOC_F_ACTION] == CMOC_ACTION_CLOSE) {
        int same = 1;
        for (unsigned i = 0; i < CMOC_RECORD_WORDS; ++i)
            if (i != CMOC_F_STAMP_MS && f[i] != cm_runtime.previous.field[i]) same = 0;
        if (same) return; /* CLOSE is a one-shot terminal, not a heartbeat. */
    }
    response = request;
    response.field[CMOC_F_STATE] = CMOC_STATE_NONE;
    response.field[CMOC_F_FLAGS] = response.field[CMOC_F_ERROR] = 0;
    response.field[CMOC_F_OWNER_EPOCH] =
        action==CMOC_ACTION_CANCEL_OWN ? f[CMOC_F_OWNER_EPOCH] : cm_runtime.epoch;
    struct cm_proc_key key;
    if (!cmoc_map_current(&cm_runtime.map, ppath(CMOC_PAGE_FILE), &cm_runtime.owner) ||
        !cmown_installed() || !cm_runtime_process_key(&request, &key)) error = CMOC_ERROR_OWNER;
    else if (!f[CMOC_F_GENERATION] || f[CMOC_F_GENERATION] != runtime->command.generation ||
             !f[CMOC_F_SERIAL] || f[CMOC_F_SERIAL] < cm_runtime.serial) error = CMOC_ERROR_GENERATION;
    else if (!aa_perm_fresh(now, f[CMOC_F_STAMP_MS], CMOC_TTL_MS)) {
        /* No heartbeat renewal and no permission. A paused, unchanged
         * process may ask again after a new observation. */
        if(action!=CMOC_ACTION_CLOSE && action!=CMOC_ACTION_CANCEL_OWN &&
           !((action==CMOC_ACTION_FINISH && cm_runtime.reset_closed) ||
             (action==CMOC_ACTION_DISARM && !cm_runtime.prepared_valid)))
            permanent_revoke(runtime,now);
        return;
    }
    else if (cm_runtime.failed &&
             (action!=CMOC_ACTION_CANCEL_OWN ||
              cm_runtime.failed==CMOC_ERROR_EXHAUSTED ||
              cm_runtime.failed==CMOC_ERROR_NATIVE_PIN ||
              cm_runtime.failed==CMOC_ERROR_NATIVE_INSTALL ||
              cm_runtime.failed==CMOC_ERROR_NATIVE_UNSTABLE)) error = cm_runtime.failed;
    else if (!permanent_route_owned()) error = CMOC_ERROR_ROUTE;
    else if (!f[CMOC_F_CONTEXT] || !f[CMOC_F_TOKEN] || !f[CMOC_F_ALLOC_WORD] ||
             f[CMOC_F_INSTANCE] > 254u) error = CMOC_ERROR_LEASE;
    if (!error) {
        enum cm_proc_state processes = cm_proc_poll(&key, now);
        if (processes == CM_PROC_PENDING) return; /* No authority or timestamp renewal. */
        if (processes != CM_PROC_VALID) error = CMOC_ERROR_OWNER;
    }
    for (unsigned i = CMOC_F_RESERVED_FIRST; !error && i < CMOC_RECORD_WORDS; ++i)
        if (f[i]) error = CMOC_ERROR_HEADER;
    if (!error && f[CMOC_F_SERIAL] == cm_runtime.serial) {
        for (unsigned i = 0; i < CMOC_RECORD_WORDS; ++i)
            if (i!=CMOC_F_STAMP_MS && (i!=CMOC_F_CM_PHASE ||
                action==CMOC_ACTION_RECONCILE || action==CMOC_ACTION_FINISH ||
                action==CMOC_ACTION_DISARM || action==CMOC_ACTION_CLOSE ||
                action==CMOC_ACTION_CANCEL_OWN) &&
               f[i]!=cm_runtime.previous.field[i]) error=CMOC_ERROR_MUTATION;
    }
    if (!error && action == CMOC_ACTION_CLOSE && f[CMOC_F_SERIAL] == cm_runtime.serial &&
        !cm_runtime.prepared_valid) return; /* already accepted, idempotent */
    int reconciling = action == CMOC_ACTION_RECONCILE || action == CMOC_ACTION_FINISH;
    int prepared = cm_runtime.prepared_valid && cm_runtime_prefix_same(&request,&cm_runtime.prepared);
    if(!error && cm_runtime.prepared_valid && !prepared &&
       (!cm_runtime.reset_closed || cm_runtime.prepared.field[CMOC_F_GENERATION]==f[CMOC_F_GENERATION]))
        error=CMOC_ERROR_MUTATION;
    if(!error && cm_runtime.staged_epoch &&
       (!cm_runtime_prefix_same(&request,&cm_runtime.staged) ||
        cm_runtime.staged_coid!=(uint32_t)direct_coid ||
        cm_runtime.staged_binding!=direct_binding.new_coid ||
        (action!=CMOC_ACTION_DISARM && action!=CMOC_ACTION_CANCEL_OWN &&
         (action!=CMOC_ACTION_BIND || f[CMOC_F_FLAGS]!=CMOC_PREPARE))))
        error=CMOC_ERROR_MUTATION;
    if (!error && (prepared || reconciling) &&
        (cm_runtime.coid != (uint32_t)direct_coid || cm_runtime.binding != direct_binding.new_coid))
        error = CMOC_ERROR_ROUTE;
    if (!error && action==CMOC_ACTION_CANCEL_OWN) {
        if(!cm_runtime_cancel_tx(runtime)) return;
        if(f[CMOC_F_SERIAL]==cm_runtime.cancel_refused_serial) return;
        enum cmown_result cancelled=cm_runtime_cancel(&request,&response);
        if(cm_runtime_pending(cancelled)) return;
        if(cancelled!=CMOWN_DONE && cancelled!=CMOWN_NOTICE) {
            error=CMOC_ERROR_CANCEL_OWN;
            cm_runtime.cancel_refused_serial=f[CMOC_F_SERIAL];
        }
        goto publish;
    }
    if (!error && action==CMOC_ACTION_DISARM) {
        /* PREPARE can be revoked before the first reply reaches the child.
         * A zero epoch is accepted only with no submitted F0A. */
        int released=f[CMOC_F_FLAGS]==(CMOC_PREPARE|CMOC_ALLOCATED|CMOC_RELEASE_CONFIRMED);
        int empty=f[CMOC_F_FLAGS]==CMOC_PREPARE && cm_runtime_empty_prepared(&request) &&
                  cm_runtime_not_submitted(&request,MUT_RELEASE);
        /* After a stalled reply the child must issue a new serial.
         * Accept only a byte-for-byte repeat of the completed disarm,
         * excluding the serial and heartbeat stamp. */
        int repeated=cm_runtime.previous.field[CMOC_F_ACTION]==CMOC_ACTION_DISARM &&
                     cm_runtime.previous.field[CMOC_F_GENERATION]==f[CMOC_F_GENERATION];
        if(repeated) {
            for(unsigned i=0;i<CMOC_RECORD_WORDS;i++)
                if(i!=CMOC_F_STAMP_MS && i!=CMOC_F_SERIAL &&
                   f[i]!=cm_runtime.previous.field[i]) error=CMOC_ERROR_MUTATION;
            if(cm_runtime.coid!=(uint32_t)direct_coid || cm_runtime.binding!=direct_binding.new_coid)
                error=CMOC_ERROR_ROUTE;
        }
        if(!aa_perm_drain_proven(runtime->command.state) || !(runtime->command.state&AA_PERM_ROUTE))
            return;
        if(f[CMOC_F_RESET_SERIAL] || f[CMOC_F_RESET_EPOCH] || f[CMOC_F_PEER] ||
           f[CMOC_F_ALLOC_VERSION] || (f[CMOC_F_CM_PHASE]!=0 && f[CMOC_F_CM_PHASE]!=3) ||
           (prepared && cm_runtime.graph_bound) || (!prepared && !repeated &&
            (f[CMOC_F_OWNER_EPOCH] || !empty || !cm_runtime_not_submitted(&request,MUT_ALLOCATE))) ||
           (f[CMOC_F_OWNER_EPOCH] && f[CMOC_F_OWNER_EPOCH]!=cm_runtime.epoch) ||
           (!f[CMOC_F_OWNER_EPOCH] && !cm_runtime_not_submitted(&request,MUT_ALLOCATE)) ||
           (!empty && !(released && (repeated || cm_runtime_lease(&request,1))))) error=CMOC_ERROR_LEASE;
        if(!error && prepared){
            enum cmown_result ok=cmown_disarm(&request);
            if(cm_runtime_pending(ok))return;
            if(ok!=CMOWN_DONE)error=CMOC_ERROR_MUTATION;
        }
        if(!error){
            cm_runtime.prepared_valid=0;
            cm_runtime.staged_epoch=0;
            cm_runtime.coid=(uint32_t)direct_coid;
            cm_runtime.binding=direct_binding.new_coid;
            cm_runtime.reset_active=cm_runtime.reset_closed=0;
            response.field[CMOC_F_STATE]=CMOC_STATE_DISARMED;
            response.field[CMOC_F_FLAGS]=f[CMOC_F_FLAGS];
            response.field[CMOC_F_OWNER_EPOCH]=f[CMOC_F_OWNER_EPOCH];
        }
        goto publish;
    }
    if (!error && reconciling) {
        unsigned graph=(f[CMOC_F_FLAGS]&CMOC_GRAPH)!=0;
        unsigned phase=f[CMOC_F_CM_PHASE];
        unsigned allowed = CMOC_GRAPH|CMOC_PREPARE|CMOC_REMOVE_SEEN|CMOC_ALLOCATED|
                           CMOC_RELEASE_CONFIRMED|CMOC_D6_REGISTERED;
        if (!prepared || !cm_runtime.reset_active || f[CMOC_F_OWNER_EPOCH]!=cm_runtime.epoch ||
            !f[CMOC_F_RESET_EPOCH] || !f[CMOC_F_RESET_SERIAL] || !f[CMOC_F_ALLOC_VERSION] ||
            (!!(f[CMOC_F_FLAGS]&CMOC_PREPARE)==graph) ||
            (graph && (!(f[CMOC_F_FLAGS]&CMOC_ALLOCATED) ||
             !f[CMOC_F_CM_BUILD_TAG] || f[CMOC_F_CM_BUILD_TAG]>=0x8000u ||
             f[CMOC_F_CM_REMOVE_TAG]!=(f[CMOC_F_CM_BUILD_TAG]|0x8000u) ||
             (phase!=2 && phase!=5 && phase!=6) ||
             (action==CMOC_ACTION_FINISH && phase!=5))) ||
            (!graph && (cm_runtime.graph_bound || (phase!=0 && phase!=3))) ||
            (!(f[CMOC_F_FLAGS]&CMOC_ALLOCATED) && (f[CMOC_F_FLAGS]&CMOC_RELEASE_CONFIRMED)) ||
            (f[CMOC_F_FLAGS]&~allowed) ||
            (cm_runtime.graph_bound && !cmoc_identity_same(&request,&cm_runtime.graph)))
            error=CMOC_ERROR_MUTATION;
        else if (!aa_perm_drain_proven(runtime->command.state) ||
                 !(runtime->command.state&AA_PERM_ROUTE) || !reset_ledger(&request)) return;
    } else if (!error && (f[CMOC_F_RESET_SERIAL] || f[CMOC_F_RESET_EPOCH] || f[CMOC_F_ALLOC_VERSION] || f[CMOC_F_PEER]))
        error=CMOC_ERROR_HEADER;
    /* A cached PREPARE is never an epoch observation. Check even while
     * F0A or the first graph binding is outstanding. */
    if (!error && prepared &&
        (reconciling || action==CMOC_ACTION_BIND ||
         (cm_runtime.reset_active && action!=CMOC_ACTION_CLOSE))) {
        enum cmown_result current=cmown_refresh(&request,&response);
        if (cm_runtime_pending(current)) return;
        if (current==CMOWN_NOTICE) goto publish;
        if (current!=CMOWN_DONE || reconciling) error=CMOC_ERROR_MUTATION;
    }
    if (!error && action == CMOC_ACTION_BIND && f[CMOC_F_FLAGS] == CMOC_PREPARE) {
        if (!cm_runtime_registration(&request)) error = CMOC_ERROR_LEASE;
        else if (cm_runtime.prepared_valid && cm_runtime_prefix_same(&request, &cm_runtime.prepared)) {
            response.field[CMOC_F_STATE] = CMOC_STATE_BOUND;
            response.field[CMOC_F_FLAGS] = CMOC_PREPARE | CMOC_VALID;
        } else {
            enum cmown_result ready = cm_runtime_not_submitted(&request, MUT_ALLOCATE) &&
                       cm_runtime_not_submitted(&request, MUT_RELEASE) &&
                       cm_runtime_not_submitted(&request, MUT_UNREG_CD)
                       ? cm_runtime_prepare(&request) : CMOWN_REFUSED;
            if (cm_runtime_pending(ready)) return;
            if (ready!=CMOWN_DONE) error=CMOC_ERROR_SOURCE;
            else {
                response.field[CMOC_F_OWNER_EPOCH] = cm_runtime.epoch;
                response.field[CMOC_F_STATE] = CMOC_STATE_BOUND;
                response.field[CMOC_F_FLAGS] = CMOC_PREPARE | CMOC_VALID;
            }
        }
    } else if (!error && action == CMOC_ACTION_CLOSE && !cm_runtime.graph_bound &&
               cm_runtime.prepared_valid && cm_runtime_prefix_same(&request, &cm_runtime.prepared) &&
               f[CMOC_F_OWNER_EPOCH] == cm_runtime.epoch && cm_runtime_empty_prepared(&request)) {
        enum cmown_result ok=cmown_disarm(&request);
        if(cm_runtime_pending(ok))return;
        if(ok!=CMOWN_DONE)error=CMOC_ERROR_MUTATION;
        else cm_runtime.prepared_valid = 0;
    } else if (!error) {
        if (!cm_runtime.prepared_valid || !cm_runtime_prefix_same(&request, &cm_runtime.prepared) ||
            f[CMOC_F_OWNER_EPOCH] != cm_runtime.epoch ||
            !cm_runtime_lease(&request, action == CMOC_ACTION_RELEASED || action == CMOC_ACTION_CLOSE)) error = CMOC_ERROR_LEASE;
        else if (action == CMOC_ACTION_BIND && f[CMOC_F_FLAGS] == CMOC_GRAPH) {
            if (!cm_runtime.graph_bound) {
                enum cmown_result bound=cmown_bind(&request);
                if (cm_runtime_pending(bound)) return;
                if (bound!=CMOWN_DONE) error=CMOC_ERROR_SOURCE;
                else {cm_runtime.graph = request; cm_runtime.graph_bound = 1;}
            } else if (!cmoc_identity_same(&request, &cm_runtime.graph)) error = CMOC_ERROR_MUTATION;
            if (!error) {
                enum cmown_result serviced=cmown_service(&request, 0, &response);
                if (cm_runtime_pending(serviced)) return;
                if (serviced!=CMOWN_DONE) error=CMOC_ERROR_OPERATION;
            }
        } else if (action == CMOC_ACTION_SERVICE || action == CMOC_ACTION_RELEASED) {
            unsigned allowed = CMOC_GRAPH | CMOC_REMOVE_SEEN;
            if (action == CMOC_ACTION_RELEASED) allowed |= CMOC_AUTOMATIC | CMOC_OWN_REMOVE;
            if (!cm_runtime.graph_bound || !cmoc_identity_same(&request, &cm_runtime.graph) ||
                !(f[CMOC_F_FLAGS] & CMOC_GRAPH) || (f[CMOC_F_FLAGS] & ~allowed)) error = CMOC_ERROR_MUTATION;
            else {
                enum cmown_result serviced=cmown_service(&request, action == CMOC_ACTION_RELEASED, &response);
                if (cm_runtime_pending(serviced)) return;
                if (serviced!=CMOWN_DONE) error=CMOC_ERROR_OPERATION;
            }
        } else if (action == CMOC_ACTION_CLOSE) {
            if (!aa_perm_drain_proven(runtime->command.state) || !(runtime->command.state&AA_PERM_ROUTE))
                return;
            if (!cm_runtime.retired || !cm_runtime_close_same(&request)) error = CMOC_ERROR_OPERATION;
            else {
                enum cmown_result closed=cmown_close(&request);
                if (cm_runtime_pending(closed)) return;
                if (closed!=CMOWN_DONE) error=CMOC_ERROR_OPERATION;
                else {
                    cm_runtime.graph_bound=cm_runtime.prepared_valid=0;
                    cm_runtime.reset_active=cm_runtime.reset_closed=0;
                }
            }
        } else error = CMOC_ERROR_HEADER;
    }
 publish:
    if (response.field[CMOC_F_STATE]==CMOC_STATE_RESET_WAIT ||
        response.field[CMOC_F_STATE]==CMOC_STATE_RESET_CLEAR ||
        response.field[CMOC_F_STATE]==CMOC_STATE_RESET_CLOSED) cm_runtime.reset_active=1;
    if (response.field[CMOC_F_STATE]==CMOC_STATE_RESET_CLOSED) {
        cm_runtime.retired=1;
        cm_runtime.reset_closed=1;
    }
    if (!error && response.field[CMOC_F_STATE]==CMOC_STATE_FAULT)
        error=response.field[CMOC_F_ERROR]?response.field[CMOC_F_ERROR]:CMOC_ERROR_OPERATION;
    if (error) {
        if(action==CMOC_ACTION_CANCEL_OWN) response=request;
        else cm_runtime.failed = error;
        response.field[CMOC_F_STATE] = CMOC_STATE_FAULT;
        response.field[CMOC_F_FLAGS] = 0; response.field[CMOC_F_ERROR] = error;
    }
    response.field[CMOC_F_STAMP_MS] = now;
    if (f[CMOC_F_SERIAL] >= cm_runtime.serial) {
        cm_runtime.serial = f[CMOC_F_SERIAL]; cm_runtime.previous = request;
    }
    if (response.field[CMOC_F_STATE] == CMOC_STATE_CM_RETIRED &&
        (response.field[CMOC_F_FLAGS] & CMOC_RELEASE_CONFIRMED)) cm_runtime.retired = 1;
    if (!cmoc_lane_write(&cm_runtime.map.page->response, &response)) cm_runtime.failed = CMOC_ERROR_EXHAUSTED;
    if (cm_runtime.failed || (cm_runtime.reset_active && !cm_runtime.reset_closed) ||
        response.field[CMOC_F_STATE] == CMOC_STATE_FAULT ||
        response.field[CMOC_F_STATE] == CMOC_STATE_NATIVE_REVOKED ||
        (response.field[CMOC_F_FLAGS] & CMOC_AUTOMATIC)) permanent_revoke(runtime, now);
}

static enum cmown_result cm_runtime_stop(void)
{
    enum cmown_result stopped=cmown_deactivate();
    if(stopped!=CMOWN_DONE) return stopped;
    cm_proc_stop();
    cmoc_map_close(&cm_runtime.map, ppath(CMOC_PAGE_FILE));
    return CMOWN_DONE;
}

/* Stage native quiescence while the old control page and route still exist.
 * Commit the fresh serial space only after the parent replaces its page. */
static enum cmown_result cm_runtime_next_child_prepare(int reaped)
{
    if (!reaped || cm_runtime.failed ||
        !cmoc_map_current(&cm_runtime.map, ppath(CMOC_PAGE_FILE), &cm_runtime.owner))
        return CMOWN_REFUSED;
    if (cm_runtime_close_pending()) return CMOWN_BUSY;
    if (cm_runtime.next_child_epoch) return CMOWN_DONE;
    uint32_t epoch=0;
    enum cmown_result prepared=cmown_prepare(&epoch);
    if(cm_runtime_pending(prepared)) return CMOWN_BUSY;
    if(prepared!=CMOWN_DONE || !epoch) return CMOWN_REFUSED;
    cm_runtime.next_child_epoch=epoch;
    return CMOWN_DONE;
}

static void cm_runtime_next_child_commit(void)
{
    memset(&cm_runtime.map.page->request, 0, sizeof cm_runtime.map.page->request);
    memset(&cm_runtime.map.page->response, 0, sizeof cm_runtime.map.page->response);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    cm_runtime.prepared = cm_runtime.graph = cm_runtime.previous = (struct cmoc_record){0};
    cm_runtime.serial = cm_runtime.prepared_valid = cm_runtime.graph_bound = cm_runtime.retired = 0;
    cm_runtime.epoch = cm_runtime.next_child_epoch;
    cm_runtime.next_child_epoch=0;
    cm_runtime.reset_active=cm_runtime.reset_closed=0;
    cm_runtime.cancel_state=cm_runtime.cancel_refused_serial=0;
}
