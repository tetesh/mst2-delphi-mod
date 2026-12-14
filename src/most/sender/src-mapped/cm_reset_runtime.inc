/* Each lane describes an actual SAL mutation. A reset certificate never
 * writes an ACK and cannot replace a pending wire operation. */
/* The F00 terminal is a vector index (151c44/151c88 -> 16806c).
 * Preserve the original four indices even when a listener is later
 * registered at the same address with identical context. */
static uint32_t registration_slots(const struct cmoc_record *id)
{
    uint32_t slots=0;
    for(unsigned i=0;i<4;i++) {
        struct release_record r;
        unsigned index=0xff;
        if(release_read(&g_perm_map.page->mutation[MUT_REG_CD+i],&r) &&
           r.generation==id->field[CMOC_F_GENERATION] && r.context==id->field[CMOC_F_CONTEXT] &&
           r.function==0xf00u && r.state==ACKED && r.result<0xfeu)index=r.result;
        slots|=index<<(8*i);
    }
    return slots;
}
static int reset_registration_ledger(const struct cmoc_record *id,int finishing)
{
    if(registration_slots(id)!=cm_runtime.registrations)return 0;
    static const unsigned tags[]={0xcd01u,0x3f0ffu,0x30301u,0x3d601u};
    unsigned count=(id->field[CMOC_F_FLAGS]&CMOC_D6_REGISTERED)?4u:3u;
    if(count==3 && !cm_runtime_not_submitted(id,MUT_REG_D6)) return 0;
    for(unsigned i=0;i<count;i++) {
        struct release_record r;
        if(!release_read(&g_perm_map.page->mutation[MUT_REG_CD+i],&r) ||
           r.generation!=id->field[CMOC_F_GENERATION] || r.context!=id->field[CMOC_F_CONTEXT] ||
           r.function!=0xf00u || r.tag!=tags[i] || r.state!=ACKED ||
           (i==0?r.result!=id->field[CMOC_F_INSTANCE]:r.result>=0xfeu)) return 0;
        if(!finishing) {
            if(!cm_runtime_not_submitted(id,MUT_UNREG_CD+i)) return 0;
        } else if(!release_read(&g_perm_map.page->mutation[MUT_UNREG_CD+i],&r) ||
                  r.generation!=id->field[CMOC_F_GENERATION] || r.context!=id->field[CMOC_F_CONTEXT] ||
                  r.function!=0xf01u || r.tag!=tags[i] || r.state!=SUBMITTED || r.result!=1) return 0;
    }
    return 1;
}
static int reset_d6_ledger(const struct cmoc_record *id,int finishing)
{
    const uint32_t *f=id->field;
    struct release_record conn,disc;
    if(cm_runtime_not_submitted(id,MUT_CONNECT))
        return !f[CMOC_F_PEER] && cm_runtime_not_submitted(id,MUT_DISCONNECT);
    if(!(f[CMOC_F_FLAGS]&CMOC_D6_REGISTERED) ||
       !release_read(&g_perm_map.page->mutation[MUT_CONNECT],&conn) ||
       conn.generation!=f[CMOC_F_GENERATION] || conn.context!=f[CMOC_F_CONTEXT] ||
       conn.function!=0xcceu || conn.state!=ACKED || !conn.tag) return 0;
    if(conn.result==9u) return cm_runtime_not_submitted(id,MUT_DISCONNECT);
    if(conn.result!=13u || conn.endpoint!=f[CMOC_F_PEER] ||
       !(conn.endpoint>>16) || (conn.endpoint>>16)>=0xfff0u) return 0;
    if(cm_runtime_not_submitted(id,MUT_DISCONNECT)) return !finishing;
    return release_read(&g_perm_map.page->mutation[MUT_DISCONNECT],&disc) &&
        disc.generation==conn.generation && disc.context==conn.context &&
        disc.function==0xccfu && disc.tag && disc.tag!=conn.tag &&
        disc.endpoint==conn.endpoint && disc.state==ACKED && disc.result==13u;
}
static int reset_ledger(const struct cmoc_record *id)
{
    const uint32_t *f=id->field;
    int finishing=f[CMOC_F_ACTION]==CMOC_ACTION_FINISH;
    if(!reset_registration_ledger(id,finishing) || !reset_d6_ledger(id,finishing)) return 0;
    if(!(f[CMOC_F_FLAGS]&CMOC_ALLOCATED))
        return !cm_runtime.graph_bound && cm_runtime_empty_prepared(id) &&
               cm_runtime_not_submitted(id,MUT_RELEASE);
    struct release_record r;
    if(!cm_runtime_record(id,MUT_ALLOCATE,0xf0au,f[CMOC_F_ALLOC_WORD],0,&r) ||
       r.resource!=f[CMOC_F_INSTANCE]<<16 || r.endpoint!=0xffff0000u) return 0;
    if(f[CMOC_F_FLAGS]&CMOC_RELEASE_CONFIRMED)
        return cm_runtime_record(id,MUT_RELEASE,0xf0bu,f[CMOC_F_ALLOC_WORD],0,&r) &&
               r.resource==((f[CMOC_F_INSTANCE]<<16)|f[CMOC_F_HANDLE]) && r.endpoint==0xffff0000u;
    return cm_runtime_not_submitted(id,MUT_RELEASE);
}
