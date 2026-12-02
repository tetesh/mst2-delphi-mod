#include "registry_snapshot.h"
#define ENTRY_BYTES 68u
#define MAX_ENTRIES 1024u
static int words(int (*rd)(uint32_t,void*,unsigned,void*),void *ctx,
                 uint32_t table,uint32_t pair[2]) {
    if (table > UINT32_MAX-12u) return -1;
    return rd(table+4u,pair,8u,ctx);
}
int registry_snapshot_read(int (*rd)(uint32_t,void*,unsigned,void*),void *ctx,
    uint32_t table,uint32_t wanted,struct registry_snapshot *out) {
    struct registry_snapshot s={0}; uint32_t pair[2],again[2],i,value;
    if (!rd || !out || !table || (table&3u)) return -1;
    if (words(rd,ctx,table,pair)) return -2;
    s.begin=pair[0];s.end=pair[1];s.first_match=UINT32_MAX;
    if (s.end<s.begin || ((s.end-s.begin)%ENTRY_BYTES)!=0u ||
        (s.begin&3u) || (s.end&3u)) return -3;
    s.count=(s.end-s.begin)/ENTRY_BYTES;
    if (s.count>MAX_ENTRIES || (s.count && !s.begin)) return -4;
    for(i=0;i<s.count;i++) {
        /* end bounds this addition: context+12 fits inside its 68B entry. */
        if(rd(s.begin+i*ENTRY_BYTES+12u,&value,4u,ctx)) return -5;
        if(i==255u)s.indexed255_context=value;
        if(value==wanted){if(!s.matches)s.first_match=i;s.matches++;}
    }
    if(words(rd,ctx,table,again))return -6;
    if(again[0]!=pair[0] || again[1]!=pair[1])return -7;
    /* Begin/end stability does not prove the contents were immutable.
     * Concurrent in-place updates remain a diagnostic limitation. */
    *out=s;return 0;
}
int registry_snapshot_dump(int (*rd)(uint32_t,void*,unsigned,void*),void *ctx,
    uint32_t table,struct registry_entry_view *out,unsigned max_entries) {
    uint32_t pair[2],i,count,begin,end;
    if (!rd || !out || !table || (table&3u) || !max_entries) return -1;
    if (rd(table+4u,pair,8u,ctx)) return -2;
    begin=pair[0];end=pair[1];
    if (end<begin || ((end-begin)%ENTRY_BYTES)!=0u || (begin&3u) || (end&3u)) return -3;
    count=(end-begin)/ENTRY_BYTES;
    if (count>MAX_ENTRIES || (count && !begin)) return -4;
    if (count>max_entries) count=max_entries;
    for(i=0;i<count;i++) {
        uint32_t base=begin+i*ENTRY_BYTES;
        unsigned char e[32];
        if(rd(base,e,32u,ctx)) return -5;
        out[i].kind=(uint32_t)e[0]|((uint32_t)e[1]<<8)|((uint32_t)e[2]<<16)|((uint32_t)e[3]<<24);
        out[i].fb=e[4];out[i].inst=e[5];
        out[i].regtype=(uint32_t)e[8]|((uint32_t)e[9]<<8)|((uint32_t)e[10]<<16)|((uint32_t)e[11]<<24);
        out[i].target=(uint32_t)e[12]|((uint32_t)e[13]<<8)|((uint32_t)e[14]<<16)|((uint32_t)e[15]<<24);
        out[i].active=e[16];out[i].avail=e[17];
        out[i].selctx=(uint32_t)e[20]|((uint32_t)e[21]<<8)|((uint32_t)e[22]<<16)|((uint32_t)e[23]<<24);
        out[i].conn=(uint32_t)e[28]|((uint32_t)e[29]<<8)|((uint32_t)e[30]<<16)|((uint32_t)e[31]<<24);
    }
    return (int)count;
}
