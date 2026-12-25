#include "bounded_ring.c"

#include <assert.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>

static void test_warning_state(void)
{
    alignas(64) uint8_t memory[512];
    struct aa_ring *ring = (struct aa_ring *)memory;
    struct aa_ring_speed_cache cache = {0};
    const uint64_t captured = UINT64_C(0x100000000) + 1000;
    unsigned red = 1;
    assert(aa_ring_init(memory, aa_ring_size(2, 16), 1, 42, 2, 16, 1000) == AA_RING_OK);
    assert(aa_ring_begin(ring, 1, 1000) == AA_RING_OK);
    assert(aa_ring_speed_sign_read(ring, 1, captured, &cache, &red) == 0 && red == 0);

    /* Legacy publication is a normal sample, even after red was observed. */
    aa_ring_speed_limit_publish(ring, 1, captured, 80);
    assert(aa_ring_speed_sign_read(ring, 1, captured, &cache, &red) == 80 && red == 0);
    aa_ring_speed_sign_publish(ring, 1, captured + 10, 80, 1);
    assert(ring->speed_kmh == (80u | 0x100u));
    assert(aa_ring_speed_sign_read(ring, 1, captured + 10, &cache, &red) == 80 && red == 1);
    assert(aa_ring_speed_limit_read(ring, 1, captured + 10, &cache) == 80);
    aa_ring_speed_limit_publish(ring, 1, captured + 20, 80);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 20, &cache, &red) == 80 && red == 0);
    aa_ring_speed_sign_publish(ring, 1, captured + 21, 80, 2);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 21, &cache, &red) == 80 && red == 0);
    assert(cache.captured_ms == captured + 20);

    aa_ring_speed_sign_publish(ring, 1, captured + 30, 80, 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 30, &cache, &red) == 80 && red == 1);
    /* Simulate a partially overwritten sample with a different value and face.
     * A reader can only reuse the original pair and its original timestamp. */
    uint32_t seq = __atomic_load_n(&ring->speed_sequence, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_sequence, seq + 1u, __ATOMIC_SEQ_CST);
    __atomic_store_n(&ring->speed_kmh, 60u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->speed_time_lo, (uint32_t)(captured + 2029), __ATOMIC_RELAXED);
    struct aa_ring_speed_cache empty = {0};
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2029, &empty, &red) == 0 && red == 0);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2029, &cache, &red) == 80 && red == 1);
    struct aa_ring_speed_cache wrong_generation = cache;
    assert(aa_ring_speed_sign_read(ring, 2, captured + 2029, &wrong_generation, &red) == 0 && red == 0);
    assert(cache.captured_ms == captured + 30);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2030, &cache, &red) == 0 && red == 0);
    assert(cache.red == 0);
    __atomic_store_n(&ring->speed_sequence, seq + 2u, __ATOMIC_SEQ_CST);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2030, &cache, &red) == 60 && red == 0);

    /* A completed publication with a future timestamp cannot replace a
     * previous fresh sample seen before the consumer sampled the clock. */
    aa_ring_speed_sign_publish(ring, 1, captured + 2040, 80, 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2040, &cache, &red) == 80 && red == 1);
    aa_ring_speed_sign_publish(ring, 1, captured + 2050, 60, 0);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2049, &cache, &red) == 80 && red == 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2050, &cache, &red) == 60 && red == 0);

    /* Stable malformed words must discard any previously valid cache. */
    aa_ring_speed_sign_publish(ring, 1, captured + 2060, 80, 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2060, &cache, &red) == 80 && red == 1);
    __atomic_store_n(&ring->speed_kmh, 80u | 0x200u, __ATOMIC_RELAXED);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2061, &cache, &red) == 0 && red == 0);
    __atomic_store_n(&ring->speed_kmh, 4u | 0x100u, __ATOMIC_RELAXED);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2061, &cache, &red) == 0 && red == 0);

    aa_ring_speed_sign_publish(ring, 1, captured + 2070, 80, 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 2070, &cache, &red) == 80 && red == 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 4069, &cache, &red) == 80 && red == 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 4070, &cache, &red) == 0 && red == 0);
    aa_ring_speed_sign_publish(ring, 1, captured + 4080, 80, 1);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 4080, &cache, &red) == 80 && red == 1);
    assert(aa_ring_revoke_async(ring, 1) == AA_RING_OK);
    assert(aa_ring_speed_sign_read(ring, 1, captured + 4080, &cache, &red) == 0 && red == 0);
    assert(aa_ring_revoke(ring, 1, AA_RING_REASON_STOP, 3000) == AA_RING_OK);
    assert(aa_ring_begin(ring, 2, 3000) == AA_RING_OK);
    assert(aa_ring_speed_sign_read(ring, 2, captured + 4081, &cache, &red) == 0 && red == 0);
    aa_ring_speed_sign_publish(ring, 2, captured + 4090, 70, 0);
    aa_ring_speed_sign_publish(ring, 1, captured + 4091, 80, 1);
    assert(aa_ring_speed_sign_read(ring, 2, captured + 4091, &cache, &red) == 70 && red == 0);
    puts("PASS warning color transitions, coherent busy cache, flags, and generation fence");
}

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
    test_warning_state();
    return 0;
}
