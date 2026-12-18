#define _POSIX_C_SOURCE 200809L
#include "bootstrap_data.h"
#include "r16_engine.h"
#include "waiting_slate.h"
#include "stream_protocol.h"
#include "permanent_media.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Deterministic worker double. The transcode suite covers the real worker
 * and its late completion races on both actual and generated phone input. */
enum {
    R29_MAX_AU = 169629, R31_MAX_AU = 266781, R29_SLOT = 179016, R31_SLOT = 281288,
    R29_MAPPING = 22916288, R31_MAPPING = 36007104, R31_BLOCKS = 44
};

static uint8_t max_au[R31_MAX_AU];

static void *allocate_aligned(size_t alignment, size_t size)
{
    void *pointer = NULL;
    return posix_memalign(&pointer, alignment, size) ? NULL : pointer;
}
static const char *transport_path;
static unsigned checked_phone;

struct r18_transcode {
    unsigned generation, config_calls, submit_calls, queued, encoded;
    unsigned output_room;
    int hold, reject, fault;
    unsigned recovery_calls;
    uint64_t recovery_ns;
    struct r18_transcode_completion completion;
    struct r18_transcode_au au;
};

int r18_transcode_create(struct r18_transcode **out, const char *path)
{
    (void)path;
    *out = calloc(1, sizeof(**out));
    return !*out;
}

void r18_transcode_close(struct r18_transcode *w)
{
    free(w);
}

void r18_transcode_reset(struct r18_transcode *w, uint32_t generation)
{
    w->generation = generation;
    w->queued = w->encoded = 0;
    w->recovery_ns = 0;
}

int r18_transcode_config(struct r18_transcode *w, uint32_t generation,
                        const uint8_t *data, size_t size)
{
    assert(w->generation == generation && data && size);
    ++w->config_calls;
    return 0;
}

int r18_transcode_submit(struct r18_transcode *w, uint32_t generation, uint32_t ticket,
                        const uint8_t *data, size_t size, uint64_t captured, int allow_encode)
{
    assert(w->generation == generation && !w->queued && data && size && allow_encode);
    ++w->submit_calls;
    w->completion = (struct r18_transcode_completion){generation, ticket, NULL, 0};
    w->au.generation = generation;
    w->au.captured_ns = captured;
    w->au.scheduled_ns = captured; /* Regular schedule in this transport double. */
    w->au.size = sizeof(max_au);
    w->au.idr = 1;
    w->au.recovery = w->recovery_ns && captured >= w->recovery_ns;
    if (w->au.recovery) w->recovery_ns = 0;
    memcpy(w->au.data, max_au, sizeof(max_au));
    w->queued = 1;
    return R18_TRANSCODE_SUBMITTED;
}

int r18_transcode_completion(struct r18_transcode *w, struct r18_transcode_completion *out)
{
    if (!w->queued || w->hold)
        return R18_TRANSCODE_PENDING;
    *out = w->completion;
    w->queued = 0;
    if (w->reject) {
        out->failure_stage = "missing_initial_idr";
        return R18_TRANSCODE_REJECTED;
    }
    w->encoded = 1;
    return R18_TRANSCODE_PROCESSED;
}

void r18_transcode_resync_output(struct r18_transcode *w)
{
    w->encoded = 0;
}

void r18_transcode_request_idr(struct r18_transcode *w, uint64_t captured_ns)
{
    assert(captured_ns);
    w->encoded = 0;
    w->recovery_ns = captured_ns;
    ++w->recovery_calls;
}

int r18_transcode_poll(struct r18_transcode *w, struct r18_transcode_au *out)
{
    if (w->fault) {
        w->fault = 0;
        out->failure_stage = "worker_discontinuity";
        return R18_TRANSCODE_DISCONTINUITY;
    }
    if (!w->encoded)
        return R18_TRANSCODE_EMPTY;
    *out = w->au;
    w->encoded = 0;
    return R18_TRANSCODE_AU;
}

void r18_transcode_set_output_room(struct r18_transcode *w, unsigned room)
{
    w->output_room = room;
}

int r18_transcode_lock_output(struct r18_transcode *w, uint64_t epoch)
{
    assert(w && epoch == 0); /* This synchronous stub has one output epoch. */
    return 1;
}

void r18_transcode_unlock_output(struct r18_transcode *w)
{
    assert(w);
}

#define MS UINT64_C(1000000)
static const uint64_t boot = UINT64_C(0x12345678);

static uint32_t add(struct aa_ring *ring, unsigned gen, unsigned kind, uint64_t captured)
{
    uint8_t wire[40] = {0};
    const unsigned payload_size = kind == INPUT_DATA ? 1 : 0;
    static const uint8_t data = 0x65;
    memcpy(wire, "AAS2", 4);
    put_le32(wire + 4, aa_ring_boot_tag(boot));
    put_le32(wire + 8, gen);
    put_le32(wire + 12, kind);
    put_le32(wire + 16, kind == INPUT_RUN);
    put_le32(wire + 20, payload_size);
    put_le64(wire + 24, captured / 1000);
    put_le64(wire + 32, captured);
    uint32_t ticket;
    assert(aa_ring_publish_parts_ticket(ring, AA_RING_DATA, gen, wire, sizeof(wire),
                                        &data, payload_size, &ticket) == AA_RING_OK);
    return ticket;
}

static void run(struct r16_engine *s, uint64_t now)
{
    for (unsigned i = 0; i < 200; ++i) {
        int rc = r16_engine_step(s, now);
        assert(rc >= 0);
        if (!rc)
            return;
    }
    assert(!"exceeded engine step budget");
}

static void expect(struct aa_ring *ring, unsigned type, unsigned generation)
{
    struct aa_ring_record record;
    assert(aa_ring_peek(ring, &record) == AA_RING_OK && record.size > 40);
    assert(!memcmp(record.data, "R16P", 4));
    assert(r16_u32(record.data + 4) == type && r16_u32(record.data + 8) == generation);
    struct aa_perm_pes pes;
    assert(aa_perm_pes_info(&record, &pes) && pes.type == type && pes.phone_generation == generation);
    if (type == R16_SOURCE_AA) {
        assert(record.size == AA_RING_OUTPUT_PAYLOAD);
        assert(pes.ts.size == R31_BLOCKS * R16_TS_BLOCK_BYTES && pes.startup && pes.flags == R16_FLAG_IDR);
        assert(r16_u32(record.data + 36) >> R16_AU_BYTES_SHIFT == sizeof(max_au));
        const uint8_t *header = pes.ts.data + 3 * R16_TS_PACKET_BYTES + 4;
        assert(header[4] == 0 && header[5] == 0);
        static uint8_t malformed[AA_RING_OUTPUT_PAYLOAD];
        memcpy(malformed, record.data, record.size);
        r16_put32(malformed + 36, ((sizeof(max_au) + 1u) << R16_AU_BYTES_SHIFT) | R16_FLAG_IDR);
        struct aa_ring_record invalid = record;
        invalid.data = malformed;
        assert(!aa_perm_pes_info(&invalid, &pes));
        invalid = record;
        invalid.size -= R16_TS_BLOCK_BYTES;
        assert(!aa_perm_pes_info(&invalid, &pes));
        if (!checked_phone++) {
            FILE *f = fopen(transport_path, "wb");
            assert(f && fwrite(record.data + R16_PES_HEADER, 1, pes.ts.size, f) == pes.ts.size &&
                   !fclose(f));
        }
    }
    assert(aa_ring_consume(ring, &record) == AA_RING_OK);
}

static void expect_receipt(struct aa_ring *ring, uint32_t gen, uint32_t ticket, uint32_t status)
{
    struct aa_ring_completion c;
    assert(aa_ring_completion_read(ring, &c) == AA_RING_OK);
    assert(c.generation == gen && c.ticket == ticket && c.status == status);
}

static void begin(struct aa_ring *ring, unsigned gen, unsigned ms)
{
    assert(aa_ring_begin(ring, gen, ms) == AA_RING_OK);
    add(ring, gen, INPUT_START, 0);
    add(ring, gen, INPUT_RUN, 0);
    add(ring, gen, INPUT_DATA, 0);
}

static unsigned ts_pid(const uint8_t *packet)
{
    return ((packet[1] & 31u) << 8) | packet[2];
}

static uint64_t parse_pcr(const uint8_t *packet)
{
    assert(packet[0] == 0x47 && ts_pid(packet) == 4096u && (packet[5] & 0x10));
    assert((packet[10] & 0x7e) == 0x7e);
    uint64_t base = ((uint64_t)packet[6] << 25) | ((uint64_t)packet[7] << 17) |
        ((uint64_t)packet[8] << 9) | ((uint64_t)packet[9] << 1) | (packet[10] >> 7);
    return 300u * base + ((unsigned)(packet[10] & 1u) << 8) + packet[11];
}

static uint64_t parse_pts(const uint8_t *stamp, unsigned prefix)
{
    assert(stamp[0] >> 4 == prefix && (stamp[0] & stamp[2] & stamp[4] & 1u));
    uint64_t pts = (stamp[0] >> 1) & 7u;
    pts = (pts << 8) | stamp[1];
    pts = (pts << 7) | (stamp[2] >> 1);
    pts = (pts << 8) | stamp[3];
    return (pts << 7) | (stamp[4] >> 1);
}

static void check_packet_and_reader_bounds(void)
{
    static uint8_t bytes[R31_SLOT + 1];
    struct r16_ts_mux mux;
    struct aa_perm_pes pes;
    assert(!r16_ts_init(&mux, r14_tables));
    const unsigned cases[] = {R16_TS_FINITE_AU_BYTES, R16_TS_FINITE_AU_BYTES + 1u,
                               R29_MAX_AU + 1u, R31_MAX_AU};
    const unsigned blocks[] = {11, 11, 29, 44};
    const uint64_t pts = (UINT64_C(1) << 33) + 39801;
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        size_t length = 0;
        uint8_t *ts = bytes + R16_PES_HEADER;
        bytes[R31_SLOT] = 0xa5;
        if (r16_ts_packetize(&mux, max_au, cases[i], pts, ts,
                             R31_SLOT - R16_PES_HEADER, &length)) {
            fprintf(stderr, "expected AU size %u to reach TS mux output\n", cases[i]);
            abort();
        }
        assert(length == blocks[i] * 6392u && bytes[R31_SLOT] == 0xa5);
        const uint8_t *first = ts + 3u * 188u + 4u;
        assert(((unsigned)first[4] << 8 | first[5]) == (i ? 0u : 65535u));
        assert(parse_pts(first + 9, 3) == 39801 && parse_pts(first + 14, 1) == 39801);
        for (size_t block = 0; block < length; block += 6392u)
            assert(parse_pcr(ts + block) == UINT64_C(11001) * 300u + (uint64_t)(block / 6392u) * 351000u);

        memcpy(bytes, "R16P", 4);
        r16_put32(bytes + 4, R16_SOURCE_AA);
        r16_put32(bytes + 8, 3);
        r16_put32(bytes + 12, 4);
        r16_put64(bytes + 16, 1000000000u);
        r16_put64(bytes + 24, pts);
        r16_put32(bytes + 32, (uint32_t)length);
        r16_put32(bytes + 36, R16_FLAG_IDR | (i ? cases[i] << R16_AU_BYTES_SHIFT : 0));
        struct aa_ring_record record = {bytes, AA_RING_DATA, 4,
                                        (uint32_t)length + R16_PES_HEADER, 0};
        assert(aa_perm_pes_info(&record, &pes) && pes.startup && pes.media_pts90 == pts);
        if (i) {
            uint8_t *last = ts + length - 188;
            uint8_t saved = last[0];
            last[0] = 0;
            assert(!aa_perm_pes_info(&record, &pes));
            last[0] = saved;
            r16_put32(bytes + 36, R16_FLAG_IDR | ((cases[i] - 1u) << R16_AU_BYTES_SHIFT));
            assert(!aa_perm_pes_info(&record, &pes));
            r16_put32(bytes + 36, R16_FLAG_IDR | ((cases[i] + 1u) << R16_AU_BYTES_SHIFT));
            assert(!aa_perm_pes_info(&record, &pes));
            r16_put32(bytes + 36, R16_FLAG_IDR | (cases[i] << R16_AU_BYTES_SHIFT));
            record.size -= 6392u;
            assert(!aa_perm_pes_info(&record, &pes));
            record.size += 6392u;
            assert(aa_perm_pes_info(&record, &pes));
        }
    }
    puts("PASS raw TS clock/PTS wrap, finite-65535/zero PES, R29+1, 44-block max and packet end fences");
}

/* Shadow the old lead in the test only to demonstrate its failure under
 * the same 13 ms inter-block cadence and two 100 ms scheduler stalls. */
#ifndef R31_TEST_TX_LEAD_TICKS
#define R31_TEST_TX_LEAD_TICKS 75600u
#endif

static uint32_t tx_now;

static unsigned elapsed_ms(unsigned index)
{
    return index * 13u + (index >= 14u ? 100u : 0u) + (index >= 28u ? 100u : 0u);
}
struct tx_check {
    unsigned sent;
    uint64_t first_pts;
};

static uint32_t tx_ms(void) { return tx_now; }

static uint64_t tx_ns(void *context)
{
    (void)context;
    return tx_now * MS + 12345u;
}

static enum aa_perm_gate tx_permit(void *context, uint32_t generation)
{
    (void)context;
    assert(generation == R16_ENGINE_GENERATION);
    return AA_PERM_ALLOW;
}

static int tx_block(void *context, const void *data, unsigned short bytes)
{
    struct tx_check *check = context;
    const uint8_t *ts = data;
    assert(bytes == 6392u && parse_pcr(ts) == (uint64_t)elapsed_ms(check->sent) * 27000u);
    if (!check->sent) {
        const uint8_t *header = ts + 3u * 188u + 4u;
        assert(!header[4] && !header[5]);
        check->first_pts = parse_pts(header + 9, 3);
        assert(parse_pts(header + 14, 1) == check->first_pts);
        assert(check->first_pts == R31_TEST_TX_LEAD_TICKS);
    } else {
        for (unsigned i = 1; i < 34; ++i) {
            const uint8_t *packet = ts + i * 188u;
            assert(ts_pid(packet) == 17u && !(packet[1] & 0x40));
        }
    }
    ++check->sent;
    return check->sent == R31_BLOCKS ? AA_PERM_TX_COMPLETE_PENDING : 1;
}

static void check_sender_clock_and_final_completion(struct aa_ring *in, struct aa_ring *out)
{
    struct aa_perm_stream stream = {.generation = R16_ENGINE_GENERATION, .owner = 43};
    struct tx_check check = {0};
    struct aa_perm_stream_io io = {
        .permit = tx_permit, .tx = tx_block, .context = &check, .current_ms = tx_ms,
        .current_ns = tx_ns
    };
    struct aa_ring_record head;
    for (unsigned i = 0; i < R31_BLOCKS; ++i) {
        tx_now = 4500u + elapsed_ms(i);
        assert(aa_ring_heartbeat(in, tx_now) == AA_RING_OK);
        assert(aa_ring_heartbeat(out, tx_now) == AA_RING_OK);
        const int expected = i + 1 == R31_BLOCKS ? AA_PERM_STREAM_WAIT : AA_PERM_STREAM_PROGRESS;
        const int result = aa_perm_stream_step(&stream, in, out, boot, tx_now, &io);
        if (result != expected) {
            fprintf(stderr, "sender stopped at block=%u elapsed_ms=%u result=%d fault=%u prior_blocks=%u lead_ticks=%u\n",
                    i + 1, elapsed_ms(i), result, stream.fault, check.sent, R31_TEST_TX_LEAD_TICKS);
            abort();
        }
        assert(aa_ring_peek(out, &head) == AA_RING_OK && stream.aa_frames == 0);
        uint32_t committed = i + 1u == R31_BLOCKS ? i : i + 1u;
        assert(aa_ring_output_progress(out, R16_ENGINE_GENERATION, head.ticket, R31_BLOCKS) == committed);
    }
    uint32_t final_ticket = head.ticket;
    assert(check.sent == R31_BLOCKS && stream.prepared.active);
    assert(check.first_pts - parse_pcr(stream.block) / 300u == 7290u);
    struct aa_perm_aa_timing timing = {0};
    assert(aa_perm_aa_timing_accept(&timing, &stream, 1, (tx_now + 1u) * MS, 1, 1));
    assert(timing.recent[0].au_bytes == R31_MAX_AU && timing.recent[0].blocks == R31_BLOCKS);
    assert(aa_perm_stream_complete(&stream, out, 1, tx_now + 1, 0) == AA_PERM_STREAM_PROGRESS);
    assert(aa_ring_peek(out, &head) == AA_RING_EMPTY && stream.aa_frames == 1);
    assert(!aa_ring_output_progress(out, R16_ENGINE_GENERATION, final_ticket, R31_BLOCKS));
    puts("PASS independent sender clock, DTS/PTS lead, 44 blocks over 759 ms with two stalls, 81 ms remaining, final TX fences consume");
}

struct deadline_tx {
    unsigned calls, discontinuities;
    uint64_t pcr;
    int result;
};

static int tx_deadline(void *context, const void *data, unsigned short bytes)
{
    struct deadline_tx *tx = context;
    const uint8_t *ts = data;
    assert(bytes == AA_PERM_BLOCK_BYTES);
    uint64_t pcr = parse_pcr(ts);
    assert(!tx->calls || pcr > tx->pcr);
    if (ts[5] & 0x80u) {
        const uint8_t *video = ts + R16_TS_PACKET_BYTES;
        assert(ts_pid(video) == 17u && (video[3] & 0xf0u) == 0x20 &&
               video[4] == 183u && video[5] == 0x80u);
        ++tx->discontinuities;
    }
    tx->pcr = pcr;
    ++tx->calls;
    return tx->result;
}

static enum aa_perm_stream_result step_deadline(struct aa_perm_stream *stream, struct aa_ring *in,
                                                struct aa_ring *out, const struct aa_perm_stream_io *io,
                                                uint32_t now)
{
    tx_now = now;
    assert(aa_ring_heartbeat(in, now) == AA_RING_OK);
    assert(aa_ring_heartbeat(out, now) == AA_RING_OK);
    return aa_perm_stream_step(stream, in, out, boot, now, io);
}

static int tx_boot_boundary(void *context, const void *data, unsigned short bytes)
{
    const unsigned pids[] = {4096u, 0u, 16u, 17u};
    const uint8_t *ts = data;
    unsigned *calls = context;
    assert(bytes == AA_PERM_BLOCK_BYTES);
    for (unsigned i = 0; i < sizeof(pids) / sizeof(pids[0]); ++i)
        assert(ts_pid(ts + i * R16_TS_PACKET_BYTES) == pids[i]);
    if (*calls < 2) {
        for (unsigned i = 0; i < sizeof(pids) / sizeof(pids[0]); ++i) {
            const uint8_t *packet = ts + i * R16_TS_PACKET_BYTES;
            assert((packet[3] & 0x30u) == 0x20u && (packet[5] & 0x80u));
        }
        assert(parse_pcr(ts) == 0);
        ++*calls;
        return *calls == 1 ? 0 : 1;
    }
    assert(!(ts[5] & 0x80u) && parse_pcr(ts) == 6u * 27000u);
    assert(ts[3u * R16_TS_PACKET_BYTES + 1u] & 0x40u);
    ++*calls;
    return 1;
}

static void check_boot_boundary_before_slate(struct aa_ring *in, struct aa_ring *out)
{
    const uint32_t generation = R16_ENGINE_GENERATION;
    assert(aa_ring_init(in, aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD),
                       boot, 42, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    static struct r16_engine engine;
    assert(!r16_engine_init(&engine, in, out, boot, 42, r14_tables, r16_slate_au,
                            sizeof(r16_slate_au), 1000 * MS));
    struct aa_perm_stream stream = {
        .generation = generation, .owner = 43, .discontinuity = 1, .resume_slate = 1,
    };
    unsigned calls = 0;
    struct aa_perm_stream_io io = {
        .permit = tx_permit, .tx = tx_boot_boundary, .context = &calls,
        .current_ms = tx_ms, .current_ns = tx_ns,
    };
    assert(step_deadline(&stream, in, out, &io, 1000) == AA_PERM_STREAM_WAIT);
    assert(calls == 1 && stream.discontinuity && stream.resume_slate);
    assert(step_deadline(&stream, in, out, &io, 1002) == AA_PERM_STREAM_PROGRESS);
    assert(calls == 2 && !stream.discontinuity && stream.resume_slate && !stream.slate_frames);
    assert(step_deadline(&stream, in, out, &io, 1008) == AA_PERM_STREAM_PROGRESS);
    assert(calls == 3 && !stream.resume_slate && stream.slate_frames == 1 && !stream.aa_frames);
    assert(step_deadline(&stream, in, out, &io, 1008) == AA_PERM_STREAM_WAIT && calls == 3);
    puts("PASS new route sends PCR/PAT/PMT/video discontinuity before the first slate, retries safely on busy");
}

static void check_pes_deadline_recovery(struct aa_ring *in, struct aa_ring *out,
                                        uint8_t *phone, size_t phone_bytes)
{
    const unsigned generation = R16_ENGINE_GENERATION;
    assert(aa_ring_init(in, aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD),
                       boot, 42, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    static struct r16_engine engine;
    assert(!r16_engine_init(&engine, in, out, boot, 42, r14_tables, r16_slate_au,
                            sizeof(r16_slate_au), 1000 * MS));
    struct aa_ring_record record;
    uint8_t slate[R16_PES_HEADER + AA_PERM_BLOCK_BYTES];
    assert(aa_ring_peek(out, &record) == AA_RING_OK && record.size == sizeof(slate));
    memcpy(slate, record.data, sizeof(slate));
    assert(aa_ring_consume(out, &record) == AA_RING_OK);
    assert(aa_ring_begin(in, 1, 1000) == AA_RING_OK);
    r16_put32(phone + 8, 1);
    assert(aa_ring_publish(out, AA_RING_DATA, generation, phone, phone_bytes) == AA_RING_OK);

    struct aa_perm_stream stream = {.generation = generation, .owner = 43};
    struct deadline_tx tx = {.result = 1};
    const struct aa_perm_stream_io io = {
        .permit = tx_permit, .tx = tx_deadline, .context = &tx, .current_ms = tx_ms,
        .current_ns = tx_ns
    };
    assert(step_deadline(&stream, in, out, &io, 1100) == AA_PERM_STREAM_PROGRESS);
    assert(stream.offset == AA_PERM_BLOCK_BYTES && !stream.aa_frames && tx.calls == 1);
    assert(step_deadline(&stream, in, out, &io, 1750) == AA_PERM_STREAM_EXPIRED);
    const struct aa_perm_pts_fault *fault = &stream.pts_fault;
    assert(stream.fault == AA_PERM_FAULT_PTS && !stream.prepared.active && tx.calls == 1);
    assert(fault->phase == AA_PERM_PTS_PREPARE && fault->blocks == R31_BLOCKS - 1 &&
           fault->pts90 == 840u * 90u && fault->pcr90 == 650u * 90u &&
           fault->needed90 == (42u * 6u + 40u) * 90u);

    assert(aa_ring_revoke(in, 1, AA_RING_REASON_STOP, tx_now) == AA_RING_OK);
    const uint64_t base = stream.clock_base_ns, prior_pcr = stream.last_pcr27;
    uint8_t cc[3];
    memcpy(cc, stream.continuity, sizeof(cc));
    assert(!aa_perm_stream_resume_deadline(&stream, out, 0));
    assert(aa_perm_stream_resume_deadline(&stream, out, 1));
    assert(stream.clock_base_ns == base && stream.last_pcr27 == prior_pcr &&
           !memcmp(stream.continuity, cc, sizeof(cc)) && !stream.offset);
    assert(aa_ring_peek(out, &record) == AA_RING_EMPTY);

    /* A sole in-flight slate can be published after the bounded flush. */
    assert(aa_ring_publish(out, AA_RING_DATA, generation, slate, sizeof(slate)) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 1750) == AA_PERM_STREAM_PROGRESS);
    assert(stream.resume_slate && tx.calls == 1);
    assert(aa_ring_publish(out, AA_RING_DATA, generation, slate, sizeof(slate)) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 2250) == AA_PERM_STREAM_PROGRESS);
    assert(stream.resume_slate && tx.discontinuities == 1 &&
           !memcmp(stream.continuity, cc, sizeof(cc)) &&
           (stream.block[R16_TS_PACKET_BYTES + 3] & 15u) == ((cc[2] + 15u) & 15u));
    assert(step_deadline(&stream, in, out, &io, 2256) == AA_PERM_STREAM_PROGRESS);
    assert(!stream.resume_slate && stream.slate_frames == 1 && stream.clock_base_ns == base &&
           (stream.block[R16_TS_PACKET_BYTES + 3] & 15u) == cc[0]);

    /* A late publication from the revoked phone cannot restart the stream. */
    assert(aa_ring_publish(out, AA_RING_DATA, generation, phone, phone_bytes) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 2262) == AA_PERM_STREAM_PROGRESS);
    assert(stream.aa_frames == 0 && tx.calls == 3);

    assert(aa_ring_begin(in, 2, 2300) == AA_RING_OK);
    /* A dependent PES of the new generation cannot establish the chain. */
    const uint8_t dependent[] = {0, 0, 1, 0x41, 0x80};
    uint8_t wire[R16_PES_HEADER + AA_PERM_BLOCK_BYTES] = {0};
    struct r16_ts_mux mux;
    size_t written;
    assert(!r16_ts_init(&mux, r14_tables));
    assert(!r16_ts_packetize(&mux, dependent, sizeof(dependent), 90000u, wire + R16_PES_HEADER,
                             AA_PERM_BLOCK_BYTES, &written));
    assert(written == AA_PERM_BLOCK_BYTES);
    memcpy(wire, "R16P", 4);
    r16_put32(wire + 4, R16_SOURCE_AA);
    r16_put32(wire + 8, 2);
    r16_put32(wire + 12, generation);
    r16_put64(wire + 16, 2300 * MS);
    r16_put64(wire + 24, 90000u);
    r16_put32(wire + 32, (uint32_t)written);
    assert(aa_ring_publish(out, AA_RING_DATA, generation, wire, sizeof(wire)) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 2300) == AA_PERM_STREAM_PROGRESS);
    assert(stream.aa_frames == 0 && tx.calls == 3);

    r16_put32(phone + 8, 2);
    assert(aa_ring_publish(out, AA_RING_DATA, generation, phone, phone_bytes) == AA_RING_OK);
    tx.result = AA_PERM_TX_COMPLETE_PENDING;
    assert(step_deadline(&stream, in, out, &io, 2310) == AA_PERM_STREAM_WAIT);
    assert(stream.prepared.active && stream.prepared.first && stream.prepared.entry_deadline_ns);
    assert(!aa_perm_stream_resume_deadline(&stream, out, 1));
    struct aa_perm_stream invalid_clock = stream;
    assert(aa_perm_stream_complete(&invalid_clock, out, AA_PERM_TX_EXPIRED, tx_now,
                                   stream.prepared.entry_deadline_ns) == AA_PERM_STREAM_ERROR);
    assert(invalid_clock.fault == AA_PERM_FAULT_CLOCK && !invalid_clock.offset);
    const uint64_t entry_ns = stream.prepared.entry_deadline_ns + 15 * MS;
    assert(aa_perm_stream_complete(&stream, out, AA_PERM_TX_EXPIRED,
                                   (uint32_t)(entry_ns / MS), entry_ns) == AA_PERM_STREAM_EXPIRED);
    assert(!stream.prepared.active && stream.fault == AA_PERM_FAULT_PTS && !stream.offset &&
           fault->phase == AA_PERM_PTS_TX_ENTRY && fault->blocks == R31_BLOCKS &&
           fault->pcr90 == (entry_ns - base) / MS * 90u + (entry_ns - base) % MS * 90u / MS &&
           fault->pcr90 > stream.prepared.pcr / 300u && stream.aa_frames == 0);

    /* A rejected lower entry did not submit bytes. Repeat in this host
     * media-only fixture to verify independent IDR first and clock intact. */
    tx.result = 1;
    tx.pcr = stream.last_pcr27;
    for (unsigned block = 0; block < R31_BLOCKS; ++block)
        assert(step_deadline(&stream, in, out, &io, 2320 + 6u * block) == AA_PERM_STREAM_PROGRESS);
    assert(stream.generation == generation && stream.owner == 43 && stream.clock_base_ns == base &&
           stream.last_phone_generation == 2 && stream.aa_frames == 1);
    /* A new phase whose computed PTS would go backwards is a different
     * fault from a missed entry deadline. Retain the output slot for cleanup. */
    stream.tx_pts90 += 90000u;
    assert(aa_ring_publish(out, AA_RING_DATA, generation, phone, phone_bytes) == AA_RING_OK);
    const unsigned calls = tx.calls;
    assert(step_deadline(&stream, in, out, &io, tx_now + 10u) == AA_PERM_STREAM_ERROR);
    assert(fault->phase == AA_PERM_PTS_ORDER && stream.fault == AA_PERM_FAULT_PTS &&
           tx.calls == calls && aa_ring_peek(out, &record) == AA_RING_OK);
    puts("PASS PES deadline phases, bounded flush, clock/CC, discontinuity, stale AA and independent IDR");
}

static void publish_recovery_fixture(struct aa_ring *output, uint8_t *wire, size_t capacity,
                                     const uint8_t *au, size_t length, unsigned blocks,
                                     unsigned phone, uint64_t captured_ns, uint64_t pts, unsigned flags)
{
    struct r16_ts_mux mux;
    size_t written;
    assert(!r16_ts_init(&mux, r14_tables));
    assert(!r16_ts_packetize(&mux, au, length, pts, wire + R16_PES_HEADER,
                             capacity - R16_PES_HEADER, &written));
    assert(written == blocks * AA_PERM_BLOCK_BYTES);
    memcpy(wire, "R16P", 4);
    r16_put32(wire + 4, phone ? R16_SOURCE_AA : R16_SOURCE_SLATE);
    r16_put32(wire + 8, phone);
    r16_put32(wire + 12, R16_ENGINE_GENERATION);
    r16_put64(wire + 16, captured_ns);
    r16_put64(wire + 24, pts);
    r16_put32(wire + 32, (uint32_t)written);
    if (length > R16_TS_FINITE_AU_BYTES)
        flags |= (uint32_t)length << R16_AU_BYTES_SHIFT;
    r16_put32(wire + 36, flags);
    assert(aa_ring_publish(output, AA_RING_DATA, R16_ENGINE_GENERATION, wire,
                           R16_PES_HEADER + (uint32_t)written) == AA_RING_OK);
}

/* Model the worker's pre-encode credit decision at each 50 ms slot. The
 * real engine creates the records and the real sender consumes every block.
 * The driver takes 8 ms per block through a burst of 18–20 block AUs, then
 * the picture size drops to four blocks and full cadence should return. */
static void check_encoded_backlog(struct aa_ring *in, struct aa_ring *out)
{
    assert(aa_ring_init(in, aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD),
                       boot, 42, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    struct r16_engine *engine = calloc(1, sizeof(*engine));
    assert(engine && !r16_engine_init(engine, in, out, boot, 42, r14_tables,
                                     r16_slate_au, sizeof(r16_slate_au), 1000 * MS));
    struct r18_transcode *worker;
    assert(!r18_transcode_create(&worker, "/worker"));
    engine->transcoder = worker;
    expect(out, R16_SOURCE_SLATE, 0);
    assert(aa_ring_begin(in, 1, 1000) == AA_RING_OK);
    run(engine, 1000 * MS);
#if AID_VIDEO_800X480
    assert(worker->output_room == R16_OUTPUT_MAX_AUS);
#else
    struct aa_perm_stream stream = {.generation = R16_ENGINE_GENERATION, .owner = 43};
    struct deadline_tx tx = {.result = 1};
    const struct aa_perm_stream_io io = {
        .permit = tx_permit, .tx = tx_deadline, .context = &tx, .current_ms = tx_ms,
        .current_ns = tx_ns
    };
    unsigned skipped = 0, maximum = 0, at_steady = 0;
    for (unsigned now = 1000; now < 7200; now += 2) {
        if (now == 6000) at_steady = stream.aa_frames;
        if (now < 7000 && now % 50u == 0) {
            run(engine, now * MS);
            if (worker->output_room) {
                unsigned blocks = now < 5000 ? (now % 100 ? 18u : 20u) : 4u;
                worker->encoded = 1;
                worker->au.generation = 1;
                worker->au.captured_ns = (now - 15u) * MS;
                worker->au.scheduled_ns = now * MS;
                worker->au.size = (blocks - 1u) * 6072u + 100u;
                worker->au.idr = 1;
                memcpy(worker->au.data, max_au, worker->au.size);
                worker->au.data[worker->au.size - 1] = 0x80;
                run(engine, now * MS);
                assert(!worker->encoded && !engine->first_fail_stage);
            } else {
                ++skipped;
            }
            struct aa_ring_snapshot snapshot;
            assert(aa_ring_snapshot(out, &snapshot) == AA_RING_OK);
            if (snapshot.available > maximum) maximum = snapshot.available;
        }
        if (now % 8u == 0) {
            enum aa_perm_stream_result step = step_deadline(&stream, in, out, &io, now);
            if (step == AA_PERM_STREAM_EXPIRED)
                fprintf(stderr, "expired at %u ms, depth=%u, completed=%u, blocks left=%u\n",
                        now, maximum, stream.aa_frames, stream.pts_fault.blocks);
            assert(step == AA_PERM_STREAM_WAIT || step == AA_PERM_STREAM_PROGRESS);
        }
    }
    assert(maximum >= 3 && maximum <= 16 && skipped && stream.aa_frames == engine->published_phone &&
           stream.aa_frames + skipped == 120 && stream.aa_frames - at_steady == 20 &&
           !stream.discarded && !stream.slate_frames && !tx.discontinuities);
    printf("PASS large AU burst: max depth %u, accepted %u, skipped before encode %u, restored 20 FPS\n",
           maximum, stream.aa_frames, skipped);
#endif
    r18_transcode_close(worker);
    free(engine);
}

static void check_idr_request_binding(struct aa_ring *out)
{
    const uint32_t generation = R16_ENGINE_GENERATION;
    const uint64_t requested = UINT64_C(0x45678912abcdef01);
    uint32_t phone = 0;
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(!aa_ring_recovery_read(out, &phone));
    assert(aa_ring_request_recovery(out, generation, 1, requested) == AA_RING_STALE);
    assert(aa_ring_begin(out, generation, 1000) == AA_RING_OK);
    assert(aa_ring_request_recovery(out, generation, 1, requested) == AA_RING_OK);
    assert(aa_ring_recovery_read(out, &phone) == requested && phone == 1);
    assert(aa_ring_request_recovery(out, generation + 1, 2, requested + 1) == AA_RING_STALE);
    assert(aa_ring_recovery_read(out, &phone) == requested && phone == 1);
    assert(aa_ring_revoke(out, generation, AA_RING_REASON_STOP, 1001) == AA_RING_OK);
    assert(!aa_ring_recovery_read(out, &phone));
    assert(aa_ring_begin(out, generation + 1, 1002) == AA_RING_OK);
    assert(!aa_ring_recovery_read(out, &phone));
    assert(aa_ring_request_recovery(out, generation + 1, 2, requested + 1) == AA_RING_OK);
    assert(aa_ring_recovery_read(out, &phone) == requested + 1 && phone == 2);
    puts("PASS IDR request timestamp and phone bind to current active output generation");
}

static void check_aa_frame_timing(struct aa_ring *out)
{
    const unsigned generation = R16_ENGINE_GENERATION;
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_begin(out, generation, 1000) == AA_RING_OK);
    uint8_t wire[R16_PES_HEADER + AA_PERM_BLOCK_BYTES];
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au),
                             1, 1, 1000 * MS, 90000u, R16_FLAG_IDR);
    struct aa_perm_stream stream = {.prepared = {.active = 1}};
    assert(aa_ring_peek(out, &stream.record) == AA_RING_OK);
    assert(aa_perm_pes_info(&stream.record, &stream.pes));
    assert(stream.pes.au_bytes == sizeof(r16_slate_au));

    struct aa_perm_aa_timing timing = {0};
    assert(!aa_perm_aa_timing_accept(&timing, &stream, 0, 1000 * MS, 1, 1));
    assert(!aa_perm_aa_timing_accept(&timing, &stream, 1, 0, 1, 1));
    stream.prepared.clock_only = 1;
    assert(!aa_perm_aa_timing_accept(&timing, &stream, 1, 1000 * MS, 1, 1));
    stream.prepared.clock_only = 0;
    stream.pes.type = R16_SOURCE_SLATE;
    assert(!aa_perm_aa_timing_accept(&timing, &stream, 1, 1000 * MS, 1, 1));
    stream.pes.type = R16_SOURCE_AA;
    stream.pes.ts.size *= 2;
    assert(!aa_perm_aa_timing_accept(&timing, &stream, 1, 1000 * MS, 1, 1));
    stream.pes.ts.size /= 2;
    assert(aa_perm_aa_timing_accept(&timing, &stream, 1, 1000 * MS, 1, 1));
    assert(!aa_perm_aa_timing_accept(&timing, &stream, 1, 1050 * MS, 1, 1));

    assert(!aa_perm_aa_pause_due(&timing, 1, 1, 1, 1074));
    assert(aa_perm_aa_pause_due(&timing, 1, 1, 1, 1075));
    aa_perm_aa_timing_pause(&timing, 1075, 0, AA_PERM_AA_DRIVER_READY);
    assert(!aa_perm_aa_pause_due(&timing, 1, 1, 1, 1094));
    assert(!aa_perm_aa_pause_due(&timing, 2, 1, 1, 1095));
    assert(aa_perm_aa_pause_due(&timing, 1, 1, 1, 1095));
    aa_perm_aa_timing_pause(&timing, 1095, 3, AA_PERM_AA_TX_PENDING | AA_PERM_AA_TX_BUSY);
    aa_perm_aa_timing_pause(&timing, 1115, UINT32_MAX, AA_PERM_AA_VIEW_PLAYING);

    stream.pes.captured_ns += 500 * MS;
    assert(aa_perm_aa_timing_accept(&timing, &stream, 1, 1500 * MS, 1, 1));
    assert(timing.gaps.count == 1 && timing.gaps.max == 500 && timing.au_bytes.count == 2);
    assert(timing.worst_pause.samples == 3 && timing.worst_pause.empty == 1 &&
           timing.worst_pause.unavailable == 1 && timing.worst_pause.max_depth == 3 &&
           timing.worst_pause.pending == 1 && timing.worst_pause.busy == 1 &&
           timing.worst_pause.driver_unready == 2 && timing.worst_pause.view_not_playing == 2);
    assert(!timing.pause.samples);

    for (unsigned i = 1; i <= 20; ++i) {
        stream.pes.captured_ns += 50 * MS;
        assert(aa_perm_aa_timing_accept(&timing, &stream, 1, (1500 + 50 * i) * MS, 1, 1));
    }
    uint32_t gap_p95, au_p95;
    aa_perm_aa_timing_p95(&timing, &gap_p95, &au_p95);
    assert(gap_p95 == 50 && au_p95 == sizeof(r16_slate_au));
    assert(timing.recent_count == AA_PERM_AA_FRAME_SAMPLES);
    assert(timing.recent[(timing.recent_next + AA_PERM_AA_FRAME_SAMPLES - 1) %
                         AA_PERM_AA_FRAME_SAMPLES].accepted_ms == 2500);
    stream.pes.captured_ns += 1000 * MS;
    assert(aa_perm_aa_timing_accept(&timing, &stream, 1, 3500 * MS, 2, 1));
    assert(timing.gaps.count == 21 && timing.gaps.max == 500);
    puts("PASS debug AA timing counts only final successful unique frames, measures gap/size and samples pause");
}

static int tx_carplay_view(void *context, const void *data, unsigned short bytes)
{
    unsigned *calls = context;
    const uint8_t *ts = data;
    assert(bytes == AA_PERM_BLOCK_BYTES);
    if (*calls < 2) {
        const unsigned pids[] = {4096u, 0u, 16u, 17u};
        for (unsigned i = 0; i < sizeof(pids) / sizeof(pids[0]); ++i) {
            const uint8_t *packet = ts + i * R16_TS_PACKET_BYTES;
            assert(ts_pid(packet) == pids[i] && (packet[5] & 0x80u));
        }
    }
    ++*calls;
    return 1;
}

static void check_carplay_view_resume(struct aa_ring *in, struct aa_ring *out,
                                      uint8_t *pes, size_t pes_bytes)
{
    const uint32_t generation = R16_ENGINE_GENERATION;
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_begin(out, generation, 1000) == AA_RING_OK);
    unsigned calls = 0;
    const struct aa_perm_stream_io io = {
        .permit = tx_permit, .tx = tx_carplay_view, .context = &calls,
        .current_ms = tx_ms, .current_ns = tx_ns
    };
    struct aa_perm_stream waiting = {0};
    tx_now = 1000;
    assert(aa_perm_stream_carplay_resume(&waiting, 43, generation, tx_ns(NULL)));
    assert(step_deadline(&waiting, in, out, &io, 999 + AA_PERM_VIEW_WAIT_MS) == AA_PERM_STREAM_WAIT);
    assert(step_deadline(&waiting, in, out, &io, 1000 + AA_PERM_VIEW_WAIT_MS) ==
           AA_PERM_STREAM_VIEW_FALLBACK);
    assert(!calls);

    /* Reuse the valid 44-block IDR/PES from the engine fixture. */
    struct aa_perm_stream stream = {.owner = 43, .generation = generation};
    assert(aa_perm_stream_enable_carplay(&stream, generation));
    r16_put32(pes + 4, R16_SOURCE_CARPLAY);
    r16_put32(pes + 8, generation);
    r16_put64(pes + 16, 3100 * MS);
    assert(aa_ring_publish(out, AA_RING_DATA, generation, pes, pes_bytes) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 3100) == AA_PERM_STREAM_PROGRESS);
    assert(calls == 1 && stream.submitted && !stream.have_pts && !stream.offset);
    uint64_t base = stream.clock_base_ns;

    tx_now = 3102;
    assert(aa_perm_stream_carplay_resume(&stream, 43, generation, tx_ns(NULL)));
    assert(step_deadline(&stream, in, out, &io, 3103) == AA_PERM_STREAM_PROGRESS);
    assert(calls == 1 && stream.discarded == 1);
    r16_put64(pes + 16, 3104 * MS);
    assert(aa_ring_publish(out, AA_RING_DATA, generation, pes, pes_bytes) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 3104) == AA_PERM_STREAM_PROGRESS);
    assert(calls == 2 && !stream.offset);
    assert(step_deadline(&stream, in, out, &io, 3106) == AA_PERM_STREAM_PROGRESS);
    assert(calls == 3 && stream.offset == AA_PERM_BLOCK_BYTES);

    assert(aa_ring_revoke(out, generation, AA_RING_REASON_STOP, 3106) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 3108) == AA_PERM_STREAM_STOP);
    /* The controller grants finishing the single borrowed head on normal STOP. */
    stream.finish_carplay = 1;
    ++stream.record.ticket;
    assert(step_deadline(&stream, in, out, &io, 3109) == AA_PERM_STREAM_STOP);
    --stream.record.ticket;
    assert(calls == 3 && stream.offset == AA_PERM_BLOCK_BYTES);
    for (unsigned i = 1; i < R31_BLOCKS; ++i)
        assert(step_deadline(&stream, in, out, &io, 3110 + 2 * i) == AA_PERM_STREAM_PROGRESS);
    assert(calls == R31_BLOCKS + 2 && stream.clock_base_ns == base && !stream.offset &&
           !stream.carplay_view_after_ns && !stream.finish_carplay && stream.carplay_frames == 1 &&
           !stream.slate_frames);
    assert(step_deadline(&stream, in, out, &io, 3400) == AA_PERM_STREAM_STOP);
    puts("PASS CarPlay marker-only return, bounded IDR wait and exact committed STOP tail");
}

static void check_pes_deadline_idr_recovery(struct aa_ring *in, struct aa_ring *out)
{
    const unsigned generation = R16_ENGINE_GENERATION;
    assert(aa_ring_init(in, aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD),
                       boot, 42, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_begin(in, 1, 1000) == AA_RING_OK);
    assert(aa_ring_begin(out, generation, 1000) == AA_RING_OK);

    static uint8_t wire[R16_PES_HEADER + 17u * AA_PERM_BLOCK_BYTES];
    static uint8_t large_p[100000];
    const uint8_t dependent[] = {0, 0, 1, 0x41, 0x80};
    memset(large_p, 0xff, sizeof(large_p));
    memcpy(large_p, dependent, sizeof(dependent));
    struct aa_perm_stream stream = {.generation = generation, .owner = 43};
    struct deadline_tx tx = {.result = 1};
    const struct aa_perm_stream_io io = {
        .permit = tx_permit, .tx = tx_deadline, .context = &tx, .current_ms = tx_ms,
        .current_ns = tx_ns
    };
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             1, 1000 * MS, 90000u, R16_FLAG_IDR);
    assert(step_deadline(&stream, in, out, &io, 1000) == AA_PERM_STREAM_PROGRESS);
    assert(stream.aa_frames == 1 && stream.last_phone_generation == 1);
    publish_recovery_fixture(out, wire, sizeof(wire), large_p, sizeof(large_p), 17,
                             1, 1100 * MS, 99000u, 0);
    for (unsigned i = 0; i < 16; ++i)
        assert(step_deadline(&stream, in, out, &io, 1100 + i * 46u) == AA_PERM_STREAM_PROGRESS);
    assert(stream.offset == 16u * AA_PERM_BLOCK_BYTES && tx.calls == 17);
    assert(step_deadline(&stream, in, out, &io, 1912) == AA_PERM_STREAM_EXPIRED);
    assert(stream.pts_fault.total == 17 && stream.pts_fault.blocks == 1 &&
           stream.pts_fault.needed90 == 40u * 90u &&
           stream.pts_fault.pts90 - stream.pts_fault.pcr90 == 28u * 90u);

    const uint64_t request_ns = tx_ns(NULL), base = stream.clock_base_ns;
    assert(aa_ring_connection_publish(in, 7) == AA_RING_OK);
    assert(aa_perm_stream_recover_idr(&stream, out, (struct aa_perm_phone){42, 1, 7}, request_ns));
    assert(!stream.offset && stream.aa_frames == 1 && stream.last_phone_generation == 1);
    struct aa_ring_record head;
    assert(aa_ring_peek(out, &head) == AA_RING_EMPTY);
    const unsigned clock_blocks = stream.clock_blocks;
    assert(step_deadline(&stream, in, out, &io, 1913) == AA_PERM_STREAM_PROGRESS);
    assert(stream.clock_blocks == clock_blocks + 1 && tx.discontinuities == 0);
    assert(stream.prepared.phone_generation == 1 && stream.prepared.phone_pid == 42 &&
           stream.prepared.phone_binding == 7 && stream.prepared.recovery_started_ns == request_ns);
    const struct aa_perm_tx_fence fence = {.recovery_started_ns = stream.prepared.recovery_started_ns};
    assert(aa_perm_tx_deadline_status(&fence, request_ns + 499 * MS) == 0);
    assert(aa_perm_tx_deadline_status(&fence, request_ns + 500 * MS) == AA_PERM_TX_RECOVERY_EXPIRED);

    /* Pending residues and independent pictures that predate the request
     * cannot bridge a broken encoder reference chain. */
    publish_recovery_fixture(out, wire, sizeof(wire), dependent, sizeof(dependent), 1,
                             1, 1920 * MS, 172800u, 0);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             1, 1921 * MS, 172890u, R16_FLAG_IDR);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             1, request_ns - 1, 172980u, R16_FLAG_IDR | R16_FLAG_RECOVERY);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             2, 1922 * MS, 172980u, R16_FLAG_IDR | R16_FLAG_RECOVERY);
    for (unsigned i = 0; i < 4; ++i)
        assert(step_deadline(&stream, in, out, &io, 1925 + i) == AA_PERM_STREAM_PROGRESS);
    assert(aa_ring_peek(out, &head) == AA_RING_EMPTY && stream.aa_frames == 1 &&
           tx.discontinuities == 0);

    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             1, 1930 * MS, 173700u, R16_FLAG_IDR | R16_FLAG_RECOVERY);
    const unsigned before_candidate = tx.calls;
    assert(step_deadline(&stream, in, out, &io, 1929) == AA_PERM_STREAM_WAIT);
    assert(tx.calls == before_candidate); /* Future capture cannot open the recovery boundary. */
    for (unsigned now = 1930; stream.aa_frames < 2 && now < 2130; now += 6)
        assert(step_deadline(&stream, in, out, &io, now) != AA_PERM_STREAM_ERROR);
    struct aa_ring_snapshot live;
    assert(aa_ring_snapshot(in, &live) == AA_RING_OK && live.state == AA_RING_ACTIVE &&
           live.generation == 1);
    assert(stream.aa_frames == 2 && stream.slate_frames == 0 && stream.aa_runs == 1 &&
           tx.discontinuities == 1 && stream.generation == generation && stream.owner == 43 &&
           stream.last_phone_generation == 1 && stream.clock_base_ns == base &&
           aa_ring_peek(out, &head) == AA_RING_EMPTY);

    publish_recovery_fixture(out, wire, sizeof(wire), dependent, sizeof(dependent), 1,
                             1, 2000 * MS, 178200u, 0);
    assert(step_deadline(&stream, in, out, &io, 2200) == AA_PERM_STREAM_PROGRESS);
    assert(stream.aa_frames == 3 && stream.slate_frames == 0 && tx.discontinuities == 1);
    puts("PASS last block of 17 expires at 28 ms, fresh IDR restores same phone and MOST without slate");

    /* A >1 s presentation gap restarts the sender's phase even when
     * the first AU after the idle interval is a dependent picture. */
    const uint64_t before_gap = stream.tx_pts90;
    assert(step_deadline(&stream, in, out, &io, 3000) == AA_PERM_STREAM_PROGRESS);
    publish_recovery_fixture(out, wire, sizeof(wire), dependent, sizeof(dependent), 1,
                             1, 3300 * MS, 178200u + 22u * 4500u, 0);
    assert(step_deadline(&stream, in, out, &io, 3300) == AA_PERM_STREAM_PROGRESS);
    assert(stream.aa_frames == 4 && stream.slate_frames == 0 && stream.aa_runs == 1 &&
           stream.last_phone_generation == 1 && tx.discontinuities == 1 &&
           stream.tx_pts90 > before_gap && stream.tx_pts90 - tx.pcr / 300u == 840u * 90u);
    puts("PASS sender reanchors after >1 s without changing generation or requiring an IDR");
}

struct view_tx {
    struct deadline_tx sent;
    struct aa_perm_page control;
    struct aa_perm_stream *stream;
    const struct aa_ring *input, *output;
    uint32_t leg, view;
    int video_start;
};

static enum aa_perm_gate view_permit(void *context, uint32_t generation)
{
    const struct view_tx *tx = context;
    assert(generation == R16_ENGINE_GENERATION);
    return aa_perm_may_tx(&tx->control, boot, 11, 12, tx->leg, tx->view, tx_ms);
}

static struct aa_perm_tx_fence view_fence(const struct view_tx *tx)
{
    const struct aa_perm_stream *stream = tx->stream;
    const struct aa_perm_prepared *prepared = &stream->prepared;
    return (struct aa_perm_tx_fence){
        .control = &tx->control, .boot = boot, .parent = 11, .child = 12,
        .output = tx->output, .output_pid = stream->owner, .output_generation = stream->generation,
        .input = tx->input, .phone_pid = prepared->phone_pid,
        .phone_generation = prepared->phone_generation, .phone_binding = prepared->phone_binding,
        .entry_deadline_ns = prepared->entry_deadline_ns, .view_started_ns = prepared->view_started_ns
    };
}

static int view_tx_block(void *context, const void *data, unsigned short bytes)
{
    struct view_tx *tx = context;
    const struct aa_perm_stream *stream = tx->stream;
    const struct aa_perm_prepared *prepared = &stream->prepared;
    if (stream->view.after_ns) {
        const struct aa_perm_tx_fence fence = view_fence(tx);
        assert(fence.phone_pid == 42 && fence.phone_generation && fence.phone_binding == 7);
        assert(aa_perm_tx_entry_allowed(&fence, tx->leg, tx->view, tx_ms));
        assert(!aa_perm_tx_entry_allowed(&fence, tx->leg, tx->view - 1u, tx_ms));
        struct aa_perm_tx_fence foreign = fence;
        ++foreign.phone_binding;
        assert(!aa_perm_tx_entry_allowed(&foreign, tx->leg, tx->view, tx_ms));
        assert(aa_perm_tx_deadline_status(&fence, tx_ns(NULL)) == 0);
        if (tx->sent.result == AA_PERM_TX_COMPLETE_PENDING)
            return AA_PERM_TX_COMPLETE_PENDING;
        if (prepared->first) {
            const uint8_t *ts = data;
            const uint8_t *pat = ts + R16_TS_PACKET_BYTES;
            const uint8_t *pmt = pat + R16_TS_PACKET_BYTES;
            const uint8_t *video = pmt + R16_TS_PACKET_BYTES;
            assert(ts_pid(pat) == 0 && ts_pid(pmt) == 16 && ts_pid(video) == 17);
            assert((pat[3] & 15u) == stream->continuity[0]);
            assert((pmt[3] & 15u) == stream->continuity[1]);
            assert((video[3] & 15u) == stream->continuity[2]);
            assert((video[1] & 0x40u) && stream->pes.startup && stream->pes.startup_tables);
            ++tx->video_start;
        }
    }
    return tx_deadline(&tx->sent, data, bytes);
}

static void check_same_leg_view_resume(struct aa_ring *in, struct aa_ring *out, int observed_pause)
{
    const uint32_t generation = R16_ENGINE_GENERATION;
    assert(aa_ring_init(in, aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD),
                       boot, 42, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_connection_publish(in, 7) == AA_RING_OK);
    assert(aa_ring_begin(in, 1, 1000) == AA_RING_OK);
    assert(aa_ring_begin(out, generation, 1000) == AA_RING_OK);

    static uint8_t wire[R16_PES_HEADER + 17u * AA_PERM_BLOCK_BYTES];
    struct aa_perm_stream stream = {.generation = generation, .owner = 43};
    struct view_tx tx = {
        .sent = {.result = 1}, .leg = 1, .input = in, .output = out, .stream = &stream,
        .control = {.magic = AA_PERM_MAGIC, .version = AA_PERM_VERSION, .bytes = sizeof(tx.control),
                    .boot_lo = (uint32_t)boot, .parent_pid = 11, .child_pid = 12}
    };
    aa_perm_write(&tx.control.command, (struct aa_perm_value){tx.leg, AA_PERM_ROUTE, 1000, 0});
    aa_perm_write(&tx.control.reply, (struct aa_perm_value){tx.leg, AA_PERM_PLAYING, 1000, 0});
    const struct aa_perm_stream_io io = {
        .permit = view_permit, .tx = view_tx_block, .context = &tx, .current_ms = tx_ms,
        .current_ns = tx_ns
    };
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             1, 1000 * MS, 90000u, R16_FLAG_IDR);
    assert(step_deadline(&stream, in, out, &io, 1000) == AA_PERM_STREAM_PROGRESS);
    const uint64_t base = stream.clock_base_ns;
    const uint64_t previous_pts = stream.tx_pts90;
    const uint8_t pat_cc = stream.continuity[0], pmt_cc = stream.continuity[1];

    static uint8_t partial[100000];
    const uint8_t dependent[] = {0, 0, 1, 0x41, 0x80};
    memset(partial, 0xff, sizeof(partial));
    memcpy(partial, dependent, sizeof(dependent));
    publish_recovery_fixture(out, wire, sizeof(wire), partial, sizeof(partial), 17,
                             1, 1100 * MS, 99000u, 0);
    assert(step_deadline(&stream, in, out, &io, 1100) == AA_PERM_STREAM_PROGRESS);
    assert(stream.offset == AA_PERM_BLOCK_BYTES && tx.sent.calls == 2);
    struct aa_ring_snapshot output;
    struct aa_perm_value paused = {tx.leg, AA_PERM_PAUSED, 1100, 1};
    struct aa_perm_value playing = {tx.leg, AA_PERM_PLAYING, 16100, 1};
    aa_perm_write(&tx.control.reply, observed_pause ? paused : playing);
    tx_now = observed_pause ? paused.stamp_ms : playing.stamp_ms;
    assert(aa_ring_heartbeat(out, tx_now) == AA_RING_OK);
    assert(view_permit(&tx, generation) == AA_PERM_RETRY);
    aa_perm_stream_view_pause(&stream, (struct aa_perm_phone){42, 1, 7});
    assert(aa_ring_snapshot(out, &output) == AA_RING_OK);
    assert(aa_perm_stream_flush_view(&stream, out, output.available));
    assert(!stream.offset && stream.aa_frames == 1 && stream.slate_frames == 0);
    if (observed_pause) {
        assert(aa_ring_revoke(in, 1, AA_RING_REASON_STOP, 1101) == AA_RING_OK);
        assert(aa_ring_begin(in, 2, playing.stamp_ms) == AA_RING_OK);
        assert(aa_ring_snapshot(out, &output) == AA_RING_OK);
        assert(aa_perm_stream_flush_view(&stream, out, output.available));
    }
    tx_now = playing.stamp_ms;
    aa_perm_write(&tx.control.reply, playing);
    tx.view = playing.detail;
    assert(view_permit(&tx, generation) == AA_PERM_ALLOW);
    const uint64_t confirmed = tx_ns(NULL);
    assert(aa_perm_stream_view_playing(&stream, confirmed) == 1);
    uint32_t phone = observed_pause ? 2 : 1;
    aa_perm_stream_view_focus(&stream, out, phone, confirmed + 1);
    uint32_t requested_phone = 0;
    uint64_t request = aa_ring_recovery_read(out, &requested_phone);
    if (observed_pause) assert(!request);
    else assert(request == confirmed + 1 && requested_phone == phone);

    uint32_t flags = R16_FLAG_IDR | (observed_pause ? 0 : R16_FLAG_RECOVERY);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             0, 0, 1449090u, R16_FLAG_IDR);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             phone, confirmed, 1449100u, flags);
    publish_recovery_fixture(out, wire, sizeof(wire), dependent, sizeof(dependent), 1,
                             phone, 16103 * MS, 1449110u, 0);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             3, 16104 * MS, 1449120u, flags);
    if (!observed_pause)
        publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                                 phone, 16105 * MS, 1449130u, R16_FLAG_IDR);
    for (unsigned now = 16105; now < (observed_pause ? 16109u : 16110u); ++now)
        assert(step_deadline(&stream, in, out, &io, now) == AA_PERM_STREAM_PROGRESS);
    assert(tx.sent.calls == 2 && stream.discarded == (observed_pause ? 4u : 5u));

    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             phone, 16120 * MS, 1450800u, flags);
    struct aa_ring *foreign = allocate_aligned(64, aa_ring_size(4, 64));
    assert(foreign && aa_ring_init(foreign, aa_ring_size(4, 64), boot, 42, 4, 64, 16120) == AA_RING_OK);
    assert(aa_ring_connection_publish(foreign, 8) == AA_RING_OK);
    assert(aa_ring_begin(foreign, phone, 16120) == AA_RING_OK);
    assert(step_deadline(&stream, foreign, out, &io, 16120) == AA_PERM_STREAM_PROGRESS);
    assert(tx.sent.calls == 2);
    assert(aa_ring_init(foreign, aa_ring_size(4, 64), boot, 44, 4, 64, 16120) == AA_RING_OK);
    assert(aa_ring_connection_publish(foreign, 7) == AA_RING_OK);
    assert(aa_ring_begin(foreign, phone, 16120) == AA_RING_OK);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             phone, 16120 * MS, 1450800u, flags);
    assert(step_deadline(&stream, foreign, out, &io, 16120) == AA_PERM_STREAM_PROGRESS);
    assert(tx.sent.calls == 2);
    free(foreign);

    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             phone, 16121 * MS, 1450890u, flags);
    for (unsigned now = 16121; stream.aa_frames < 2 && now < 16321; now += 6)
        assert(step_deadline(&stream, in, out, &io, now) != AA_PERM_STREAM_ERROR);
    assert(stream.aa_frames == 2 && "same-leg view return must send the fresh IDR without slate");
    assert(stream.slate_frames == 0 && tx.sent.discontinuities == 1 && stream.clock_base_ns == base &&
           stream.tx_pts90 > previous_pts && stream.owner == 43 && stream.generation == generation &&
           stream.continuity[0] == ((pat_cc + 2u) & 15u) &&
           stream.continuity[1] == ((pmt_cc + 2u) & 15u) && tx.video_start == 1 && !stream.view.after_ns);
    publish_recovery_fixture(out, wire, sizeof(wire), dependent, sizeof(dependent), 1,
                             phone, 16180 * MS, 1456200u, 0);
    assert(step_deadline(&stream, in, out, &io, 16200) == AA_PERM_STREAM_PROGRESS);
    assert(stream.aa_frames == 3 && stream.slate_frames == 0 && tx.sent.discontinuities == 1);
    puts(observed_pause ? "PASS observed PAUSED, retired generation and first IDR from the replacement generation without slate" :
                          "PASS missed PAUSED, mid-PES flush, live phone request and fresh IDR without slate");

    /* The controller sees a near-deadline candidate. Delay the queued marker
     * or first PES until after the entry deadline, as the worker could. */
    aa_perm_stream_view_pause(&stream, (struct aa_perm_phone){42, phone, 7});
    assert(aa_ring_snapshot(out, &output) == AA_RING_OK);
    assert(aa_perm_stream_flush_view(&stream, out, output.available));
    tx.view = 2;
    tx_now = 16300;
    const uint64_t second_view = tx_ns(NULL);
    assert(aa_perm_stream_view_playing(&stream, second_view) == 1);
    aa_perm_stream_view_focus(&stream, out, phone, second_view + 1);
    unsigned ready_ms = observed_pause ? 18290u : 18299u;
    aa_perm_write(&tx.control.reply, (struct aa_perm_value){tx.leg, AA_PERM_PLAYING, ready_ms, tx.view});
    assert(step_deadline(&stream, in, out, &io, ready_ms) == AA_PERM_STREAM_WAIT);
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             phone, 18280 * MS, 1645200u, R16_FLAG_IDR | R16_FLAG_RECOVERY);
    if (observed_pause) {
        assert(step_deadline(&stream, in, out, &io, ready_ms) == AA_PERM_STREAM_PROGRESS);
        assert(tx.sent.discontinuities == 2 && !stream.offset);
    }
    const unsigned before_timeout = tx.sent.calls;
    const unsigned before_markers = tx.sent.discontinuities;
    const uint64_t previous_pcr = stream.last_pcr27;
    tx.sent.result = AA_PERM_TX_COMPLETE_PENDING;
    assert(step_deadline(&stream, in, out, &io, 18299) == AA_PERM_STREAM_WAIT);
    assert(stream.prepared.active && stream.prepared.first == observed_pause &&
           stream.prepared.clock_only == !observed_pause);
    struct aa_perm_tx_fence fence = view_fence(&tx);
    assert(fence.view_started_ns == second_view &&
           (observed_pause ? fence.entry_deadline_ns > tx_ns(NULL) : !fence.entry_deadline_ns));
    assert(aa_perm_stream_view_playing(&stream, tx_ns(NULL)) == 1 && stream.view.after_ns == second_view);
    assert(aa_perm_tx_deadline_status(&fence, tx_ns(NULL)) == 0);
    assert(aa_perm_tx_deadline_status(&fence, second_view - 1) == AA_PERM_TX_CLOCK_FAULT);
    struct aa_perm_tx_fence near_wrap = {.view_started_ns = UINT64_MAX - MS};
    assert(aa_perm_tx_deadline_status(&near_wrap, UINT64_MAX) == 0);
    for (tx_now = 18300; tx_now <= 18301; ++tx_now) {
        assert(aa_perm_tx_entry_allowed(&fence, tx.leg, tx.view, tx_ms));
        assert(aa_perm_tx_deadline_status(&fence, tx_ns(NULL)) == AA_PERM_TX_VIEW_EXPIRED);
    }
    assert(aa_perm_stream_complete(&stream, out, AA_PERM_TX_VIEW_EXPIRED, 18301, 0) ==
           AA_PERM_STREAM_VIEW_FALLBACK);
    assert(!stream.prepared.active && !stream.offset && stream.view.after_ns == second_view &&
           stream.last_pcr27 == previous_pcr && stream.aa_frames == 3 && tx.sent.calls == before_timeout);
    aa_perm_write(&tx.control.command, (struct aa_perm_value){tx.leg, AA_PERM_REVOKE, 18301, 0});
    assert(step_deadline(&stream, in, out, &io, 18301) == AA_PERM_STREAM_STOP);
    aa_perm_write(&tx.control.command, (struct aa_perm_value){tx.leg, AA_PERM_ROUTE, 18301, 0});
    assert(step_deadline(&stream, in, out, &io, 18301) == AA_PERM_STREAM_VIEW_FALLBACK);
    assert(tx.sent.calls == before_timeout);
    aa_perm_stream_view_pause(&stream, (struct aa_perm_phone){0});
    assert(aa_ring_snapshot(out, &output) == AA_RING_OK && output.available == 1u);
    assert(aa_perm_stream_flush_view(&stream, out, output.available));
    tx.sent.result = 1;
    publish_recovery_fixture(out, wire, sizeof(wire), r16_slate_au, sizeof(r16_slate_au), 1,
                             0, 0, 1647000u, R16_FLAG_IDR);
    assert(step_deadline(&stream, in, out, &io, 18331) == AA_PERM_STREAM_PROGRESS);
    assert(step_deadline(&stream, in, out, &io, 18337) == AA_PERM_STREAM_PROGRESS);
    assert(stream.slate_frames == 1 && stream.aa_frames == 3 && tx.sent.discontinuities == before_markers + 1u);
    assert(aa_ring_revoke(out, generation, AA_RING_REASON_STOP, 18338) == AA_RING_OK);
    assert(step_deadline(&stream, in, out, &io, 18378) == AA_PERM_STREAM_STOP &&
           stream.fault == AA_PERM_FAULT_OWNER);
    puts(observed_pause ? "PASS first PES queued +1999 ms, blocked at +2000/+2001 ms, then slate or STOP" :
                          "PASS marker queued +1999 ms, blocked at +2000/+2001 ms, then slate or STOP");
}

static void check_codec_recovery_request(struct aa_ring *in, struct aa_ring *out)
{
    const uint32_t generation = R16_ENGINE_GENERATION;
    assert(aa_ring_init(in, aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD),
                       boot, 42, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD, 1000) == AA_RING_OK);
    assert(aa_ring_init(out, aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD),
                       boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000) == AA_RING_OK);
    static struct r16_engine engine;
    struct r18_transcode *worker;
    assert(!r16_engine_init(&engine, in, out, boot, 42, r14_tables, r16_slate_au,
                            sizeof(r16_slate_au), 1000 * MS));
    assert(!r18_transcode_create(&worker, "/worker"));
    engine.transcoder = worker;
    expect(out, R16_SOURCE_SLATE, 0);
    begin(in, 1, 1100);
    add(in, 1, INPUT_DATA, 1100 * MS);
    run(&engine, 1100 * MS);
    expect(out, R16_SOURCE_AA, 1);

    /* A request bound to a different phone has no effect on a live decoder. */
    assert(aa_ring_request_recovery(out, generation, 2, 1120 * MS) == AA_RING_OK);
    run(&engine, 1120 * MS);
    assert(!worker->recovery_calls);
    assert(aa_ring_request_recovery(out, generation, 1, 1140 * MS) == AA_RING_OK);
    add(in, 1, INPUT_DATA, 1139 * MS);
    run(&engine, 1140 * MS);
    struct aa_ring_record record;
    assert(aa_ring_peek(out, &record) == AA_RING_EMPTY && worker->recovery_calls == 1);
    const uint32_t recovered = add(in, 1, INPUT_DATA, 1150 * MS);
    run(&engine, 1150 * MS);
    expect_receipt(in, 1, recovered, AA_RING_PROCESSED);
    assert(aa_ring_peek(out, &record) == AA_RING_OK);
    struct aa_perm_pes pes;
    assert(aa_perm_pes_info(&record, &pes) && pes.type == R16_SOURCE_AA &&
           pes.phone_generation == 1 && pes.flags == (R16_FLAG_IDR | R16_FLAG_RECOVERY) &&
           pes.captured_ns == 1150 * MS && record.generation == generation);
    assert(aa_ring_consume(out, &record) == AA_RING_OK);
    add(in, 1, INPUT_DATA, 1160 * MS);
    run(&engine, 1160 * MS);
    expect(out, R16_SOURCE_AA, 1);
    assert(worker->recovery_calls == 1 && worker->generation == 1 && engine.live);
    assert(!r16_engine_stop(&engine, AA_RING_REASON_SHUTDOWN, 1170 * MS));
    r18_transcode_close(worker);
    puts("PASS codec forwards only current phone request and tags one fresh IDR without slate");
}

static void check_slate_cadence(struct r16_engine *s, struct aa_ring *in, struct aa_ring *out,
                                const char *path)
{
    assert(!r16_engine_init(s, in, out, boot, 42, r14_tables, r16_slate_au,
                            sizeof(r16_slate_au), 1000 * MS));
    FILE *f = fopen(path, "wb");
    assert(f);
    uint64_t previous_pts = 0;
    for (unsigned i = 0; i < 4; ++i) {
        struct aa_ring_record record;
        if (i) {
            uint64_t due = (1000u + 500u * i) * MS;
            assert(r16_engine_step(s, due - MS) == 0);
            assert(aa_ring_peek(out, &record) == AA_RING_EMPTY);
            assert(r16_engine_step(s, due) == 1);
        }
        assert(aa_ring_peek(out, &record) == AA_RING_OK);
        struct aa_perm_pes pes;
        assert(aa_perm_pes_info(&record, &pes) && pes.type == R16_SOURCE_SLATE &&
               !pes.phone_generation && pes.flags == R16_FLAG_IDR);
        if (i)
            assert(s->last_pts - previous_pts == 45000);
        previous_pts = s->last_pts;
        assert(pes.ts.size == R16_TS_BLOCK_BYTES);
        assert(fwrite(pes.ts.data, 1, pes.ts.size, f) == pes.ts.size);
        assert(aa_ring_consume(out, &record) == AA_RING_OK);
    }
    assert(!fclose(f));
    assert(s->published_slate == 4);
}

int main(int argc, char **argv)
{
    assert(argc == 4);
    /* A real slate picture followed by an Annex B filler NAL reaches the exact
     * transport limit without a phone capture or an encoder dependency. */
    static const uint8_t filler[] = {0, 0, 1, 0x0c};
    const size_t filler_offset = sizeof(r16_slate_au);
    const size_t padding_offset = filler_offset + sizeof(filler);
    assert(padding_offset < sizeof(max_au));
    memcpy(max_au, r16_slate_au, filler_offset);
    memcpy(max_au + filler_offset, filler, sizeof(filler));
    memset(max_au + padding_offset, 0xff, sizeof(max_au) - padding_offset - 1);
    max_au[sizeof(max_au) - 1] = 0x80;
    FILE *f = fopen(argv[1], "wb");
    assert(f && fwrite(max_au, 1, sizeof(max_au), f) == sizeof(max_au) && !fclose(f));
    transport_path = argv[2];
    check_packet_and_reader_bounds();
    size_t size = aa_ring_size(AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD);
    size_t input_size = aa_ring_size(AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD);
    assert(AA_RING_INPUT_SLOTS == 64u && AA_RING_INPUT_PAYLOAD == 262184u && input_size == 16780992u);
    struct aa_ring *in = allocate_aligned(64, input_size), *out = allocate_aligned(64, size);
    struct aa_ring_snapshot snap;
    struct aa_ring_record head;
    static struct r16_engine s;
    struct r18_transcode *w;
    assert(in && out);
    assert(aa_ring_init(in, input_size, boot, 42, AA_RING_INPUT_SLOTS, AA_RING_INPUT_PAYLOAD, 1000)
           == AA_RING_OK);
    assert(aa_ring_init(out, size, boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000)
           == AA_RING_OK);
    assert(size == R31_MAPPING && aa_ring_validate(out, size, boot, 128, R31_SLOT) == AA_RING_OK);
    const size_t previous_size = aa_ring_size(AA_RING_OUTPUT_SLOTS, R29_SLOT);
    assert(previous_size == R29_MAPPING && aa_ring_validate(out, size, boot, 128, R29_SLOT) ==
           AA_RING_INVALID);
    struct aa_ring *previous = allocate_aligned(64, previous_size);
    assert(previous && aa_ring_init(previous, previous_size, boot, 43, 128, R29_SLOT, 1000) ==
           AA_RING_OK);
    assert(aa_ring_validate(previous, previous_size, boot, 128, R31_SLOT) == AA_RING_INVALID);
    free(previous);

    static uint8_t ts[R31_BLOCKS * R16_TS_BLOCK_BYTES];
    static uint8_t too_large[R31_MAX_AU + 1u];
    struct r16_ts_mux mux;
    assert(!r16_ts_init(&mux, r14_tables));
    size_t written = 777;
    assert(r16_ts_packetize(&mux, too_large, sizeof(too_large), 100800, ts, sizeof(ts), &written));
    assert(written == 777 && !mux.continuity[0] && !mux.continuity[2]);
    assert(r16_ts_packetize(&mux, max_au, sizeof(max_au), 100800, ts, sizeof(ts) - 1, &written));
    assert(written == 777 && !mux.continuity[0] && !mux.continuity[2]);
    check_slate_cadence(&s, in, out, argv[3]);
    assert(aa_ring_init(out, size, boot, 43, AA_RING_OUTPUT_SLOTS, AA_RING_OUTPUT_PAYLOAD, 1000)
           == AA_RING_OK);
    assert(!r16_engine_init(&s, in, out, boot, 42, r14_tables, r16_slate_au,
                            sizeof(r16_slate_au), 1000 * MS));
    assert(!r18_transcode_create(&w, "/worker"));
    s.transcoder = w;
    expect(out, R16_SOURCE_SLATE, 0);

    run(&s, 1600 * MS);
    expect(out, R16_SOURCE_SLATE, 0);
    begin(in, 1, 1700);
    uint32_t first = add(in, 1, INPUT_DATA, 1700 * MS);
    w->hold = 1;
    run(&s, 1700 * MS);
    assert(w->config_calls == 1 && w->submit_calls == 1 && s.input_pending && !s.live);
    run(&s, 2100 * MS);
    expect(out, R16_SOURCE_SLATE, 0);
    assert(aa_ring_snapshot(out, &snap) == AA_RING_OK && snap.heartbeat_ms == 2100);
    assert(aa_ring_peek(in, &head) == AA_RING_OK && head.ticket == first && w->submit_calls == 1);
    assert(aa_ring_completion_read(in, &(struct aa_ring_completion){0}) == AA_RING_EMPTY);

    w->hold = 0;
    run(&s, 2120 * MS);
    assert(s.live && s.published_phone == 1);
    expect_receipt(in, 1, first, AA_RING_PROCESSED);
    expect(out, R16_SOURCE_AA, 1);
    /* Send a second identical maximum PES through the actual sender.
     * Synthetic sender time starts after the rest of the engine fixture. */
    static uint8_t retransmit[R31_SLOT];
    assert(aa_ring_peek(out, &head) == AA_RING_EMPTY);
    struct aa_ring_record next;
    assert(aa_ring_peek(in, &next) == AA_RING_EMPTY);
    FILE *transport = fopen(transport_path, "rb");
    assert(transport && fread(retransmit + R16_PES_HEADER, 1, sizeof(retransmit) - R16_PES_HEADER,
                              transport) == sizeof(retransmit) - R16_PES_HEADER && !fclose(transport));
    memcpy(retransmit, "R16P", 4);
    r16_put32(retransmit + 4, R16_SOURCE_AA);
    r16_put32(retransmit + 8, 1);
    r16_put32(retransmit + 12, R16_ENGINE_GENERATION);
    r16_put64(retransmit + 16, 1700 * MS);
    r16_put64(retransmit + 24, s.last_pts);
    r16_put32(retransmit + 32, sizeof(retransmit) - R16_PES_HEADER);
    r16_put32(retransmit + 36, R16_FLAG_IDR | (R31_MAX_AU << R16_AU_BYTES_SHIFT));
    uint64_t first_pts = s.last_pts;
    add(in, 1, INPUT_DATA, 1740 * MS);
    uint32_t prior = add(in, 1, INPUT_DATA, 1780 * MS);
    run(&s, 2140 * MS);
    assert(s.last_pts == first_pts + 7200);
    expect_receipt(in, 1, prior, AA_RING_PROCESSED);
    expect(out, R16_SOURCE_AA, 1);
    expect(out, R16_SOURCE_AA, 1);

    assert(aa_ring_heartbeat(in, 4000) == AA_RING_OK);
    run(&s, 4000 * MS);
    assert(s.live && aa_ring_peek(out, &head) == AA_RING_EMPTY);

    w->hold = 1;
    uint32_t stopped = add(in, 1, INPUT_DATA, 4040 * MS);
    run(&s, 4040 * MS);
    assert(s.input_pending && s.pending_input.ticket == stopped);
    assert(aa_ring_revoke_async(in, 1) == AA_RING_OK);
    run(&s, 4050 * MS);
    expect(out, R16_SOURCE_SLATE, 0);
    assert(!s.live && !s.input_pending && w->generation == 0);
    assert(aa_ring_peek(in, &head) == AA_RING_EMPTY);
    expect_receipt(in, 1, prior, AA_RING_PROCESSED);
    assert(aa_ring_revoke(in, 1, AA_RING_REASON_STOP, 4050) == AA_RING_OK);

    begin(in, 2, 4100);
    uint32_t reconnect = add(in, 2, INPUT_DATA, 4100 * MS);
    w->hold = 0;
    run(&s, 4100 * MS);
    expect_receipt(in, 2, reconnect, AA_RING_PROCESSED);
    expect(out, R16_SOURCE_AA, 2);

    w->fault = 1;
    run(&s, 4200 * MS);
    expect(out, R16_SOURCE_SLATE, 0);
    assert(!s.live && s.first_fail_stage && !strcmp(s.first_fail_stage, "worker_discontinuity"));
    add(in, 2, INPUT_DATA, 4300 * MS);
    run(&s, 4300 * MS);
    expect(out, R16_SOURCE_AA, 2);

    w->reject = 1;
    uint32_t rejected = add(in, 2, INPUT_DATA, 4340 * MS);
    run(&s, 4340 * MS);
    expect_receipt(in, 2, rejected, AA_RING_REJECTED);
    expect(out, R16_SOURCE_SLATE, 0);
    assert(!s.live && !s.input_pending && aa_ring_peek(out, &head) == AA_RING_EMPTY);

    assert(aa_ring_revoke(in, 2, AA_RING_REASON_STOP, 4500) == AA_RING_OK);
    assert(aa_ring_begin(in, 3, 4500) == AA_RING_OK);
    r16_put32(retransmit + 8, 3);
    assert(aa_ring_publish(out, AA_RING_DATA, R16_ENGINE_GENERATION, retransmit,
                           sizeof(retransmit)) == AA_RING_OK);
    check_sender_clock_and_final_completion(in, out);
    assert(!r16_engine_stop(&s, AA_RING_REASON_SHUTDOWN, 5500 * MS));
    assert(aa_ring_snapshot(out, &snap) == AA_RING_OK && snap.state != AA_RING_ACTIVE);
    r18_transcode_close(w);
    check_boot_boundary_before_slate(in, out);
    check_pes_deadline_recovery(in, out, retransmit, sizeof(retransmit));
    check_pes_deadline_idr_recovery(in, out);
    check_same_leg_view_resume(in, out, 0);
    check_same_leg_view_resume(in, out, 1);
    check_idr_request_binding(out);
    check_aa_frame_timing(out);
    check_codec_recovery_request(in, out);
    check_encoded_backlog(in, out);
    check_carplay_view_resume(in, out, retransmit, sizeof(retransmit));
    free(in);
    assert(checked_phone);
    puts("PASS actual engine publishes intact 44-block H.264 PES in expanded ring");
    puts("PASS sender PES validation rejects oversize declaration and truncated max PES");
    puts("PASS mux rejects max+1 AU and short output before modifying mux state");
    puts("PASS codec output ring validates current shape and rejects R29 in both directions");
    free(out);
    puts("R20_ENGINE_PASS held-credit/heartbeat/slate/quiet/STOP/reconnect/rejection");
    return 0;
}
