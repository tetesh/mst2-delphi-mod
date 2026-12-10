#include "bounded_ring.c"

#include <assert.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>

int main(void)
{
    alignas(64) uint8_t memory[512];
    struct aa_ring *ring = (struct aa_ring *)memory;
    struct aa_ring_speed_cache cache = {0};
    const uint64_t captured = UINT64_C(0x100000000) + 1000;
    const size_t size = aa_ring_size(2, 16);
    assert(size == 256);
    assert(aa_ring_init(memory, size, 1, 42, 2, 16, 1000) == AA_RING_OK);
    assert(aa_ring_speed_limit_read(ring, 1, captured, &cache) == 0);
    assert(aa_ring_begin(ring, 1, 1000) == AA_RING_OK);
    const uint64_t request = UINT64_C(0x2310456789abcde0);
    uint32_t phone = 0;
    assert(aa_ring_request_recovery(ring, 1, 23, request) == AA_RING_OK);
    aa_ring_speed_limit_publish(ring, 1, captured, 80);
    assert(aa_ring_recovery_read(ring, &phone) == request && phone == 23);
    assert(aa_ring_request_recovery(ring, 1, 24, request + 1) == AA_RING_OK);
    assert(aa_ring_speed_limit_read(ring, 1, captured, &cache) == 80);
    assert(aa_ring_recovery_read(ring, &phone) == request + 1 && phone == 24);
    assert(aa_ring_speed_limit_read(ring, 1, captured - 1, &cache) == 0);
    assert(aa_ring_speed_limit_read(ring, 1, captured, &cache) == 80);
    assert(aa_ring_speed_limit_read(ring, 1, captured + 1000, &cache) == 80);
    /* Pause the producer mid-heartbeat without changing session or sample. */
    uint32_t seq = __atomic_load_n(&ring->sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->sequence, seq + 1u, __ATOMIC_SEQ_CST);
    assert(aa_ring_speed_limit_read(ring, 1, captured + 1000, &cache) == 80);
    __atomic_store_n(&ring->sequence, seq + 2u, __ATOMIC_SEQ_CST);
    /* A busy sign record preserves the latest coherent reading, but it
     * must neither create a value for a new reader nor extend its lifetime. */
    seq = __atomic_load_n(&ring->speed_sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_sequence, seq + 1u, __ATOMIC_SEQ_CST);
    struct aa_ring_speed_cache empty = {0};
    assert(aa_ring_speed_limit_read(ring, 1, captured + 1080, &empty) == 0);
    assert(aa_ring_speed_limit_read(ring, 1, captured + 1999, &cache) == 80);
    assert(aa_ring_speed_limit_read(ring, 1, captured + 2000, &cache) == 0);
    __atomic_store_n(&ring->speed_sequence, seq + 2u, __ATOMIC_SEQ_CST);
    aa_ring_speed_limit_publish(ring, 1, captured + 2000, 60);
    assert(aa_ring_speed_limit_read(ring, 1, captured + 2000, &cache) == 60);
    seq = __atomic_load_n(&ring->speed_sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_sequence, seq + 1u, __ATOMIC_SEQ_CST);
    struct aa_ring_speed_cache first_generation = cache;
    assert(aa_ring_speed_limit_read(ring, 2, captured + 2000, &cache) == 0);
    cache = first_generation;

    assert(aa_ring_revoke_async(ring, 1) == AA_RING_OK);
    assert(aa_ring_speed_limit_read(ring, 1, captured + 2000, &cache) == 0);
    __atomic_store_n(&ring->speed_sequence, seq + 2u, __ATOMIC_SEQ_CST);
    assert(aa_ring_revoke(ring, 1, AA_RING_REASON_STOP, 3000) == AA_RING_OK);
    assert(aa_ring_begin(ring, 2, 3000) == AA_RING_OK);
    aa_ring_speed_limit_publish(ring, 2, captured + 2100, 70);
    aa_ring_speed_limit_publish(ring, 1, captured + 2101, 60);
    aa_ring_speed_limit_publish(ring, 2, captured + 2101, 170);
    assert(aa_ring_speed_limit_read(ring, 2, captured + 2101, &cache) == 70);
    puts("PASS speed sign lease expiry, generation fence, fresh publication and independent recovery mailbox");
    return 0;
}
