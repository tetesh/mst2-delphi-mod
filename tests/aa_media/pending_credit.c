#include "r14_source_core.h"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BINDING = 42, SESSION = 77, OWNER = 19, PID = 9 };
static struct r14_source_core source;
static struct r14_focus_page page;
static int session;
static uint32_t now = 100;
static unsigned ack_calls, projected, native;
static int inline_frame, concurrent_stop, ack_error, native_result, reject_projection;
static int inline_return;

static int focus(int mode)
{
    if (mode == R14_PROJECTED) {
        ++projected;
        return !reject_projection;
    }
    assert(mode == R14_NATIVE);
    ++native;
    if (inline_return) {
        inline_return = 0;
        assert(r14_source_core_main_focus(&source, BINDING, R14_PROJECTED));
        r14_source_core_dispatch(&source, BINDING, now, focus);
        assert(native == 1); /* Never nest calls to the native setter. */
    }
    return native_result;
}

static void request(uint32_t generation, uint32_t command)
{
    const struct r14_focus_request req = {PID, generation, generation, ++now, command};
    r14_focus_write(&page, &req);
    r14_source_core_controller(&source, &page, OWNER, now);
}

static void drain(void)
{
    struct aa_ring_record record;
    while (aa_ring_peek(source.ring, &record) == AA_RING_OK)
        assert(aa_ring_consume(source.ring, &record) == AA_RING_OK);
}

static void begin(uint32_t generation, int new_session)
{
    assert(source.generation == generation);
    request(generation, R14_FOCUS);
    r14_source_core_dispatch(&source, BINDING, now, focus);
    session = new_session;
    assert(r14_source_core_event(&source, BINDING, SECONDARY_BEGIN, session, 0, 0, NULL, 0));
    drain();
}

static void setup(unsigned slots)
{
    const size_t size = aa_ring_size(slots, 64);
    source.boot = UINT64_C(0x1122334455667788);
    source.pid = PID;
    source.ring = aligned_alloc(64, (size + 63) & ~(size_t)63);
    assert(source.ring && aa_ring_init(source.ring, size, source.boot, PID, slots, 64, now) == AA_RING_OK);
    r14_focus_init(&page, source.boot, OWNER, 500);
    r14_source_core_tick(&source, now);
    assert(source.generation == 0);
    r14_source_core_setup(&source, BINDING, 0);
    r14_source_core_tick(&source, ++now);
    begin(1, SESSION);
}

static int frame_at(unsigned id, uint64_t mono)
{
    uint8_t bytes[] = {(uint8_t)id, (uint8_t)(id ^ 0xffu)};
    int ok = r14_source_core_event(&source, BINDING, SECONDARY_FRAME, session, id, mono,
                                   bytes, sizeof(bytes));
    memset(bytes, 0, sizeof(bytes));
    return ok;
}

static int frame(unsigned id)
{
    return frame_at(id, id + 100);
}

static void complete_at(unsigned id, unsigned status, uint64_t mono)
{
    struct aa_ring_record record;
    assert(aa_ring_peek(source.ring, &record) == AA_RING_OK);
    assert(record.size == 42 && record.data[24] == id && record.data[32] == (uint8_t)mono &&
           record.data[40] == id && record.data[41] == (id ^ 0xffu));
    assert((status ? aa_ring_consume_completed(source.ring, &record, status) :
                     aa_ring_consume(source.ring, &record)) == AA_RING_OK);
}

static void complete(unsigned id, unsigned status)
{
    complete_at(id, status, id + 100);
}

static void stop(uint32_t binding, int stopped_session)
{
    r14_source_core_event(&source, binding, SECONDARY_STOP, stopped_session, 0, 0, NULL, 0);
}

static void *stop_thread(void *arg)
{
    (void)arg;
    for (unsigned i = 0; i < 1000; ++i)
        stop(BINDING, session);
    return NULL;
}

static int ack(uint32_t binding, uint32_t gen, int ack_session)
{
    assert(binding == BINDING && ack_session == session &&
           r14_source_core_ack_owner(&source, binding, gen, ack_session));
    ++ack_calls;
    if (inline_frame) {
        assert(frame((unsigned)inline_frame));
        inline_frame = 0;
    }
    if (concurrent_stop) {
        pthread_t threads[2];
        for (unsigned i = 0; i < 2; ++i)
            assert(!pthread_create(&threads[i], NULL, stop_thread, NULL));
        for (unsigned i = 0; i < 2; ++i)
            assert(!pthread_join(threads[i], NULL));
        assert(!r14_source_core_ack_owner(&source, binding, gen, ack_session));
        r14_source_core_tick(&source, ++now);
        assert(!source.generation && source.credit_dispatching);
        return -5; /* Queue-boundary owner recheck rejects the ACK. */
    }
    return ack_error;
}

static void dispatch_ack(uint32_t binding)
{
    r14_source_core_ack(&source, binding, now, ack);
}

static unsigned rechecks, wake_case;
static uint32_t wake_clock(void) { return now; }
static int revalidate(uint32_t generation, uint32_t owner_epoch, uint32_t focus_epoch)
{
    assert(generation == 1 && owner_epoch == source.projection_owner_epoch && focus_epoch == 1);
    if (rechecks++)
        return 0;
    /* Already granted input can arrive, but no new credit can be issued. */
    assert(frame(2));
    complete(2, AA_RING_PROCESSED);
    dispatch_ack(BINDING);
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(!ack_calls && !native && projected == 1);
    if (wake_case == 1)
        request(1, R14_FOCUS);
    else if (wake_case == 2)
        request(1, R14_FOCUS_STOP);
    else if (wake_case == 3) {
        r14_focus_init(&page, source.boot, OWNER, 501);
        assert(!r14_source_core_verified_controller(&source, &page, OWNER, 500, ++now));
    } else if (wake_case == 4)
        stop(BINDING, session);
    else if (wake_case == 5)
        r14_source_core_controller(&source, &page, OWNER, ++now);
    else if (wake_case == 6)
        r14_source_core_lost(&source, BINDING);
    return 0;
}

static void wake_recheck(unsigned scenario)
{
    setup(8);
    wake_case = scenario;
    assert(frame(1));
    complete(1, AA_RING_PROCESSED);
    source.clock_ms = wake_clock;
    source.refresh_owner = revalidate;
    now += scenario == 5 ? R14_FOCUS_TTL_MS + 1u : OWNER_SAMPLE_TTL_MS + 1u;
    dispatch_ack(BINDING);
    assert(!ack_calls && !rechecks);
    r14_source_core_tick(&source, now);
    assert(rechecks == (scenario == 5 ? 0u : 1u));
    dispatch_ack(BINDING);
    if (scenario == 1) {
        assert(ack_calls == 1 && source.generation == 1 && !source.endings[0]);
        dispatch_ack(BINDING);
        assert(ack_calls == 2);
    } else {
        if (!scenario) {
            assert(source.generation == 1 && !source.endings[0] && !ack_calls);
            now += OWNER_REFRESH_GRACE_MS;
            r14_source_core_tick(&source, now);
            /* A valid reply can arrive after retirement and cannot restore it. */
            request(1, R14_FOCUS);
            dispatch_ack(BINDING);
        }
        unsigned code = source.endings[0] >> 24;
        assert(!ack_calls && !source.generation && code);
        if (!scenario) assert(code == R14_END_OWNER_STALE);
        if (scenario == 2) assert(code == R14_END_STOP);
        if (scenario == 3) assert(code == R14_END_OWNER_CHANGED);
        if (scenario == 4) assert(source.phone_stop);
        if (scenario == 5) assert(code == R14_END_EXPIRED);
        if (scenario == 6) assert(!source.setup_binding);
    }
}

static int observe_stop(uint32_t generation, uint32_t owner_epoch, uint32_t focus_epoch)
{
    assert(generation == 1 && owner_epoch == source.projection_owner_epoch && focus_epoch == 1);
    return 1;
}

static void wake_incoherent(int stop)
{
    setup(8);
    source.clock_ms = wake_clock;
    source.refresh_owner = stop ? observe_stop : revalidate;
    /* No earlier stale read. The observer stops after opening its seqlock
     * publication, leaving the last accepted FOCUS younger than its TTL. */
    now += OWNER_SAMPLE_TTL_MS + (stop ? 0u : OWNER_REFRESH_GRACE_MS) + 1u;
    assert(now - source.focus_sample < R14_FOCUS_TTL_MS);
    ++source.controller_sequence;
    r14_source_core_tick(&source, now);
    assert(!source.generation && source.endings[0] >> 24 == (stop ? R14_END_STOP : R14_END_OWNER_STALE));
    if (!stop)
        assert(source.stale_age_ms == OWNER_SAMPLE_TTL_MS + OWNER_REFRESH_GRACE_MS + 1u);
}

static int finish_admitted_ack(uint32_t binding, uint32_t generation, int ack_session)
{
    now += OWNER_SAMPLE_TTL_MS + 1u;
    return ack(binding, generation, ack_session);
}

static void wake_inflight_ack(void)
{
    setup(8);
    source.clock_ms = wake_clock;
    source.refresh_owner = revalidate;
    assert(frame(1) && frame(2));
    complete(1, AA_RING_PROCESSED);
    complete(2, AA_RING_PROCESSED);
    r14_source_core_ack(&source, BINDING, now, finish_admitted_ack);
    assert(ack_calls == 1 && source.credit_acks == 1 && r14_source_core_pending(&source, 1) == 1);
    dispatch_ack(BINDING);
    assert(ack_calls == 1 && r14_source_core_pending(&source, 1) == 1);
    request(1, R14_FOCUS);
    dispatch_ack(BINDING);
    assert(ack_calls == 2 && !r14_source_core_pending(&source, 1));
}

static void burst(unsigned depth)
{
    setup(8);
    for (unsigned i = 1; i <= depth; ++i)
        assert(frame(i) && "burst frames must be accepted before ACK");
    dispatch_ack(BINDING);
    assert(!ack_calls);
    for (unsigned i = 1; i <= depth; ++i)
        complete(i, AA_RING_PROCESSED);
    for (unsigned i = 1; i <= depth; ++i) {
        if (i == 1 && depth == 4)
            inline_frame = 5; /* Full FIFO can accept another frame during ACK. */
        dispatch_ack(BINDING);
        assert(ack_calls == i);
    }
    if (depth == 4) {
        dispatch_ack(BINDING);
        assert(ack_calls == 4);
        complete(5, AA_RING_PROCESSED);
        dispatch_ack(BINDING);
        assert(ack_calls == 5);
    }
    dispatch_ack(BINDING);
    assert(ack_calls == (depth == 4 ? 5 : depth) && source.credit_acks == ack_calls);
}

static void config_gaps(void)
{
    setup(8);
    const uint8_t config[] = {0, 0, 1, 0x67};
    for (unsigned i = 1; i <= 4; ++i) {
        assert(frame(i));
        assert(r14_source_core_event(&source, BINDING, SECONDARY_CONFIG, 0, 0, 0,
                                     config, sizeof(config)));
    }
    for (unsigned i = 1; i <= 4; ++i) {
        complete(i, AA_RING_PROCESSED);
        struct aa_ring_record record;
        assert(aa_ring_peek(source.ring, &record) == AA_RING_OK && record.size == 44 &&
               !memcmp(record.data + 40, config, sizeof(config)));
        assert(aa_ring_consume(source.ring, &record) == AA_RING_OK);
    }
    for (unsigned i = 1; i <= 4; ++i) {
        dispatch_ack(BINDING);
        assert(ack_calls == i);
    }
}

static void receipt(int reject)
{
    setup(8);
    assert(frame(1) && frame(2) && frame(3));
    complete(1, reject ? AA_RING_PROCESSED : 0);
    complete(2, reject ? AA_RING_REJECTED : AA_RING_PROCESSED);
    complete(3, AA_RING_PROCESSED);
    dispatch_ack(BINDING);
    dispatch_ack(BINDING);
    dispatch_ack(BINDING);
    if (reject)
        assert(ack_calls == 1 && source.credit_rejected == 1 && source.cancelled == 1);
    else
        assert(!ack_calls && !source.cancelled); /* Processed newer ticket proves nothing. */
}

static void repeated_rejection(void)
{
    setup(8);
    const unsigned delay[] = {0, 2000, 4000, 8000, 16000, 16000, 0, 2000};
    for (unsigned i = 0; i < sizeof(delay) / sizeof(*delay); ++i) {
        if (i == 6) {
            assert(frame(90));
            complete(90, AA_RING_PROCESSED);
            dispatch_ack(BINDING);
            assert(source.credit_acks == 1);
        }
        assert(frame(i + 1));
        complete(i + 1, AA_RING_REJECTED);
        dispatch_ack(BINDING);
        uint32_t failure_at = ++now;
        r14_source_core_tick(&source, now);
        assert(!source.generation && source.credit_rejected == i + 1);
        stop(BINDING, session);
        if (delay[i]) {
            now = failure_at + delay[i] - 1u;
            r14_source_core_tick(&source, now);
            assert(!source.generation && "Repeated codec failure must back off");
        }
        if (i == 7) {
            r14_source_core_setup(&source, BINDING + 1, 0);
            r14_source_core_tick(&source, now);
            assert(source.generation == i + 2 && "New receiver must not inherit a cooldown");
            return;
        }
        now = failure_at + delay[i];
        r14_source_core_tick(&source, now);
        assert(source.generation == i + 2);
        begin(i + 2, SESSION + (int)i + 1);
    }
}

static void overflow(unsigned slots, unsigned capacity)
{
    setup(slots);
    for (unsigned i = 1; i <= capacity; ++i)
        assert(frame(i));
    assert(!frame(capacity + 1));
    assert(source.cancelled == 1 && (capacity == 4 ? source.credit_overrun : source.full));
    dispatch_ack(BINDING);
    struct aa_ring_snapshot state;
    assert(!ack_calls && aa_ring_snapshot(source.ring, &state) == AA_RING_OK &&
           state.state == AA_RING_REVOKED && state.available == capacity);
}

static void lifecycle(void)
{
    setup(8);
    assert(frame(1));
    assert(!r14_source_core_event(&source, BINDING, SECONDARY_FRAME, session + 1, 1, 2,
                                  (const uint8_t *)"x", 1));
    complete(1, AA_RING_PROCESSED);
    dispatch_ack(BINDING + 1);
    assert(!ack_calls);
    request(1, R14_FOCUS_STOP);
    r14_source_core_tick(&source, ++now);
    assert(!source.generation);
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 1 && !source.release_queued);
    stop(BINDING + 1, session);
    stop(BINDING, session + 1);
    r14_source_core_tick(&source, ++now);
    assert(!source.generation && !source.phone_stop);
    stop(BINDING, session);
    r14_source_core_tick(&source, ++now);
    assert(source.generation == 2 && source.phone_stop == 1 && !source.projection_binding);
    begin(2, SESSION + 1);
    stop(BINDING, SESSION);
    assert(source.phone_stop == 1 && source.cancelled != 2);
    assert(frame(2));
    dispatch_ack(BINDING);
    assert(!ack_calls);
    complete(2, AA_RING_PROCESSED);
    dispatch_ack(BINDING);
    assert(ack_calls == 1 && projected == 2);
}

static int refresh_op;

/* A supervisor publication can complete while the reader samples time.
 * The old observation must neither expire a renewed grant nor mask STOP. */
static uint32_t clock_with_publication(void)
{
    if (refresh_op >= 0) {
        int op = refresh_op;
        refresh_op = -1;
        if (op == R14_FOCUS) now += 1000;
        request(1, (uint32_t)op);
    }
    return now;
}

static void focus_publication(int op)
{
    setup(8);
    source.clock_ms = clock_with_publication;
    refresh_op = op;
    r14_source_core_tick(&source, now);
    if (op == R14_FOCUS_STOP) {
        assert(!source.generation && "STOP published during clock read must be observed");
        return;
    }
    assert(source.generation == 1 && source.focus_sample == now && "renewal must replace stale sample");
    /* No further publication. An expired owner still revokes a fresh command. */
    now += 1001;
    r14_source_core_tick(&source, now);
    assert(!source.generation);
}

static void release_recovery(int queued)
{
    setup(8);
    native_result = queued;
    if (queued)
        r14_source_core_main_focus(&source, BINDING, R14_NATIVE);
    request(1, R14_FOCUS_STOP);
    r14_source_core_tick(&source, ++now);
    assert(!source.generation && source.projection_generation == 1);
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 1 && source.release_queued == (unsigned)queued);
    native_result = 1;
    for (unsigned i = 0; i < 10; ++i)
        r14_source_core_dispatch(&source, BINDING, ++now, focus);
    assert(native == 1);
    now += 1000;
    if (queued) {
        r14_source_core_main_focus(&source, BINDING + 1, R14_PROJECTED);
        r14_source_core_dispatch(&source, BINDING, now, focus);
        assert(native == 1 && "a queued release is not retried on time alone");
        assert(r14_source_core_main_focus(&source, BINDING, R14_PROJECTED));
    }
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 2 && source.release_queued && projected == 1);
    assert(!r14_source_core_main_focus(&source, BINDING, R14_PROJECTED));
    stop(BINDING, session + 1);
    stop(BINDING + 1, session);
    now += 1000;
    r14_source_core_tick(&source, now);
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 2 && !source.generation && !source.phone_stop);
    stop(BINDING, session);
    r14_source_core_tick(&source, ++now);
    assert(source.generation == 2 && source.phone_stop == 1);
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(projected == 1);
    begin(2, SESSION + 1);
    assert(projected == 2 && frame(3));
    r14_source_core_main_focus(&source, BINDING, R14_NATIVE);
    assert(r14_source_core_main_focus(&source, BINDING, R14_PROJECTED));
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 2 && projected == 2 && source.generation == 2);
}

static void release_overlap(int before_tick, int fail_repeat)
{
    setup(8);
    native_result = 1;
    r14_source_core_main_focus(&source, BINDING, R14_NATIVE);
    if (before_tick) {
        assert(!frame_at(1, 0) && source.generation == source.cancelled);
    } else {
        request(1, R14_FOCUS_STOP);
        r14_source_core_tick(&source, ++now);
        inline_return = 1;
    }
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 1 && source.release_queued);
    if (before_tick) {
        assert(r14_source_core_main_focus(&source, BINDING, R14_PROJECTED));
        r14_source_core_tick(&source, now);
    }
    assert(!source.generation && source.projection_generation == 1 && !source.phone_stop);
    now += 499;
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 1);
    native_result = !fail_repeat;
    r14_source_core_dispatch(&source, BINDING, ++now, focus);
    assert(native == 2);
    now += 500;
    native_result = 1;
    r14_source_core_dispatch(&source, BINDING, now, focus);
    assert(native == 2u + (unsigned)fail_repeat);
    r14_source_core_tick(&source, ++now);
    assert(!source.generation && !source.phone_stop && projected == 1);
    stop(BINDING, session);
    r14_source_core_tick(&source, ++now);
    assert(source.generation == 2 && source.phone_stop == 1);
}

static void release_limit(void)
{
    setup(8);
    request(1, R14_FOCUS_STOP);
    r14_source_core_tick(&source, ++now);
    for (unsigned i = 0; i < 10; ++i) {
        r14_source_core_dispatch(&source, BINDING, now, focus);
        now += 500;
    }
    assert(native == 3 && !source.release_queued && source.release_retries == 2);
    assert(source.endings[0] >> 24 == R14_END_STOP);
    assert(!source.generation && source.projection_generation == 1);
    stop(BINDING, SESSION);
    r14_source_core_tick(&source, ++now);
    assert(source.generation == 2);
}

static void failed_first_projection(void)
{
    size_t size = aa_ring_size(8, 64);
    source.boot = 123;
    source.pid = PID;
    source.ring = aligned_alloc(64, (size + 63) & ~(size_t)63);
    assert(source.ring && aa_ring_init(source.ring, size, source.boot, PID, 8, 64, now) == AA_RING_OK);
    r14_focus_init(&page, source.boot, OWNER, 500);
    r14_source_core_setup(&source, BINDING, 0);
    r14_source_core_tick(&source, ++now);
    request(1, R14_FOCUS);
    reject_projection = 1;
    r14_source_core_dispatch(&source, BINDING, now, focus);
    r14_source_core_tick(&source, ++now);
    assert(source.focus_failed == 1 && !source.generation && !source.projection_generation);
    native_result = 1;
    r14_source_core_dispatch(&source, BINDING, now, focus);
    r14_source_core_tick(&source, ++now);
    assert(source.generation == 2 && !source.phone_stop && !source.media_generation);
    reject_projection = 0;
    begin(2, SESSION);
    assert(projected == 2 && source.focuses == 1);
}

static void stop_race(void)
{
    setup(8);
    assert(frame(1) && frame(2));
    complete(1, AA_RING_PROCESSED);
    concurrent_stop = 1;
    dispatch_ack(BINDING);
    drain();
    r14_source_core_tick(&source, ++now);
    assert(source.generation == 2 && source.phone_stop == 1 && !source.credit_acks);
    begin(2, SESSION + 1);
    assert(frame(3));
    complete(3, AA_RING_PROCESSED);
    concurrent_stop = 0;
    dispatch_ack(BINDING);
    assert(source.credit_acks == 1 && ack_calls == 2);
}

static void failed_ack(void)
{
    setup(8);
    assert(frame(1) && frame(2));
    complete(1, AA_RING_PROCESSED);
    complete(2, AA_RING_PROCESSED);
    ack_error = -5;
    inline_frame = 3;
    dispatch_ack(BINDING);
    dispatch_ack(BINDING);
    assert(ack_calls == 1 && source.credit_acks == 0 && source.credit_failed == 1 &&
           (int32_t)source.credit_error == -5 && source.cancelled == 1);
}

static void input_gap_timing(void)
{
    struct r14_input_timing timing;
    setup(8);
    assert(frame_at(1, UINT64_C(1000000000)));
    assert(!r14_source_core_input_timing(&source, &timing));
    complete_at(1, AA_RING_PROCESSED, UINT64_C(1000000000));
    dispatch_ack(BINDING);

    r14_source_core_timing_epoch(&source, 11);
    assert(frame_at(2, UINT64_C(1120000000)));
    assert(!r14_source_core_input_timing(&source, &timing));
    assert(frame_at(3, UINT64_C(1320000000)));
    assert(r14_source_core_input_timing(&source, &timing));
    assert(timing.epoch == 11 && timing.generation == 1 && timing.gap.count == 1);
    assert(timing.gap.max_us == 200000 && timing.max_end_ms == 1320);
    assert(timing.max_start_used == 1 && timing.max_end_used == 1);
    assert(!timing.full_start && !timing.full_end);

    assert(frame_at(4, UINT64_C(1560000000)));
    assert(r14_source_core_input_timing(&source, &timing));
    assert(timing.gap.count == 2 && timing.gap.max_us == 240000 && timing.max_end_ms == 1560);
    assert(timing.max_start_used == 2 && timing.max_end_used == 2);
    assert(timing.full_start == 1 && timing.full_end == 1);
    uint32_t previous_max_ticket = timing.max_ticket;

    complete_at(2, AA_RING_PROCESSED, UINT64_C(1120000000));
    complete_at(3, AA_RING_PROCESSED, UINT64_C(1320000000));
    dispatch_ack(BINDING);
    dispatch_ack(BINDING);
    assert(frame_at(5, UINT64_C(13560000000)));
    assert(r14_source_core_input_timing(&source, &timing));
    assert(timing.gap.count == 3 && timing.gap.min_us == 200000 && timing.gap.max_us == 12000000);
    assert(timing.gap.total_us == UINT64_C(12440000));
    assert(timing.max_end_ms == 13560 && timing.max_ticket > previous_max_ticket);
    assert(timing.max_start_used == 3 && timing.max_end_used == 1);
    assert(timing.full_start == 2 && timing.full_end == 1);

    r14_source_core_timing_epoch(&source, 12);
    assert(!r14_source_core_input_timing(&source, &timing));
    assert(frame_at(6, UINT64_C(13600000000)));
    assert(!r14_source_core_input_timing(&source, &timing));
}

static void ring_abi(void)
{
    setup(8);
    size_t size = aa_ring_size(8, 64);
    assert(aa_ring_validate(source.ring, size, source.boot, 8, 64) == AA_RING_OK);
    /* Change the version word of this synthetic mapped header to v1. */
    const uint32_t previous = 1;
    memcpy((uint8_t *)source.ring + sizeof(uint32_t), &previous, sizeof(previous));
    assert(aa_ring_validate(source.ring, size, source.boot, 8, 64) == AA_RING_INVALID);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "burst2")) burst(2);
    else if (!strcmp(argv[1], "burst3")) burst(3);
    else if (!strcmp(argv[1], "burst4-inline")) burst(4);
    else if (!strcmp(argv[1], "config-gaps")) config_gaps();
    else if (!strcmp(argv[1], "wake-stale")) wake_recheck(0);
    else if (!strcmp(argv[1], "wake-renew")) wake_recheck(1);
    else if (!strcmp(argv[1], "wake-stop")) wake_recheck(2);
    else if (!strcmp(argv[1], "wake-wrong-start")) wake_recheck(3);
    else if (!strcmp(argv[1], "wake-phone-stop")) wake_recheck(4);
    else if (!strcmp(argv[1], "wake-expired")) wake_recheck(5);
    else if (!strcmp(argv[1], "wake-lost")) wake_recheck(6);
    else if (!strcmp(argv[1], "wake-incoherent")) wake_incoherent(0);
    else if (!strcmp(argv[1], "wake-incoherent-stop")) wake_incoherent(1);
    else if (!strcmp(argv[1], "wake-inflight-ack")) wake_inflight_ack();
    else if (!strcmp(argv[1], "rejected")) receipt(1);
    else if (!strcmp(argv[1], "repeat-rejected")) repeated_rejection();
    else if (!strcmp(argv[1], "wrong-ticket")) receipt(0);
    else if (!strcmp(argv[1], "failed-ack")) failed_ack();
    else if (!strcmp(argv[1], "credit-overflow")) overflow(8, 4);
    else if (!strcmp(argv[1], "ring-overflow")) overflow(2, 2);
    else if (!strcmp(argv[1], "lifecycle")) lifecycle();
    else if (!strcmp(argv[1], "focus-renew")) focus_publication(R14_FOCUS);
    else if (!strcmp(argv[1], "focus-stop")) focus_publication(R14_FOCUS_STOP);
    else if (!strcmp(argv[1], "release-retry")) release_recovery(0);
    else if (!strcmp(argv[1], "main-return")) release_recovery(1);
    else if (!strcmp(argv[1], "return-before-tick")) release_overlap(1, 0);
    else if (!strcmp(argv[1], "return-inline")) release_overlap(0, 0);
    else if (!strcmp(argv[1], "return-retry")) release_overlap(0, 1);
    else if (!strcmp(argv[1], "release-limit")) release_limit();
    else if (!strcmp(argv[1], "failed-projection")) failed_first_projection();
    else if (!strcmp(argv[1], "stop-race")) stop_race();
    else if (!strcmp(argv[1], "input-gap-timing")) input_gap_timing();
    else if (!strcmp(argv[1], "ring-abi")) ring_abi();
    else assert(!"unknown case");
    free(source.ring);
    printf("PENDING_CREDIT_PASS %s\n", argv[1]);
    return 0;
}
