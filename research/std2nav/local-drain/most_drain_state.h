#ifndef MU0867_MOST_DRAIN_STATE_H
#define MU0867_MOST_DRAIN_STATE_H
#include <stdint.h>
/* All fields are 32-bit for lock-free ARMv7 shared-memory atomics. Counters use
 * modular arithmetic; an individual, bounded retirement must be below 2 GiB.
 * A caller may request retirement only after its producer is quiescent. */
#define MU0867_DRAIN_MAGIC UINT32_C(0x4d443831)
struct most_drain_state {
    uint32_t magic, pid, valid;
    uint32_t request, expected_bytes, expected_known;
    uint32_t ack, ack_bytes;
    uint32_t received_bytes, remainder, fault, waits, fences;
    uint32_t staged_bytes, stage_valid, connection_live;
    uint32_t connection_epoch, expected_epoch;
};
static inline int most_drain_can_ack(uint32_t request_before, uint32_t request_after,
    uint32_t total_before, uint32_t total_after, uint32_t remainder, uint32_t fault,
    int staged_at_wait_boundary, int connected, uint32_t dma_busy, uint32_t tx_allowed,
    uint32_t expected_known, uint32_t expected)
{
    return request_before && request_before == request_after &&
        total_before == total_after && remainder == 0 && !fault && staged_at_wait_boundary &&
        connected && dma_busy == 0 && tx_allowed == 255 &&
        (expected_known && total_after == expected);
}
#endif
