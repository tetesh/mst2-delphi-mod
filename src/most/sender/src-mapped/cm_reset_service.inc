static int same_watch(const struct cmoc_record *id)
{
    for(unsigned i=CMOC_F_BOOT_LO;i<=CMOC_F_INSTANCE;i++)
        if(owner.watched.field[i]!=id->field[i]) return 0;
    return owner.watch_epoch!=0;
}
static int manager_ready(uint32_t m)
{
    return m>=0x1000u && m<0xffff0000u && !(m&3u) &&
           (!observed(&watching_manager) || observed(&watching_manager)==m) &&
           !observed(&allocator_unstable) && !READ8(0x24c8f2u);
}
int cmown_watch(const struct cmoc_record *id,uint32_t epoch,uint32_t registrations)
{
    if(!id || !enter()) return 0;
    int result=0;
    uint32_t m=CMOWN_MANAGER;
    if(!m && !observed(&watching_manager)) goto done;
    if(owner.error || !manager_ready(m)) {result=-1;goto done;}
    if(owner.epoch!=epoch || !native_ready() || owner.bound) goto done;
    int reg=registration(id);
    if(reg!=1) {result=reg;goto done;}
    if(owner.trylock(allocator_mutex(m))) goto done;
    if(m!=CMOWN_MANAGER || allocation.serial==UINT32_MAX ||
       (owner.watch_epoch && !owner.reset_finished && owner.reset_seen)) result=-1;
    else {
        allocation=(struct allocation_watch){.manager=m,.app=CMOWN_APP,.epoch=epoch,
            .instance=FIELD(id,INSTANCE),.word=FIELD(id,ALLOC_WORD),.serial=allocation.serial+1u};
        owner.registration_slots=registrations;
        owner.watched=*id;owner.watch_epoch=epoch;owner.watch_version=allocation.serial;
        owner.reset_seen=owner.reset_finished=0;
        owner.old_source_index=10;owner.old_sink_index=20;
        memset(owner.reset_source,0,sizeof owner.reset_source);
        memset(owner.reset_sink,0,sizeof owner.reset_sink);
        publish_word(&watching_manager,m);
        result=1;
    }
    if(owner.unlock(allocator_mutex(m))) {publish_word(&allocator_unstable,1);result=-1;}
 done:
    leave();return result;
}

/* Kind 3 is a listener registration. Other clients can legitimately share
 * F0 and CM. CD and D6 must stay exclusive on this cleanup path. */
static int reset_registry(const struct cmoc_record *id,int finishing)
{
    uint32_t dispatcher=CMOWN_APP+0xf0u,begin=CMOWN_WORD(dispatcher+8u),end=CMOWN_WORD(dispatcher+12u);
    if((begin&3u) || end<begin || (end-begin)%68u || (end-begin)/68u>1024u ||
       (end!=begin && !begin)) return -1;
    unsigned required=7u | ((FIELD(id,FLAGS)&CMOC_D6_REGISTERED)?8u:0),seen=0;
    for(uint32_t p=begin;p<end;p+=68u) {
        uint32_t kind=CMOWN_WORD(p);
        unsigned fb=READ8(p+4u),instance=READ8(p+5u);
        unsigned bit=(fb==0xcd && instance==1 && !kind)?1u:
                     (fb==0xf0 && instance==255 && kind==3)?2u:
                     (fb==3 && instance==1 && kind==3)?4u:
                     (fb==0xd6 && instance==1 && kind==3)?8u:0u;
        /* F01 leaves a disabled slot in the vector. The stock path
         * at 150074 clears active, +17 and +20 under this same lock. */
        if(!bit) continue;
        if(!READ8(p+16u) && !READ8(p+17u) && !CMOWN_WORD(p+20u)) continue;
        if(CMOWN_WORD(p+8u)!=1u || CMOWN_WORD(p+12u)!=FIELD(id,CONTEXT)) {
            if(bit==1 || bit==8) return -1;
            continue;
        }
        unsigned shift=bit==1?0u:bit==2?8u:bit==4?16u:24u;
        uint32_t index=(owner.registration_slots>>shift)&0xffu;
        if(READ8(p+16u)!=1u || (seen&bit) || !(required&bit) ||
           index>=254u || p-begin!=index*68u ||
           (kind==3 && CMOWN_WORD(p+20u)!=FIELD(id,CONTEXT))) return -1;
        seen|=bit;
    }
    return finishing?(!seen):(seen==required?1:-1);
}

static int reset_release(const struct cmoc_record *id,struct cmoc_record *out)
{
    if(allocation.invalid || allocation.frame || allocation.epoch!=owner.watch_epoch ||
       allocation.serial!=owner.watch_version || FIELD(id,ALLOC_VERSION)!=owner.watch_version ||
       allocation.app!=CMOWN_APP || allocation.manager!=CMOWN_MANAGER ||
       allocation.word!=FIELD(id,ALLOC_WORD) || allocation.instance!=FIELD(id,INSTANCE)) return -1;
    unsigned method=0;
    if(FIELD(id,FLAGS)&CMOC_ALLOCATED) {
        if(!allocation.acquired || allocation.handle!=FIELD(id,HANDLE) ||
           allocation.width!=FIELD(id,WIDTH) || allocation.label!=FIELD(id,LABEL) ||
           allocation.width!=32 || !allocation.label ||
           (owner.reset_source[4] && !old_source(owner.reset_source,id))) return -1;
        method=allocation.released;
        if(!method) return 0;
        if(lookup_pair(allocation.manager,(uint16_t)allocation.handle) || allocation.invalid) return -1;
        if(!!(FIELD(id,FLAGS)&CMOC_RELEASE_CONFIRMED)!=!!allocation.f0b_seen) return 0;
        /* A submitted F0B can arrive after external teardown. Require
         * both the independently witnessed release and its own terminal. */
        if(allocation.f0b_seen)method=CMOC_RELEASE_CONFIRMED;
    } else if(allocation.acquired || owner.bound || owner.reset_source[4]) return -1;
    if(!native_ready() || !all_idle(owner.last) || owner.last[217]) return 0;
    if(!reset_graph_absent(owner.last)) return -1;
    int finishing=FIELD(id,ACTION)==CMOC_ACTION_FINISH;
    int reg=reset_registry(id,finishing);
    if(reg!=1) return reg;
    FIELD(out,FLAGS)=CMOC_VALID|CMOC_SOURCE_RETIRED|method;
    FIELD(out,STATE)=finishing?CMOC_STATE_RESET_CLOSED:CMOC_STATE_RESET_CLEAR;
    if(finishing) {
        owner.reset_finished=1;
        owner.bound=0;
    }
    return 1;
}

/* A nested allocator event can precede both client delivery and the CM
 * reset. Revoke immediately. No release permission exists in this state. */
static int native_revoked(struct cmoc_record *out)
{
    if(!owner.watch_epoch || !owner.watch_version ||
       observed(&revoked_version)!=owner.watch_version)return 0;
    FIELD(out,STATE)=CMOC_STATE_NATIVE_REVOKED;
    FIELD(out,FLAGS)=0;
    FIELD(out,OWNER_EPOCH)=owner.watch_epoch;
    FIELD(out,ALLOC_VERSION)=owner.watch_version;
    return 1;
}

int cmown_refresh(const struct cmoc_record *id,struct cmoc_record *out)
{
    if(!id || !out || !enter()) return 0;
    int result=-1;
    if(owner.error || !same_watch(id) ||
       (FIELD(id,OWNER_EPOCH) && FIELD(id,OWNER_EPOCH)!=owner.watch_epoch)) goto done;
    if(!owner.reset_seen) {
        if(owner.epoch==owner.watch_epoch) result=native_revoked(out)?2:1;
        goto done;
    }
    reset_notice(out);
    result=2;
    if(FIELD(id,ACTION)!=CMOC_ACTION_RECONCILE && FIELD(id,ACTION)!=CMOC_ACTION_FINISH) goto done;
    if(FIELD(id,RESET_SERIAL)!=owner.reset_serial || FIELD(id,RESET_EPOCH)!=owner.epoch) goto done;
    if(owner.bound && !cmoc_identity_same(id,&owner.identity)) {result=-1;goto done;}
    uint32_t m=CMOWN_MANAGER;
    if(!manager_ready(m)) {result=-1;goto done;}
    int reg=registry_lock();
    if(reg!=1) {result=reg;goto done;}
    if(owner.trylock(allocator_mutex(m))) {result=0;goto done;}
    if(observed(&pending_unlocks)) result=0;
    else if(observed(&allocator_unstable) || reset_release(id,out)<0) result=-1;
    if(owner.unlock(allocator_mutex(m))) {publish_word(&allocator_unstable,1);result=-1;}
 done:
    if(result<0) fault(CMOC_ERROR_MUTATION);
    leave();
    return observed(&allocator_unstable)?-1:result;
}

int cmown_disarm(const struct cmoc_record *id)
{
    if(!id || !enter()) return 0;
    int result=-1;
    uint32_t m=CMOWN_MANAGER;
    if(owner.error || owner.bound || !same_watch(id) ||
       (FIELD(id,OWNER_EPOCH) && FIELD(id,OWNER_EPOCH)!=owner.watch_epoch) ||
       !manager_ready(m)) goto done;
    if(owner.trylock(allocator_mutex(m))) {result=0;goto done;}
    int released=(FIELD(id,FLAGS)&CMOC_RELEASE_CONFIRMED)!=0;
    if(observed(&pending_unlocks)) result=0;
    else if(!observed(&allocator_unstable) && allocation.manager==m && allocation.epoch==owner.watch_epoch &&
       allocation.serial==owner.watch_version && !allocation.frame && !allocation.invalid &&
       (released?(allocation.acquired && allocation.released==CMOC_RELEASE_CONFIRMED &&
        allocation.handle==FIELD(id,HANDLE) && allocation.width==FIELD(id,WIDTH) &&
        allocation.label==FIELD(id,LABEL) && !lookup_pair(m,(uint16_t)allocation.handle) &&
        !allocation.invalid):!allocation.acquired)) {
        owner.watch_epoch=0;
        owner.reset_seen=owner.reset_finished=0;
        result=1;
    }
    if(owner.unlock(allocator_mutex(m))) {publish_word(&allocator_unstable,1);result=-1;}
 done:
    leave();return result;
}
