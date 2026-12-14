#include "r16_engine.h"
#include "r22_layout.h"
#if AID_VIDEO_800X480
#include "r16_slate_800x480.h"
#endif
#include "stream_protocol.h"

#include <string.h>

enum phone_phase { PHONE_START, PHONE_RUN, PHONE_DATA, PHONE_STOPPED };
enum publication { PUBLISH_ERROR = -1, PUBLISH_STALE, PUBLISH_OK, PUBLISH_RETRY };

#define NS_PER_MS UINT64_C(1000000)
#define SLATE_INTERVAL_NS (500 * NS_PER_MS)

/* Reserve even a legal 44-block IDR while known pictures finish.
 * At the sender's 13 ms/block and 40 ms decode budget, 61 blocks cost
 * 833 ms of the 840 ms lead. The deadline checks remain authoritative.
 * Only one unmeasured AU may enter VE. Polling its result debits that
 * credit until its packetized cost is known. Keep capture-PTS aid12 as is. */
enum { OUTPUT_BUDGET = (840u - 40u) / 13u, OUTPUT_DEPTH = 16u };

static unsigned output_room(const struct r16_engine *s, unsigned available)
{
#if AID_VIDEO_800X480
    unsigned occupied = available + (s->encoded_pending != 0);
    return occupied < R16_OUTPUT_MAX_AUS ? R16_OUTPUT_MAX_AUS - occupied : 0;
#else
    if (available >= OUTPUT_DEPTH || s->encoded_pending)
        return 0;
    unsigned reserved = R16_TS_MAX_BLOCKS;
    for (unsigned i = 0; i < available; ++i) {
        uint32_t ticket = s->next_output_ticket - 1u - i;
        unsigned blocks = s->output_blocks[ticket % R16_OUTPUT_MAX_AUS];
        if (!blocks || blocks > R16_TS_MAX_BLOCKS)
            return 0;
        if (i + 1u == available)
            blocks -= aa_ring_output_progress(s->output, R16_ENGINE_GENERATION, ticket, blocks);
        reserved += blocks;
    }
    return reserved <= OUTPUT_BUDGET;
#endif
}

_Static_assert(R16_PES_HEADER + R16_TS_MAX_BLOCKS * R16_TS_BLOCK_BYTES <= AA_RING_OUTPUT_PAYLOAD,
               "maximum PES must fit one output slot");
_Static_assert(R16_PES_HEADER + (R16_TS_MAX_BLOCKS + 1u) * R16_TS_BLOCK_BYTES >
               AA_RING_OUTPUT_PAYLOAD, "update maximum PES block count for larger output slots");
_Static_assert(R16_TS_MAX_AU_BYTES <= (UINT32_MAX >> R16_AU_BYTES_SHIFT),
               "large AU size must fit the R16P header");

static uint64_t ticks90(uint64_t nanoseconds)
{
    return nanoseconds / 100000 * 9 + nanoseconds % 100000 * 9 / 100000;
}

static uint64_t wall_pts(const struct r16_engine *s, uint64_t now)
{
    return 100800 + ticks90(now - s->origin_ns);
}

struct layout {
    unsigned vcl, sets_before_vcl;
    size_t config_end;
    int has_parameter_sets, bad_vcl;
};

static struct layout classify(const uint8_t *au, size_t bytes)
{
    struct layout types = {0};
    uint32_t last = UINT32_MAX;
    unsigned sets = 0;
    int closing_pps = 0;
    for (size_t i = 0; i < bytes; ++i) {
        uint8_t byte = au[i];
        if ((last & 0xffffffu) == 1u) {
            unsigned type = byte & 31u;
            size_t nal_start = i - 3;
            if (nal_start && !au[nal_start - 1]) --nal_start;
            if (closing_pps) types.config_end = nal_start;
            closing_pps = 0;
            if (type == 7 || type == 8) {
                types.has_parameter_sets = 1;
                if (!types.vcl && type == 7) sets |= 1u;
                if (!types.vcl && type == 8 && (sets & 1u)) {
                    sets |= 2u;
                    closing_pps = 1;
                }
            }
            if (type >= 1 && type <= 5) {
                if ((type != 1 && type != 5) || (types.vcl && types.vcl != type))
                    types.bad_vcl = 1;
                if (!types.vcl) {
                    types.vcl = type;
                    types.sets_before_vcl = sets == 3u;
                }
            }
        }
        last = (last << 8) | byte;
    }
    if (closing_pps) types.config_end = bytes;
    return types;
}

static int input_snapshot(struct r16_engine *s, struct aa_ring_snapshot *snapshot)
{
    int rc = aa_ring_snapshot(s->input, snapshot);
    if (rc == AA_RING_OK && (snapshot->boot != s->boot ||
                            snapshot->producer_pid != s->input_pid))
        return AA_RING_INVALID;
    return rc;
}

static void fallback(struct r16_engine *s)
{
    if (s->live) {
        ++s->resync;
        s->need_slate = 1;
    }
    s->live = 0;
    s->last_raw_us = 0;
}

static void change_phone(struct r16_engine *s, uint32_t generation)
{
    if (generation == s->phone_generation)
        return;
    fallback(s);
    s->phone_generation = generation;
    s->recovery_pending_ns = 0;
    s->encoded_pending = 0;
    s->input_pending = 0;
    if (s->transcoder) r18_transcode_reset(s->transcoder, generation);
    s->phone_phase = PHONE_START;
    s->config_bytes = 0;
}

static int monotonic_pts(const struct r16_engine *s, uint64_t pts, uint64_t *out)
{
    if (s->last_pts == UINT64_MAX)
        return -1;
    *out = pts > s->last_pts ? pts : s->last_pts + 1;
    return 0;
}

static int publish(struct r16_engine *s, uint32_t phone, uint64_t captured, uint64_t pts,
                   uint32_t flags, const uint8_t *au, size_t size)
{
    const unsigned type = phone ? R16_SOURCE_AA : R16_SOURCE_SLATE;
    struct r16_ts_mux next_mux = s->mux;
    size_t ts_bytes = 0;
    if (r16_ts_packetize(&next_mux, au, size, pts, s->record + R16_PES_HEADER,
                         sizeof(s->record) - R16_PES_HEADER, &ts_bytes))
        return PUBLISH_ERROR;
    memcpy(s->record, "R16P", 4);
    r16_put32(s->record + 4, type);
    r16_put32(s->record + 8, phone);
    r16_put32(s->record + 12, R16_ENGINE_GENERATION);
    r16_put64(s->record + 16, captured);
    r16_put64(s->record + 24, pts);
    r16_put32(s->record + 32, (uint32_t)ts_bytes);
    if (size > R16_TS_FINITE_AU_BYTES)
        flags |= (uint32_t)size << R16_AU_BYTES_SHIFT;
    r16_put32(s->record + 36, flags);
    if (phone) {
        struct aa_ring_snapshot confirmed;
        int rc = input_snapshot(s, &confirmed);
        if (rc == AA_RING_RETRY)
            return PUBLISH_RETRY;
        if (rc != AA_RING_OK)
            return PUBLISH_ERROR;
        if (confirmed.generation != phone || confirmed.state != AA_RING_ACTIVE)
            return PUBLISH_STALE;
    }
    uint32_t ticket;
    int rc = aa_ring_publish_parts_ticket(s->output, AA_RING_DATA, R16_ENGINE_GENERATION,
                                          s->record, (uint32_t)ts_bytes + R16_PES_HEADER,
                                          NULL, 0, &ticket);
    if (rc != AA_RING_OK)
        return PUBLISH_ERROR;
    s->output_blocks[ticket % R16_OUTPUT_MAX_AUS] = (uint8_t)(ts_bytes / R16_TS_BLOCK_BYTES);
    s->next_output_ticket = ticket + 1u;
    s->mux = next_mux;
    s->last_pts = pts;
    return PUBLISH_OK;
}

static int publish_slate(struct r16_engine *s, uint64_t now)
{
    uint64_t pts;
#if AID_VIDEO_800X480
    const unsigned alternate = s->published_slate & 1u;
    const uint8_t *slate = alternate ? r16_slate_au_idr1 : s->slate;
    const size_t bytes = alternate ? sizeof(r16_slate_au_idr1) : s->slate_bytes;
    if (monotonic_pts(s, wall_pts(s, now), &pts) ||
        publish(s, 0, 0, pts, R16_FLAG_IDR, slate, bytes) != PUBLISH_OK)
#else
    if (monotonic_pts(s, wall_pts(s, now), &pts) ||
        publish(s, 0, 0, pts, R16_FLAG_IDR, s->slate, s->slate_bytes) != PUBLISH_OK)
#endif
        return -1;
    ++s->published_slate;
    s->need_slate = 0;
    s->next_slate_ns = now + SLATE_INTERVAL_NS;
    return 1;
}

int r16_engine_init(struct r16_engine *s, struct aa_ring *input, struct aa_ring *output,
                    uint64_t boot, uint32_t pid, const uint8_t *tables, const uint8_t *slate,
                    size_t slate_bytes, uint64_t now)
{
    if (!s || !input || !output || !boot || !pid || !now || !slate || !slate_bytes ||
        slate_bytes > R16_TS_MAX_AU_BYTES)
        return -1;
    struct layout type = classify(slate, slate_bytes);
    if (type.bad_vcl || type.vcl != 5 || !type.sets_before_vcl)
        return -1;
    memset(s, 0, sizeof(*s));
    s->input = input;
    s->output = output;
    s->boot = boot;
    s->input_pid = pid;
    s->slate = slate;
    s->slate_bytes = slate_bytes;
    s->origin_ns = now;
    uint32_t ms = (uint32_t)(now / NS_PER_MS);
    struct aa_ring_snapshot current;
    int rc = input_snapshot(s, &current);
    if (rc != AA_RING_OK && rc != AA_RING_RETRY)
        return -1;
    if (r16_ts_init(&s->mux, tables) ||
        aa_ring_begin(output, R16_ENGINE_GENERATION, ms) != AA_RING_OK)
        return -1;
    s->heartbeat_ms = ms;
    if (publish_slate(s, now) < 0) {
        (void)r16_engine_stop(s, AA_RING_REASON_CORRUPT, now);
        return -1;
    }
    return 0;
}

int r16_engine_stop(struct r16_engine *s, uint32_t reason, uint64_t now)
{
    change_phone(s, 0);
    return aa_ring_revoke(s->output, R16_ENGINE_GENERATION, reason, (uint32_t)(now / NS_PER_MS)) ==
           AA_RING_OK ? 0 : -1;
}

static int drop(struct r16_engine *s)
{
    ++s->dropped;
    fallback(s);
    return 1;
}

static int fault(struct r16_engine *s, const char *stage)
{
    if (!s->first_fail_stage) {
        s->first_fail_stage = stage;
        s->first_fail_generation = s->phone_generation;
    }
    return drop(s);
}

static void hold_input(struct r16_engine *s, const struct aa_ring_record *entry, uint8_t status)
{
    s->pending_input = *entry;
    s->input_pending = 1;
    s->input_completion = status;
}

static void rearm_recovery(struct r16_engine *s)
{
    if (s->recovery_pending_ns)
        r18_transcode_request_idr(s->transcoder, s->recovery_pending_ns);
}

static int reject_input(struct r16_engine *s, const struct aa_ring_record *entry, const char *stage)
{
    if (s->phone_phase != PHONE_STOPPED) {
        r18_transcode_reset(s->transcoder, s->phone_generation);
        rearm_recovery(s);
    }
    s->encoded_pending = 0;
    hold_input(s, entry, AA_RING_REJECTED);
    return fault(s, stage);
}

/* The worker owns a copy. Only this consumer owns the record and advances
 * the ring; the producer can reclaim the slot after the tagged result. */
static int submit_phone(struct r16_engine *s, const struct aa_ring_record *entry,
                        const uint8_t *data, size_t size, uint64_t captured, uint64_t now)
{
    if ((now > captured && now - captured > R18_VIDEO_MAX_CAPTURE_AGE_NS) ||
        (captured > now && captured - now > NS_PER_MS * 1000))
        return reject_input(s, entry, "capture_time");
    int rc = r18_transcode_submit(s->transcoder, entry->generation, entry->ticket, data, size, captured, 1);
    if (rc == R18_TRANSCODE_BUSY)
        return 0;
    if (rc != R18_TRANSCODE_SUBMITTED)
        return reject_input(s, entry, "transcode_submit");
    hold_input(s, entry, 0);
    return 1;
}

static int finish_input(struct r16_engine *s)
{
    if (!s->input_completion) {
        struct r18_transcode_completion result;
        int rc = r18_transcode_completion(s->transcoder, &result);
        if (rc == R18_TRANSCODE_PENDING)
            return 0;
        if ((rc != R18_TRANSCODE_PROCESSED && rc != R18_TRANSCODE_REJECTED) ||
            result.generation != s->pending_input.generation ||
            result.ticket != s->pending_input.ticket)
            return -1;
        if (rc == R18_TRANSCODE_REJECTED) {
            s->input_completion = AA_RING_REJECTED;
            s->encoded_pending = 0;
            rearm_recovery(s);
            fault(s, result.failure_stage ? result.failure_stage : "decode_rejected");
        } else {
            s->input_completion = AA_RING_PROCESSED;
        }
    }
    /* STOP/revoke can arrive while the decoder is processing. An obsolete head
     * will be drained using ordinary consume on the next step. */
    struct aa_ring_snapshot current;
    int rc = input_snapshot(s, &current);
    if (rc == AA_RING_RETRY)
        return 0;
    if (rc != AA_RING_OK)
        return -1;
    if (current.state != AA_RING_ACTIVE || current.generation != s->pending_input.generation)
        return 0;
    rc = aa_ring_consume_completed(s->input, &s->pending_input, s->input_completion);
    if (rc == AA_RING_RETRY)
        return 0;
    if (rc == AA_RING_STALE) {
        rc = input_snapshot(s, &current);
        if (rc == AA_RING_RETRY || (rc == AA_RING_OK &&
            (current.state != AA_RING_ACTIVE || current.generation != s->pending_input.generation)))
            return 0;
        return -1;
    }
    if (rc != AA_RING_OK)
        return -1;
    s->input_pending = 0;
    return 1;
}

static int encoded_frame(struct r16_engine *s, uint32_t available, uint64_t now)
{
    if (!s->transcoder || available >= R16_OUTPUT_MAX_AUS) return 0;
    if (!s->encoded_pending) {
        int rc = r18_transcode_poll(s->transcoder, &s->encoded);
        if (rc < 0) return -1;
        if (rc == R18_TRANSCODE_EMPTY) return 0;
        if (rc == R18_TRANSCODE_DISCONTINUITY) {
            /* A fence may have cleared a queued recovery IDR before the
             * engine accepted it. Keep the ring's request outstanding. */
            rearm_recovery(s);
            return fault(s, s->encoded.failure_stage ? s->encoded.failure_stage : "transcode_reset");
        }
        s->encoded_pending = 1;
    }
    struct r18_transcode_au *au = &s->encoded;
    if (!s->phone_generation || au->generation != s->phone_generation) {
        s->encoded_pending = 0;
        return 1;
    }
    if (s->recovery_pending_ns && (!au->recovery || au->captured_ns < s->recovery_pending_ns)) {
        s->encoded_pending = 0;
        return 1;
    }
    const int recovery = s->recovery_pending_ns != 0;
    const int size_valid = au->size && au->size <= R16_TS_MAX_AU_BYTES;
    struct layout type = size_valid ? classify(au->data, au->size) : (struct layout){0};
    const int idr = au->idr != 0;
    const char *failure = NULL;
    if (!size_valid || type.bad_vcl ||
        type.vcl != (idr ? 5u : 1u) || (idr && !type.sets_before_vcl) || (recovery && !idr))
        failure = "encoded_annexb";
    else if (!au->captured_ns || (now > au->captured_ns && now - au->captured_ns > R18_VIDEO_MAX_CAPTURE_AGE_NS))
        failure = "encoded_stale";
    else if (!s->live && !idr)
        failure = "encoded_resync";
    uint64_t candidate = wall_pts(s, now), pts;
    uint64_t captured_us = au->captured_ns / 1000;
    uint64_t frame_clock_ns = AID_VIDEO_800X480 ? captured_us * 1000 : au->scheduled_ns;
    int new_phase = !s->live || (!AID_VIDEO_800X480 && recovery);
    if (!failure && ((!AID_VIDEO_800X480 && !frame_clock_ns) ||
                     (s->live && captured_us <= s->last_raw_us))) {
        failure = "encoded_clock";
    } else if (!failure && !new_phase) {
        if (frame_clock_ns < s->anchor_clock_ns) {
            failure = "encoded_clock";
        } else {
            uint64_t ticks = ticks90(frame_clock_ns - s->anchor_clock_ns);
            if (ticks > UINT64_MAX - s->anchor_pts) return -1;
            candidate = s->anchor_pts + ticks;
            if (!AID_VIDEO_800X480 && candidate <= s->last_pts)
                failure = "encoded_clock";
        }
    }
    if (monotonic_pts(s, candidate, &pts)) return -1;
    if (!r18_transcode_lock_output(s->transcoder, au->output_epoch)) {
        s->encoded_pending = 0;
        return 1;
    }
    if (failure) {
        r18_transcode_unlock_output(s->transcoder);
        s->encoded_pending = 0;
        r18_transcode_resync_output(s->transcoder);
        rearm_recovery(s);
        return fault(s, failure);
    }
    uint32_t flags = (idr ? R16_FLAG_IDR : 0) | (recovery ? R16_FLAG_RECOVERY : 0);
    int rc = publish(s, au->generation, au->captured_ns, pts, flags, au->data, au->size);
    r18_transcode_unlock_output(s->transcoder);
    if (rc == PUBLISH_RETRY) return 0; /* Preserve the encoded reference chain. */
    s->encoded_pending = 0;
    if (rc == PUBLISH_STALE) {
        change_phone(s, 0);
        return drop(s);
    }
    if (rc != PUBLISH_OK) return -1;
    if (recovery)
        s->recovery_pending_ns = 0;
    if (new_phase) {
        s->anchor_clock_ns = frame_clock_ns;
        s->anchor_pts = pts;
    }
    s->last_raw_us = captured_us;
    s->live = 1;
    ++s->published_phone;
    return 1;
}

static int read_record(struct r16_engine *s, const struct aa_ring_record *entry, uint64_t now)
{
    if (!s->phone_generation || entry->generation != s->phone_generation)
        return 1; /* Retired records must be consumed before the producer can begin again. */
    if (entry->kind == AA_RING_STOP) {
        if (s->transcoder) r18_transcode_reset(s->transcoder, 0);
        s->recovery_pending_ns = 0;
        s->encoded_pending = 0;
        s->phone_phase = PHONE_STOPPED;
        return drop(s);
    }
    if (entry->kind != AA_RING_DATA || entry->size < INPUT_HEADER_BYTES)
        return fault(s, "input_record");
    const uint8_t *wire = entry->data;
    const uint32_t type = get_le32(wire + 12), value = get_le32(wire + 16);
    const size_t length = get_le32(wire + 20);
    const uint64_t raw = get_le64(wire + 24), captured = get_le64(wire + 32);
    if (memcmp(wire, "AAS2", 4) || get_le32(wire + 4) != aa_ring_boot_tag(s->boot) ||
        get_le32(wire + 8) != entry->generation || type < INPUT_START || type > INPUT_STOP ||
        length != entry->size - INPUT_HEADER_BYTES || value != (type == INPUT_RUN) ||
        (type == INPUT_DATA ? !length : length || raw || captured)) {
        if (type == INPUT_DATA && (captured || raw))
            return reject_input(s, entry, "input_wire");
        return fault(s, "input_wire");
    }
    if (type == INPUT_START && s->phone_phase == PHONE_START) {
        s->phone_phase = PHONE_RUN;
        return 1;
    }
    if (type == INPUT_RUN && s->phone_phase == PHONE_RUN) {
        s->phone_phase = PHONE_DATA;
        return 1;
    }
    if (type != INPUT_DATA)
        return drop(s);
    const uint8_t *data = wire + INPUT_HEADER_BYTES;
    if (captured || raw) {
        if (!captured)
            return reject_input(s, entry, "capture_time");
        if (s->phone_phase != PHONE_DATA)
            return reject_input(s, entry, "input_phase");
        return submit_phone(s, entry, data, length, captured, now);
    }
    if (s->phone_phase != PHONE_DATA)
        return drop(s);
    if (r18_transcode_config(s->transcoder, entry->generation, data, length))
        return fault(s, "transcode_config");
    return 1;
}

static void observe_recovery_request(struct r16_engine *s)
{
    uint32_t phone_generation;
    uint64_t request_ns = aa_ring_recovery_read(s->output, &phone_generation);
    if (!request_ns || request_ns <= s->recovery_seen_ns)
        return;
    s->recovery_seen_ns = request_ns;
    if (!s->transcoder || !s->live || !s->phone_generation || phone_generation != s->phone_generation)
        return;
    s->recovery_pending_ns = request_ns;
    s->encoded_pending = 0;
    r18_transcode_request_idr(s->transcoder, request_ns);
}

int r16_engine_step(struct r16_engine *s, uint64_t now)
{
    if (now < s->origin_ns)
        return -1;
    uint32_t ms = (uint32_t)(now / NS_PER_MS);
    if (ms - s->heartbeat_ms >= 100u) {
        if (aa_ring_heartbeat(s->output, ms) != AA_RING_OK)
            return -1;
        s->heartbeat_ms = ms;
    }
    struct aa_ring_snapshot in, out;
    int in_rc = input_snapshot(s, &in);
    int out_rc = aa_ring_snapshot(s->output, &out);
    if (in_rc == AA_RING_RETRY || out_rc == AA_RING_RETRY)
        return 0;
    if (in_rc != AA_RING_OK || out_rc != AA_RING_OK || out.state != AA_RING_ACTIVE ||
        out.boot != s->boot || out.generation != R16_ENGINE_GENERATION)
        return -1;
    change_phone(s, in.state == AA_RING_ACTIVE ? in.generation : 0);
    observe_recovery_request(s);
    if (s->transcoder)
        r18_transcode_set_output_room(s->transcoder, output_room(s, out.available));
    if (s->need_slate && !out.available)
        return publish_slate(s, now);
    if (s->input_pending) {
        int completed = finish_input(s);
        if (completed)
            return completed;
        /* A previous picture can finish encoding while this AU decodes. */
        if (!s->need_slate && s->phone_generation) {
            int encoded = encoded_frame(s, out.available, now);
            if (encoded)
                return encoded;
        }
        if (!s->live && !out.available && now >= s->next_slate_ns)
            return publish_slate(s, now);
        return 0;
    }
    if (!s->need_slate && s->phone_generation) {
        int encoded = encoded_frame(s, out.available, now);
        if (encoded) return encoded;
    }
    if (s->encoded_pending) return 0; /* Retry the same AU before reading new input. */

    struct aa_ring_record entry;
    int next = aa_ring_peek(s->input, &entry);
    if (next == AA_RING_OK) {
        /* The metadata snapshot can predate the record's newly published generation. */
        if (entry.generation > in.generation)
            return 0;
        int rc = read_record(s, &entry, now);
        if (rc <= 0 || s->input_pending)
            return rc;
        return aa_ring_consume(s->input, &entry) == AA_RING_OK ? 1 : -1;
    }
    if (next != AA_RING_EMPTY)
        return -1;
    if (!s->live && !out.available && now >= s->next_slate_ns)
        return publish_slate(s, now);
    return 0;
}
