#ifndef AA_R16_ENGINE_H
#define AA_R16_ENGINE_H

#include "bounded_ring.h"
#include "r16_ts.h"
#include "r16_wire.h"
#include "r18_transcode.h"

#define R16_ENGINE_GENERATION 1u
#define R16_CONFIG_BYTES 4096u

struct r16_engine {
    struct aa_ring *input, *output;
    struct r18_transcode *transcoder;
    struct r18_transcode_au encoded;
    struct aa_ring_record pending_input;
    uint8_t encoded_pending, input_pending, input_completion;
    struct r16_ts_mux mux;
    const uint8_t *slate;
    size_t slate_bytes, config_bytes;
    uint64_t boot, origin_ns, next_slate_ns, last_pts;
    uint64_t anchor_clock_ns, anchor_pts, last_raw_us;
    uint64_t recovery_seen_ns, recovery_pending_ns;
    uint32_t input_pid, phone_generation, heartbeat_ms;
    /* Sole producer's cost ledger. The consumer may report partial progress. */
    uint32_t next_output_ticket;
    uint8_t output_blocks[R16_OUTPUT_MAX_AUS];
    uint32_t published_slate, published_phone, dropped, overflow, resync;
    const char *first_fail_stage;
    uint32_t first_fail_generation;
    uint8_t phone_phase, live, need_slate;
    uint8_t config[R16_CONFIG_BYTES];
    uint8_t prepared[R16_TS_MAX_AU_BYTES];
    uint8_t record[AA_RING_OUTPUT_PAYLOAD];
};

int r16_engine_init(struct r16_engine *engine, struct aa_ring *input, struct aa_ring *output,
                    uint64_t boot, uint32_t input_pid, const uint8_t *tables,
                    const uint8_t *slate, size_t slate_bytes, uint64_t now_ns);
/* Positive means progress. Zero means idle, pending work or transient
 * snapshot. Negative means ring integrity was lost. */
int r16_engine_step(struct r16_engine *engine, uint64_t now_ns);
int r16_engine_stop(struct r16_engine *engine, uint32_t reason, uint64_t now_ns);

#endif
