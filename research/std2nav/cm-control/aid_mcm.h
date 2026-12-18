#ifndef MU0867_AID_MCM_H
#define MU0867_AID_MCM_H

#include <stddef.h>
#include <stdint.h>

enum { AID_MCM_REPLY_CAPACITY = 17 };

struct aid_mcm_peer {
    uint16_t logical_node;
    uint16_t position_node;
    uint8_t instance;
    uint32_t connected_generation;
    uint16_t connected_width;
    uint16_t connected_label;
    uint8_t connected_sink;
    uint32_t disconnected_generation;
    uint16_t disconnect_tag;
};

/* Independent allocator evidence for one leg, never inferred from an MCM
 * command or a local CREATE ACK. The caller serializes access, retires the
 * previous owner, and associates a generation with the incoming transaction.
 */
struct aid_mcm_allocation {
    uint32_t generation;
    uint8_t sink;
    uint16_t width;
    uint16_t label;
};

/* Consume a plain or FDH 0x10 unsegmented EHC->INIC MCM addressed to this peer.
 * Supply room for a reply in the FIFO before calling. Nonzero returns the
 * size of a plain INIC->EHC MCM response and commits the modeled sink step.
 * Zero leaves the sink unchanged. Transport completion is separate.
 */
size_t aid_mcm_receive(struct aid_mcm_peer *peer,
                       const struct aid_mcm_allocation *allocation,
                       const uint8_t *input, size_t bytes,
                       uint8_t *reply, size_t reply_capacity);

#endif
