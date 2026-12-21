#ifndef AA_DISCONNECT_ACK_H
#define AA_DISCONNECT_ACK_H

#include <stddef.h>
#include "release_delivery.h"

#define D6_DISCONNECT_FUNCTION 0x0ccfu
#define D6_DISCONNECT_ACK 13u
#define D6_DISCONNECT_ACK_BYTES 23u

/* A compact terminal observation of the original Most SAL delivery.
 * resource identifies the remote node and handle; endpoint is the attempted
 * local coid. Only the cleanup client consumes this evidence. */
static inline int disconnect_ack_decode(struct release_record *ack, unsigned generation,
                                        unsigned coid, const unsigned char header[32],
                                        const unsigned char *p, size_t n)
{
    if (!generation || !coid || n != D6_DISCONNECT_ACK_BYTES ||
        header[4] != n || header[5] || header[6] || header[7] ||
        header[12] != 0x9b || header[13] != 5 || header[14] || header[15] ||
        header[18] != 34 || header[24] != 1 || header[25] || header[26] || header[27] ||
        p[0] != 21 || p[3] != 0xd6 || p[4] != 1 || p[5] != 0x0c || p[6] != 0xcf ||
        p[7] != D6_DISCONNECT_ACK || p[8] || p[9] != 2)
        return 0;
    unsigned node = (unsigned)p[1] << 8 | p[2];
    unsigned tag = (unsigned)p[21] << 8 | p[22];
    if (!node || node >= 0xfff0u || !tag) return 0;
    *ack = (struct release_record){
        .generation = generation, .function = D6_DISCONNECT_FUNCTION, .tag = tag,
        .context = (uint32_t)p[16] << 24 | (uint32_t)p[17] << 16 | (unsigned)p[18] << 8 | p[19],
        .resource = (uint32_t)node << 16 | (unsigned)p[10] << 8 | p[11],
        .endpoint = coid, .state = ACKED, .result = D6_DISCONNECT_ACK
    };
    return 1;
}

static inline int disconnect_ack_correlates(const struct release_record *ack,
                                         const struct release_record *pending,
                                         unsigned generation, unsigned coid)
{
    return generation && coid && ack->generation == generation &&
           pending->generation == generation && ack->endpoint == coid &&
           ack->function == D6_DISCONNECT_FUNCTION && pending->function == D6_DISCONNECT_FUNCTION &&
           ack->state == ACKED && ack->result == D6_DISCONNECT_ACK &&
           ack->tag && ack->tag == pending->tag && pending->context &&
           (!ack->context || ack->context == pending->context) &&
           (ack->resource >> 16) != 0 && (ack->resource >> 16) < 0xfff0u &&
           pending->endpoint == ack->resource;
}
static inline int disconnect_ack_matches(const struct release_record *ack,
                                         const struct release_record *pending,
                                         unsigned generation, unsigned coid)
{
    return disconnect_ack_correlates(ack,pending,generation,coid) &&
           (pending->state == SUBMITTED || pending->state == DELIVERY_UNKNOWN);
}
#endif
