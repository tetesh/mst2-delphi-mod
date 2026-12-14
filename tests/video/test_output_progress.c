/* One output ring, one producer, one consumer. The optional pacing hint
 * must never replace a receipt or carry through a new head or generation. */
#include "bounded_ring.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static struct aa_ring_record publish(struct aa_ring *ring, uint32_t generation)
{
    struct aa_ring_record head;
    assert(aa_ring_publish(ring, AA_RING_DATA, generation, "x", 1) == AA_RING_OK);
    assert(aa_ring_peek(ring, &head) == AA_RING_OK);
    return head;
}

int main(void)
{
    _Alignas(64) uint8_t bytes[192 + 2 * 20];
    memset(bytes, 0x7f, sizeof(bytes));
    struct aa_ring *ring = (struct aa_ring *)bytes;
    assert(AA_RING_LAYOUT_VERSION == 2 && aa_ring_size(2, 4) == sizeof(bytes));
    assert(!aa_ring_init(ring, sizeof(bytes), 1, 23, 2, 4, 77));
    assert(!aa_ring_begin(ring, 4, 77));
    struct aa_ring_record head = publish(ring, 4);
    assert(!head.ticket && !aa_ring_output_progress(ring, 4, 0, 3));
    assert(aa_ring_output_advance(ring, &head, 0, 3) == AA_RING_INVALID);
    assert(aa_ring_output_advance(ring, &head, 2, 3) == AA_RING_STALE);
    assert(aa_ring_output_advance(ring, &head, 1, 3) == AA_RING_OK);
    assert(aa_ring_output_advance(ring, &head, 1, 3) == AA_RING_STALE);
    assert(aa_ring_output_progress(ring, 4, 0, 3) == 1);
    assert(aa_ring_output_advance(ring, &head, 2, 3) == AA_RING_OK);
    assert(aa_ring_output_advance(ring, &head, 3, 3) == AA_RING_INVALID);
    assert(aa_ring_output_progress(ring, 4, 0, 3) == 2);
    assert(!aa_ring_output_progress(ring, 4, 0, 2));
    assert(!aa_ring_output_progress(ring, 4, 1, 3));
    assert(!aa_ring_output_progress(ring, 5, 0, 3));
    struct aa_ring_completion done;
    assert(aa_ring_completion_read(ring, &done) == AA_RING_EMPTY);
    assert(aa_ring_consume(ring, &head) == AA_RING_OK);
    /* Skip whole one-block records, preserving the previous zero tag.
     * The old count must be gone even when ticket zero becomes current. */
    assert(aa_ring_test_seed_empty(ring, UINT32_MAX) == AA_RING_OK);
    struct aa_ring_record last = publish(ring, 4);
    assert(last.ticket == UINT32_MAX && !aa_ring_output_progress(ring, 4, UINT32_MAX, 3));
    assert(aa_ring_output_advance(ring, &head, 1, 3) == AA_RING_STALE);
    assert(aa_ring_consume(ring, &last) == AA_RING_OK);
    head = publish(ring, 4);
    assert(!head.ticket && !aa_ring_output_progress(ring, 4, 0, 3));
    assert(aa_ring_output_advance(ring, &head, 1, 3) == AA_RING_OK);
    assert(aa_ring_output_progress(ring, 4, 0, 3) == 1);
    assert(aa_ring_revoke(ring, 4, AA_RING_REASON_STOP, 80) == AA_RING_OK);
    assert(!aa_ring_output_progress(ring, 4, 0, 3));
    assert(aa_ring_begin(ring, 5, 81) == AA_RING_OK);
    assert(!aa_ring_output_progress(ring, 5, 0, 3));
    assert(aa_ring_output_advance(ring, &head, 2, 3) == AA_RING_STALE);
    assert(aa_ring_consume(ring, &head) == AA_RING_OK);
    head = publish(ring, 5);
    assert(aa_ring_output_advance(ring, &head, 1, 3) == AA_RING_OK);
    assert(aa_ring_consume_completed(ring, &head, AA_RING_PROCESSED) == AA_RING_OK);
    assert(aa_ring_completion_read(ring, &done) == AA_RING_OK && done.generation == 5 &&
           done.ticket == head.ticket && done.status == AA_RING_PROCESSED);
    assert(!aa_ring_output_progress(ring, 5, head.ticket, 3));
    puts("PASS output hint layout, matching head, monotonic partial progress, wrap, revoke, receipts");
    return 0;
}
