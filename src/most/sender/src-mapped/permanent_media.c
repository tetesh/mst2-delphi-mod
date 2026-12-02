#include "permanent_media.h"
#include "r16_wire.h"
#include "r16_ts.h"

#include <string.h>

enum { PACKET_BYTES = R16_TS_PACKET_BYTES, PAT_PID = 0, PMT_PID = 16, VIDEO_PID = 17, PCR_PID = 4096,
       NULL_PID = 8191, PCR_INTERVAL_MS = 40, TICKS_PER_MS = 90,
       MIN_ACCEPTED_START_GAP_MS = 6, MIN_BUSY_RETRY_GAP_MS = 2, PTS_BLOCK_BUDGET_MS = 13,
       PTS_DECODE_MS = 40, PTS_STALL_MS = 200,
       PTS_MAX_BUDGET_MS = R16_TS_MAX_BLOCKS * PTS_BLOCK_BUDGET_MS + PTS_DECODE_MS + PTS_STALL_MS,
       PTS_EPOCH_LEAD_TICKS = ((PTS_MAX_BUDGET_MS + 39u) / 40u) * 40u * TICKS_PER_MS };
#define PTS_MASK ((UINT64_C(1) << 33) - 1u)

static unsigned payload_offset(const uint8_t *packet)
{
    if (!(packet[3] & 0x10)) return PACKET_BYTES;
    return packet[3] & 0x20 ? 5u + packet[4] : 4u;
}

static int read_pts(const uint8_t *pes, unsigned size, uint64_t *pts)
{
    if (size < 14u || pes[0] || pes[1] || pes[2] != 1u || pes[3] != 0xe0 ||
        (pes[6] & 0xc0u) != 0x80u || pes[8] < 5u || 9u + pes[8] > size)
        return 0;
    const uint8_t *p = pes + 9;
    unsigned flags = pes[7] >> 6;
    if ((flags != 2u && flags != 3u) || (p[0] >> 4) != flags ||
        !(p[0] & p[2] & p[4] & 1u)) return 0;
    *pts = ((uint64_t)(p[0] & 14u) << 29) | ((uint64_t)p[1] << 22) |
           ((uint64_t)(p[2] & 254u) << 14) | ((uint64_t)p[3] << 7) | (p[4] >> 1);
    return 1;
}

/* A zero-length PES relies on the enclosing record for its exact extent.
 * Check the packet layout emitted by r16_ts_packetize, including the final
 * partial packet and block padding. TS stuffing is outside the video data. */
static int large_packet_valid(const uint8_t *p, unsigned index, unsigned pid, unsigned payload,
                              unsigned remaining)
{
    if (index % R16_TS_BLOCK_PACKETS == 0)
        return pid == PCR_PID && (p[1] & 0xe0u) == 0 && (p[3] & 0xf0u) == 0x20u &&
               p[4] == 183 && p[5] == 0x10;
    if (index == 1 || index == 2)
        return pid == (index == 1 ? 0u : 16u) && (p[1] & 0x40u) && payload;
    if (!remaining)
        return pid == NULL_PID && (p[1] & 0xe0u) == 0 &&
               payload == R16_TS_VIDEO_PAYLOAD_BYTES;
    const unsigned expected = remaining < R16_TS_VIDEO_PAYLOAD_BYTES ?
        remaining : R16_TS_VIDEO_PAYLOAD_BYTES;
    return pid == VIDEO_PID && payload == expected && (p[1] & 0xe0u) == (index == 3 ? 0x40u : 0) &&
           (expected == R16_TS_VIDEO_PAYLOAD_BYTES || !p[4] || !p[5]);
}

static int record_info(const struct aa_ring_record *record, unsigned large_au,
                       int *decodable, int *startup_tables, uint64_t *pts)
{
    if (!record->data || record->kind != AA_RING_DATA || !record->size ||
        record->size % AA_PERM_BLOCK_BYTES || record->size > AA_RING_OUTPUT_PAYLOAD)
        return 0;
    const unsigned large_pes = large_au ? R16_TS_PES_BYTES + large_au : 0;
    if (large_pes && record->size / AA_PERM_BLOCK_BYTES != r16_ts_au_blocks(large_au))
        return 0;
    unsigned tables = 0, video = 0, expect = large_pes, startup = 0, vcl = 0, video_cc = 0;
    uint32_t nal = 0xffffffffu;
    for (unsigned i = 0; i < record->size; i += PACKET_BYTES) {
        const uint8_t *p = record->data + i;
        if (p[0] != 0x47 || (p[1] & 0x80) || (p[3] & 0xc0)) return 0;
        unsigned offset = payload_offset(p);
        if (offset > PACKET_BYTES) return 0;
        unsigned payload = PACKET_BYTES - offset;
        unsigned pid = ((p[1] & 31u) << 8) | p[2];
        if (large_pes && !large_packet_valid(p, i / PACKET_BYTES, pid, payload, large_pes - video))
            return 0;
        if (!payload) continue;
        int start = (p[1] & 0x40) != 0;
        if (!video && start && (pid == 0u || pid == 16u) &&
            offset + 1u + p[offset] < PACKET_BYTES &&
            p[offset + 1u + p[offset]] == (pid == 0u ? 0u : 2u))
            tables |= pid == 0u ? 1u : 2u;
        if (pid != VIDEO_PID) continue;
        if (start) {
            if (video || !read_pts(p + offset, payload, pts)) return 0;
            unsigned length = ((unsigned)p[offset + 4] << 8) | p[offset + 5];
            unsigned head = 9u + p[offset + 8];
            if (large_pes) {
                if (length || p[offset + 6] != 0x80u || p[offset + 7] != 0xc0u ||
                    head != R16_TS_PES_BYTES ||
                    (p[offset + 14] & 0xf0u) != 0x10u ||
                    ((p[offset + 9] ^ p[offset + 14]) & 15u) ||
                    memcmp(p + offset + 10, p + offset + 15, 4))
                    return 0;
            } else {
                if (!length) return 0;
                expect = 6u + length;
            }
            if (expect <= head) return 0;
            offset += head;
        } else if (!video || (large_pes && (p[3] & 15u) != video_cc)) return 0;
        video_cc = ((p[3] & 15u) + 1u) & 15u;
        video += payload;
        if (video > expect) return 0;
        if (startup < 3u) {
            for (unsigned b = offset; b < PACKET_BYTES; ++b) {
                if ((nal & 0xffffffu) == 1u) {
                    unsigned type = p[b] & 31u;
                    if (type == 7u && startup == 0u) startup = 1u;
                    else if (type == 8u && startup == 1u) startup = 2u;
                    else if (type >= 1u && type <= 5u) {
                        vcl = p[b] & 0x80u ? 0 : type;
                        startup = type == 5u && startup == 2u ? 3u : 4u;
                    }
                    if (startup >= 3u) break;
                }
                nal = (nal << 8) | p[b];
            }
        }
    }
    *decodable = startup == 3u;
    *startup_tables = tables == 3u;
    return video && video == expect &&
           (!large_pes || (*startup_tables && (vcl == 1u || (vcl == 5u && *decodable))));
}

int aa_perm_pes_info(const struct aa_ring_record *record, struct aa_perm_pes *pes)
{
    const uint8_t *header = record->data;
    if (record->kind != AA_RING_DATA || !header || record->size <= R16_PES_HEADER ||
        record->size > AA_RING_OUTPUT_PAYLOAD ||
        header[0] != 'R' || header[1] != '1' || header[2] != '6' || header[3] != 'P' ||
        r16_u32(header + 12) != record->generation)
        return 0;
    const uint32_t flags = r16_u32(header + 36);
    const unsigned large_au = flags >> R16_AU_BYTES_SHIFT;
    if ((flags & R16_FLAGS_MASK & ~R16_FLAG_IDR) ||
        (large_au && (large_au <= R16_TS_FINITE_AU_BYTES || large_au > R16_TS_MAX_AU_BYTES)))
        return 0;
    struct aa_perm_pes result = {
        .ts = *record, .type = r16_u32(header + 4), .phone_generation = r16_u32(header + 8),
        .captured_ns = r16_u64(header + 16), .media_pts90 = r16_u64(header + 24),
        .flags = flags & R16_FLAG_IDR
    };
    result.ts.data += R16_PES_HEADER;
    result.ts.size -= R16_PES_HEADER;
    int decodable, tables;
    uint64_t pts = 0;
    if (r16_u32(header + 32) != result.ts.size ||
        !record_info(&result.ts, large_au, &decodable, &tables, &pts) ||
        pts != (result.media_pts90 & PTS_MASK) ||
        !!(result.flags & R16_FLAG_IDR) != decodable)
        return 0;
    result.startup = decodable && (result.flags & R16_FLAG_IDR);
    if (result.type == R16_SOURCE_SLATE) {
        if (result.phone_generation || result.captured_ns || !result.startup || !tables)
            return 0;
    } else if (result.type != R16_SOURCE_AA || !result.phone_generation || !result.captured_ns) {
        return 0;
    }
    *pes = result;
    return 1;
}

enum aa_perm_gate aa_perm_media_current(const struct aa_ring *output, uint64_t boot,
                                        uint32_t owner, uint32_t generation,
                                        aa_perm_clock current_ms, int (*alive)(uint32_t))
{
    if (!owner || !generation || (alive && alive(owner) != 1))
        return AA_PERM_DENY;
    uint32_t now = current_ms();
    struct aa_ring_snapshot out;
    int rc = aa_ring_snapshot(output, &out);
    if (rc == AA_RING_RETRY)
        return AA_PERM_RETRY;
    if (rc != AA_RING_OK || out.boot != boot || out.producer_pid != owner ||
        out.generation != generation || out.state != AA_RING_ACTIVE)
        return AA_PERM_DENY;
    if (aa_perm_fresh(now, out.heartbeat_ms, AA_PERM_TTL_MS))
        return AA_PERM_ALLOW;
    return aa_perm_fresh(out.heartbeat_ms, now, AA_PERM_TTL_MS) ? AA_PERM_RETRY : AA_PERM_DENY;
}

static enum aa_perm_gate phone_current(const struct aa_ring *input, uint64_t boot,
                                       uint32_t producer, uint32_t generation, uint32_t now)
{
    if (!input) return AA_PERM_DENY;
    struct aa_ring_snapshot source;
    int rc = aa_ring_snapshot(input, &source);
    if (rc == AA_RING_RETRY) return AA_PERM_RETRY;
    if (rc != AA_RING_OK || source.boot != boot || source.state != AA_RING_ACTIVE ||
        source.generation != generation || (producer && source.producer_pid != producer))
        return AA_PERM_DENY;
    if (aa_perm_fresh(now, source.heartbeat_ms, AA_PERM_TTL_MS))
        return AA_PERM_ALLOW;
    return aa_perm_fresh(source.heartbeat_ms, now, AA_PERM_TTL_MS) ? AA_PERM_RETRY : AA_PERM_DENY;
}

int aa_perm_tx_entry_allowed(const struct aa_perm_tx_fence *fence, uint32_t generation,
                             uint32_t view_epoch, aa_perm_clock clock)
{
    return aa_perm_media_current(fence->output, fence->boot, fence->output_pid,
                                 fence->output_generation, clock, 0) == AA_PERM_ALLOW &&
           (!fence->phone_generation ||
            (fence->phone_pid && phone_current(fence->input, fence->boot, fence->phone_pid,
                                              fence->phone_generation, clock()) == AA_PERM_ALLOW)) &&
           aa_perm_may_tx(fence->control, fence->boot, fence->parent, fence->child,
                          generation, view_epoch, clock) == AA_PERM_ALLOW;
}

static enum aa_perm_stream_result failed(struct aa_perm_stream *stream, unsigned reason)
{
    stream->fault = reason;
    return AA_PERM_STREAM_ERROR;
}

static int consume(struct aa_perm_stream *stream, struct aa_ring *output)
{
    if (aa_ring_consume(output, &stream->record) != AA_RING_OK)
        return 0;
    stream->record = (struct aa_ring_record){0};
    stream->offset = 0;
    return 1;
}

static enum aa_perm_stream_result discard_phone(struct aa_perm_stream *stream, struct aa_ring *output)
{
    if (!consume(stream, output))
        return failed(stream, AA_PERM_FAULT_RING);
    stream->waiting_busy = 0;
    if (stream->discarded != UINT32_MAX) ++stream->discarded;
    return AA_PERM_STREAM_PROGRESS;
}

int aa_perm_stream_flush_view(struct aa_perm_stream *stream, struct aa_ring *output, uint32_t count)
{
    if (stream->prepared.active) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        struct aa_ring_record record;
        if (aa_ring_peek(output, &record) != AA_RING_OK || record.generation != stream->generation ||
            record.kind != AA_RING_DATA || aa_ring_consume(output, &record) != AA_RING_OK)
            return 0;
    }
    stream->record = (struct aa_ring_record){0};
    stream->pes = (struct aa_perm_pes){0};
    stream->offset = 0;
    stream->waiting_busy = 0;
    stream->last_source = 0;
    stream->last_phone_generation = 0;
    stream->resume_slate = 1;
    stream->discontinuity = stream->submitted;
    return 1;
}

static void pid_discontinuity(uint8_t *packet, unsigned pid, unsigned next_cc)
{
    packet[0] = 0x47;
    packet[1] = (uint8_t)(pid >> 8);
    packet[2] = (uint8_t)pid;
    packet[3] = (uint8_t)(0x20u | ((next_cc + 15u) & 15u));
    packet[4] = 183;
    packet[5] = 0x80;
}

static void transport_discontinuity(struct aa_perm_stream *stream, uint64_t pcr)
{
    r16_ts_clock_block(stream->block, pcr);
    stream->block[5] |= 0x80u;
    uint8_t *packet = stream->block + PACKET_BYTES;
    if (!stream->submitted) {
        /* A new resource leg restarts PCR and all payload counters. A
         * decoder that retained the prior program may reuse any of them. */
        pid_discontinuity(packet, PAT_PID, stream->continuity[0]);
        packet += PACKET_BYTES;
        pid_discontinuity(packet, PMT_PID, stream->continuity[1]);
        packet += PACKET_BYTES;
    }
    /* A same-leg view resume keeps PAT/PMT continuity. A VIDEO marker
     * discards a PES interrupted when the view paused. */
    pid_discontinuity(packet, VIDEO_PID, stream->continuity[2]);
}

enum aa_perm_stream_result aa_perm_stream_step(struct aa_perm_stream *stream,
        const struct aa_ring *input, struct aa_ring *output, uint64_t boot,
        uint32_t now, const struct aa_perm_stream_io *io)
{
    if (stream->prepared.active) return AA_PERM_STREAM_WAIT;
    if (!stream->record.data) {
        int rc = aa_ring_peek(output, &stream->record);
        if (rc == AA_RING_RETRY) return AA_PERM_STREAM_WAIT;
        if (rc != AA_RING_OK && rc != AA_RING_EMPTY)
            return failed(stream, AA_PERM_FAULT_RING);
        if (rc == AA_RING_OK) {
            if (stream->record.generation != stream->generation ||
                stream->record.kind == AA_RING_STOP) {
                stream->fault = AA_PERM_FAULT_OWNER;
                return AA_PERM_STREAM_STOP;
            }
            if (!aa_perm_pes_info(&stream->record, &stream->pes))
                return failed(stream, AA_PERM_FAULT_RECORD);
            if (stream->resume_slate && stream->pes.type != R16_SOURCE_SLATE)
                return discard_phone(stream, output);
            stream->due_ms = now;
            uint64_t delta = stream->pes.media_pts90 - stream->media_pts90;
            uint64_t from_anchor_ms = (stream->pes.media_pts90 - stream->anchor_media_pts90) / TICKS_PER_MS;
            stream->new_epoch = !stream->have_pts || stream->resume_slate ||
                stream->last_source != stream->pes.type ||
                stream->last_phone_generation != stream->pes.phone_generation ||
                !delta || delta > 90000u || from_anchor_ms > INT32_MAX;
            /* The wire PTS and the due turn follow the same admitted
             * source phase; late dispatch does not shift the phase. */
            if (!stream->new_epoch) {
                uint32_t due = stream->anchor_ms + (uint32_t)from_anchor_ms;
                if ((int32_t)(now - due) < 0) stream->due_ms = due;
            }
        }
    }
    int phone_retry = 0;
    if (stream->record.data && !stream->offset && stream->pes.type == R16_SOURCE_AA) {
        enum aa_perm_gate phone = phone_current(input, boot, 0, stream->pes.phone_generation, now);
        if (phone == AA_PERM_DENY || (phone == AA_PERM_ALLOW && !stream->pes.startup &&
            (stream->last_source != R16_SOURCE_AA ||
             stream->last_phone_generation != stream->pes.phone_generation)))
            return discard_phone(stream, output);
        phone_retry = phone == AA_PERM_RETRY;
    }
    if (stream->resume_slate && !stream->record.data)
        return AA_PERM_STREAM_WAIT;
    int discontinuity = stream->discontinuity;
    int clock_only = discontinuity || !stream->record.data || phone_retry ||
        (!stream->offset && (int32_t)(now - stream->due_ms) < 0);
    /* A pending job already prevents a second submission. Count its
     * execution and collection time within the next block's interval.
     * A missed turn grants no credit for subsequent blocks. The lower
     * callback or nonblocking write remains authoritative for backpressure. */
    if ((clock_only && (!discontinuity || stream->submitted) &&
         (!stream->have_pts || now - stream->last_submit < PCR_INTERVAL_MS)) ||
        (stream->submitted && now - stream->accepted_start_ms < MIN_ACCEPTED_START_GAP_MS) ||
        (stream->waiting_busy && now - stream->busy_start_ms < MIN_BUSY_RETRY_GAP_MS))
        return AA_PERM_STREAM_WAIT;
    int first = !clock_only && !stream->offset;

    enum aa_perm_gate gate = aa_perm_media_current(output, boot, stream->owner,
                                     stream->generation, io->current_ms, io->producer_alive);
    if (gate == AA_PERM_DENY) stream->fault = AA_PERM_FAULT_OWNER;
    if (gate == AA_PERM_ALLOW)
        gate = io->permit(io->context, stream->generation);
    if (gate != AA_PERM_ALLOW)
        return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;

    uint64_t ns = io->current_ns(io->context);
    if (!ns || (stream->clock_base_ns && ns < stream->clock_base_ns))
        return failed(stream, AA_PERM_FAULT_CLOCK);
    uint64_t elapsed = stream->clock_base_ns ? ns - stream->clock_base_ns : 0;
    uint64_t pcr = (elapsed / 1000u) * 27u + (elapsed % 1000u) * 27u / 1000u;
    if (stream->submitted && pcr <= stream->last_pcr27)
        return failed(stream, AA_PERM_FAULT_CLOCK);
    now = (uint32_t)(ns / 1000000u);
    uint64_t pts = stream->tx_pts90;
    uint64_t entry_deadline_ns = 0;
    uint8_t cc[3] = {stream->continuity[0], stream->continuity[1], stream->continuity[2]};
    if (discontinuity) {
        transport_discontinuity(stream, pcr);
    } else if (clock_only) {
        r16_ts_clock_block(stream->block, pcr);
    } else {
        uint64_t pcr90 = pcr / 300u;
        if (first) {
            pts = stream->new_epoch ? pcr90 + PTS_EPOCH_LEAD_TICKS :
                   stream->anchor_tx_pts90 + (stream->pes.media_pts90 - stream->anchor_media_pts90);
            if (stream->have_pts && pts <= stream->tx_pts90)
                return failed(stream, AA_PERM_FAULT_PTS);
        }
        /* Enter a block only while the current PES can still finish with
         * a decode allowance. An ordinary stall spends the phase reserve.
         * Expiry goes through the existing revoke, which fences dependent AUs. */
        unsigned blocks_left = (stream->pes.ts.size - stream->offset) / AA_PERM_BLOCK_BYTES;
        unsigned needed = ((blocks_left - 1u) * MIN_ACCEPTED_START_GAP_MS + PTS_DECODE_MS) * TICKS_PER_MS;
        if (pts < pcr90 || pts - pcr90 < needed)
            return failed(stream, AA_PERM_FAULT_PTS);
        uint64_t last_entry90 = pts - needed;
        uint64_t base_ns = stream->clock_base_ns ? stream->clock_base_ns : ns;
        if (last_entry90 / 9u > (UINT64_MAX - base_ns) / 100000u)
            return failed(stream, AA_PERM_FAULT_CLOCK);
        entry_deadline_ns = base_ns + last_entry90 / 9u * 100000u;
        uint64_t fraction_ns = last_entry90 % 9u * 100000u / 9u;
        if (fraction_ns > UINT64_MAX - entry_deadline_ns)
            return failed(stream, AA_PERM_FAULT_CLOCK);
        entry_deadline_ns += fraction_ns;
        if (ns > entry_deadline_ns)
            return failed(stream, AA_PERM_FAULT_PTS);
        memcpy(stream->block, stream->pes.ts.data + stream->offset, AA_PERM_BLOCK_BYTES);
        if (r16_ts_stamp_block(stream->block, pcr, first, pts & PTS_MASK))
            return failed(stream, AA_PERM_FAULT_STAMP);
        r16_ts_continuity_block(stream->block, cc);
    }

    /* Liveness and admission can schedule. Repeat the ring fence before
     * driver submission. A started PES keeps its continuity; a borrowed but
     * wholly unsubmitted AA record has no such claim after phone STOP. */
    gate = aa_perm_media_current(output, boot, stream->owner, stream->generation,
                                 io->current_ms, 0);
    if (gate == AA_PERM_DENY) stream->fault = AA_PERM_FAULT_OWNER;
    if (gate != AA_PERM_ALLOW)
        return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;
    if (first && stream->pes.type == R16_SOURCE_AA) {
        gate = phone_current(input, boot, 0, stream->pes.phone_generation, now);
        if (gate == AA_PERM_RETRY) return AA_PERM_STREAM_WAIT;
        if (gate != AA_PERM_ALLOW) return discard_phone(stream, output);
    }
    gate = io->permit_final ? io->permit_final(io->context, stream->generation, now) :
                             io->permit(io->context, stream->generation);
    if (gate != AA_PERM_ALLOW)
        return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;
    stream->prepared = (struct aa_perm_prepared){
        .ns = ns, .pcr = pcr, .pts = pts, .entry_deadline_ns = entry_deadline_ns, .now = now,
        .continuity = {cc[0], cc[1], cc[2]}, .first = first,
        .phone_generation = first && stream->pes.type == R16_SOURCE_AA ? stream->pes.phone_generation : 0,
        .clock_only = clock_only, .active = 1
    };
    int rc = io->tx(io->context, stream->block, AA_PERM_BLOCK_BYTES);
    if (rc == AA_PERM_TX_COMPLETE_PENDING) return AA_PERM_STREAM_WAIT;
    return aa_perm_stream_complete(stream, output, rc, now);
}

enum aa_perm_stream_result aa_perm_stream_complete(struct aa_perm_stream *stream,
        struct aa_ring *output, int rc, uint32_t completed_ms)
{
    if (!stream->prepared.active) return AA_PERM_STREAM_WAIT;
    const struct aa_perm_prepared sent = stream->prepared;
    stream->prepared.active = 0;
    if (rc == AA_PERM_TX_CANCELLED) return AA_PERM_STREAM_WAIT;
    if (rc == AA_PERM_TX_EXPIRED) return failed(stream, AA_PERM_FAULT_PTS);
    if (rc == 0) {
        if (stream->busy != UINT32_MAX) ++stream->busy;
        stream->busy_start_ms = sent.now;
        if (!stream->waiting_busy) {
            stream->busy_at = sent.now;
            stream->waiting_busy = 1;
        }
        return completed_ms - stream->busy_at < AA_PERM_BUSY_TIMEOUT_MS
            ? AA_PERM_STREAM_WAIT : failed(stream, AA_PERM_FAULT_BUSY);
    }
    if (rc != 1) return failed(stream, AA_PERM_FAULT_TX);
    if (!stream->clock_base_ns) stream->clock_base_ns = sent.ns;
    stream->last_pcr27 = sent.pcr;
    stream->last_submit = completed_ms;
    stream->accepted_start_ms = sent.now;
    stream->submitted = 1;
    stream->waiting_busy = 0;
    if (stream->blocks != UINT32_MAX) ++stream->blocks;
    if (sent.clock_only) {
        stream->discontinuity = 0;
        if (stream->clock_blocks != UINT32_MAX) ++stream->clock_blocks;
        return AA_PERM_STREAM_PROGRESS;
    }

    for (unsigned i = 0; i < 3; ++i)
        stream->continuity[i] = sent.continuity[i];
    if (sent.first) {
        if (stream->new_epoch) {
            stream->anchor_ms = sent.now;
            stream->anchor_media_pts90 = stream->pes.media_pts90;
            stream->anchor_tx_pts90 = sent.pts;
        }
        stream->have_pts = 1;
        stream->media_pts90 = stream->pes.media_pts90;
        stream->tx_pts90 = sent.pts;
    }
    stream->offset += AA_PERM_BLOCK_BYTES;
    if (stream->offset == stream->pes.ts.size) {
        if (stream->pes.type == R16_SOURCE_AA) {
            if ((stream->last_source != R16_SOURCE_AA ||
                 stream->last_phone_generation != stream->pes.phone_generation) &&
                stream->aa_runs != UINT32_MAX)
                ++stream->aa_runs;
            if (stream->aa_frames != UINT32_MAX) ++stream->aa_frames;
        } else if (stream->slate_frames != UINT32_MAX) {
            ++stream->slate_frames;
        }
        stream->resume_slate = 0;
        stream->last_source = stream->pes.type;
        stream->last_phone_generation = stream->pes.phone_generation;
        if (!consume(stream, output))
            return failed(stream, AA_PERM_FAULT_RING);
    }
    return AA_PERM_STREAM_PROGRESS;
}
