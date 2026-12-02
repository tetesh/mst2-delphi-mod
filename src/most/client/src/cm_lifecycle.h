#ifndef NAV_CM_LIFECYCLE_H
#define NAV_CM_LIFECYCLE_H
#include <stdint.h>
#include <stddef.h>

/* CM's connection cache is independent of the local F0A/F0B resource.
 * A terminal Build can describe an already cached edge. Start retiring that exact
 * source/sink edge before releasing its owner; await its terminal before
 * starting another leg.
 * Transport submission alone never proves either CM operation completed. */
enum nav_cm_phase {
    NAV_CM_NONE, NAV_CM_BUILD_PENDING, NAV_CM_LIVE, NAV_CM_BUILD_FAILED,
    NAV_CM_REMOVE_PENDING, NAV_CM_RETIRED, NAV_CM_REMOVE_FAILED
};
struct nav_cm_lifecycle {
    enum nav_cm_phase phase;
    uint32_t context, token;
    uint16_t build_tag, remove_tag, peer_node, peer_handle;
    uint8_t error;
};
static inline int nav_cm_quiet(const struct nav_cm_lifecycle *s)
{
    return s->phase == NAV_CM_NONE || s->phase == NAV_CM_BUILD_FAILED ||
           s->phase == NAV_CM_RETIRED;
}
static inline int nav_cm_begin(struct nav_cm_lifecycle *s, uint32_t context,
                               uint32_t token, uint16_t tag)
{
    if (!nav_cm_quiet(s) || !context || !token || !tag || tag >= 0x8000u) return 0;
    *s = (struct nav_cm_lifecycle){.phase=NAV_CM_BUILD_PENDING,
        .context=context, .token=token, .build_tag=tag, .remove_tag=(uint16_t)(tag | 0x8000u)};
    return 1;
}
static inline int nav_cm_receive(struct nav_cm_lifecycle *s, unsigned source,
                                 const unsigned char *b, size_t n)
{
    static const unsigned char pair[6] = {0xcd,1,20,0xd6,1,20};
    if (source != 34 || !b || n < 23 || b[3] != 3 || b[4] != 1 ||
        n-21 != ((unsigned)b[8]<<8 | b[9])) return 0;
    uint32_t context=(uint32_t)b[16]<<24 | (uint32_t)b[17]<<16 |
                     (uint32_t)b[18]<<8 | b[19];
    if (context && context != s->context) return 0;
    unsigned fn=(unsigned)b[5]<<8 | b[6], tag=(unsigned)b[21]<<8 | b[22];
    int removing=s->phase == NAV_CM_REMOVE_PENDING;
    unsigned node=(unsigned)b[1]<<8 | b[2], handle=(unsigned)b[10]<<8 | b[11];
    if(removing && (node != s->peer_node || handle != s->peer_handle)) return 0;
    if ((!removing && s->phase != NAV_CM_BUILD_PENDING) ||
        fn != (removing ? 0x201u : 0x200u) ||
        tag != (removing ? s->remove_tag : s->build_tag)) return 0;
    if (b[7] == 13 && n == 29) {
        for (unsigned i=0;i<6;i++) if (b[23+i] != pair[i]) return 0;
        if(!removing){s->peer_node=(uint16_t)node;s->peer_handle=(uint16_t)handle;}
        s->phase = removing ? NAV_CM_RETIRED : NAV_CM_LIVE;
        return 1;
    }
    if (b[7] == 9 && n >= 24) {
        s->error=b[23];
        s->phase = removing ? NAV_CM_REMOVE_FAILED : NAV_CM_BUILD_FAILED;
        return 1;
    }
    return 0;
}
static inline int nav_cm_deallocate(const struct nav_cm_lifecycle *s,
                                     const unsigned char *b, size_t n)
{
    if(s->phase!=NAV_CM_REMOVE_PENDING || !b || n!=24 ||
       b[3]!=0xcd || b[4]!=1 || b[5]!=1 || b[6]!=2 || b[7]!=6 ||
       b[8]!=0 || b[9]!=3 || b[23]!=20 ||
       ((unsigned)b[1]<<8 | b[2])!=s->peer_node ||
       ((unsigned)b[10]<<8 | b[11])!=s->peer_handle) return 0;
    uint32_t context=(uint32_t)b[16]<<24 | (uint32_t)b[17]<<16 |
                     (uint32_t)b[18]<<8 | b[19];
    return !context || context==s->context;
}
static inline size_t nav_cm_remove(struct nav_cm_lifecycle *s, unsigned char *b, size_t cap)
{
    static const unsigned char pair[6] = {0xcd,1,20,0xd6,1,20};
    if (s->phase != NAV_CM_LIVE || !b || cap < 29) return 0;
    for (unsigned i=0;i<29;i++) b[i]=0;
    b[0]=21; b[1]=b[2]=255; b[3]=3; b[4]=1; b[5]=2; b[6]=1; b[7]=6;
    b[9]=8; b[12]=255;
    b[16]=s->context>>24; b[17]=s->context>>16; b[18]=s->context>>8; b[19]=s->context;
    b[21]=s->remove_tag>>8; b[22]=s->remove_tag;
    for (unsigned i=0;i<6;i++) b[23+i]=pair[i];
    s->phase=NAV_CM_REMOVE_PENDING;
    return 29;
}
#endif
