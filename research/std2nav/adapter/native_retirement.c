#include "native_retirement.h"

static int matches(const struct arbiter *a, const struct native_retirement *record,
                   const struct native_sample *sample)
{
    const struct arbiter_token *t = &sample->stream;
    const struct native_writer_state *w = &sample->writer;
    const struct most_drain_state *d = &sample->reader;
    return a->lease && t->owner == ARB_NATIVE && t->operation == ARB_OPEN &&
           t->lease == a->lease && t->seq == a->lease &&
           t->epochs.boot == a->epochs.boot && t->epochs.nav == a->epochs.nav &&
           t->epochs.cs == a->epochs.cs && t->epochs.most == a->epochs.most &&
           t->epochs.aa == a->epochs.aa &&
           sample->allocation && sample->allocation == a->allocation &&
           w->magic == MU0867_NATIVE_WRITER_MAGIC && w->pid && w->pid == record->nav_pid &&
           w->seq && !(w->seq & 1u) && !w->fault && !w->inflight && w->generation &&
           w->generation == record->before_first_write.writer.generation &&
           w->fd >= 0 && w->fd == record->before_first_write.writer.fd &&
           d->magic == MU0867_DRAIN_MAGIC && d->pid && d->pid == record->most_pid &&
           d->valid == 1 && !d->fault && d->connection_live == 1 && d->connection_epoch &&
           d->connection_epoch == record->before_first_write.reader.connection_epoch;
}

static int complete(const struct arbiter *a, const struct native_retirement *record,
                    uint32_t accepted)
{
    const struct native_sample *base = &record->before_first_write;
    const struct native_sample *stop = &record->after_close;
    const struct native_sample *done = &record->after_drain;
    const struct most_drain_state *d = &done->reader;
    /* Writer and reader totals have independent histories. Convert once
     * from bounded lease bytes to the cumulative Most target, modulo 2^32. */
    uint32_t target = base->reader.received_bytes + accepted;
    return a->owner == ARB_NATIVE && a->phase == ARB_QUIESCING && a->native_close_held &&
           !a->writer_closed && !a->writer_absent && !a->stopped && !a->drain_requested &&
           record->submissions_blocked == 1 && record->nav_pid != record->most_pid &&
           matches(a, record, base) && matches(a, record, stop) && matches(a, record, done) &&
           base->writer.status == NATIVE_WRITER_OPEN &&
           base->writer.total_bytes == base->writer.closed_bytes &&
           base->reader.stage_valid == 1 && !base->reader.remainder &&
           base->reader.staged_bytes == base->reader.received_bytes &&
           !base->reader.request && !base->reader.ack &&
           native_writer_is_closed(&stop->writer) && stop->writer.seq > base->writer.seq &&
           accepted < UINT32_C(0x80000000) && accepted % 188u == 0 &&
           stop->reader.received_bytes - base->reader.received_bytes <= accepted &&
           !stop->reader.request && !stop->reader.ack && stop->reader.fences == base->reader.fences &&
           native_writer_is_closed(&done->writer) && done->writer.seq == stop->writer.seq &&
           done->writer.total_bytes == stop->writer.total_bytes &&
           d->expected_known == 1 && d->expected_epoch == d->connection_epoch &&
           d->request == a->lease && d->ack == d->request &&
           d->fences == stop->reader.fences + 1u && d->expected_bytes == target &&
           d->ack_bytes == target && d->received_bytes == target &&
           d->stage_valid == 1 && d->staged_bytes == target && !d->remainder;
}

struct arbiter_result replay_native_retirement(struct arbiter *a,
                                               const struct native_retirement *record)
{
    uint32_t accepted = record->after_close.writer.total_bytes -
                        record->before_first_write.writer.total_bytes;
    if (complete(a, record, accepted)) {
        struct arbiter_event e = {ARB_WRITER_CLOSED, record->after_close.stream,
                                  ARB_ACTUAL_WRITER_CLOSE, accepted, 0};
        struct arbiter_result r = arbiter_step(a, &e);
        if (r.actions)
            return r;
        e.type = ARB_PRODUCER_STOPPED;
        e.proof = ARB_NO_SUBMIT_KNOWN_ACCEPTED_COUNT;
        r = arbiter_step(a, &e);
        if (r.actions == ARB_DRAIN && r.bytes == accepted) {
            e.type = ARB_LOCAL_DRAINED;
            e.proof = ARB_MATCHED_LOCAL_DRAIN;
            e.allocation = record->after_drain.allocation;
            return arbiter_step(a, &e);
        }
    }
    /* Address loss to the current epoch even when the record is stale. */
    const struct arbiter_event lost = {.type = ARB_OBSERVATION_LOST, .token.epochs = a->epochs};
    return arbiter_step(a, &lost);
}
