#ifndef CP111_SESSION_GATE_H
#define CP111_SESSION_GATE_H

#include "carplay_h264.h"
#include "cp111_media_diag.h"
#include "cp111_trace.h"
#include "r16_ts.h"

/* All calls run on one owner thread. The route token identifies one request
 * in that owner's lifetime, including requests canceled before READY. */
enum cp111_route_state {
    CP111_ROUTE_IDLE, CP111_ROUTE_PENDING, CP111_ROUTE_READY, CP111_ROUTE_DRAINING
};

enum cp111_result {
    CP111_DROPPED = 0, CP111_CONFIG_OK = 1, CP111_TS = 2,
    CP111_REJECT_CONFIG = -10, CP111_REJECT_FRAME = -11, CP111_REJECT_PTS = -12,
    CP111_REJECT_MUX = -13, CP111_TRANSPORT_ERROR = -14
};

struct cp111_session_gate {
    struct carplay_h264 video;
    struct r16_ts_mux mux;
    struct cp111_trace trace;
    struct cp111_stage_record first_failure;
    struct cp111_media_diag media_diag;
    uint64_t route_token;
    uint64_t previous_pts;
    uint64_t aa_generation;
    uint32_t cp_generation;
    uint32_t failure_generation;
    enum cp111_route_state route;
    unsigned connected;
    unsigned aa_active;
    unsigned emitted;
    size_t latest_au_bytes;
    unsigned latest_idr;
    unsigned removed_aud;
    uint8_t access_unit[CARPLAY_H264_MAX_BYTES];
};

void cp111_gate_init(struct cp111_session_gate *);
int cp111_gate_connect(struct cp111_session_gate *, uint32_t generation, uint64_t ms);
int cp111_gate_disconnect(struct cp111_session_gate *, uint32_t generation, uint64_t ms,
                          int32_t reason);
int cp111_gate_aa(struct cp111_session_gate *, uint64_t generation, int active);
uint64_t cp111_gate_request_route(struct cp111_session_gate *, uint32_t generation);
int cp111_gate_route_ready(struct cp111_session_gate *, uint64_t token, uint64_t ms);
int cp111_gate_output_ready(struct cp111_session_gate *, uint64_t token);
int cp111_gate_route_released(struct cp111_session_gate *, uint64_t token);

/* pts90 is a caller-provided, already mapped timestamp. No connection is
 * opened here. A returned TS unit is eligible for submission, not TX proof. */
int cp111_gate_feed(struct cp111_session_gate *, uint32_t generation, unsigned opcode,
                    const uint8_t *input, size_t size, uint64_t pts90, uint64_t ms,
                    uint8_t *out, size_t capacity, size_t *written);

#endif
