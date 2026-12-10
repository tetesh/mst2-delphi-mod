#include "permanent_media.h"
#include "r16_wire.h"

#include <assert.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>

static alignas(64) uint8_t space[2048];
static struct aa_ring *const output = (void *)space;

static void complete_aa(struct aa_perm_stream *stream, uint32_t now, uint32_t phone)
{
    const uint8_t payload = 0;
    assert(aa_ring_publish(output, AA_RING_DATA, 1, &payload, sizeof payload) == AA_RING_OK);
    assert(aa_ring_peek(output, &stream->record) == AA_RING_OK);
    stream->pes = (struct aa_perm_pes){
        .type = R16_SOURCE_AA, .phone_generation = phone, .ts = {.size = AA_PERM_BLOCK_BYTES}
    };
    stream->prepared = (struct aa_perm_prepared){.active = 1, .now = now};
    assert(aa_perm_stream_complete(stream, output, 1, now, 0) == AA_PERM_STREAM_PROGRESS);
}

static void stable(struct aa_perm_stream *stream, uint32_t first, uint32_t duration, uint32_t phone)
{
    for (uint32_t t = 0; t <= duration; t += 250)
        complete_aa(stream, first + t, phone);
}

int main(void)
{
    assert(aa_ring_init(output, aa_ring_size(8, 64), 1, 42, 8, 64, 0) == AA_RING_OK);
    assert(aa_ring_begin(output, 1, 0) == AA_RING_OK);
    struct aa_perm_stream stream = {0};
    struct aa_perm_pes_retry retry = {0};
    const uint32_t first = 40000, second = first + 125237;
    assert(aa_perm_pes_retry_allowed(&retry, &stream, 0, first));
    aa_perm_pes_retry_started(&retry, first);
    stable(&stream, first + 500, 7000, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 0, first + 7500)); /* Unresolved attempt. */
    aa_perm_pes_retry_resumed(&retry, &stream, 0);
    stable(&stream, first + 7750, 5000, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 0, first + 12750)); /* Rapid repeat. */
    stable(&stream, first + 13000, 112000, 1);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, 0, second));
    aa_perm_pes_retry_started(&retry, second);
    aa_perm_pes_retry_resumed(&retry, &stream, 0);
    stable(&stream, second + 100, 5500, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 0, second + 5600));
    stable(&stream, second + 5850, 5250, 1);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, 0, second + 11100));
    aa_perm_pes_retry_started(&retry, second + 11100);
    aa_perm_pes_retry_resumed(&retry, &stream, 0);
    stable(&stream, second + 11350, 18000, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 0, second + 29350)); /* Two attempts in 30 s. */
    stable(&stream, second + 29600, 250, 1);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, 0, second + 30000));
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 0, second + 31000)); /* Stale AA. */
    complete_aa(&stream, second + 31350, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 0, second + 31350)); /* Restarted streak. */
    stable(&stream, second + 31600, 6500, 2);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 0, second + 38100)); /* Different phone. */

    /* A completed fallback records its new phone generation, not the old one. */
    retry = (struct aa_perm_pes_retry){0};
    aa_perm_pes_retry_started(&retry, second + 38000);
    aa_perm_pes_retry_resumed(&retry, &stream, 2);
    stable(&stream, second + 38350, 6500, 2);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, 2, second + 44850));
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 3, second + 44850)); /* Changed view. */
    stream.pes.phone_generation = 3;
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 2, second + 44850));
    assert(aa_perm_stream_flush_view(&stream, output, 0));
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, 2, second + 44850));
    puts("PASS PES retries after 125s, stable AA, incomplete recovery, rapid repeat and rolling limit");
    return 0;
}
