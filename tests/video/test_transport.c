#define _POSIX_C_SOURCE 200809L
#include "bootstrap_data.h"
#include "r16_engine.h"
#include "r16_slate.h"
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
    int hold, reject, fault;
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
    w->au.size = sizeof(max_au);
    w->au.idr = 1;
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
    }
    assert(check.sent == R31_BLOCKS && stream.prepared.active);
    assert(check.first_pts - parse_pcr(stream.block) / 300u == 7290u);
    assert(aa_perm_stream_complete(&stream, out, 1, tx_now + 1) == AA_PERM_STREAM_PROGRESS);
    assert(aa_ring_peek(out, &head) == AA_RING_EMPTY && stream.aa_frames == 1);
    puts("PASS independent sender clock, DTS/PTS lead, 44 blocks over 759 ms with two stalls, 81 ms remaining, final TX fences consume");
}

int main(int argc, char **argv)
{
    assert(argc == 3);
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
    free(in);
    assert(checked_phone);
    puts("PASS actual engine publishes intact 44-block H.264 PES in expanded ring");
    puts("PASS sender PES validation rejects oversize declaration and truncated max PES");
    puts("PASS mux rejects max+1 AU and short output before modifying mux state");
    puts("PASS codec output ring validates current shape and rejects R29 in both directions");
    free(out);
    puts("R20_ENGINE_PASS held-credit/heartbeat/slate/quiet/STOP/reconnect/rejection");
}
