/* A native init clears all CM operations, sources and backlinks under
 * its own lock. Preserve the first pre-image across repeated init calls.
 * A later init never heals a foreign mutation or an observation gap. */
static int reset_graph_absent(const unsigned char *p)
{
    for(unsigned i=0;i<10;i++) {
        const unsigned char *s=p+SOURCES+8u*i;
        if((s[4]==0xcd && s[5]==1 && s[6]==20) ||
           (i==owner.old_source_index && !cleared_source(s))) return 0;
    }
    for(unsigned i=0;i<20;i++) {
        const unsigned char *t=p+SINKS+4u*i;
        if(((t[0]==0xd6 || t[0]==0xfe) && t[1]==1 && t[2]==20) ||
           (i==owner.old_sink_index && (t[0] || t[3]!=0xff)) ||
           (owner.old_source_index<10 && t[3]==owner.old_source_index)) return 0;
    }
    for(unsigned i=0;i<3;i++) if(active(p,i) &&
        ((owner.old_source_index<10 && p[14u*i+11]==owner.old_source_index) ||
         (owner.old_sink_index<20 && p[14u*i+12]==owner.old_sink_index))) return 0;
    return 1;
}
static void reset_journal(const unsigned char *before,const unsigned char *after)
{
    if(owner.reset_finished) return;
    if(memcmp(before,owner.last,SINKS+80u)) fault(CMOC_ERROR_NATIVE_UNSTABLE);
    if(!owner.reset_seen) {
        owner.old_source_index=10;owner.old_sink_index=20;
        for(unsigned i=0;i<10;i++) {
            const unsigned char *s=before+SOURCES+8*i;
            if(s[4]!=0xcd || s[5]!=1 || s[6]!=20) continue;
            if(owner.old_source_index!=10 || (s[7]!=0 && s[7]!=0xff))
                fault(CMOC_ERROR_SOURCE);
            owner.old_source_index=i;
            memcpy(owner.reset_source,s,8);
        }
        for(unsigned i=0;i<20;i++) {
            const unsigned char *t=before+SINKS+4*i;
            if((t[0]==0xd6 || t[0]==0xfe) && t[1]==1 && t[2]==20) {
                if(owner.old_sink_index!=20 || owner.old_source_index>=10 ||
                   t[3]!=owner.old_source_index) fault(CMOC_ERROR_SOURCE);
                owner.old_sink_index=i;
                memcpy(owner.reset_sink,t,4);
            } else if(owner.old_source_index<10 && t[3]==owner.old_source_index)
                fault(CMOC_ERROR_SOURCE);
        }
        if(owner.bound && !owner.source_retired) {
            struct removal *e=&owner.events[owner.source];
            if(owner.old_source_index!=owner.source || !old_source(owner.reset_source,&owner.identity) ||
               (owner.old_sink_index!=owner.sink && !(owner.old_sink_index==20 &&
                e->serial && e->done && !e->invalid && e->epoch==owner.watch_epoch &&
                e->sink==owner.sink && e->incarnation==owner.incarnation[owner.source])))
                fault(CMOC_ERROR_SOURCE);
        }
        if(owner.bound) {
            owner.old_source_index=owner.source;
            owner.old_sink_index=owner.sink;
        }
    }
    owner.reset_seen=1;
    for(unsigned i=0;i<3;i++) {
        const unsigned char *slot=after+14*i;
        if(slot[10] || slot[11]!=0xff || slot[12]!=0xff) fault(CMOC_ERROR_OPERATION);
    }
    for(unsigned i=0;i<10;i++) if(!cleared_source(after+SOURCES+8*i)) fault(CMOC_ERROR_SOURCE);
    for(unsigned i=0;i<20;i++) {
        const unsigned char *t=after+SINKS+4*i;
        if(t[0] || t[3]!=0xff) fault(CMOC_ERROR_SOURCE);
    }
}
static void reset_notice(struct cmoc_record *out)
{
    FIELD(out,OWNER_EPOCH)=owner.watch_epoch;
    FIELD(out,RESET_EPOCH)=owner.epoch;
    FIELD(out,RESET_SERIAL)=owner.reset_serial;
    FIELD(out,ALLOC_VERSION)=owner.watch_version;
    FIELD(out,STATE)=CMOC_STATE_RESET_WAIT;
    FIELD(out,FLAGS)=0;
    FIELD(out,ERROR)=0;
}
