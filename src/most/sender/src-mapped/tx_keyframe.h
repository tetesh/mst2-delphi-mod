#ifndef AA_TX_KEYFRAME_H
#define AA_TX_KEYFRAME_H

#include "tx_executor.h"
#include "../../../common/tx_keyframe_format.h"
#include "../../../video/transport/r16_wire.h"

/* The including sender supplies memcpy with its target libc declaration.
 * TSF1 stores little-endian metadata followed by the submitted TS blocks
 * and TFE1. Keep the 120-byte layout in sync with unpack_tx_keyframe.py. */
enum { TX_KEYFRAME_TS_MAX = AA_RING_OUTPUT_PAYLOAD - R16_PES_HEADER };

struct tx_keyframe {
    uint32_t leg, epoch, attempted, used;
    uint32_t source, phone, owner, generation, media_epoch, view, ticket, delivery;
    uint32_t total, first_job, last_job, frames_before, au_bytes;
    uint64_t boot, capture_ns, source_pts, wire_pts, first_return_ns, last_return_ns;
    uint8_t bytes[TX_KEYFRAME_HEADER + TX_KEYFRAME_TS_MAX + TX_KEYFRAME_TRAILER];
};

/* Controller only, after matching the job and SUBMITTING ledger, and before
 * stream_complete changes the record. Retain bytes and scalar identity only. */
static inline int tx_keyframe_collect(struct tx_keyframe *capture, const struct aa_perm_stream *stream,
                                      const struct tx_job *job, uint32_t leg, uint32_t epoch,
                                      uint32_t view)
{
    if (capture->leg != leg || (epoch && capture->epoch != epoch)) {
        capture->used = capture->attempted = 0;
        capture->leg = leg;
        capture->epoch = epoch;
    }
    if (!epoch || epoch != job->timing.epoch || job->generation != leg ||
        job->view_epoch != view || !stream->prepared.active ||
        (job->result != 0 && job->result != 1)) {
        capture->used = 0;
        return 0;
    }
    if (job->result == 0 || stream->prepared.clock_only)
        return 0;

    const struct aa_perm_pes *pes = &stream->pes;
    const uint32_t type = pes->type;
    const uint32_t bit = type == R16_SOURCE_AA ? 1u : type == R16_SOURCE_CARPLAY ? 2u : 0u;
    const uint32_t frames = type == R16_SOURCE_AA ? stream->aa_frames : stream->carplay_frames;
    const uint32_t offset = stream->offset;
    const uint32_t delivery = job->fd >= 0;
    if (!bit || (capture->attempted & bit) || !pes->startup || !pes->startup_tables ||
        job->size != AA_PERM_BLOCK_BYTES || pes->ts.size > TX_KEYFRAME_TS_MAX ||
        pes->ts.size % AA_PERM_BLOCK_BYTES || offset % AA_PERM_BLOCK_BYTES ||
        offset >= pes->ts.size || !!stream->prepared.first != !offset ||
        !leg || !job->id || !job->fence.boot || !job->timing.returned_ns ||
        !pes->phone_generation || !pes->captured_ns || !pes->au_bytes ||
        !stream->generation || !stream->owner || job->fence.output_pid != stream->owner ||
        job->fence.output_generation != stream->generation ||
        job->fence.media_epoch != stream->media_epoch ||
        job->fence.output_ticket != stream->record.ticket) {
        capture->used = 0;
        return 0;
    }

    if (!offset) {
        capture->used = 0;
        capture->source = type;
        capture->phone = pes->phone_generation;
        capture->owner = stream->owner;
        capture->generation = stream->generation;
        capture->media_epoch = stream->media_epoch;
        capture->view = view;
        capture->ticket = stream->record.ticket;
        capture->delivery = delivery;
        capture->total = pes->ts.size;
        capture->first_job = job->id;
        capture->frames_before = frames;
        capture->au_bytes = pes->au_bytes;
        capture->boot = job->fence.boot;
        capture->capture_ns = pes->captured_ns;
        capture->source_pts = pes->media_pts90;
        capture->wire_pts = stream->prepared.pts;
        capture->first_return_ns = job->timing.returned_ns;
    } else if (capture->used != offset || capture->source != type ||
               capture->phone != pes->phone_generation || capture->owner != stream->owner ||
               capture->generation != stream->generation || capture->media_epoch != stream->media_epoch ||
               capture->view != view || capture->ticket != stream->record.ticket ||
               capture->delivery != delivery || capture->total != pes->ts.size ||
               capture->frames_before != frames || capture->au_bytes != pes->au_bytes ||
               capture->boot != job->fence.boot || capture->capture_ns != pes->captured_ns ||
               capture->source_pts != pes->media_pts90 || capture->wire_pts != stream->prepared.pts ||
               capture->last_job >= job->id || capture->last_return_ns > job->timing.returned_ns) {
        capture->used = 0;
        return 0;
    }
    memcpy(capture->bytes + TX_KEYFRAME_HEADER + offset, stream->block, AA_PERM_BLOCK_BYTES);
    capture->used = offset + AA_PERM_BLOCK_BYTES;
    capture->last_job = job->id;
    capture->last_return_ns = job->timing.returned_ns;
    return capture->used == capture->total;
}

/* Once complete, consume the attempt before opening the optional RAM file.
 * The final frame count comes from stream_complete. No partial size is returned. */
static inline unsigned tx_keyframe_finish(struct tx_keyframe *capture, uint32_t frames_after)
{
    if (!capture->used || capture->used != capture->total)
        return 0;
    unsigned total = TX_KEYFRAME_HEADER + capture->used + TX_KEYFRAME_TRAILER;
    capture->used = 0;
    capture->attempted |= capture->source == R16_SOURCE_AA ? 1u : 2u;
    uint8_t *header = capture->bytes;
    memcpy(header, TX_KEYFRAME_MAGIC, 4);
    r16_put32(header + TX_KEYFRAME_TOTAL_AT, total);
    r16_put64(header + TX_KEYFRAME_BOOT_AT, capture->boot);
    r16_put32(header + 16, capture->leg);
    r16_put32(header + TX_KEYFRAME_EPOCH_AT, capture->epoch);
    r16_put32(header + TX_KEYFRAME_SOURCE_AT, capture->source);
    r16_put32(header + 28, capture->phone);
    r16_put32(header + 32, capture->generation);
    r16_put32(header + 36, capture->owner);
    r16_put32(header + 40, capture->view);
    r16_put32(header + 44, capture->media_epoch);
    r16_put32(header + 48, capture->ticket);
    r16_put32(header + 52, capture->first_job);
    r16_put32(header + 56, capture->last_job);
    r16_put32(header + 60, capture->frames_before);
    r16_put32(header + 64, frames_after);
    r16_put32(header + TX_KEYFRAME_TS_BYTES_AT, capture->total);
    r16_put64(header + 72, capture->capture_ns);
    r16_put64(header + 80, capture->source_pts);
    r16_put64(header + 88, capture->wire_pts);
    r16_put64(header + TX_KEYFRAME_FIRST_RETURN_AT, capture->first_return_ns);
    r16_put64(header + 104, capture->last_return_ns);
    r16_put32(header + 112, capture->au_bytes);
    r16_put32(header + 116, capture->delivery);
    memcpy(header + total - TX_KEYFRAME_TRAILER, TX_KEYFRAME_END, TX_KEYFRAME_TRAILER);
    return total;
}

#endif
