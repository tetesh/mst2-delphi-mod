#include "native_retirement.h"

#include <assert.h>
#include <stdio.h>

static struct arbiter a;
static struct arbiter_token ambient = {.epochs = {1, 2, 3, 4, 5}};

static struct arbiter_result fire(unsigned type, struct arbiter_token token,
                                  unsigned proof, uint32_t value)
{
    struct arbiter_event e = {type, token, proof, value, 0};
    return arbiter_step(&a, &e);
}

static void dispatch(struct arbiter_token operation)
{
    assert(fire(ARB_CS_TERMINAL, operation, ARB_ACTUAL_CS_RESULT, 0).actions == ARB_ROUTE_NATIVE_ACK);
    assert(!fire(ARB_NATIVE_DISPATCHED, operation, ARB_ACTUAL_NAV_DISPATCH_RETURN, 0).actions);
}

static struct native_retirement fixture(uint32_t writer_base, uint32_t most_base, uint32_t bytes)
{
    struct native_retirement record = {.nav_pid = 45, .most_pid = 76, .submissions_blocked = 1};
    struct native_sample *base = &record.before_first_write;
    struct native_sample *stop = &record.after_close;
    struct native_sample *done = &record.after_drain;
    struct native_writer_state writer = {0};

    arbiter_init(&a, ambient.epochs, 1);
    fire(ARB_ARM, ambient, ARB_ARM_PROOF, 0);
    base->stream = fire(ARB_NATIVE_OPEN, ambient, ARB_EXACT_NATIVE_SOURCE, 0).request;
    base->allocation = 27;
    fire(ARB_LOWER_OPEN, base->stream, ARB_CURRENT_ALLOCATION_TX_ALLOW, base->allocation);
    dispatch(base->stream);
    assert(a.phase == ARB_ACTIVE && a.owner == ARB_NATIVE);
    native_writer_init(&writer, record.nav_pid);
    writer.total_bytes = writer.closed_bytes = writer_base;
    assert(native_writer_open_begin(&writer));
    native_writer_open_end(&writer, 8);
    assert(native_writer_snapshot(&writer, &base->writer));
    base->reader = (struct most_drain_state){
        .magic = MU0867_DRAIN_MAGIC, .valid = 1, .pid = record.most_pid, .connection_live = 1,
        .connection_epoch = 14, .stage_valid = 1, .staged_bytes = most_base,
        .received_bytes = most_base, .fences = 5
    };
    *stop = *base;
    assert(native_writer_write_begin(&writer, 8, 1));
    native_writer_write_end(&writer, bytes, bytes + 188); /* short positive write */
    assert(native_writer_close_begin(&writer, 8, 1));
    native_writer_close_end(&writer, 0);
    assert(native_writer_snapshot(&writer, &stop->writer));
    assert(fire(ARB_NATIVE_CLOSE, ambient, ARB_EXACT_NATIVE_SOURCE, 0).actions & ARB_QUIESCE);

    *done = *stop;
    struct most_drain_state *d = &done->reader;
    d->request = d->ack = done->stream.lease;
    d->expected_epoch = d->connection_epoch;
    d->expected_known = 1;
    d->received_bytes = d->staged_bytes = d->expected_bytes = d->ack_bytes = most_base + bytes;
    d->fences++;
    return record;
}

static void test_retire(uint32_t writer_base, uint32_t most_base, uint32_t bytes)
{
    struct native_retirement record = fixture(writer_base, most_base, bytes);
    struct arbiter_result result = replay_native_retirement(&a, &record);
    assert(result.actions == ARB_REQUEST_CLOSE);
    assert(a.phase == ARB_CLOSING && a.accepted == bytes && a.drained && a.writer_closed);
    assert(result.request.lease == record.after_close.stream.lease);
    assert(result.request.seq != result.request.lease);
    dispatch(result.request);
    assert(a.phase == ARB_CLOSING);
    fire(ARB_LOWER_FREED, result.request, ARB_MATCHED_REMOVE_AND_TX_DENY, 27);
    assert(a.phase == ARB_FREE);
}

static void test_invalid(void)
{
    struct native_retirement clean = fixture(450, 231, 376);
    struct arbiter initial = a;
    unsigned cases = 0;
#define REJECT(change) do { \
    struct native_retirement bad = clean; \
    a = initial; \
    change; \
    assert(replay_native_retirement(&a, &bad).actions == ARB_QUARANTINE); \
    assert(a.phase == ARB_UNKNOWN && !a.drained && !a.writer_closed && !a.stopped); \
    ++cases; \
} while (0)
    REJECT(bad.submissions_blocked = 0);
    REJECT(bad.before_first_write.writer.total_bytes++);
    REJECT(bad.before_first_write.reader.remainder = 1);
    REJECT(bad.before_first_write.reader.ack = bad.after_drain.reader.ack);
    REJECT(bad.after_close.stream.epochs.boot++);
    REJECT(bad.after_close.stream.epochs.nav++);
    REJECT(bad.after_close.stream.seq++);
    REJECT(bad.after_close.stream.owner = ARB_AA);
    REJECT(bad.after_close.writer.generation++);
    REJECT(bad.after_close.writer.pid++);
    REJECT(bad.after_close.writer.seq++);
    REJECT(bad.after_close.writer.inflight = 1);
    REJECT(bad.after_close.writer.status = NATIVE_WRITER_CLOSING);
    REJECT(bad.after_close.writer.closed_bytes++);
    REJECT(bad.after_close.reader.received_bytes += 377);
    REJECT(bad.after_drain.writer.fault = NATIVE_WRITER_FAULT_ALIAS);
    REJECT(bad.after_drain.writer.seq += 2);
    REJECT(bad.after_drain.stream.lease++);
    REJECT(bad.after_drain.stream.epochs.most++);
    REJECT(bad.after_drain.allocation++);
    REJECT(bad.after_drain.reader.pid++);
    REJECT(bad.after_drain.reader.connection_epoch++);
    REJECT(bad.after_drain.reader.connection_live = 0);
    REJECT(bad.after_drain.reader.fault = 1);
    REJECT(bad.after_drain.reader.expected_epoch++);
    REJECT(bad.after_drain.reader.expected_known = 0);
    REJECT(bad.after_drain.reader.expected_bytes = 376);
    REJECT(bad.after_drain.reader.ack_bytes++);
    REJECT(bad.after_drain.reader.received_bytes++);
    REJECT(bad.after_drain.reader.staged_bytes++);
    REJECT(bad.after_drain.reader.stage_valid = 0);
    REJECT(bad.after_drain.reader.remainder = 1);
    REJECT(bad.after_drain.reader.request++);
    REJECT(bad.after_drain.reader.ack = 0);
    REJECT(bad.after_drain.reader.fences--);
    REJECT(bad.after_drain = bad.after_close);
#undef REJECT
    struct native_retirement partial = fixture(0, 0, 187);
    assert(replay_native_retirement(&a, &partial).actions == ARB_QUARANTINE);
    struct native_retirement large = fixture(0, 0, (UINT32_C(0x80000000) / 188u + 1u) * 188u);
    assert(replay_native_retirement(&a, &large).actions == ARB_QUARANTINE);
    printf("PASS %u missing, stale or conflicting records quarantined\n", cases + 2);
}

int main(void)
{
    test_retire(0, 0, 0);
    test_retire(450, 231, 376);
    test_retire(UINT32_MAX - 100, UINT32_MAX - 10, 376);
    puts("PASS Native retirement with independent cumulative totals, wrap and delayed lower release");
    test_invalid();
    return 0;
}
