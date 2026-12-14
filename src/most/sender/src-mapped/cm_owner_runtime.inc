/* Single-worker bridge between the SAL mutation journal and the native CM
 * owner. A child request is a correlation key, never proof of completion. */
#include "cm_owner_native.h"
#include "cm_owner_posix.h"
#include "cm_owner_proc.h"

static struct {
    struct cmoc_mapping map;
    struct cmoc_owner owner;
    struct cmoc_record prepared, graph, previous;
    uint32_t epoch, serial, graph_bound, prepared_valid, retired, failed;
    unsigned tick_at, coid, binding, reset_active, reset_closed, registrations;
} cm_runtime;

static void permanent_revoke(struct permanent_runtime *, unsigned);

static int cm_runtime_start(void)
{
    cm_runtime.owner = (struct cmoc_owner){(uint32_t)g_perm_boot,
        (uint32_t)(g_perm_boot >> 32), g_perm_pid, (uint32_t)g_perm_parent_start,
        (uint32_t)(g_perm_parent_start >> 32)};
    return cmown_install(0) && cmoc_map_create(&cm_runtime.map,
        ppath(CMOC_PAGE_FILE), &cm_runtime.owner) && cm_proc_start();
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

#include "cm_reset_runtime.inc"

static void cm_runtime_tick(struct permanent_runtime *runtime, unsigned now)
{
    if (!cm_runtime.map.page || now - cm_runtime.tick_at < AA_PERM_TICK_MS) return;
    cm_runtime.tick_at = now;
    struct cmoc_record request, response;
    if (!cmoc_lane_read(&cm_runtime.map.page->request, &request)) return;
    const uint32_t *f = request.field;
    unsigned action = f[CMOC_F_ACTION], error = 0;
    /* A delayed CLOSE belongs to the old leg; it cannot invalidate a newer
     * prepared source, even if the worker did not sample the old CLOSE. */
    if (f[CMOC_F_GENERATION] < runtime->command.generation &&
        (!cm_runtime.prepared_valid || action == CMOC_ACTION_CLOSE || action == CMOC_ACTION_FINISH ||
         action == CMOC_ACTION_DISARM)) return;
    /* CLEAN and CLOSE occupy separate lanes. The parent can advance
     * between them. Only the exact previously acknowledged retirement
     * can be ignored in that gap. No earlier SERVICE can take its place. */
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
            if (i != CMOC_F_STAMP_MS && i != CMOC_F_CM_PHASE &&
                f[i] != cm_runtime.previous.field[i]) same = 0;
        if (same) return; /* CLOSE is a one-shot terminal, not a heartbeat. */
    }
    response = request;
    response.field[CMOC_F_STATE] = CMOC_STATE_NONE;
    response.field[CMOC_F_FLAGS] = response.field[CMOC_F_ERROR] = 0;
    response.field[CMOC_F_OWNER_EPOCH] = cm_runtime.epoch;
    struct cm_proc_key key;
    if (!cmoc_map_current(&cm_runtime.map, ppath(CMOC_PAGE_FILE), &cm_runtime.owner) ||
        !cmown_installed() || !cm_runtime_process_key(&request, &key)) error = CMOC_ERROR_OWNER;
    else if (!f[CMOC_F_GENERATION] || f[CMOC_F_GENERATION] != runtime->command.generation ||
             !f[CMOC_F_SERIAL] || f[CMOC_F_SERIAL] < cm_runtime.serial) error = CMOC_ERROR_GENERATION;
    else if (!aa_perm_fresh(now, f[CMOC_F_STAMP_MS], CMOC_TTL_MS)) {
        /* No heartbeat renewal and no permission. A paused, unchanged
         * process may ask again after a new observation. */
        if(!((action==CMOC_ACTION_FINISH && cm_runtime.reset_closed) ||
             (action==CMOC_ACTION_DISARM && !cm_runtime.prepared_valid)))
            permanent_revoke(runtime,now);
        return;
    }
    else if (cm_runtime.failed) error = cm_runtime.failed;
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
                action==CMOC_ACTION_DISARM) && f[i]!=cm_runtime.previous.field[i]) error=CMOC_ERROR_MUTATION;
    }
    if (!error && action == CMOC_ACTION_CLOSE && f[CMOC_F_SERIAL] == cm_runtime.serial &&
        !cm_runtime.prepared_valid) return; /* already accepted, idempotent */
    int reconciling = action == CMOC_ACTION_RECONCILE || action == CMOC_ACTION_FINISH;
    int prepared = cm_runtime.prepared_valid && cm_runtime_prefix_same(&request,&cm_runtime.prepared);
    if(!error && cm_runtime.prepared_valid && !prepared &&
       cm_runtime.prepared.field[CMOC_F_GENERATION]==f[CMOC_F_GENERATION]) error=CMOC_ERROR_MUTATION;
    if (!error && (prepared || reconciling) &&
        (cm_runtime.coid != (uint32_t)direct_coid || cm_runtime.binding != direct_binding.new_coid))
        error = CMOC_ERROR_ROUTE;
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
            int ok=cmown_disarm(&request);
            if(!ok)return;
            if(ok<0)error=CMOC_ERROR_MUTATION;
        }
        if(!error){
            cm_runtime.prepared_valid=0;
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
        (reconciling || action==CMOC_ACTION_BIND || cm_runtime.reset_active)) {
        int current=cmown_refresh(&request,&response);
        if (!current) return;
        if (current<0 || (current==1 && reconciling)) error=CMOC_ERROR_MUTATION;
        if (current==2) goto publish;
    }
    if (!error && action == CMOC_ACTION_BIND && f[CMOC_F_FLAGS] == CMOC_PREPARE) {
        if (!cm_runtime_registration(&request)) error = CMOC_ERROR_LEASE;
        else if (cm_runtime.prepared_valid && cm_runtime_prefix_same(&request, &cm_runtime.prepared)) {
            response.field[CMOC_F_STATE] = CMOC_STATE_BOUND;
            response.field[CMOC_F_FLAGS] = CMOC_PREPARE | CMOC_VALID;
        } else {
            uint32_t epoch = 0;
            int ready = cm_runtime_not_submitted(&request, MUT_ALLOCATE) &&
                        cm_runtime_not_submitted(&request, MUT_RELEASE) &&
                        cm_runtime_not_submitted(&request, MUT_UNREG_CD) ? cmown_prepare(&epoch) : -1;
            uint32_t slots=registration_slots(&request);
            if (ready==1) ready=cmown_watch(&request,epoch,slots);
            if (ready < 0) error = CMOC_ERROR_SOURCE;
            else if (!ready) return;
            else {
                cm_runtime.prepared = request;
                cm_runtime.registrations=slots;
                cm_runtime.coid=(uint32_t)direct_coid;
                cm_runtime.binding=direct_binding.new_coid;
                cm_runtime.reset_active=cm_runtime.reset_closed=0;
                cm_runtime.prepared_valid = 1; cm_runtime.epoch = epoch;
                cm_runtime.graph_bound = cm_runtime.retired = 0;
                response.field[CMOC_F_OWNER_EPOCH] = epoch;
                response.field[CMOC_F_STATE] = CMOC_STATE_BOUND;
                response.field[CMOC_F_FLAGS] = CMOC_PREPARE | CMOC_VALID;
            }
        }
    } else if (!error && action == CMOC_ACTION_CLOSE && !cm_runtime.graph_bound &&
               cm_runtime.prepared_valid && cm_runtime_prefix_same(&request, &cm_runtime.prepared) &&
               f[CMOC_F_OWNER_EPOCH] == cm_runtime.epoch && cm_runtime_empty_prepared(&request)) {
        int ok=cmown_disarm(&request);
        if(!ok)return;
        if(ok<0)error=CMOC_ERROR_MUTATION;
        else cm_runtime.prepared_valid = 0;
    } else if (!error) {
        if (!cm_runtime.prepared_valid || !cm_runtime_prefix_same(&request, &cm_runtime.prepared) ||
            f[CMOC_F_OWNER_EPOCH] != cm_runtime.epoch ||
            !cm_runtime_lease(&request, action == CMOC_ACTION_RELEASED)) error = CMOC_ERROR_LEASE;
        else if (action == CMOC_ACTION_BIND && f[CMOC_F_FLAGS] == CMOC_GRAPH) {
            if (!cm_runtime.graph_bound) {
                if (!cmown_bind(&request)) return; /* owner mutex contention or no complete graph yet */
                else {cm_runtime.graph = request; cm_runtime.graph_bound = 1;}
            } else if (!cmoc_identity_same(&request, &cm_runtime.graph)) error = CMOC_ERROR_MUTATION;
            if (!error && !cmown_service(&request, 0, &response)) return;
        } else if (action == CMOC_ACTION_SERVICE || action == CMOC_ACTION_RELEASED) {
            unsigned allowed = CMOC_GRAPH | CMOC_REMOVE_SEEN;
            if (action == CMOC_ACTION_RELEASED) allowed |= CMOC_AUTOMATIC | CMOC_OWN_REMOVE;
            if (!cm_runtime.graph_bound || !cmoc_identity_same(&request, &cm_runtime.graph) ||
                !(f[CMOC_F_FLAGS] & CMOC_GRAPH) || (f[CMOC_F_FLAGS] & ~allowed)) error = CMOC_ERROR_MUTATION;
            else if (!cmown_service(&request, action == CMOC_ACTION_RELEASED, &response)) return;
        } else if (action == CMOC_ACTION_CLOSE) {
            if (!cm_runtime.retired || !cmown_close(&request)) error = CMOC_ERROR_OPERATION;
            else {cm_runtime.graph_bound = cm_runtime.prepared_valid = 0;}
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
    if (error) {
        cm_runtime.failed = error;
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

static void cm_runtime_stop(void)
{
    cm_proc_stop();
    cmown_deactivate();
    cmoc_map_close(&cm_runtime.map, ppath(CMOC_PAGE_FILE));
}

/* A replacement child starts serial 1. Reset lanes only after the previous
 * process has actually been reaped and the native source is quiescent. */
static int cm_runtime_next_child(int reaped)
{
    uint32_t epoch;
    if (!reaped || cm_runtime.failed || (cm_runtime.graph_bound && !cm_runtime.retired) ||
        !cmoc_map_current(&cm_runtime.map, ppath(CMOC_PAGE_FILE), &cm_runtime.owner) ||
        cmown_prepare(&epoch) != 1) return 0;
    memset(&cm_runtime.map.page->request, 0, sizeof cm_runtime.map.page->request);
    memset(&cm_runtime.map.page->response, 0, sizeof cm_runtime.map.page->response);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    cm_runtime.prepared = cm_runtime.graph = cm_runtime.previous = (struct cmoc_record){0};
    cm_runtime.serial = cm_runtime.prepared_valid = cm_runtime.graph_bound = cm_runtime.retired = 0;
    cm_runtime.epoch = epoch;
    cm_runtime.reset_active=cm_runtime.reset_closed=0;
    return 1;
}
