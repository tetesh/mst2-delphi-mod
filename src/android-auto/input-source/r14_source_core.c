#include "r14_source_core.h"

extern void *memcpy(void *, const void *, size_t);

#define OWNER_SAMPLE_TTL_MS 1000u
#define HEARTBEAT_INTERVAL_MS 100u
#define AAS2_HEADER_SIZE 40u

_Static_assert(__atomic_always_lock_free(4, 0), "source callback requires lock-free words");

#define load r14_focus_load
#define store r14_focus_store

static void count(uint32_t *word)
{
    (void)__atomic_fetch_add(word, 1u, __ATOMIC_RELAXED);
}

static int claim(uint32_t *word)
{
    uint32_t unset = 0;
    return __atomic_compare_exchange_n(word, &unset, 1u, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static void advance_watermark(uint32_t *word, uint32_t generation)
{
    uint32_t previous = load(word);
    while (generation > previous &&
           !__atomic_compare_exchange_n(word, &previous, generation, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        ;
}

static int fresh(uint32_t now, uint32_t stamp, uint32_t ttl)
{
    return now && stamp && now - stamp <= ttl;
}

static void cancel(struct r14_source_core *s, uint32_t gen, enum aa_ring_reason reason)
{
    if (!gen)
        return;
    /* The callback publishes only the exact revoke bit. Its reason is
     * diagnostic; the lifecycle thread owns the coherent control fields. */
    (void)aa_ring_revoke_async(s->ring, gen);
    uint32_t retired = load(&s->cancelled);
    if (gen == load(&s->generation) && gen > retired) {
        store(&s->cancel_reason, reason);
        while (gen > retired &&
               !__atomic_compare_exchange_n(&s->cancelled, &retired, gen, 0,
                                            __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            ;
    }
}

void r14_source_core_controller(struct r14_source_core *s, const struct r14_focus_page *page,
                                uint32_t pid, uint32_t now)
{
    struct r14_focus_request request = {0};
    uint64_t start = r14_focus_controller_start(page, s->boot);
    if (!now || !start || !pid || r14_focus_controller(page, s->boot) != pid) {
        now = pid = 0;
        start = 0;
    }
    int coherent = pid && r14_focus_read(page, &request);
    uint32_t previous = load(&s->controller_pid);
    int changed = previous != pid || s->controller_start != start;
    uint32_t owner_epoch = load(&s->controller_epoch);
    if (changed && owner_epoch == UINT32_MAX) {
        r14_source_core_disable(s);
        return;
    }

    /* On handover revoke the old video generation before exposing any
     * command from the replacement. The phone connection stays bound. */
    uint32_t sequence = load(&s->controller_sequence);
    __atomic_store_n(&s->controller_sequence, sequence + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (changed && previous)
        cancel(s, load(&s->generation), AA_RING_REASON_STOP);
    if (changed)
        store(&s->controller_epoch, owner_epoch + 1u);
    s->controller_start = start;
    store(&s->controller_pid, pid);
    store(&s->controller_sample, now);
    store(&s->focus_coherent, (uint32_t)coherent);
    store(&s->focus_request.source_pid, request.source_pid);
    store(&s->focus_request.generation, request.generation);
    store(&s->focus_request.epoch, request.epoch);
    store(&s->focus_request.stamp_ms, request.stamp_ms);
    store(&s->focus_request.command, request.command);
    store(&s->controller_sequence, sequence + 2u);
}

/* -1 is a definitive mismatch/STOP, 0 is a writer in progress. */
static int command(const struct r14_source_core *s, uint32_t gen, uint32_t now,
                   struct r14_focus_request *request, uint32_t *owner_epoch)
{
    uint32_t first = load(&s->controller_sequence);
    if (first & 1u)
        return 0;
    uint32_t pid = load(&s->controller_pid);
    uint32_t owner_sample = load(&s->controller_sample);
    int coherent = load(&s->focus_coherent);
    *owner_epoch = load(&s->controller_epoch);
    *request = (struct r14_focus_request){
        load(&s->focus_request.source_pid), load(&s->focus_request.generation),
        load(&s->focus_request.epoch), load(&s->focus_request.stamp_ms),
        load(&s->focus_request.command)
    };
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (load(&s->controller_sequence) != first)
        return 0;
    if (s->clock_ms)
        now = s->clock_ms();
    if (!pid || !fresh(now, owner_sample, OWNER_SAMPLE_TTL_MS))
        return -1;
    if (!coherent)
        return 0;
    if (request->source_pid != s->pid || request->generation != gen ||
        request->command != R14_FOCUS || !request->epoch ||
        !fresh(now, request->stamp_ms, R14_FOCUS_TTL_MS))
        return -1;
    return 1;
}

static int same_projection_owner(const struct r14_source_core *s)
{
    uint32_t epoch = load(&s->projection_owner_epoch);
    return epoch && epoch == load(&s->controller_epoch) && load(&s->controller_pid);
}

void r14_source_core_setup(struct r14_source_core *s, uint32_t binding)
{
    /* The supervisor publishes the ring before starting lifecycle. A setup
     * callback may arrive earlier, so only store identity here. Lifecycle
     * publishes it without racing the supervisor's pointer assignment. */
    if (binding && !load(&s->disabled))
        store(&s->setup_binding, binding);
}

void r14_source_core_lost(struct r14_source_core *s, uint32_t binding)
{
    uint32_t expected = binding;
    (void)__atomic_compare_exchange_n(&s->setup_binding, &expected, 0u, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    uint32_t gen = load(&s->generation);
    if (binding == load(&s->live_binding))
        cancel(s, gen, AA_RING_REASON_DESTROY);
}

void r14_source_core_disable(struct r14_source_core *s)
{
    store(&s->disabled, 1u);
    cancel(s, load(&s->generation), AA_RING_REASON_SHUTDOWN);
}

static void begin_generation(struct r14_source_core *s, uint32_t binding, uint32_t now)
{
    if (!claim(&s->credit_dispatching))
        return;
    if (claim(&s->media_gate)) {
        struct aa_ring_snapshot snapshot;
        /* The old payload slots belong to the consumer until drained. An
         * inactive predecessor can then discard its unacknowledged tickets. */
        int started = binding == load(&s->setup_binding) &&
                      aa_ring_snapshot(s->ring, &snapshot) == AA_RING_OK && !snapshot.available &&
                      aa_ring_begin(s->ring, s->serial + 1u, now) == AA_RING_OK;
        if (started) {
            store(&s->credit_tail, load(&s->credit_head));
            store(&s->live_binding, binding);
            store(&s->last_generation, ++s->serial);
        }
        store(&s->media_gate, 0u);
        if (started)
            store(&s->generation, s->serial);
    }
    store(&s->credit_dispatching, 0u);
}

void r14_source_core_tick(struct r14_source_core *s, uint32_t now)
{
    uint32_t gen = load(&s->generation);
    uint32_t binding = load(&s->setup_binding);
    if (binding && s->ring)
        (void)aa_ring_connection_publish(s->ring, binding);
    uint32_t projected = load(&s->projection_generation);
    if (gen) {
        enum aa_ring_reason reason = gen == load(&s->cancelled) ?
                                     (enum aa_ring_reason)load(&s->cancel_reason) : 0;
        if (!reason && (!now || load(&s->disabled)))
            reason = AA_RING_REASON_SHUTDOWN;
        if (!reason && binding != load(&s->live_binding))
            reason = AA_RING_REASON_DESTROY;
        if (!reason && projected == gen) {
            struct r14_focus_request request;
            uint32_t owner_epoch;
            int result = command(s, gen, now, &request, &owner_epoch);
            if (!same_projection_owner(s) || result < 0 ||
                (result > 0 && request.epoch != load(&s->projection_epoch)) ||
                (result == 0 && !fresh(now, load(&s->focus_sample), R14_FOCUS_TTL_MS)))
                reason = AA_RING_REASON_STOP;
            else if (result > 0)
                store(&s->focus_sample, request.stamp_ms);
        }
        if (reason) {
            (void)aa_ring_revoke_async(s->ring, gen);
            store(&s->generation, 0u);
            (void)aa_ring_revoke(s->ring, gen, reason, now);
            /* Return after publishing retirement. The consumer owns any
             * remaining slots and can observe the revoked predecessor. */
            return;
        }
    }
    if (!gen && claim(&s->dispatching)) {
        projected = load(&s->projection_generation);
        uint32_t media = load(&s->media_generation);
        int stopped = projected && projected == media && projected == load(&s->phone_stop);
        if (load(&s->projection_binding) != binding || stopped ||
            (load(&s->release_queued) && projected != media)) {
            store(&s->projection_generation, 0u);
            store(&s->projection_binding, 0u);
        }
        if (binding && now && !load(&s->disabled) && !load(&s->projection_binding) &&
            s->serial < UINT32_MAX)
            begin_generation(s, binding, now);
        store(&s->dispatching, 0u);
    }
    if (now && (!s->heartbeat || now - s->heartbeat >= HEARTBEAT_INTERVAL_MS)) {
        (void)aa_ring_heartbeat(s->ring, now);
        s->heartbeat = now;
    }
}

void r14_source_core_dispatch(struct r14_source_core *s, uint32_t binding, uint32_t now,
                              int (*set_focus)(int))
{
    if (!binding || binding != load(&s->setup_binding) || !claim(&s->dispatching))
        return;
    uint32_t gen = load(&s->generation);
    if (load(&s->projection_binding) == binding) {
        if ((!gen || gen == load(&s->cancelled) || load(&s->disabled)) &&
            !load(&s->release_attempted) && !load(&s->credit_dispatching)) {
            store(&s->release_attempted, 1u);
            if (set_focus(R14_NATIVE)) {
                count(&s->releases);
                store(&s->release_queued, 1u);
            } else {
                count(&s->focus_failed);
            }
        }
        goto done;
    }
    struct r14_focus_request request;
    uint32_t owner_epoch;
    if (!gen || binding != load(&s->live_binding) || load(&s->disabled) ||
        gen == load(&s->cancelled) || command(s, gen, now, &request, &owner_epoch) != 1 ||
        owner_epoch != load(&s->controller_epoch) ||
        gen != load(&s->generation) || binding != load(&s->setup_binding))
        goto done;
    store(&s->release_attempted, 0u);
    store(&s->release_queued, 0u);
    store(&s->projection_binding, binding);
    store(&s->projection_epoch, request.epoch);
    store(&s->projection_owner_epoch, owner_epoch);
    store(&s->focus_sample, request.stamp_ms);
    if (set_focus(R14_PROJECTED)) {
        store(&s->projection_generation, gen);
        count(&s->focuses);
        if (!same_projection_owner(s))
            cancel(s, gen, AA_RING_REASON_STOP);
    } else {
        count(&s->focus_failed);
        cancel(s, gen, AA_RING_REASON_INTERRUPTED);
    }
done:
    store(&s->dispatching, 0u);
}

static void put(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        p[i] = (uint8_t)(value >> (8u * i));
}

static int publish(struct r14_source_core *s, uint32_t gen, unsigned type, unsigned value,
                   const uint8_t *bytes, unsigned size, uint64_t stamp, uint64_t mono,
                   uint32_t *ticket)
{
    uint8_t wire[AAS2_HEADER_SIZE] = {'A', 'A', 'S', '2'};
    put(wire + 4, aa_ring_boot_tag(s->boot));
    put(wire + 8, gen);
    put(wire + 12, type);
    put(wire + 16, value);
    put(wire + 20, size);
    put(wire + 24, (uint32_t)stamp);
    put(wire + 28, (uint32_t)(stamp >> 32));
    put(wire + 32, (uint32_t)mono);
    put(wire + 36, (uint32_t)(mono >> 32));
    int result = aa_ring_publish_parts_ticket(s->ring, AA_RING_DATA, gen, wire, sizeof(wire),
                                              bytes, size, ticket);
    if (result == AA_RING_FULL) {
        count(&s->full);
        cancel(s, gen, AA_RING_REASON_OVERLOAD);
    } else if (result == AA_RING_INVALID) {
        cancel(s, gen, AA_RING_REASON_CORRUPT);
    }
    return result == AA_RING_OK;
}

int r14_source_core_ack_owner(const struct r14_source_core *s, uint32_t binding, uint32_t gen,
                              int session)
{
    return binding && gen && binding == load(&s->setup_binding) && binding == load(&s->live_binding) &&
           binding == load(&s->projection_binding) && gen == load(&s->generation) &&
           gen == load(&s->projection_generation) && gen == load(&s->media_generation) &&
           gen != load(&s->cancelled) && gen != load(&s->phone_stop) &&
           same_projection_owner(s) && !load(&s->disabled) && (uint32_t)session == load(&s->session);
}

uint32_t r14_source_core_pending(const struct r14_source_core *s, uint32_t gen)
{
    uint32_t tail = load(&s->credit_tail);
    uint32_t pending = load(&s->credit_head) - tail;
    return gen && gen == load(&s->generation) && gen != load(&s->cancelled) &&
           pending <= AA_RING_COMPLETION_DEPTH ? pending : 0;
}

void r14_source_core_ack(struct r14_source_core *s, uint32_t binding, uint32_t now,
                         r14_ack_fn ack)
{
    if (!binding || !ack || !claim(&s->credit_dispatching))
        return;
    uint32_t gen = load(&s->generation);
    int session = (int32_t)load(&s->session);
    uint32_t tail = load(&s->credit_tail);
    if (!r14_source_core_pending(s, gen) || !r14_source_core_ack_owner(s, binding, gen, session))
        goto done;
    uint32_t ticket = s->credit_tickets[tail % AA_RING_COMPLETION_DEPTH];
    struct aa_ring_completion completion;
    int result = aa_ring_completion_find(s->ring, gen, ticket, &completion);
    if (result == AA_RING_INVALID) {
        cancel(s, gen, AA_RING_REASON_CORRUPT);
        goto done;
    }
    if (result != AA_RING_OK)
        goto done;
    if (completion.status == AA_RING_REJECTED) {
        count(&s->credit_rejected);
        cancel(s, gen, AA_RING_REASON_CODEC);
        goto done;
    }
    struct r14_focus_request request;
    struct aa_ring_snapshot state;
    uint32_t owner_epoch;
    if (command(s, gen, now, &request, &owner_epoch) != 1 ||
        owner_epoch != load(&s->controller_epoch) || request.epoch != load(&s->projection_epoch) ||
        aa_ring_snapshot(s->ring, &state) != AA_RING_OK || state.generation != gen ||
        state.state != AA_RING_ACTIVE || !r14_source_core_ack_owner(s, binding, gen, session))
        goto done;

    /* Reserve the freed FIFO slot before invoking native queueing. The peer
     * may send the next frame on the same stack. On ACK failure retire the
     * generation, including any inline frame. Never retry an ambiguous ACK. */
    store(&s->credit_tail, tail + 1u);
    int error = ack(binding, gen, session);
    if (error) {
        store(&s->credit_error, (uint32_t)error);
        count(&s->credit_failed);
        cancel(s, gen, AA_RING_REASON_INTERRUPTED);
    } else {
        count(&s->credit_acks);
    }
done:
    store(&s->credit_dispatching, 0u);
}

int r14_source_core_event(struct r14_source_core *s, uint32_t binding, enum secondary_event event,
                          int session, uint64_t stamp, uint64_t mono,
                          const uint8_t *bytes, unsigned size)
{
    if (event == SECONDARY_STOP) {
        uint32_t projection = load(&s->projection_generation);
        if (projection && binding == load(&s->projection_binding) &&
            projection == load(&s->media_generation) && (uint32_t)session == load(&s->session) &&
            projection == load(&s->projection_generation)) {
            advance_watermark(&s->phone_stop, projection);
            cancel(s, projection, AA_RING_REASON_STOP);
        }
        return 0;
    }
    uint32_t gen = load(&s->generation);
    uint32_t projection = load(&s->projection_generation);
    if (!gen || binding != load(&s->setup_binding) || binding != load(&s->live_binding) ||
        gen != projection || !same_projection_owner(s) || load(&s->disabled) ||
        gen == load(&s->cancelled))
        return 0;
    if (event != SECONDARY_BEGIN && event != SECONDARY_CONFIG && event != SECONDARY_FRAME)
        return 0;
    if (!claim(&s->media_gate)) {
        count(&s->contention);
        cancel(s, gen, AA_RING_REASON_OVERLOAD);
        return 0;
    }
    int result = 0;
    if (gen != load(&s->generation) || gen == load(&s->cancelled) ||
        gen == load(&s->phone_stop) || binding != load(&s->setup_binding) ||
        load(&s->disabled) || !same_projection_owner(s))
        goto done;
    uint32_t media_gen = load(&s->media_generation);
    if (event == SECONDARY_BEGIN) {
        if (media_gen == gen) {
            if ((uint32_t)session != load(&s->session))
                cancel(s, gen, AA_RING_REASON_CORRUPT);
            goto done;
        }
        store(&s->session, (uint32_t)session);
        store(&s->media_generation, gen);
        result = publish(s, gen, 1, 0, NULL, 0, 0, 0, NULL) &&
                 publish(s, gen, 2, 1, NULL, 0, 0, 0, NULL);
        if (result)
            count(&s->starts);
        if (result && s->preconfig_generation == gen && s->preconfig_size) {
            result = publish(s, gen, 3, 0, s->preconfig, s->preconfig_size, 0, 0, NULL);
            if (result)
                count(&s->configs);
            s->preconfig_size = 0;
        }
    } else {
        if (event == SECONDARY_FRAME &&
            (media_gen != gen || (uint32_t)session != load(&s->session)))
            goto done;
        if (!bytes || !size || (event == SECONDARY_CONFIG && size > R14_CONFIG_LIMIT) ||
            (event == SECONDARY_FRAME && !mono)) {
            cancel(s, gen, AA_RING_REASON_CORRUPT);
            goto done;
        }
        if (event == SECONDARY_CONFIG && media_gen != gen) {
            if (s->preconfig_generation != gen) {
                s->preconfig_generation = gen;
                s->preconfig_size = 0;
            }
            if (size > sizeof(s->preconfig) - s->preconfig_size) {
                cancel(s, gen, AA_RING_REASON_CORRUPT);
                goto done;
            }
            memcpy(s->preconfig + s->preconfig_size, bytes, size);
            s->preconfig_size += size;
            result = 1;
        } else {
            if (event == SECONDARY_FRAME) {
                uint32_t head = load(&s->credit_head);
                if (head - load(&s->credit_tail) >= AA_RING_COMPLETION_DEPTH) {
                    count(&s->credit_overrun);
                    cancel(s, gen, AA_RING_REASON_OVERLOAD);
                    goto done;
                }
                uint32_t ticket;
                result = publish(s, gen, 3, 0, bytes, size, stamp, mono, &ticket);
                if (result) {
                    s->credit_tickets[head % AA_RING_COMPLETION_DEPTH] = ticket;
                    store(&s->credit_head, head + 1u);
                    count(&s->frames);
                }
            } else {
                result = publish(s, gen, 3, 0, bytes, size, stamp, mono, NULL);
                if (result)
                    count(&s->configs);
            }
        }
    }
done:
    store(&s->media_gate, 0u);
    return result;
}
