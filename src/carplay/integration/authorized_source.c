#include "authorized_source.h"

#include "r16_wire.h"

#include <fcntl.h>
#include <string.h>

#define NS_PER_MS UINT64_C(1000000)
#define NS_PER_SEC UINT64_C(1000000000)
#define TICKS_PER_SEC UINT64_C(90000)

static int current(const struct cp111_authorized_source *source, const struct cp111_peer_id *id)
{
    const struct cp111_peer_id *active = &source->peer.id;
    return id && active->generation && id->generation == active->generation &&
           id->session == active->session && id->connection == active->connection;
}

int cp111_source_init(struct cp111_authorized_source *source, struct aa_ring *ring, size_t ring_bytes,
                      uint64_t boot, uint32_t owner)
{
    struct aa_ring_snapshot snapshot;
    if (!source || !ring || !boot || !owner ||
        aa_ring_validate(ring, ring_bytes, boot, CP111_MOST_OUTPUT_SLOTS,
                         AA_RING_OUTPUT_PAYLOAD) != AA_RING_OK ||
        aa_ring_snapshot(ring, &snapshot) != AA_RING_OK || snapshot.producer_pid != owner ||
        snapshot.generation || snapshot.state != AA_RING_IDLE)
        return 0;
    memset(source, 0, sizeof(*source));
    source->ring = ring;
    cp111_rx_init(&source->rx);
    cp111_gate_init(&source->gate);
    return 1;
}

int cp111_source_bind(struct cp111_authorized_source *source, const struct cp111_authorized_peer *peer,
                      uint64_t now_ns)
{
    if (!source || !source->ring || !peer || !peer->id.session || !peer->id.connection ||
        peer->id.generation <= source->gate.cp_generation || source->peer.id.generation ||
        !now_ns || now_ns < source->last_now_ns || peer->stream_type != CP111_STREAM_TYPE ||
        peer->fd < 0 || !peer->cipher || !peer->cipher->update || !peer->map_time)
        return 0;
    int flags = fcntl(peer->fd, F_GETFL);
    if (flags == -1 || !(flags & O_NONBLOCK))
        return 0;
    uint32_t ms = (uint32_t)(now_ns / NS_PER_MS);
    uint32_t generation = peer->id.generation;
    if (aa_ring_begin(source->ring, generation, ms) != AA_RING_OK)
        return 0;
    if (cp111_rx_attach(&source->rx, generation, peer->fd, peer->cipher,
                        source->input, sizeof(source->input)) != CP111_RX_MORE ||
        !cp111_gate_connect(&source->gate, generation, ms)) {
        cp111_rx_detach(&source->rx, generation);
        aa_ring_revoke(source->ring, generation, AA_RING_REASON_CORRUPT, ms);
        return 0;
    }
    source->peer = *peer;
    source->origin_ns = 0;
    source->last_pts = 0;
    source->last_now_ns = now_ns;
    source->picture_bytes = 0;
    memset(&source->flow, 0, sizeof(source->flow));
    return 1;
}

static void end_pause(struct cp111_source_flow *flow, uint64_t now_ns)
{
    if (flow->pause_since_ns) {
        flow->paused_ns += now_ns - flow->pause_since_ns;
        flow->pause_since_ns = 0;
    }
}

static int pause_input(struct cp111_source_flow *flow, uint64_t now_ns)
{
    if (!flow->pause_since_ns) {
        flow->pause_since_ns = now_ns;
        ++flow->pauses;
    }
    return CP111_SOURCE_BACKPRESSURE;
}

static int retire(struct cp111_authorized_source *source, uint32_t ms, uint32_t reason, int result)
{
    uint32_t generation = source->peer.id.generation;
    int revoked = aa_ring_revoke(source->ring, generation, reason, ms);
    cp111_rx_detach(&source->rx, generation);
    cp111_gate_disconnect(&source->gate, generation, ms, result < 0 ? result : 0);
    if (source->gate.route == CP111_ROUTE_DRAINING)
        cp111_gate_route_released(&source->gate, source->gate.route_token);
    memset(&source->peer, 0, sizeof(source->peer));
    source->pending.size = 0;
    end_pause(&source->flow, source->last_now_ns);
    source->flow.retired_ns = source->last_now_ns;
    source->flow.retire_result = result < 0 || revoked == AA_RING_OK ? result : CP111_SOURCE_RING;
    return source->flow.retire_result;
}

int cp111_source_close(struct cp111_authorized_source *source, const struct cp111_peer_id *id,
                       uint64_t now_ns)
{
    if (!source || !current(source, id))
        return CP111_SOURCE_STALE;
    if (now_ns < source->last_now_ns)
        now_ns = source->last_now_ns;
    source->last_now_ns = now_ns;
    return retire(source, (uint32_t)(now_ns / NS_PER_MS), AA_RING_REASON_STOP, CP111_SOURCE_CLOSED);
}

static int put_picture(struct cp111_authorized_source *source, uint32_t generation,
                       uint64_t now_ns)
{
    struct cp111_source_flow *flow = &source->flow;
    size_t size = source->pending.size;
    uint64_t arrival_ns = source->pending.arrival_ns;
    uint8_t header[R16_PES_HEADER] = {'R', '1', '6', 'P'};
    r16_put32(header + 4, R16_SOURCE_CARPLAY);
    r16_put32(header + 8, generation);
    r16_put32(header + 12, generation);
    r16_put64(header + 16, arrival_ns);
    r16_put64(header + 24, source->pending.pts);
    r16_put32(header + 32, (uint32_t)size);
    uint32_t flags = source->gate.latest_idr ? R16_FLAG_IDR : 0;
    if (source->gate.latest_au_bytes > R16_TS_FINITE_AU_BYTES)
        flags |= (uint32_t)source->gate.latest_au_bytes << R16_AU_BYTES_SHIFT;
    r16_put32(header + 36, flags);
    int published = aa_ring_publish_parts(source->ring, AA_RING_DATA, generation, header,
                                          sizeof(header), source->ts, (uint32_t)size);
    if (published == AA_RING_FULL || published == AA_RING_RETRY) {
        ++flow->publish_retries;
        return pause_input(flow, now_ns);
    }
    uint32_t ms = (uint32_t)(now_ns / NS_PER_MS);
    if (published == AA_RING_STALE)
        return retire(source, ms, AA_RING_REASON_STOP, CP111_SOURCE_CLOSED);
    if (published != AA_RING_OK)
        return retire(source, ms, AA_RING_REASON_CORRUPT, CP111_SOURCE_RING);
    source->pending.size = 0;
    source->picture_bytes = size;
    ++flow->published;
    if (source->gate.latest_idr) {
        if (!flow->first_idr_ns)
            flow->first_idr_ns = arrival_ns;
        flow->last_idr_ns = arrival_ns;
    }
    if (now_ns - arrival_ns > flow->max_publish_age_ns)
        flow->max_publish_age_ns = now_ns - arrival_ns;
    if (++flow->depth > flow->peak_depth)
        flow->peak_depth = flow->depth;
    end_pause(flow, now_ns);
    return CP111_SOURCE_PICTURE;
}

static uint64_t mapped_pts(struct cp111_authorized_source *source, uint64_t raw, uint64_t *media_ns)
{
    const struct cp111_authorized_peer *peer = &source->peer;
    if (peer->map_time(peer->clock, &peer->id, raw, media_ns) != 1)
        return 0;
    if (!source->last_pts)
        return TICKS_PER_SEC;
    if (*media_ns < source->origin_ns)
        return 0;
    uint64_t elapsed = *media_ns - source->origin_ns;
    uint64_t pts = TICKS_PER_SEC + elapsed / NS_PER_SEC * TICKS_PER_SEC +
                   (elapsed % NS_PER_SEC * TICKS_PER_SEC + NS_PER_SEC / 2) / NS_PER_SEC;
    return pts > source->last_pts ? pts : 0;
}

int cp111_source_step(struct cp111_authorized_source *source, const struct cp111_peer_id *id,
                      uint64_t now_ns)
{
    if (!source || !current(source, id))
        return CP111_SOURCE_STALE;
    uint32_t ms = (uint32_t)(source->last_now_ns / NS_PER_MS);
    if (now_ns < source->last_now_ns)
        return retire(source, ms, AA_RING_REASON_CORRUPT, CP111_SOURCE_CLOCK);
    source->last_now_ns = now_ns;
    ms = (uint32_t)(now_ns / NS_PER_MS);
    if (aa_ring_heartbeat(source->ring, ms) != AA_RING_OK)
        return retire(source, ms, AA_RING_REASON_CORRUPT, CP111_SOURCE_RING);
    struct aa_ring_snapshot live;
    int snapshot = aa_ring_snapshot(source->ring, &live);
    if (snapshot == AA_RING_RETRY)
        return pause_input(&source->flow, now_ns);
    if (snapshot != AA_RING_OK || live.generation != id->generation)
        return retire(source, ms, AA_RING_REASON_CORRUPT, CP111_SOURCE_RING);
    if (live.state == AA_RING_REVOKED && live.reason == AA_RING_REASON_INTERRUPTED)
        return retire(source, ms, AA_RING_REASON_STOP, CP111_SOURCE_CLOSED);
    if (live.state != AA_RING_ACTIVE)
        return retire(source, ms, AA_RING_REASON_CORRUPT, CP111_SOURCE_RING);

    source->flow.depth = live.available;
    if (live.available > source->flow.peak_depth)
        source->flow.peak_depth = live.available;
    if (live.available >= CP111_SOURCE_QUEUE_LIMIT)
        return pause_input(&source->flow, now_ns);
    if (source->pending.size)
        return put_picture(source, id->generation, now_ns);
    end_pause(&source->flow, now_ns);

    struct cp111_packet packet;
    size_t header_used = source->rx.header_used;
    size_t body_used = source->rx.body_used;
    size_t body_expected = source->rx.body_expected;
    int received = cp111_rx_step(&source->rx, id->generation, &packet);
    if (received == CP111_RX_MORE)
        return CP111_SOURCE_WAIT;
    if (received == CP111_RX_EOF)
        return retire(source, ms, AA_RING_REASON_STOP, CP111_SOURCE_CLOSED);
    if (received == CP111_RX_TRUNCATED) {
        /* EOF cannot complete this partial record. The parser never decrypts
         * it and the consumer never sees it. Retire only the peer generation. */
        source->flow.eof_header_bytes = header_used;
        source->flow.eof_body_bytes = body_used;
        source->flow.eof_expected_body = body_expected;
        return retire(source, ms, AA_RING_REASON_STOP, CP111_SOURCE_TRUNCATED);
    }
    if (received < 0)
        return retire(source, ms, AA_RING_REASON_CORRUPT, received);

    uint64_t media_ns = 0, pts = 0;
    if (packet.opcode == CARPLAY_H264_AU && source->gate.route == CP111_ROUTE_READY) {
        pts = mapped_pts(source, packet.timing, &media_ns);
        if (!pts)
            return retire(source, ms, AA_RING_REASON_CORRUPT, CP111_SOURCE_CLOCK);
    }
    size_t size;
    int result = cp111_gate_feed(&source->gate, id->generation, packet.opcode, source->input,
                                 packet.size, pts, ms, source->ts, sizeof(source->ts), &size);
    if (result == CP111_CONFIG_OK && source->gate.route == CP111_ROUTE_IDLE) {
        uint64_t token = cp111_gate_request_route(&source->gate, id->generation);
        if (!cp111_gate_output_ready(&source->gate, token))
            return retire(source, ms, AA_RING_REASON_CODEC, CP111_SOURCE_ADMISSION);
    }
    if (result < 0)
        return retire(source, ms, AA_RING_REASON_CODEC, result);
    if (result != CP111_TS)
        return CP111_SOURCE_WAIT;

    if (!source->last_pts)
        source->origin_ns = media_ns;
    source->last_pts = pts;
    source->pending.arrival_ns = now_ns;
    source->pending.pts = pts;
    source->pending.size = size;
    ++source->flow.accepted;
    source->flow.au_bytes += source->gate.latest_au_bytes;
    if (source->gate.latest_au_bytes > R16_TS_FINITE_AU_BYTES)
        ++source->flow.large;
    return put_picture(source, id->generation, now_ns);
}
