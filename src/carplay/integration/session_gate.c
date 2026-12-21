#include "session_gate.h"

#include "bootstrap_data.h"

#include <string.h>

static void mark(struct cp111_session_gate *gate, uint64_t ms, enum cp111_phase phase,
                 enum cp111_status status, int reason, uint32_t first, uint32_t second)
{
    if (!cp111_trace_mark(&gate->trace, gate->cp_generation, ms, phase,
                          status, reason, first, second) &&
        status == CP111_FAIL && !gate->failure_generation) {
        gate->failure_generation = gate->cp_generation;
        gate->first_failure = gate->trace.first_failure;
    }
}

static void retire_route(struct cp111_session_gate *gate)
{
    if (gate->route != CP111_ROUTE_IDLE)
        gate->route = CP111_ROUTE_DRAINING;
    gate->video.synced = 0;
    gate->emitted = 0;
    gate->previous_pts = 0;
}

static int selected(const struct cp111_session_gate *gate, uint32_t generation)
{
    return generation && gate->connected && gate->cp_generation == generation &&
           !gate->aa_active;
}

void cp111_gate_init(struct cp111_session_gate *gate)
{
    memset(gate, 0, sizeof(*gate));
}

int cp111_gate_connect(struct cp111_session_gate *gate, uint32_t generation, uint64_t ms)
{
    if (gate->connected || generation <= gate->cp_generation)
        return 0;
    gate->cp_generation = generation;
    gate->connected = 1;
    uint64_t media_serial = gate->media_diag.serial;
    memset(&gate->media_diag, 0, sizeof(gate->media_diag));
    gate->media_diag.serial = media_serial;
    carplay_h264_reset(&gate->video);
    cp111_trace_init(&gate->trace, generation);
    mark(gate, ms, CP111_PEER, CP111_PASS, 0, 0, 0);
    return 1;
}

int cp111_gate_disconnect(struct cp111_session_gate *gate, uint32_t generation, uint64_t ms,
                          int32_t reason)
{
    if (!generation || !gate->connected || gate->cp_generation != generation)
        return 0;
    mark(gate, ms, CP111_TEARDOWN, reason ? CP111_FAIL : CP111_PASS, reason, 0, 0);
    gate->connected = 0;
    retire_route(gate);
    carplay_h264_reset(&gate->video);
    return 1;
}

int cp111_gate_aa(struct cp111_session_gate *gate, uint64_t generation, int active)
{
    if (!generation)
        return 0;
    if (active) {
        if (generation <= gate->aa_generation)
            return 0;
        gate->aa_generation = generation;
        retire_route(gate);
    } else if (!gate->aa_active || generation != gate->aa_generation) {
        return 0;
    }
    gate->aa_active = active != 0;
    return 1;
}

uint64_t cp111_gate_request_route(struct cp111_session_gate *gate, uint32_t generation)
{
    if (!selected(gate, generation) || gate->route != CP111_ROUTE_IDLE ||
        !gate->video.config_size || gate->route_token == UINT64_MAX)
        return 0;
    gate->route = CP111_ROUTE_PENDING;
    return ++gate->route_token;
}

int cp111_gate_output_ready(struct cp111_session_gate *gate, uint64_t token)
{
    if (!token || token != gate->route_token || gate->route != CP111_ROUTE_PENDING ||
        !selected(gate, gate->cp_generation))
        return 0;
    if (r16_ts_init(&gate->mux, r14_tables))
        return 0;
    gate->video.synced = 0;
    gate->route = CP111_ROUTE_READY;
    return 1;
}

int cp111_gate_route_ready(struct cp111_session_gate *gate, uint64_t token, uint64_t ms)
{
    if (!cp111_gate_output_ready(gate, token))
        return 0;
    mark(gate, ms, CP111_MOST_READY, CP111_PASS, 0, 0, 0);
    return 1;
}

int cp111_gate_route_released(struct cp111_session_gate *gate, uint64_t token)
{
    if (!token || token != gate->route_token || gate->route != CP111_ROUTE_DRAINING)
        return 0;
    gate->route = CP111_ROUTE_IDLE;
    return 1;
}

struct sps_observation {
    enum carplay_sps_status status;
    enum carplay_sps_reason reason;
    struct carplay_sps_info info;
    uint32_t index;
    const uint8_t *nal;
    size_t length;
};

static void observe_sps(struct sps_observation *sps, uint32_t index,
                        const uint8_t *nal, size_t length)
{
    sps->index = index;
    sps->nal = nal;
    sps->length = length;
    sps->status = carplay_sps_check_nal_detail(nal, length, &sps->info, &sps->reason);
}

static void record_media(struct cp111_session_gate *gate, uint64_t ms,
                         unsigned opcode, const uint8_t *input, size_t input_size,
                         int converter_result, int gate_result,
                         const struct sps_observation *sps,
                         const struct carplay_avcc_detail *avcc)
{
    struct cp111_media_diag *diag = &gate->media_diag;
    if (diag->generation == gate->cp_generation &&
        (diag->gate_result < 0 || gate_result >= 0))
        return;
    uint64_t serial = diag->serial + 1;
    memset(diag, 0, sizeof(*diag));
    diag->serial = serial;
    diag->monotonic_ms = ms;
    diag->generation = gate->cp_generation;
    diag->opcode = opcode;
    diag->input_size = input_size;
    diag->converter_result = converter_result;
    diag->gate_result = gate_result;
    diag->sps_status = CARPLAY_SPS_NOT_CHECKED;
    diag->nal_index = CP111_MEDIA_NO_NAL;
    diag->avcc_error_offset = SIZE_MAX;
    if (avcc) {
        diag->avcc_reason = avcc->reason;
        diag->avcc_error_offset = avcc->error_offset;
        diag->nal_index = avcc->nal_index;
        diag->nal_length = avcc->nal_length;
    }
    if (sps) {
        diag->sps_status = sps->status;
        diag->rejection_reason = sps->reason;
        diag->nal_index = sps->index;
        diag->nal_length = sps->length;
        diag->info_valid = sps->status != CARPLAY_SPS_INVALID;
        if (diag->info_valid)
            diag->info = sps->info;
    }
    /* For malformed avcC omit bytes outside the recognized config prefix.
     * For an AU copy only the isolated SPS. */
    const uint8_t *sample;
    size_t length;
    if (avcc && avcc->validated_prefix) {
        diag->sample_kind = CP111_MEDIA_SAMPLE_AVCC;
        sample = input;
        length = avcc->validated_prefix;
    } else if (opcode == CARPLAY_H264_AU && sps) {
        diag->sample_kind = CP111_MEDIA_SAMPLE_SPS;
        sample = sps->nal;
        length = sps->length;
    } else {
        return;
    }
    diag->sample_size = length > sizeof(diag->sample) ? sizeof(diag->sample) : length;
    diag->sample_truncated = diag->sample_size < (avcc ? input_size : length);
    memcpy(diag->sample, sample, diag->sample_size);
}

/* Conversion already checked framing and the entire parameter-set table.
 * Use the original length boundaries. Looking for Annex B delimiters would
 * allow an illegal delimiter inside an SPS to hide its malformed suffix. */
static int verify_config(const uint8_t *input, struct sps_observation *sps)
{
    unsigned sps_count = input[5] & 31u;
    const uint8_t *nal_prefix = input + 6;
    for (unsigned i = 0; i < sps_count; ++i) {
        size_t length = ((size_t)nal_prefix[0] << 8) | nal_prefix[1];
        struct sps_observation current;
        observe_sps(&current, i, nal_prefix + 2, length);
        if (!i || current.status != CARPLAY_SPS_ADMITTED)
            *sps = current;
        if (current.status != CARPLAY_SPS_ADMITTED)
            return 0;
        nal_prefix += 2 + length;
    }
    return 1;
}

static uint32_t nal_length(const uint8_t *input, unsigned length_bytes)
{
    uint32_t length = 0;
    for (unsigned i = 0; i < length_bytes; i++)
        length = (length << 8) | input[i];
    return length;
}

/* Conversion already checked the AU's length fields. Skip entire slice
 * bodies here, inspecting only configuration present in-band. */
static int verify_in_band_sps(const uint8_t *input, size_t size, unsigned length_bytes,
                              struct sps_observation *sps)
{
    for (uint32_t index = 0; size; ++index) {
        uint32_t length = nal_length(input, length_bytes);
        input += length_bytes;
        if ((input[0] & 31u) == 7u) {
            observe_sps(sps, index, input, length);
            if (sps->status != CARPLAY_SPS_ADMITTED)
                return 0;
        }
        input += length;
        size -= length_bytes + length;
    }
    return 1;
}

static int configure(struct cp111_session_gate *gate, const uint8_t *input,
                     size_t size, uint64_t ms)
{
    struct carplay_h264_result unit;
    struct carplay_avcc_detail detail;
    int status = carplay_h264_feed_detail(&gate->video, CARPLAY_H264_AVCC, input, size,
                                         NULL, 0, &unit, &detail);
    struct sps_observation sps;
    if (status != CARPLAY_H264_CONFIGURED ||
        !verify_config(input, &sps)) {
        record_media(gate, ms, CARPLAY_H264_AVCC, input, size, status, CP111_REJECT_CONFIG,
                     status == CARPLAY_H264_CONFIGURED ? &sps : NULL, &detail);
        mark(gate, ms, CP111_SPS, CP111_FAIL, CP111_REJECT_CONFIG, (uint32_t)size, 0);
        carplay_h264_reset(&gate->video);
        retire_route(gate);
        return CP111_REJECT_CONFIG;
    }
    record_media(gate, ms, CARPLAY_H264_AVCC, input, size, status, CP111_CONFIG_OK, &sps,
                 &detail);
    mark(gate, ms, CP111_SPS, CP111_PASS, 0, sps.info.visible_width, sps.info.visible_height);
    return CP111_CONFIG_OK;
}

int cp111_gate_feed(struct cp111_session_gate *gate, uint32_t generation, unsigned opcode,
                    const uint8_t *input, size_t size, uint64_t pts90, uint64_t ms,
                    uint8_t *out, size_t capacity, size_t *written)
{
    *written = 0;
    gate->latest_au_bytes = 0;
    gate->latest_idr = 0;
    if (!selected(gate, generation))
        return CP111_DROPPED;
    if (opcode == CARPLAY_H264_AVCC)
        return configure(gate, input, size, ms);
    if (opcode != CARPLAY_H264_AU || gate->route != CP111_ROUTE_READY)
        return CP111_DROPPED;

    struct carplay_h264_result unit;
    int status = carplay_h264_feed(&gate->video, opcode, input, size, gate->access_unit,
                                  sizeof(gate->access_unit), &unit);
    if (status == CARPLAY_H264_UNSYNCED)
        return CP111_DROPPED;
    if (status != CARPLAY_H264_FRAME) {
        record_media(gate, ms, opcode, input, size, status, CP111_REJECT_FRAME, NULL, NULL);
        mark(gate, ms, CP111_FIRST_IDR, CP111_FAIL, CP111_REJECT_FRAME, (uint32_t)size, 0);
        return CP111_REJECT_FRAME;
    }
    struct sps_observation sps;
    if (!verify_in_band_sps(input, size, gate->video.length_size, &sps)) {
        record_media(gate, ms, opcode, input, size, status, CP111_REJECT_CONFIG, &sps, NULL);
        mark(gate, ms, CP111_SPS, CP111_FAIL, CP111_REJECT_CONFIG, (uint32_t)unit.size, 0);
        carplay_h264_reset(&gate->video);
        retire_route(gate);
        return CP111_REJECT_CONFIG;
    }
    if (!pts90 || (gate->emitted && pts90 <= gate->previous_pts)) {
        record_media(gate, ms, opcode, input, size, status, CP111_REJECT_PTS, NULL, NULL);
        mark(gate, ms, CP111_FIRST_IDR, CP111_FAIL, CP111_REJECT_PTS, 0, 0);
        gate->video.synced = 0;
        return CP111_REJECT_PTS;
    }
    /* AID 10.25 SW1701 needs the SPS before the first IDR. The converter keeps
     * a leading AUD, if supplied, and inserts SPS/PPS immediately after it.
     * Skip just that non-VCL unit. No encoded slice bytes are changed. */
    const unsigned length_bytes = gate->video.length_size;
    size_t offset = 0;
    if ((input[length_bytes] & 31u) == 9u) {
        offset = 4u + nal_length(input, length_bytes);
    }
    if (r16_ts_packetize(&gate->mux, gate->access_unit + offset, unit.size - offset, pts90,
                         out, capacity, written)) {
        record_media(gate, ms, opcode, input, size, status, CP111_REJECT_MUX, NULL, NULL);
        mark(gate, ms, CP111_FIRST_IDR, CP111_FAIL, CP111_REJECT_MUX, (uint32_t)unit.size, 0);
        gate->video.synced = 0;
        return CP111_REJECT_MUX;
    }
    if (!gate->emitted)
        mark(gate, ms, CP111_FIRST_IDR, CP111_PASS, 0, (uint32_t)(unit.size - offset),
             (uint32_t)(*written / R16_TS_BLOCK_BYTES));
    gate->emitted = 1;
    gate->previous_pts = pts90;
    gate->latest_au_bytes = unit.size - offset;
    gate->latest_idr = unit.idr;
    if (offset && gate->removed_aud != UINT32_MAX)
        ++gate->removed_aud;
    return CP111_TS;
}
