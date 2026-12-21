#ifndef __QNXNTO__
#define _POSIX_C_SOURCE 200809L
#endif
#include "permanent_media.h"
#include "r16_wire.h"
#include "r16_ts.h"
#include "../../../common/aa_debug_timing.h"

#include <string.h>

enum { PACKET_BYTES = R16_TS_PACKET_BYTES, PAT_PID = 0, PMT_PID = 16, VIDEO_PID = 17, PCR_PID = 4096,
       NULL_PID = 8191, PCR_INTERVAL_MS = 40, TICKS_PER_MS = 90,
       MIN_ACCEPTED_START_GAP_MS = 6, MIN_BUSY_RETRY_GAP_MS = 2, PTS_BLOCK_BUDGET_MS = 13,
       CP_FRAME_INTERVAL_MS = 40, /* 25 fps requested by the CarPlay display offer. */
       CP_MAX_START_COMPENSATION_MS = 4, /* Bound recovery after a late controller turn. */
       PTS_DECODE_MS = 40, PTS_STALL_MS = 200,
       PTS_MAX_BUDGET_MS = R16_TS_MAX_BLOCKS * PTS_BLOCK_BUDGET_MS + PTS_DECODE_MS + PTS_STALL_MS,
       PTS_EPOCH_LEAD_TICKS = ((PTS_MAX_BUDGET_MS + 39u) / 40u) * 40u * TICKS_PER_MS };
enum { PES_RETRY_STABLE_FRAMES = 8 };
#define PES_RETRY_STABLE_NS UINT64_C(2000000000)
#define PES_RETRY_AA_GAP_NS UINT64_C(1000000000)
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

static int record_info(const struct aa_ring_record *record, unsigned large_au, int carplay,
                       int *decodable, int *startup_tables, uint64_t *pts, uint32_t *au_bytes)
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
            *au_bytes = expect - head;
            offset += head;
        } else if (!video || ((large_pes || carplay) && (p[3] & 15u) != video_cc)) return 0;
        video_cc = ((p[3] & 15u) + 1u) & 15u;
        video += payload;
        if (video > expect) return 0;
        if (startup < 3u) {
            for (unsigned b = offset; b < PACKET_BYTES; ++b) {
                if ((nal & 0xffffffu) == 1u) {
                    unsigned type = p[b] & 31u;
                    /* AID 10.25 can reject startup pictures preceded by AUD. */
                    if (carplay && type == 9u) return 0;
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

static int pes_info(const struct aa_ring_record *record, struct aa_perm_pes *pes, int carplay)
{
    const uint8_t *header = record->data;
    if (record->kind != AA_RING_DATA || !header || record->size <= R16_PES_HEADER ||
        record->size > AA_RING_OUTPUT_PAYLOAD ||
        header[0] != 'R' || header[1] != '1' || header[2] != '6' || header[3] != 'P' ||
        r16_u32(header + 12) != record->generation)
        return 0;
    const uint32_t flags = r16_u32(header + 36);
    const unsigned large_au = flags >> R16_AU_BYTES_SHIFT;
    if ((flags & R16_FLAGS_MASK & ~(R16_FLAG_IDR | R16_FLAG_RECOVERY)) ||
        (large_au && (large_au <= R16_TS_FINITE_AU_BYTES || large_au > R16_TS_MAX_AU_BYTES)))
        return 0;
    struct aa_perm_pes result = {
        .ts = *record, .type = r16_u32(header + 4), .phone_generation = r16_u32(header + 8),
        .captured_ns = r16_u64(header + 16), .media_pts90 = r16_u64(header + 24),
        .flags = flags & R16_FLAGS_MASK
    };
    if (carplay != (result.type == R16_SOURCE_CARPLAY)) return 0;
    result.ts.data += R16_PES_HEADER;
    result.ts.size -= R16_PES_HEADER;
    int decodable, tables;
    uint64_t pts = 0;
    if (r16_u32(header + 32) != result.ts.size ||
        !record_info(&result.ts, large_au, carplay, &decodable, &tables, &pts, &result.au_bytes) ||
        pts != (result.media_pts90 & PTS_MASK) ||
        !!(result.flags & R16_FLAG_IDR) != decodable)
        return 0;
    result.startup = decodable && (result.flags & R16_FLAG_IDR);
    result.startup_tables = tables;
    if (result.type == R16_SOURCE_SLATE) {
        if (result.phone_generation || result.captured_ns || !result.startup || !tables)
            return 0;
    } else if ((!carplay && result.type != R16_SOURCE_AA) || !result.phone_generation || !result.captured_ns) {
        return 0;
    }
    if ((result.flags & R16_FLAG_RECOVERY) && (result.type != R16_SOURCE_AA || !result.startup || !tables))
        return 0;
    *pes = result;
    return 1;
}

int aa_perm_pes_info(const struct aa_ring_record *record, struct aa_perm_pes *pes)
{
    return pes_info(record, pes, 0);
}

#if defined(AIDNAV_CARPLAY_111) && AIDNAV_CARPLAY_111
int aa_perm_carplay_first(const struct aa_ring_record *record, uint32_t generation,
                          uint64_t after_ns, uint64_t now_ns)
{
    if (record->generation != generation || record->kind == AA_RING_STOP) return 0;
    struct aa_perm_pes pes;
    if (!pes_info(record, &pes, 1) || pes.phone_generation != generation) return -1;
    return pes.startup && pes.startup_tables && pes.captured_ns > after_ns &&
           now_ns >= pes.captured_ns && now_ns - pes.captured_ns <=
           (uint64_t)AA_PERM_TTL_MS * 1000000u;
}
#endif

int aa_perm_stream_enable_carplay(struct aa_perm_stream *stream, uint32_t carplay_generation)
{
    if (!stream || !stream->owner || !stream->generation || !carplay_generation ||
        stream->carplay_generation || stream->record.data || stream->prepared.active || stream->submitted ||
        stream->resume_slate || stream->view.after_ns || stream->recovery_phone.generation)
        return 0;
    stream->carplay_generation = carplay_generation;
    stream->discontinuity = 1;
    return 1;
}

int aa_perm_stream_switch_source(struct aa_perm_stream *stream, uint32_t owner, uint32_t generation,
                                 uint32_t carplay_generation, uint64_t after_ns)
{
    if (!stream || !owner || !generation || !after_ns || stream->prepared.active || stream->offset ||
        stream->media_epoch == UINT32_MAX || (carplay_generation && carplay_generation != generation))
        return 0;
    ++stream->media_epoch;
    stream->owner = owner;
    stream->generation = generation;
    stream->carplay_generation = carplay_generation;
    stream->carplay_started = stream->finish_carplay = 0;
    stream->carplay_next_start_ns = stream->carplay_last_entry_ns = 0;
    stream->source_after_ns = after_ns;
    stream->carplay_view_after_ns = 0;
    stream->record = (struct aa_ring_record){0};
    stream->pes = (struct aa_perm_pes){0};
    stream->view = (struct aa_perm_view_resume){0};
    stream->recovery_phone = (struct aa_perm_phone){0};
    stream->recovery_request_ns = 0;
    stream->offset = 0;
    stream->waiting_busy = 0;
    stream->fault = AA_PERM_FAULT_NONE;
    stream->source_boundary = stream->discontinuity = 1;
    stream->resume_slate = stream->skip_recovery_slate = !carplay_generation;
    return 1;
}

int aa_perm_stream_carplay_resume(struct aa_perm_stream *stream, uint32_t owner, uint32_t generation,
                                 uint64_t confirmed_ns)
{
    if (!stream || !confirmed_ns || confirmed_ns < stream->last_observed_ns ||
        (stream->carplay_generation &&
         (stream->owner != owner || stream->carplay_generation != generation)) ||
        !aa_perm_stream_switch_source(stream, owner, generation, generation, confirmed_ns))
        return 0;
    /* Keep the established program's counters. A new leg or one that
     * has sent only a marker still needs the full table discontinuity. */
    stream->source_boundary = !stream->have_pts;
    stream->carplay_view_after_ns = confirmed_ns;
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

static int output_ticket_current(const struct aa_ring *ring, uint32_t generation, uint32_t ticket)
{
    struct aa_ring_record head;
    return aa_ring_peek(ring, &head) == AA_RING_OK && head.kind == AA_RING_DATA &&
           head.generation == generation && head.ticket == ticket;
}

/* The controller authorized this exact head after witnessing normal STOP.
 * The old slot is borrowed until consume, even if its producer starts a
 * new generation. This does not authorize any other slot of either stream. */
static enum aa_perm_gate carplay_tail_current(const struct aa_ring *ring, uint64_t boot,
                                             uint32_t owner, uint32_t generation, uint32_t ticket)
{
    struct aa_ring_snapshot out;
    int rc = aa_ring_snapshot(ring, &out);
    if (rc == AA_RING_RETRY) return AA_PERM_RETRY;
    if (rc != AA_RING_OK || out.boot != boot || out.producer_pid != owner ||
        out.generation < generation ||
        (out.generation == generation &&
         (out.state != AA_RING_REVOKED || out.reason != AA_RING_REASON_STOP)))
        return AA_PERM_DENY;
    return output_ticket_current(ring, generation, ticket) ? AA_PERM_ALLOW : AA_PERM_DENY;
}

static enum aa_perm_gate stream_media_current(const struct aa_perm_stream *stream,
        const struct aa_ring *output, uint64_t boot, aa_perm_clock clock, int (*alive)(uint32_t))
{
    if (stream->finish_carplay) {
        if (!stream->offset || !stream->carplay_generation || !stream->record.data)
            return AA_PERM_DENY;
        return carplay_tail_current(output, boot, stream->owner, stream->generation,
                                    stream->record.ticket);
    }
    return aa_perm_media_current(output, boot, stream->owner, stream->generation, clock, alive);
}

static enum aa_perm_gate phone_current(const struct aa_ring *input, uint64_t boot,
                                       uint32_t producer, uint32_t generation, uint32_t state, uint32_t now)
{
    if (!input) return AA_PERM_DENY;
    struct aa_ring_snapshot source;
    int rc = aa_ring_snapshot(input, &source);
    if (rc == AA_RING_RETRY) return AA_PERM_RETRY;
    if (rc != AA_RING_OK || source.boot != boot || source.state != state ||
        (state == AA_RING_REVOKED && source.reason != AA_RING_REASON_STOP) ||
        source.generation != generation || (producer && source.producer_pid != producer))
        return AA_PERM_DENY;
    if (aa_perm_fresh(now, source.heartbeat_ms, AA_PERM_TTL_MS))
        return AA_PERM_ALLOW;
    return aa_perm_fresh(source.heartbeat_ms, now, AA_PERM_TTL_MS) ? AA_PERM_RETRY : AA_PERM_DENY;
}

int aa_perm_tx_entry_allowed(const struct aa_perm_tx_fence *fence, uint32_t generation,
                             uint32_t view_epoch, aa_perm_clock clock)
{
    const uint32_t phone_state = fence->phone_state ? fence->phone_state : AA_RING_ACTIVE;
    enum aa_perm_gate media = fence->finish_carplay ?
        carplay_tail_current(fence->output, fence->boot, fence->output_pid,
                             fence->output_generation, fence->output_ticket) :
        aa_perm_media_current(fence->output, fence->boot, fence->output_pid,
                              fence->output_generation, clock, 0);
    return media == AA_PERM_ALLOW &&
           (!fence->check_output_ticket || output_ticket_current(fence->output,
               fence->output_generation, fence->output_ticket)) &&
           (!fence->phone_generation ||
            (fence->phone_pid && phone_current(fence->input, fence->boot, fence->phone_pid,
                                              fence->phone_generation, phone_state, clock()) == AA_PERM_ALLOW &&
             (!fence->phone_binding || aa_ring_connection_read(fence->input) == fence->phone_binding))) &&
           aa_perm_may_tx(fence->control, fence->boot, fence->parent, fence->child,
                          generation, view_epoch, clock) == AA_PERM_ALLOW;
}

int aa_perm_tx_deadline_status(const struct aa_perm_tx_fence *fence, uint64_t now_ns)
{
    if (!now_ns || now_ns < fence->view_started_ns || now_ns < fence->recovery_started_ns)
        return AA_PERM_TX_CLOCK_FAULT;
    if (fence->view_started_ns && now_ns - fence->view_started_ns >= AA_PERM_VIEW_WAIT_NS)
        return AA_PERM_TX_VIEW_EXPIRED;
    if (fence->recovery_started_ns && now_ns - fence->recovery_started_ns >= AA_PERM_RECOVERY_WAIT_NS)
        return AA_PERM_TX_RECOVERY_EXPIRED;
    if (fence->entry_deadline_ns && now_ns > fence->entry_deadline_ns)
        return AA_PERM_TX_EXPIRED;
    return 0;
}

static enum aa_perm_stream_result failed(struct aa_perm_stream *stream, unsigned reason)
{
    stream->fault = reason;
    return AA_PERM_STREAM_ERROR;
}

uint32_t aa_perm_pes_timing_epoch(const char *boot, uint64_t now_ns)
{
    return aa_debug_timing_epoch(boot, now_ns);
}

static const uint32_t aa_gap_bounds_ms[AA_PERM_AA_HIST_BINS - 1] = {
    20, 30, 40, 45, 50, 55, 60, 65, 75, 90, 100, 150, 250, 500, 1000
};
static const uint32_t aa_au_bounds_bytes[AA_PERM_AA_HIST_BINS - 1] = {
    4u * 1024, 8u * 1024, 16u * 1024, 24u * 1024, 32u * 1024,
    40u * 1024, 48u * 1024, 64u * 1024, 80u * 1024, 96u * 1024,
    112u * 1024, 128u * 1024, 160u * 1024, 192u * 1024, 224u * 1024
};

static void aa_distribution_add(struct aa_perm_aa_distribution *stat,
                                const uint32_t *bounds, uint32_t value)
{
    if (stat->count == UINT32_MAX) return;
    unsigned bin = 0;
    while (bin < AA_PERM_AA_HIST_BINS - 1 && value > bounds[bin]) ++bin;
    ++stat->bins[bin];
    ++stat->count;
    if (value > stat->max) stat->max = value;
}

static uint32_t aa_distribution_p95(const struct aa_perm_aa_distribution *stat,
                                     const uint32_t *bounds)
{
    uint32_t rank = stat->count - stat->count / 20u;
    uint32_t cumulative = 0;
    for (unsigned i = 0; i < AA_PERM_AA_HIST_BINS - 1; ++i) {
        cumulative += stat->bins[i];
        if (rank <= cumulative) return bounds[i] < stat->max ? bounds[i] : stat->max;
    }
    return stat->max;
}

static const struct aa_perm_aa_frame *aa_latest_frame(const struct aa_perm_aa_timing *timing)
{
    return &timing->recent[(timing->recent_next + AA_PERM_AA_FRAME_SAMPLES - 1u) %
                           AA_PERM_AA_FRAME_SAMPLES];
}

int aa_perm_aa_timing_accept(struct aa_perm_aa_timing *timing, const struct aa_perm_stream *stream,
                             int result, uint64_t returned_ns, uint32_t leg, uint32_t view)
{
    if (!returned_ns || result != 1 || !stream->prepared.active || stream->prepared.clock_only ||
        stream->pes.type != R16_SOURCE_AA ||
        stream->offset + AA_PERM_BLOCK_BYTES != stream->pes.ts.size)
        return 0;

    const struct aa_perm_aa_frame *previous = aa_latest_frame(timing);
    uint32_t phone = stream->pes.phone_generation;
    /* A repeated/stale capture in the same phone generation is not a new picture.
     * The diagnostic filter does not influence transport acceptance. */
    if (timing->recent_count && previous->phone == phone &&
        stream->pes.captured_ns <= timing->last_capture_ns)
        return 0;

    struct aa_perm_aa_frame frame = {
        .accepted_ms = returned_ns / 1000000u, .leg = leg, .view = view, .phone = phone,
        .gap_ms = UINT32_MAX, .au_bytes = stream->pes.au_bytes,
        .blocks = stream->pes.ts.size / AA_PERM_BLOCK_BYTES
    };
    if (timing->recent_count && previous->leg == leg && previous->view == view &&
        previous->phone == phone && returned_ns >= timing->last_return_ns) {
        uint64_t gap_ms = (returned_ns - timing->last_return_ns) / 1000000u;
        frame.gap_ms = gap_ms >= UINT32_MAX ? UINT32_MAX - 1u : (uint32_t)gap_ms;
        if (!timing->gaps.count || frame.gap_ms > timing->gaps.max) {
            timing->worst_frame = frame;
            timing->worst_pause = timing->pause;
        }
        aa_distribution_add(&timing->gaps, aa_gap_bounds_ms, frame.gap_ms);
    }
    aa_distribution_add(&timing->au_bytes, aa_au_bounds_bytes, frame.au_bytes);
    timing->recent[timing->recent_next] = frame;
    timing->recent_next = (timing->recent_next + 1u) % AA_PERM_AA_FRAME_SAMPLES;
    if (timing->recent_count < AA_PERM_AA_FRAME_SAMPLES) ++timing->recent_count;
    timing->last_return_ns = returned_ns;
    timing->last_capture_ns = stream->pes.captured_ns;
    timing->pause = (struct aa_perm_aa_pause){0};
    return 1;
}

void aa_perm_aa_timing_p95(const struct aa_perm_aa_timing *timing,
                           uint32_t *gap_ms, uint32_t *au_bytes)
{
    *gap_ms = aa_distribution_p95(&timing->gaps, aa_gap_bounds_ms);
    *au_bytes = aa_distribution_p95(&timing->au_bytes, aa_au_bounds_bytes);
}

int aa_perm_aa_pause_due(const struct aa_perm_aa_timing *timing, uint32_t leg, uint32_t view,
                         uint32_t phone, uint32_t now_ms)
{
    if (!timing->recent_count) return 0;
    const struct aa_perm_aa_frame *last = aa_latest_frame(timing);
    uint32_t elapsed = now_ms - (uint32_t)last->accepted_ms;
    return last->leg == leg && last->view == view && (!phone || last->phone == phone) &&
           elapsed >= AA_PERM_AA_PAUSE_MS && elapsed <= INT32_MAX &&
           elapsed >= timing->pause.elapsed_ms + AA_PERM_AA_PAUSE_SAMPLE_MS;
}

void aa_perm_aa_timing_pause(struct aa_perm_aa_timing *timing, uint32_t now_ms,
                             uint32_t depth, unsigned flags)
{
    struct aa_perm_aa_pause *pause = &timing->pause;
    if (pause->samples == UINT32_MAX) return;
    pause->elapsed_ms = now_ms - (uint32_t)aa_latest_frame(timing)->accepted_ms;
    ++pause->samples;
    if (!depth) ++pause->empty;
    if (depth == UINT32_MAX) ++pause->unavailable;
    else if (depth > pause->max_depth) pause->max_depth = depth;
    pause->pending += !!(flags & AA_PERM_AA_TX_PENDING);
    pause->busy += !!(flags & AA_PERM_AA_TX_BUSY);
    pause->driver_unready += !(flags & AA_PERM_AA_DRIVER_READY);
    pause->view_not_playing += !(flags & AA_PERM_AA_VIEW_PLAYING);
}

static uint32_t needed90(unsigned blocks)
{
    return ((blocks - 1u) * MIN_ACCEPTED_START_GAP_MS + PTS_DECODE_MS) * TICKS_PER_MS;
}

static uint64_t pcr27_at(uint64_t elapsed_ns)
{
    return elapsed_ns / 1000u * 27u + elapsed_ns % 1000u * 27u / 1000u;
}

static enum aa_perm_stream_result clock_fault(struct aa_perm_stream *stream,
        enum aa_perm_clock_phase phase, uint64_t ns, uint64_t pcr27)
{
    stream->clock_fault = (struct aa_perm_clock_fault){
        .ns = ns, .base_ns = stream->clock_base_ns, .pcr27 = pcr27,
        .last_pcr27 = stream->last_pcr27, .last_ns = stream->last_pcr_ns,
        .last_observed_ns = stream->last_observed_ns,
        .phase = phase
    };
    return failed(stream, AA_PERM_FAULT_CLOCK);
}

static enum aa_perm_stream_result pts_fault(struct aa_perm_stream *stream, enum aa_perm_pts_phase phase,
                                             uint64_t pts, uint64_t pcr, unsigned blocks)
{
    stream->fault = AA_PERM_FAULT_PTS;
    stream->pts_fault = (struct aa_perm_pts_fault){
        .phase = phase, .pts90 = pts, .pcr90 = pcr / 300u, .needed90 = needed90(blocks),
        .blocks = blocks, .total = stream->pes.ts.size / AA_PERM_BLOCK_BYTES,
        .source = stream->pes.type, .phone_generation = stream->pes.phone_generation
    };
    return phase == AA_PERM_PTS_ORDER ? AA_PERM_STREAM_ERROR : AA_PERM_STREAM_EXPIRED;
}

int aa_perm_pes_retry_allowed(const struct aa_perm_pes_retry *retry,
                             const struct aa_perm_stream *stream, struct aa_perm_phone phone,
                             uint32_t view, uint64_t now_ns)
{
    if (!retry->attempted) return 1;
    return !retry->pending && !stream->resume_slate && stream->last_source == R16_SOURCE_AA &&
        retry->view_epoch == view && retry->phone.pid == phone.pid &&
        retry->phone.binding == phone.binding && retry->phone.generation == phone.generation &&
        phone.generation == stream->last_phone_generation && phone.generation == stream->pes.phone_generation &&
        stream->aa_stable_frames >= PES_RETRY_STABLE_FRAMES &&
        stream->aa_last_ns - stream->aa_stable_at_ns >= PES_RETRY_STABLE_NS &&
        now_ns >= stream->aa_last_ns && now_ns - stream->aa_last_ns <= PES_RETRY_AA_GAP_NS;
}

void aa_perm_pes_retry_started(struct aa_perm_pes_retry *retry)
{
    retry->attempted = 1;
    retry->pending = 1;
}

void aa_perm_pes_retry_resumed(struct aa_perm_pes_retry *retry, struct aa_perm_stream *stream,
                               struct aa_perm_phone phone, uint32_t view)
{
    stream->aa_stable_frames = 0;
    retry->phone = phone;
    retry->view_epoch = view;
    retry->pending = 0;
}

/* A confirmed same-leg view return can replace the INPUT generation. Only
 * the completed, fenced IDR establishes the new identity. Keep the attempt
 * spent until the new view has earned its own continuous run of AA frames. */
void aa_perm_pes_retry_view_accepted(struct aa_perm_pes_retry *retry, struct aa_perm_stream *stream,
                                     struct aa_perm_phone phone, uint32_t view)
{
    if (!retry->attempted || retry->pending || view <= retry->view_epoch ||
        !phone.pid || !phone.binding || !phone.generation ||
        phone.pid != retry->phone.pid || phone.binding != retry->phone.binding ||
        phone.generation < retry->phone.generation || phone.generation != stream->last_phone_generation ||
        stream->last_source != R16_SOURCE_AA || stream->view.after_ns || stream->resume_slate ||
        !stream->pes.startup || !stream->pes.startup_tables)
        return;
    aa_perm_pes_retry_resumed(retry, stream, phone, view);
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
    stream->aa_stable_frames = 0;
    stream->resume_slate = 1;
    stream->recovery_request_ns = 0;
    stream->recovery_phone = (struct aa_perm_phone){0};
    stream->discontinuity = stream->submitted;
    stream->skip_recovery_slate = 0;
    return 1;
}

void aa_perm_stream_view_pause(struct aa_perm_stream *stream, struct aa_perm_phone phone)
{
    stream->view = (struct aa_perm_view_resume){0};
    if (stream->submitted && !stream->resume_slate && stream->last_source == R16_SOURCE_AA &&
        phone.pid && phone.binding && phone.generation == stream->last_phone_generation)
        stream->view.prior = phone;
}

int aa_perm_stream_view_playing(struct aa_perm_stream *stream, uint64_t confirmed_ns)
{
    if (!stream->view.prior.generation) return 0;
    if (stream->view.after_ns) return 1;
    if (!confirmed_ns) return -1;
    stream->view.after_ns = confirmed_ns;
    stream->resume_slate = 0;
    return 1;
}

void aa_perm_stream_view_focus(struct aa_perm_stream *stream, struct aa_ring *output,
                               uint32_t phone_generation, uint64_t now_ns)
{
    struct aa_perm_view_resume *view = &stream->view;
    if (!view->after_ns || now_ns < view->after_ns ||
        phone_generation < view->prior.generation || phone_generation <= view->phone_generation)
        return;
    if (phone_generation == view->prior.generation) {
        if (aa_ring_request_recovery(output, stream->generation, phone_generation, now_ns) != AA_RING_OK)
            return;
        view->request_ns = now_ns;
    }
    view->phone_generation = phone_generation;
}

int aa_perm_stream_resume_deadline(struct aa_perm_stream *stream, struct aa_ring *output,
                                   uint32_t count)
{
    struct aa_ring_record head;
    if (stream->prepared.active || stream->fault != AA_PERM_FAULT_PTS ||
        stream->pts_fault.phase == AA_PERM_PTS_ORDER || !stream->offset ||
        stream->pes.type != R16_SOURCE_AA || !count || count > AA_RING_OUTPUT_SLOTS ||
        aa_ring_peek(output, &head) != AA_RING_OK || head.ticket != stream->record.ticket ||
        head.data != stream->record.data || !aa_perm_stream_flush_view(stream, output, count))
        return 0;
    /* The only output producer may have sampled pre-STOP state before the
     * flush and be about to publish one unlabeled slate. Wait for the next. */
    stream->skip_recovery_slate = 1;
    stream->fault = AA_PERM_FAULT_NONE;
    return 1;
}

int aa_perm_stream_recover_idr(struct aa_perm_stream *stream, struct aa_ring *output,
                              struct aa_perm_phone phone, uint64_t request_ns)
{
    struct aa_ring_record head;
    if (!request_ns || !phone.pid || !phone.binding || phone.generation != stream->pes.phone_generation ||
        stream->prepared.active || stream->recovery_request_ns ||
        !stream->submitted || stream->fault != AA_PERM_FAULT_PTS ||
        stream->pts_fault.phase == AA_PERM_PTS_ORDER || stream->pes.type != R16_SOURCE_AA ||
        stream->last_source != R16_SOURCE_AA ||
        stream->last_phone_generation != stream->pes.phone_generation ||
        aa_ring_peek(output, &head) != AA_RING_OK || head.ticket != stream->record.ticket ||
        head.data != stream->record.data || !consume(stream, output))
        return 0;
    stream->waiting_busy = 0;
    stream->fault = AA_PERM_FAULT_NONE;
    stream->recovery_request_ns = request_ns;
    stream->recovery_phone = phone;
    stream->recovery_phone_state = AA_RING_ACTIVE;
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
    if (!stream->submitted || stream->source_boundary) {
        /* Begin the selected program at an explicit table and video boundary.
         * During a same-route change PCR and the outgoing counters stay live. */
        pid_discontinuity(packet, PAT_PID, stream->continuity[0]);
        packet += PACKET_BYTES;
        pid_discontinuity(packet, PMT_PID, stream->continuity[1]);
        packet += PACKET_BYTES;
    }
    /* A same-leg view resume keeps PAT/PMT continuity. A VIDEO marker
     * discards a PES interrupted when the view paused. */
    pid_discontinuity(packet, VIDEO_PID, stream->continuity[2]);
}

static enum aa_perm_gate recovery_phone_current(const struct aa_perm_stream *stream,
                                                const struct aa_ring *input, uint64_t boot, uint32_t now)
{
    const struct aa_perm_phone *phone = &stream->recovery_phone;
    enum aa_perm_gate gate = phone_current(input, boot, phone->pid, phone->generation,
                                           stream->recovery_phone_state, now);
    if (aa_ring_connection_read(input) != phone->binding)
        return AA_PERM_DENY;
    if (gate != AA_PERM_DENY || stream->recovery_phone_state != AA_RING_REVOKED)
        return gate;
    /* A replacement can become active after the controller sampled retirement.
     * Hold the block until the controller can bind it to that generation. */
    struct aa_ring_snapshot live;
    if (aa_ring_snapshot(input, &live) == AA_RING_OK && live.boot == boot &&
        live.producer_pid == phone->pid && live.state == AA_RING_ACTIVE && live.generation > phone->generation)
        return AA_PERM_RETRY;
    return AA_PERM_DENY;
}

static enum aa_perm_gate view_phone_current(const struct aa_perm_view_resume *view,
                                            const struct aa_ring *input, uint64_t boot, uint32_t now)
{
    if (!view->phone_generation || aa_ring_connection_read(input) != view->prior.binding)
        return AA_PERM_DENY;
    return phone_current(input, boot, view->prior.pid, view->phone_generation, AA_RING_ACTIVE, now);
}

static enum aa_perm_gate final_permit(const struct aa_perm_stream *stream,
                                      const struct aa_perm_stream_io *io, uint32_t now)
{
    return io->permit_final ? io->permit_final(io->context, stream->generation, now) :
                              io->permit(io->context, stream->generation);
}

enum aa_perm_stream_result aa_perm_stream_step(struct aa_perm_stream *stream,
        const struct aa_ring *input, struct aa_ring *output, uint64_t boot,
        uint32_t now, const struct aa_perm_stream_io *io)
{
    if (stream->prepared.active) return AA_PERM_STREAM_WAIT;
    const struct aa_perm_view_resume *view = &stream->view;
    const int view_resume = view->after_ns != 0;
    const uint64_t resume_after_ns = view_resume ? view->after_ns : stream->carplay_view_after_ns;
    uint64_t view_checked_ns = 0;
    if (resume_after_ns && (view_resume || !stream->offset)) {
        /* The first block and empty queue need live authority. A committed
         * CarPlay PES uses stream_media_current, including its exact STOP tail. */
        enum aa_perm_gate gate = aa_perm_media_current(output, boot, stream->owner,
                                    stream->generation, io->current_ms, 0);
        if (gate == AA_PERM_DENY) stream->fault = AA_PERM_FAULT_OWNER;
        if (gate == AA_PERM_ALLOW) gate = final_permit(stream, io, io->current_ms());
        if (gate != AA_PERM_ALLOW)
            return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;
        view_checked_ns = io->current_ns(io->context);
        if (view_checked_ns < resume_after_ns || view_checked_ns < stream->last_observed_ns)
            return clock_fault(stream, AA_PERM_CLOCK_VIEW, view_checked_ns, 0);
        stream->last_observed_ns = view_checked_ns;
        if (!stream->offset && view_checked_ns - resume_after_ns >= AA_PERM_VIEW_WAIT_NS)
            return AA_PERM_STREAM_VIEW_FALLBACK;
    }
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
            if (!pes_info(&stream->record, &stream->pes, stream->carplay_generation != 0))
                return failed(stream, AA_PERM_FAULT_RECORD);
            if (stream->carplay_generation) {
                stream->carplay_pending_pts90 = 0;
                if (stream->pes.phone_generation != stream->carplay_generation)
                    return discard_phone(stream, output);
                if (!stream->carplay_started &&
                    (!stream->pes.startup || !stream->pes.startup_tables ||
                     stream->pes.captured_ns <= stream->source_after_ns))
                    return discard_phone(stream, output);
            }
            if (stream->resume_slate) {
                if (stream->pes.type != R16_SOURCE_SLATE)
                    return discard_phone(stream, output);
                if (stream->skip_recovery_slate) {
                    stream->skip_recovery_slate = 0;
                    return discard_phone(stream, output);
                }
            }
            if (stream->recovery_request_ns) {
                if (stream->pes.type != R16_SOURCE_AA ||
                    stream->pes.phone_generation != stream->last_phone_generation ||
                    !(stream->pes.flags & R16_FLAG_RECOVERY) ||
                    stream->pes.captured_ns < stream->recovery_request_ns)
                    return discard_phone(stream, output);
                stream->discontinuity = 1;
            }
            stream->due_ms = now;
            uint64_t delta = stream->pes.media_pts90 - stream->media_pts90;
            uint64_t from_anchor_ms = (stream->pes.media_pts90 - stream->anchor_media_pts90) / TICKS_PER_MS;
            stream->new_epoch = !stream->have_pts || stream->source_boundary ||
                stream->resume_slate || stream->recovery_request_ns || stream->carplay_view_after_ns ||
                stream->last_source != stream->pes.type ||
                stream->last_phone_generation != stream->pes.phone_generation ||
                !delta || delta > 90000u || from_anchor_ms > INT32_MAX;
            if (stream->carplay_generation) {
                /* Receiver arrival reflects queue backpressure. Convert
                 * the absolute cadence deadline once for the controller's
                 * millisecond turn. Preserve the phase across rounding. */
                if (stream->carplay_started) {
                    uint64_t next = stream->carplay_next_start_ns;
                    uint64_t earliest = stream->carplay_last_entry_ns +
                        (uint64_t)(CP_FRAME_INTERVAL_MS - CP_MAX_START_COMPENSATION_MS) * 1000000u;
                    if (next < earliest) next = earliest;
                    uint32_t due = (uint32_t)(next / 1000000u + (next % 1000000u != 0));
                    if ((int32_t)(now - due) < 0) stream->due_ms = due;
                }
                if (!stream->new_epoch) {
                    uint32_t legacy_due = stream->anchor_ms + (uint32_t)from_anchor_ms;
                    if ((int32_t)(now - legacy_due) < 0) {
                        if (stream->carplay_legacy_due_frames != UINT32_MAX)
                            ++stream->carplay_legacy_due_frames;
                        if (legacy_due - now > stream->carplay_legacy_due_max_ms)
                            stream->carplay_legacy_due_max_ms = legacy_due - now;
                    }
                }
            } else if (!stream->new_epoch) {
                /* The wire PTS and the due turn follow the same admitted
                 * source phase; late dispatch does not shift the phase. */
                uint32_t due = stream->anchor_ms + (uint32_t)from_anchor_ms;
                if ((int32_t)(now - due) < 0) stream->due_ms = due;
            }
        }
    }
    if (view_resume) {
        if (!stream->record.data) return AA_PERM_STREAM_WAIT;
        const struct aa_perm_pes *pes = &stream->pes;
        enum aa_perm_gate phone = view_phone_current(view, input, boot, now);
        if (phone == AA_PERM_RETRY) return AA_PERM_STREAM_WAIT;
        /* Use the capture clock, including for records published after flush. */
        if (phone != AA_PERM_ALLOW || pes->type != R16_SOURCE_AA || !pes->startup ||
            !pes->startup_tables ||
            pes->phone_generation != view->phone_generation || pes->captured_ns <= view->after_ns ||
            (pes->phone_generation == view->prior.generation &&
             (!(pes->flags & R16_FLAG_RECOVERY) || pes->captured_ns < view->request_ns)))
            return stream->offset ? AA_PERM_STREAM_VIEW_FALLBACK : discard_phone(stream, output);
    }
    int phone_retry = 0;
    if (stream->recovery_phone.generation) {
        if (!stream->recovery_request_ns && !stream->resume_slate && stream->record.data &&
            (stream->recovery_phone_state != AA_RING_ACTIVE || stream->pes.type != R16_SOURCE_AA ||
             stream->pes.phone_generation != stream->recovery_phone.generation ||
             !stream->pes.startup || !stream->pes.startup_tables))
            return stream->offset ? AA_PERM_STREAM_STOP : discard_phone(stream, output);
        enum aa_perm_gate phone = recovery_phone_current(stream, input, boot, io->current_ms());
        if (phone != AA_PERM_ALLOW)
            return phone == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;
    } else if (!view_resume && stream->record.data && !stream->offset && stream->pes.type == R16_SOURCE_AA) {
        enum aa_perm_gate phone = phone_current(input, boot, 0, stream->pes.phone_generation, AA_RING_ACTIVE, now);
        if (phone == AA_PERM_DENY || (phone == AA_PERM_ALLOW && !stream->pes.startup &&
            (stream->last_source != R16_SOURCE_AA ||
             stream->last_phone_generation != stream->pes.phone_generation)))
            return discard_phone(stream, output);
        phone_retry = phone == AA_PERM_RETRY;
    }
    if ((stream->resume_slate || stream->carplay_view_after_ns) && !stream->record.data)
        return AA_PERM_STREAM_WAIT;
    int discontinuity = stream->discontinuity;
    int wait_due = stream->record.data && !stream->offset && (int32_t)(now - stream->due_ms) < 0;
    if (wait_due && stream->carplay_generation && stream->carplay_due_waits != UINT32_MAX)
        ++stream->carplay_due_waits;
    int clock_only = discontinuity || !stream->record.data || phone_retry || wait_due;
    /* A pending job already prevents a second submission. Count its
     * execution and collection time within the next block's interval.
     * A missed turn grants no credit for subsequent blocks. The lower
     * callback or nonblocking write remains authoritative for backpressure. */
    /* CarPlay can use a ready lower driver as its admission gate. Keep the
     * existing Android Auto interval and the shared minimum retry interval. */
#ifndef AA_PERM_CP_START_GAP_MS
#define AA_PERM_CP_START_GAP_MS 0u
#endif
    const unsigned start_gap = stream->carplay_generation ?
        AA_PERM_CP_START_GAP_MS : MIN_ACCEPTED_START_GAP_MS;
    if ((clock_only && (!discontinuity || (stream->submitted && !stream->source_boundary)) &&
         (!stream->have_pts || now - stream->last_submit < PCR_INTERVAL_MS)) ||
        (stream->submitted && now - stream->accepted_start_ms < start_gap) ||
        (stream->waiting_busy && now - stream->busy_start_ms < MIN_BUSY_RETRY_GAP_MS))
        return AA_PERM_STREAM_WAIT;
    int first = !clock_only && !stream->offset;

    enum aa_perm_gate gate = stream_media_current(stream, output, boot,
                                      io->current_ms, io->producer_alive);
    if (gate == AA_PERM_DENY) stream->fault = AA_PERM_FAULT_OWNER;
    if (gate == AA_PERM_ALLOW)
        gate = io->permit(io->context, stream->generation);
    if (gate != AA_PERM_ALLOW)
        return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;

    uint64_t ns = io->current_ns(io->context);
    if (!ns || ns < view_checked_ns || (stream->clock_base_ns && ns < stream->clock_base_ns))
        return clock_fault(stream, AA_PERM_CLOCK_SAMPLE, ns, 0);
    uint64_t elapsed = stream->clock_base_ns ? ns - stream->clock_base_ns : 0;
    uint64_t pcr = pcr27_at(elapsed);
    if (ns < stream->last_observed_ns || (stream->submitted && pcr < stream->last_pcr27))
        return clock_fault(stream, AA_PERM_CLOCK_ORDER, ns, pcr);
    stream->last_observed_ns = ns;
    uint64_t startup_deadline = 0;
    if (stream->carplay_generation && !stream->carplay_started && stream->record.data &&
        !stream->offset) {
        const uint64_t ttl_ns = (uint64_t)AA_PERM_TTL_MS * 1000000u;
        if (ns < stream->pes.captured_ns) return AA_PERM_STREAM_WAIT;
        if (ns - stream->pes.captured_ns > ttl_ns) return discard_phone(stream, output);
        startup_deadline = stream->pes.captured_ns + ttl_ns;
    }
    now = (uint32_t)(ns / 1000000u);
    if (view_resume && stream->pes.captured_ns > ns) return AA_PERM_STREAM_WAIT;
    if (resume_after_ns && !stream->offset && ns - resume_after_ns >= AA_PERM_VIEW_WAIT_NS)
        return AA_PERM_STREAM_VIEW_FALLBACK;
    uint64_t recovery_started_ns = stream->offset ? 0 : stream->recovery_request_ns;
    if (ns < stream->recovery_request_ns)
        return clock_fault(stream, AA_PERM_CLOCK_RECOVERY, ns, pcr);
    if (recovery_started_ns && ns - recovery_started_ns >= AA_PERM_RECOVERY_WAIT_NS)
        return AA_PERM_STREAM_WAIT;
    if (stream->recovery_request_ns && stream->record.data && stream->pes.captured_ns > ns)
        return AA_PERM_STREAM_WAIT;
    uint64_t pts = stream->tx_pts90;
    uint64_t entry_deadline_ns = 0;
    if (!clock_only) {
        uint64_t pcr90 = pcr / 300u;
        unsigned blocks_left = (stream->pes.ts.size - stream->offset) / AA_PERM_BLOCK_BYTES;
        unsigned needed = needed90(blocks_left);
        if (first) {
            if (stream->carplay_generation) {
                pts = stream->carplay_pending_pts90 ? stream->carplay_pending_pts90 :
                    pcr90 + PTS_EPOCH_LEAD_TICKS;
            } else {
                pts = stream->new_epoch ? pcr90 + PTS_EPOCH_LEAD_TICKS :
                    stream->anchor_tx_pts90 + (stream->pes.media_pts90 - stream->anchor_media_pts90);
            }
            /* A source boundary can land in the same 90 kHz tick as the
             * previous picture. Wait without increasing CarPlay's lead. */
            if (stream->carplay_generation && stream->have_pts && pts <= stream->tx_pts90)
                return AA_PERM_STREAM_WAIT;
            if (stream->source_boundary && stream->have_pts && pts <= stream->tx_pts90)
                pts = stream->tx_pts90 + 1;
            if (stream->have_pts && pts <= stream->tx_pts90)
                return pts_fault(stream, AA_PERM_PTS_ORDER, pts, pcr, blocks_left);
        }
        /* Enter a block only while the current PES can still finish with
         * a decode allowance. An ordinary stall spends the phase reserve. */
        if (pts < pcr90 || pts - pcr90 < needed)
            return pts_fault(stream, AA_PERM_PTS_PREPARE, pts, pcr, blocks_left);
        uint64_t last_entry90 = pts - needed;
        uint64_t base_ns = stream->clock_base_ns ? stream->clock_base_ns : ns;
        if (last_entry90 / 9u > (UINT64_MAX - base_ns) / 100000u)
            return clock_fault(stream, AA_PERM_CLOCK_PTS_RANGE, ns, pcr);
        entry_deadline_ns = base_ns + last_entry90 / 9u * 100000u;
        uint64_t fraction_ns = last_entry90 % 9u * 100000u / 9u;
        if (fraction_ns > UINT64_MAX - entry_deadline_ns)
            return clock_fault(stream, AA_PERM_CLOCK_PTS_RANGE, ns, pcr);
        entry_deadline_ns += fraction_ns;
        if (startup_deadline && entry_deadline_ns > startup_deadline)
            entry_deadline_ns = startup_deadline;
        if (ns > entry_deadline_ns)
            return pts_fault(stream, AA_PERM_PTS_PREPARE, pts, pcr, blocks_left);
    }

    /* A ready driver and zero start gap can expose the same valid PCR tick.
     * Wait for a new tick without mutating the block or admitting a job. */
    if (stream->submitted && pcr == stream->last_pcr27) {
        if (stream->clock_waits != UINT32_MAX) ++stream->clock_waits;
        return AA_PERM_STREAM_WAIT;
    }
    uint8_t cc[3] = {stream->continuity[0], stream->continuity[1], stream->continuity[2]};
    if (discontinuity) {
        transport_discontinuity(stream, pcr);
    } else if (clock_only) {
        r16_ts_clock_block(stream->block, pcr);
    } else {
        memcpy(stream->block, stream->pes.ts.data + stream->offset, AA_PERM_BLOCK_BYTES);
        if (r16_ts_stamp_block(stream->block, pcr, first, pts & PTS_MASK))
            return failed(stream, AA_PERM_FAULT_STAMP);
        r16_ts_continuity_block(stream->block, cc);
    }

    /* Liveness and admission can schedule. Repeat the ring fence before
     * driver submission. A started PES keeps its continuity; a borrowed but
     * wholly unsubmitted AA record has no such claim after phone STOP. */
    gate = stream_media_current(stream, output, boot, io->current_ms, 0);
    if (gate == AA_PERM_DENY) stream->fault = AA_PERM_FAULT_OWNER;
    if (gate != AA_PERM_ALLOW)
        return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;
    if (view_resume) {
        gate = view_phone_current(view, input, boot, now);
        if (gate == AA_PERM_RETRY) return AA_PERM_STREAM_WAIT;
        if (gate != AA_PERM_ALLOW)
            return stream->offset ? AA_PERM_STREAM_VIEW_FALLBACK : discard_phone(stream, output);
    } else if (stream->recovery_phone.generation) {
        gate = recovery_phone_current(stream, input, boot, io->current_ms());
        if (gate != AA_PERM_ALLOW)
            return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;
    } else if (first && stream->pes.type == R16_SOURCE_AA) {
        gate = phone_current(input, boot, 0, stream->pes.phone_generation, AA_RING_ACTIVE, now);
        if (gate == AA_PERM_RETRY) return AA_PERM_STREAM_WAIT;
        if (gate != AA_PERM_ALLOW) return discard_phone(stream, output);
    }
    gate = final_permit(stream, io, now);
    if (gate != AA_PERM_ALLOW)
        return gate == AA_PERM_RETRY ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_STOP;
    uint32_t phone_generation = 0;
    if (view_resume)
        phone_generation = view->phone_generation;
    else if (stream->recovery_phone.generation)
        phone_generation = stream->recovery_phone.generation;
    else if (first && stream->pes.type == R16_SOURCE_AA)
        phone_generation = stream->pes.phone_generation;
    stream->prepared = (struct aa_perm_prepared){
        .ns = ns, .pcr = pcr, .pts = pts, .entry_deadline_ns = entry_deadline_ns, .now = now,
        /* Bound the marker and first PES entry. Once a PES starts, its
         * remaining blocks keep the normal PTS and ownership fences. */
        .view_started_ns = stream->offset ? 0 : resume_after_ns,
        .recovery_started_ns = recovery_started_ns,
        .continuity = {cc[0], cc[1], cc[2]}, .first = first,
        .phone_generation = phone_generation,
        .phone_pid = view_resume ? view->prior.pid : stream->recovery_phone.pid,
        .phone_binding = view_resume ? view->prior.binding : stream->recovery_phone.binding,
        .phone_state = stream->recovery_phone.generation ? stream->recovery_phone_state : AA_RING_ACTIVE,
        .clock_only = clock_only, .active = 1,
        .final_aa = !clock_only && stream->pes.type == R16_SOURCE_AA &&
                    stream->offset + AA_PERM_BLOCK_BYTES == stream->pes.ts.size
    };
    /* A busy lower result cannot replenish the admitted PES time budget. */
    if (first && stream->carplay_generation)
        stream->carplay_pending_pts90 = pts;
    int rc = io->tx(io->context, stream->block, AA_PERM_BLOCK_BYTES);
    if (rc == AA_PERM_TX_COMPLETE_PENDING) return AA_PERM_STREAM_WAIT;
    uint64_t result_ns = rc == AA_PERM_TX_EXPIRED || (rc == 1 && stream->prepared.final_aa)
        ? io->current_ns(io->context) : 0;
    return aa_perm_stream_complete(stream, output, rc, now, result_ns);
}

enum aa_perm_stream_result aa_perm_stream_complete(struct aa_perm_stream *stream,
        struct aa_ring *output, int rc, uint32_t completed_ms, uint64_t result_ns)
{
    if (!stream->prepared.active) return AA_PERM_STREAM_WAIT;
    const struct aa_perm_prepared sent = stream->prepared;
    stream->prepared.active = 0;
    if (rc == AA_PERM_TX_CANCELLED) return AA_PERM_STREAM_WAIT;
    if (rc == AA_PERM_TX_RECOVERY_EXPIRED)
        return sent.recovery_started_ns ? AA_PERM_STREAM_WAIT : failed(stream, AA_PERM_FAULT_TX);
    if (rc == AA_PERM_TX_CLOCK_FAULT)
        return clock_fault(stream, AA_PERM_CLOCK_TX, result_ns, sent.pcr);
    if (rc == AA_PERM_TX_VIEW_EXPIRED)
        return sent.view_started_ns ? AA_PERM_STREAM_VIEW_FALLBACK : failed(stream, AA_PERM_FAULT_TX);
    if (rc == AA_PERM_TX_EXPIRED) {
        if (sent.clock_only || !sent.entry_deadline_ns)
            return failed(stream, AA_PERM_FAULT_TX);
        if (result_ns <= sent.entry_deadline_ns)
            return clock_fault(stream, AA_PERM_CLOCK_TX_EXPIRED, result_ns, sent.pcr);
        uint64_t base = stream->clock_base_ns ? stream->clock_base_ns : sent.ns;
        unsigned blocks = (stream->pes.ts.size - stream->offset) / AA_PERM_BLOCK_BYTES;
        return pts_fault(stream, AA_PERM_PTS_TX_ENTRY, sent.pts, pcr27_at(result_ns - base), blocks);
    }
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
    stream->last_pcr_ns = sent.ns;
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
        if (stream->carplay_generation) {
            const uint64_t period = (uint64_t)CP_FRAME_INTERVAL_MS * 1000000u;
            uint64_t entry = result_ns >= sent.ns ? result_ns : sent.ns;
            uint64_t slot = stream->carplay_next_start_ns;
            /* Account only for an accepted first block. The independent
             * entry floor bounds catch-up. A full missed period discards
             * the old phase, including after input or lower-layer stalls. */
            if (!slot || entry >= slot + period) slot = entry;
            stream->carplay_next_start_ns = slot + period;
            stream->carplay_last_entry_ns = entry;
        }
    }
    stream->offset += AA_PERM_BLOCK_BYTES;
    if (stream->offset < stream->pes.ts.size) {
        /* Only the committed media block reduces the producer's remaining
         * transport budget. Clock-only, pending and rejected calls never do.
         * A stale progress hint is ignored and keeps the full-head budget. */
        (void)aa_ring_output_advance(output, &stream->record,
            stream->offset / AA_PERM_BLOCK_BYTES, stream->pes.ts.size / AA_PERM_BLOCK_BYTES);
    }
    if (stream->offset == stream->pes.ts.size) {
        if (stream->pes.type == R16_SOURCE_AA) {
            int new_run = stream->last_source != R16_SOURCE_AA ||
                          stream->last_phone_generation != stream->pes.phone_generation;
            if (new_run && stream->aa_runs != UINT32_MAX)
                ++stream->aa_runs;
            if (stream->aa_frames != UINT32_MAX) ++stream->aa_frames;
            /* Collection can be delayed. Only the sampled driver return credits progress. */
            if (!result_ns || result_ns < sent.ns || result_ns < stream->aa_last_ns) {
                stream->aa_stable_frames = 0;
            } else {
                if (new_run || !stream->aa_stable_frames || result_ns - stream->aa_last_ns > PES_RETRY_AA_GAP_NS) {
                    stream->aa_stable_at_ns = result_ns;
                    stream->aa_stable_frames = 0;
                }
                if (stream->aa_stable_frames != UINT32_MAX) ++stream->aa_stable_frames;
                stream->aa_last_ns = result_ns;
            }
        } else if (stream->pes.type == R16_SOURCE_CARPLAY) {
            if (stream->carplay_frames != UINT32_MAX) ++stream->carplay_frames;
            stream->carplay_started = 1;
            stream->finish_carplay = 0;
        } else {
            if (stream->slate_frames != UINT32_MAX) ++stream->slate_frames;
            stream->aa_stable_frames = 0;
        }
        stream->resume_slate = 0;
        stream->source_boundary = 0;
        stream->carplay_view_after_ns = 0;
        stream->view = (struct aa_perm_view_resume){0};
        stream->recovery_request_ns = 0;
        stream->recovery_phone = (struct aa_perm_phone){0};
        stream->last_source = stream->pes.type;
        stream->last_phone_generation = stream->pes.phone_generation;
        if (!consume(stream, output))
            return failed(stream, AA_PERM_FAULT_RING);
    }
    return AA_PERM_STREAM_PROGRESS;
}
