#include "pair_snapshot.h"

static void clear_bytes(void *p,unsigned n) {
    unsigned char *b=p;
    for(unsigned i=0;i<n;i++) b[i]=0;
}
static uint32_t le32(const unsigned char *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|
           ((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint32_t le16(const unsigned char *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8);
}
struct reader_state {pair_reader read;void *ctx;unsigned calls;};
/* This coarse guard is not a mapping check. The reader owns that check.
 * Limit additions before passing a range to the checked reader. */
static int pointer(uint32_t a,unsigned n) {
    return a>=0x1000u && a<0xffff0000u && !(a&3u) && n<=0xffff0000u-a;
}
static unsigned read_bytes(struct reader_state *r,uint32_t a,void *p,unsigned n) {
    if(!pointer(a,n))return PAIR_BAD_POINTER;
    r->calls++;
    return r->read(r->ctx,a,p,n)==0?PAIR_OK:PAIR_READ_ERROR;
}
static unsigned read_word(struct reader_state *r,uint32_t a,uint32_t *p) {
    unsigned char b[4];unsigned status=read_bytes(r,a,b,sizeof b);
    if(status==PAIR_OK)*p=le32(b);
    return status;
}
static unsigned socket_read(struct reader_state *r,uint32_t a,struct pair_socket *s) {
    unsigned char b[0x42];unsigned status=read_bytes(r,a,b,sizeof b);
    if(status!=PAIR_OK)return status;
    s->address=a;s->vtable=le32(b);s->width=le16(b+0x38);
    s->label=le16(b+0x3a);s->handle=b[0x3e];s->created=b[0x41];
    return PAIR_OK;
}
static unsigned observe(struct reader_state *r,uint16_t index,struct pair_observed *o) {
    unsigned char b[0x2e];uint32_t visited[PAIR_DEPTH_MAX];
    uint32_t parent,at,lo=0,hi=65535u;unsigned status;
    clear_bytes(o,sizeof *o);
    status=read_word(r,0x24c814u,&o->manager);
    if(status!=PAIR_OK)return status;
    if(!pointer(o->manager,8))return PAIR_BAD_POINTER;
    status=read_word(r,o->manager+4,&o->head);
    if(status!=PAIR_OK)return status;
    status=read_bytes(r,o->head,b,sizeof b);
    if(status!=PAIR_OK)return status;
    if(!b[0x2d])return PAIR_BAD_TREE;
    o->root=le32(b+4);at=o->root;parent=o->head;
    for(unsigned depth=0;depth<PAIR_DEPTH_MAX;depth++) {
        if(at==o->head)return PAIR_NOT_FOUND;
        for(unsigned j=0;j<depth;j++)if(visited[j]==at)return PAIR_BAD_TREE;
        visited[depth]=at;
        status=read_bytes(r,at,b,sizeof b);
        if(status!=PAIR_OK)return status;
        if(b[0x2d] || le32(b+4)!=parent)return PAIR_BAD_TREE;
        uint32_t key=le16(b+0xc);
        if(key<lo || key>hi)return PAIR_BAD_TREE;
        if(key==index) {
            uint32_t source=le32(b+0x10),network=le32(b+0x14);
            if(source==network)return PAIR_BAD_TREE;
            o->node=at;o->key=key;o->allocation_index=le16(b+0x28);
            o->connection_handle=b[0x18];o->lifecycle=le32(b+0x1c);
            status=socket_read(r,source,&o->source);
            if(status!=PAIR_OK)return status;
            return socket_read(r,network,&o->network);
        }
        parent=at;
        if(index<key) {if(key==0)return PAIR_BAD_TREE;hi=key-1;at=le32(b);}
        else {lo=key+1;at=le32(b+8);}
    }
    return PAIR_DEPTH_LIMIT;
}
unsigned pair_snapshot(pair_reader read,void *ctx,uint16_t index,
                       uint16_t label,uint16_t width,struct pair_observed *out) {
    struct pair_observed first,second;
    struct reader_state r={read,ctx,0};unsigned status;
    if(!out)return PAIR_BAD_ARGUMENT;
    clear_bytes(out,sizeof *out);
    if(!read)return out->status=PAIR_BAD_ARGUMENT;
    status=observe(&r,index,&first);
    if(status==PAIR_OK)status=observe(&r,index,&second);
    if(status==PAIR_OK) {
        const unsigned char *a=(const unsigned char*)&first;
        const unsigned char *b=(const unsigned char*)&second;
        for(unsigned i=0;i<sizeof first;i++)if(a[i]!=b[i]){status=PAIR_CHANGED;break;}
    }
    if(status==PAIR_OK) {
        *out=first;
        if(out->source.address==0x24c734u)out->flags|=PAIR_SOURCE_EXPECTED;
        if(out->allocation_index==index)out->flags|=PAIR_INDEX_MATCH;
        if(out->source.created==1)out->flags|=PAIR_SOURCE_CREATED;
        if(out->network.created==1)out->flags|=PAIR_NETWORK_CREATED;
        if(out->source.handle!=255 && out->network.handle!=255)
            out->flags|=PAIR_ENDPOINT_HANDLES_PRESENT;
        if(out->connection_handle!=255)out->flags|=PAIR_CONNECTION_PRESENT;
        if(out->network.label==label)out->flags|=PAIR_LABEL_MATCH;
        if(out->source.width==width && out->network.width==width)
            out->flags|=PAIR_WIDTH_MATCH;
        if(out->lifecycle==0)out->flags|=PAIR_LIFECYCLE_ZERO;
    }
    out->reads=r.calls;out->status=status;return status;
}
