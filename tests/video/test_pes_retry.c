#include "permanent_media.h"
#include "r16_wire.h"

#include <assert.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>

static alignas(64) uint8_t space[2048];
static struct aa_ring *const output = (void *)space;

static void complete_aa_at(struct aa_perm_stream *stream, uint32_t now, uint64_t returned_ns, uint32_t phone)
{
    const uint8_t payload = 0;
    assert(aa_ring_publish(output, AA_RING_DATA, 1, &payload, sizeof payload) == AA_RING_OK);
    assert(aa_ring_peek(output, &stream->record) == AA_RING_OK);
    stream->pes = (struct aa_perm_pes){
        .type = R16_SOURCE_AA, .phone_generation = phone, .ts = {.size = AA_PERM_BLOCK_BYTES}
    };
    stream->prepared = (struct aa_perm_prepared){.active = 1, .now = now};
    assert(aa_perm_stream_complete(stream, output, 1, now, returned_ns) == AA_PERM_STREAM_PROGRESS);
}

static void complete_aa(struct aa_perm_stream *stream, uint32_t now, uint32_t phone)
{
    complete_aa_at(stream, now, now * UINT64_C(1000000), phone);
}

static void stable(struct aa_perm_stream *stream, uint32_t first, unsigned interval,
                   unsigned frames, uint32_t phone)
{
    for (unsigned i = 0; i < frames; ++i)
        complete_aa(stream, first + i * interval, phone);
}

static void check_returned_view(uint32_t generation)
{
    const struct aa_perm_phone before = {42, 4, 7};
    const struct aa_perm_phone resumed = {42, generation, 7};
    struct aa_perm_stream stream = {0};
    struct aa_perm_pes_retry retry = {0};
    aa_perm_pes_retry_started(&retry);
    aa_perm_pes_retry_resumed(&retry, &stream, before, 0);
    stable(&stream, 250000, 250, 9, 4);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, before, 0, UINT64_C(252000000000)));
    aa_perm_stream_view_pause(&stream, before);
    assert(aa_perm_stream_flush_view(&stream, output, 0));
    assert(aa_perm_stream_view_playing(&stream, UINT64_C(291581000000)) == 1);
    aa_perm_pes_retry_view_accepted(&retry, &stream, resumed, 1);
    assert(!retry.view_epoch);
    complete_aa(&stream, 291650, generation);
    aa_perm_pes_retry_view_accepted(&retry, &stream, resumed, 1); /* Dependent picture. */
    assert(!retry.view_epoch);
    stream.pes.startup = stream.pes.startup_tables = 1;
    aa_perm_pes_retry_view_accepted(&retry, &stream, (struct aa_perm_phone){43, generation, 7}, 1);
    aa_perm_pes_retry_view_accepted(&retry, &stream, (struct aa_perm_phone){42, generation, 8}, 1);
    aa_perm_pes_retry_view_accepted(&retry, &stream, (struct aa_perm_phone){42, generation + 1, 7}, 1);
    aa_perm_pes_retry_view_accepted(&retry, &stream, resumed, 0);
    assert(!retry.view_epoch && retry.phone.generation == before.generation);
    struct aa_perm_pes_retry pending = retry;
    aa_perm_pes_retry_started(&pending);
    aa_perm_pes_retry_view_accepted(&pending, &stream, resumed, 1);
    assert(pending.pending && !pending.view_epoch);
    aa_perm_pes_retry_view_accepted(&retry, &stream, resumed, 1);
    assert(retry.attempted && !retry.pending && retry.view_epoch == 1 &&
           retry.phone.generation == generation && !stream.aa_stable_frames);
    stable(&stream, 291700, 300, 7, generation);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, resumed, 1, UINT64_C(293500000000)));
    complete_aa(&stream, 293800, generation);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, resumed, 1, UINT64_C(293800000000)));
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, before, 0, UINT64_C(293800000000)));
}

int main(void)
{
    assert(aa_ring_init(output, aa_ring_size(8, 64), 1, 42, 8, 64, 0) == AA_RING_OK);
    assert(aa_ring_begin(output, 1, 0) == AA_RING_OK);
    check_returned_view(4);
    check_returned_view(5);
    struct aa_perm_stream stream = {0};
    struct aa_perm_pes_retry retry = {0};
    const struct aa_perm_phone phone = {42, 1, 7};
    const uint32_t first = 40000, second = first + 4100;
    assert(aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first) * UINT64_C(1000000)));
    aa_perm_pes_retry_started(&retry);
    stable(&stream, first + 100, 250, 13, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 3100) * UINT64_C(1000000))); /* Pending. */
    aa_perm_pes_retry_resumed(&retry, &stream, phone, 0);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 4100) * UINT64_C(1000000))); /* No new frame. */
    stable(&stream, first + 3200, 100, 8, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (second) * UINT64_C(1000000))); /* Burst. */
    stable(&stream, first + 4000, 200, 7, 1);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 5200) * UINT64_C(1000000)));
    aa_perm_pes_retry_started(&retry);
    aa_perm_pes_retry_resumed(&retry, &stream, phone, 0);

    stable(&stream, first + 5300, 1000, 3, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 7300) * UINT64_C(1000000))); /* Time alone. */
    stable(&stream, first + 7550, 250, 5, 1);
    assert(aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 8550) * UINT64_C(1000000))); /* Third within 30 s. */
    const struct aa_perm_phone other_binding = {42, 1, 8};
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, other_binding, 0, (first + 8550) * UINT64_C(1000000)));
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 1, (first + 8550) * UINT64_C(1000000))); /* Changed view. */
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 9551) * UINT64_C(1000000))); /* Stale. */
    complete_aa(&stream, first + 9700, 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 9700) * UINT64_C(1000000))); /* Gap reset. */
    stable(&stream, first + 10000, 250, 9, 2);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (first + 12000) * UINT64_C(1000000))); /* Changed phone. */

    stream = (struct aa_perm_stream){0};
    aa_perm_pes_retry_started(&retry);
    aa_perm_pes_retry_resumed(&retry, &stream, phone, 0);
    stable(&stream, 50000, 167, 7, 1);
    /* Last frame accepted 1.1 s into the run, but collected at 2 s. */
    complete_aa_at(&stream, 52000, UINT64_C(51100000000), 1);
    assert(!aa_perm_pes_retry_allowed(&retry, &stream, phone, 0, (52000) * UINT64_C(1000000)));

    puts("PASS PES retry rearmed by new continuous complete AA progress from the same phone and view");
    return 0;
}
