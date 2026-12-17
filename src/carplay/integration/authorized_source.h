#ifndef CP111_AUTHORIZED_SOURCE_H
#define CP111_AUTHORIZED_SOURCE_H

#include "bounded_ring.h"
#include "cp111_most_wire.h"
#include "cp111_rx.h"
#include "session_gate.h"

#define CP111_STREAM_TYPE 111u
#define CP111_SOURCE_QUEUE_LIMIT 3u

/* Clamp only the presentation clock, never the source age in the ring.
 * 11112 ns is slightly more than one 90 kHz tick. */
static inline uint64_t cp111_arrival_media_ns(uint64_t arrival, uint64_t previous)
{
    uint64_t earliest = previous + UINT64_C(11112);
    return arrival < earliest ? earliest : arrival;
}

struct cp111_peer_id {
    uint64_t session;
    uint64_t connection;
    uint32_t generation;
};

/* The authenticated stream owner supplies the negotiated presentation clock.
 * The callback returns 1 and media nanoseconds from a connection-local time
 * domain, or 0 when the domain cannot be established. Zero media time is valid.
 * No wire-field format or units are assumed by the producer. */
typedef int (*cp111_map_time)(void *context, const struct cp111_peer_id *,
                             uint64_t raw_timing, uint64_t *media_ns);

struct cp111_authorized_peer {
    struct cp111_peer_id id;
    unsigned stream_type;
    int fd;
    struct cp111_cipher *cipher;
    cp111_map_time map_time;
    void *clock;
};

enum cp111_source_result {
    CP111_SOURCE_WAIT = 0, CP111_SOURCE_PICTURE = 1, CP111_SOURCE_CLOSED = 2,
    CP111_SOURCE_BACKPRESSURE = 3, CP111_SOURCE_TRUNCATED = 4,
    CP111_SOURCE_STALE = -20, CP111_SOURCE_RING = -21,
    CP111_SOURCE_CLOCK = -22, CP111_SOURCE_ADMISSION = -23
};

struct cp111_source_flow {
    uint64_t accepted, published, au_bytes, large;
    uint64_t pauses, pause_since_ns, paused_ns, publish_retries;
    uint64_t first_idr_ns, last_idr_ns, max_publish_age_ns, retired_ns;
    uint32_t depth, peak_depth;
    size_t eof_header_bytes, eof_body_bytes, eof_expected_body;
    int retire_result;
};

/* One instance per ring and producer lifetime. Access on the authorized
 * receiver's thread. The ring also outlives retired connections so Most can
 * finish outstanding TX. The producer never consumes its ring. */
struct cp111_authorized_source {
    struct aa_ring *ring;
    struct cp111_rx rx;
    struct cp111_session_gate gate;
    struct cp111_authorized_peer peer;
    uint64_t origin_ns, last_pts, last_now_ns;
    size_t picture_bytes;
    struct cp111_source_flow flow;
    struct {
        uint64_t arrival_ns, pts;
        size_t size;
    } pending;
    uint8_t input[CARPLAY_H264_MAX_BYTES];
    uint8_t ts[R16_TS_MAX_BLOCKS * R16_TS_BLOCK_BYTES];
};

int cp111_source_init(struct cp111_authorized_source *, struct aa_ring *, size_t ring_bytes,
                      uint64_t boot, uint32_t owner);
/* Call only after authorization succeeds. The FD must already be nonblocking.
 * Its ownership and the cipher's lifetime stay with the caller. */
int cp111_source_bind(struct cp111_authorized_source *, const struct cp111_authorized_peer *,
                      uint64_t now_ns);
/* Call on read readiness and on a timer to keep the ring heartbeat current.
 * At most one nonblocking read per call. BACKPRESSURE directs the owner to
 * retry on a timer with input readiness disabled. There is one whole-AU
 * credit per free slot below CP111_SOURCE_QUEUE_LIMIT. An already muxed AU
 * must publish before any further read or decryption. Negative errors other
 * than STALE retire the connection. CLOSED and TRUNCATED are terminal peer
 * EOF results. TRUNCATED means EOF interrupted an unpublished record.
 * The owner closes the FD and cipher on all terminal results. */
int cp111_source_step(struct cp111_authorized_source *, const struct cp111_peer_id *,
                      uint64_t now_ns);
int cp111_source_close(struct cp111_authorized_source *, const struct cp111_peer_id *,
                       uint64_t now_ns);

#endif
