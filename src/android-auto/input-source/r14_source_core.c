#include "r14_source_core.h"

extern void *memcpy(void *, const void *, size_t);

#define HEARTBEAT_INTERVAL_MS 100u
#define AAS2_HEADER_SIZE 40u
#define RELEASE_RETRY_MS 500u
#define RELEASE_ATTEMPTS 3u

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

static void cancel_detail(struct r14_source_core *s, uint32_t gen, enum aa_ring_reason reason,
                          unsigned detail)
{
    if (!gen)
        return;
    /* The callback publishes only the exact revoke bit. Its reason is
     * diagnostic; the lifecycle thread owns the coherent control fields. */
    (void)aa_ring_revoke_async(s->ring, gen);
    uint32_t retired = load(&s->cancelled);
    if (gen == load(&s->generation) && gen > retired) {
        store(&s->cancel_reason, (uint32_t)reason | (detail << 8));
        while (gen > retired &&
               !__atomic_compare_exchange_n(&s->cancelled, &retired, gen, 0,
                                            __ATOMIC_RELEASE, __ATOMIC_RELAXED))
            ;
    }
}

static void cancel(struct r14_source_core *s, uint32_t gen, enum aa_ring_reason reason)
{
    cancel_detail(s, gen, reason, reason);
}

void r14_source_core_controller(struct r14_source_core *s, const struct r14_focus_page *page,
                                uint32_t pid, uint32_t now)
{
    (void)r14_source_core_verified_controller(s, page, pid, r14_focus_controller_start(page, s->boot), now);
}

int r14_source_core_verified_controller(struct r14_source_core *s, const struct r14_focus_page *page,
                                        uint32_t pid, uint64_t start, uint32_t now)
{
    struct r14_focus_request request = {0};
    int coherent = page && pid && r14_focus_read(page, &request);
    if (!now || !start || !pid || r14_focus_controller(page, s->boot) != pid ||
        r14_focus_controller_start(page, s->boot) != start) {
        now = pid = 0;
        start = 0;
        coherent = 0;
    }
    uint32_t previous = load(&s->controller_pid);
    int changed = previous != pid || s->controller_start != start;
    uint32_t owner_epoch = load(&s->controller_epoch);
    if (changed && owner_epoch == UINT32_MAX) {
        r14_source_core_disable(s);
        return 0;
    }

    /* On handover revoke the old video generation before exposing any
     * command from the replacement. The phone connection stays bound. */
    uint32_t sequence = load(&s->controller_sequence);
    __atomic_store_n(&s->controller_sequence, sequence + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (changed && previous)
        cancel_detail(s, load(&s->generation), AA_RING_REASON_STOP, R14_END_OWNER_CHANGED);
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
    return pid != 0u;
}

struct owner_read {
    uint32_t sample, age;
};

/* A negative result rejects authority, zero is a concurrent writer. */
static int sample_command(const struct r14_source_core *s, uint32_t gen, uint32_t now,
                          struct r14_focus_request *request, uint32_t *owner_epoch, struct owner_read *owner)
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
    /* A delayed clock read can straddle a renewal or STOP. Include it in
     * the same snapshot as the owner and request before deciding expiry. */
    if (s->clock_ms)
        now = s->clock_ms();
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (load(&s->controller_sequence) != first)
        return 0;
    int owner_fresh = pid && fresh(now, owner_sample, OWNER_SAMPLE_TTL_MS);
    if (owner) {
        owner->sample = pid ? owner_sample : 0u;
        owner->age = pid && now && owner_sample ? now - owner_sample : UINT32_MAX;
    }
    if (!pid || !coherent)
        return owner_fresh ? 0 : -R14_END_OWNER_STALE;
    if (request->source_pid != s->pid || request->generation != gen || !request->epoch)
        return -R14_END_TARGET;
    if (request->command != R14_FOCUS)
        return -R14_END_STOP;
    if (!fresh(now, request->stamp_ms, R14_FOCUS_TTL_MS))
        return -R14_END_EXPIRED;
    return owner_fresh ? 1 : -R14_END_OWNER_STALE;
}

static int command(const struct r14_source_core *s, uint32_t gen, uint32_t now,
                   struct r14_focus_request *request, uint32_t *owner_epoch, struct owner_read *owner)
{
    int rc = sample_command(s, gen, now, request, owner_epoch, owner);
    return rc ? rc : sample_command(s, gen, now, request, owner_epoch, owner);
}

static int same_projection_owner(const struct r14_source_core *s)
{
    uint32_t epoch = load(&s->projection_owner_epoch);
    return epoch && epoch == load(&s->controller_epoch) && load(&s->controller_pid);
}

static int can_wait_for_owner(const struct r14_source_core *s, uint32_t gen,
                              const struct r14_focus_request *request, uint32_t owner_epoch,
                              const struct owner_read *owner)
{
    return s->refresh_owner && s->clock_ms && owner->sample &&
           owner->age <= OWNER_SAMPLE_TTL_MS + OWNER_REFRESH_GRACE_MS &&
           owner_epoch && owner_epoch == load(&s->projection_owner_epoch) &&
           request->command == R14_FOCUS && request->source_pid == s->pid &&
           request->generation == gen && request->epoch &&
           request->epoch == load(&s->projection_epoch);
}

void r14_source_core_setup(struct r14_source_core *s, uint32_t binding, uint32_t begin_ms)
{
    if (!binding || load(&s->disabled))
        return;
    /* The callback cannot access the ring before the supervisor publishes
     * it. Stage the lower bound without waiting for another Setup callback. */
    uint32_t sequence = __atomic_load_n(&s->setup_sequence, __ATOMIC_SEQ_CST);
    if (sequence < UINT32_MAX - 1u && !(sequence & 1u) &&
        __atomic_compare_exchange_n(&s->setup_sequence, &sequence, sequence + 1u, 0,
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
        if (binding > load(&s->setup_witness_closed) &&
            binding > __atomic_load_n(&s->setup_witness_binding, __ATOMIC_SEQ_CST)) {
            __atomic_store_n(&s->setup_witness_binding, binding, __ATOMIC_SEQ_CST);
            __atomic_store_n(&s->setup_begin_ms, begin_ms, __ATOMIC_SEQ_CST);
        }
        __atomic_store_n(&s->setup_sequence, sequence + 2u, __ATOMIC_SEQ_CST);
    }
    store(&s->setup_binding, binding);
}

void r14_source_core_lost(struct r14_source_core *s, uint32_t binding)
{
    /* A delayed Setup can reconfigure video, but it cannot revive the
     * recovery witness for a retired phone binding. */
    advance_watermark(&s->setup_witness_closed, binding);
    uint32_t expected = binding;
    (void)__atomic_compare_exchange_n(&s->setup_binding, &expected, 0u, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    expected = binding;
    (void)__atomic_compare_exchange_n(&s->main_native_binding, &expected, 0u, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    uint32_t gen = load(&s->generation);
    if (binding == load(&s->live_binding))
        cancel(s, gen, AA_RING_REASON_DESTROY);
}

/* Observe accepted MAIN video indications only. They never authorize a
 * secondary projection or replace the phone's matching STOP. */
int r14_source_core_main_focus(struct r14_source_core *s, uint32_t binding, unsigned mode)
{
    if (!binding || binding != load(&s->setup_binding) || load(&s->disabled))
        return 0;
    if (mode == R14_NATIVE) {
        store(&s->main_native_binding, binding);
        return 0;
    }
    uint32_t previous = binding;
    if (mode != R14_PROJECTED ||
        !__atomic_compare_exchange_n(&s->main_native_binding, &previous, 0u, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        return 0;
    count(&s->main_returns);
    uint32_t projected = load(&s->projection_generation);
    /* A NATIVE call can overlap the return itself, even before the
     * lifecycle thread clears a cancelled generation. A published attempt
     * is enough to remember the edge. Dispatch still checks retirement. */
    if (projected && load(&s->release_attempted) && binding == load(&s->projection_binding) &&
        projected == load(&s->media_generation) && projected != load(&s->phone_stop) &&
        projected == load(&s->projection_generation))
        advance_watermark(&s->release_on_return, projected);
    return 1;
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
        uint32_t cancelled = gen == load(&s->cancelled) ? load(&s->cancel_reason) : 0;
        enum aa_ring_reason reason = (enum aa_ring_reason)(cancelled & 0xffu);
        unsigned detail = cancelled >> 8;
        if (!reason && (!now || load(&s->disabled)))
            reason = AA_RING_REASON_SHUTDOWN;
        if (!reason && binding != load(&s->live_binding))
            reason = AA_RING_REASON_DESTROY;
        if (!reason && projected == gen) {
            struct r14_focus_request request;
            uint32_t owner_epoch;
            struct owner_read owner = {0};
            int result = command(s, gen, now, &request, &owner_epoch, &owner);
            int recheck_owner = 0;
            if (result == -R14_END_OWNER_STALE) {
                store(&s->stale_age_ms, owner.age);
                recheck_owner = can_wait_for_owner(s, gen, &request, owner_epoch, &owner);
                if (recheck_owner)
                    store(&s->projection_owner_sample, owner.sample);
            } else if (!result && s->clock_ms && s->refresh_owner && same_projection_owner(s)) {
                now = s->clock_ms();
                uint32_t previous_sample = load(&s->projection_owner_sample);
                recheck_owner = !fresh(now, previous_sample, OWNER_SAMPLE_TTL_MS) &&
                                 fresh(now, previous_sample, OWNER_SAMPLE_TTL_MS + OWNER_REFRESH_GRACE_MS) &&
                                 fresh(now, load(&s->focus_sample), R14_FOCUS_TTL_MS);
                owner_epoch = load(&s->projection_owner_epoch);
                request.epoch = load(&s->projection_epoch);
            }
            if (recheck_owner) {
                int stop = s->refresh_owner(gen, owner_epoch, request.epoch);
                now = s->clock_ms();
                owner = (struct owner_read){0};
                result = command(s, gen, now, &request, &owner_epoch, &owner);
                if (stop)
                    result = -R14_END_STOP;
                else if (result == -R14_END_OWNER_STALE &&
                         can_wait_for_owner(s, gen, &request, owner_epoch, &owner))
                    result = 0;
                /* The callback cannot restore a generation cancelled by
                 * a concurrent STOP, owner replacement or lost peer. */
                if (load(&s->cancelled) == gen) {
                    cancelled = load(&s->cancel_reason);
                    reason = (enum aa_ring_reason)(cancelled & 0xffu);
                    detail = cancelled >> 8;
                } else if (!now || load(&s->disabled)) {
                    reason = AA_RING_REASON_SHUTDOWN;
                } else if (load(&s->setup_binding) != binding) {
                    reason = AA_RING_REASON_DESTROY;
                }
            }
            if (!reason) {
                if (!result && s->clock_ms)
                    now = s->clock_ms();
                uint32_t previous_sample = !result ? load(&s->projection_owner_sample) : 0u;
                if (!same_projection_owner(s))
                    detail = R14_END_OWNER_CHANGED;
                else if (result < 0)
                    detail = (unsigned)-result;
                else if (result > 0 && request.epoch != load(&s->projection_epoch))
                    detail = R14_END_EPOCH;
                else if (!result && !fresh(now, previous_sample, OWNER_SAMPLE_TTL_MS + OWNER_REFRESH_GRACE_MS)) {
                    store(&s->stale_age_ms, now && previous_sample ? now - previous_sample : UINT32_MAX);
                    detail = R14_END_OWNER_STALE;
                } else if (!result && !fresh(now, load(&s->focus_sample), R14_FOCUS_TTL_MS))
                    detail = R14_END_INCOHERENT;
                else if (result > 0) {
                    store(&s->projection_owner_sample, owner.sample);
                    store(&s->focus_sample, request.stamp_ms);
                }
                if (detail)
                    reason = AA_RING_REASON_STOP;
            }
        }
        if (reason) {
            if (reason == AA_RING_REASON_CODEC) {
                uint32_t acks = load(&s->credit_acks);
                uint32_t receiver = load(&s->live_binding);
                uint32_t delay = 0;
                if (receiver && s->rejected_binding == receiver && s->rejected_acks == acks)
                    delay = s->retry_after_ms >= 16000u ? 16000u :
                            s->retry_after_ms ? 2u * s->retry_after_ms : 2000u;
                s->retry_after_ms = delay;
                s->rejected_binding = receiver;
                s->rejected_acks = acks;
                s->rejected_at = now;
            }
            (void)aa_ring_revoke_async(s->ring, gen);
            store(&s->endings[(gen - 1u) % 4u],
                  ((detail ? detail : (unsigned)reason) << 24) | (now & 0xffffffu));
            store(&s->generation, 0u);
            (void)aa_ring_revoke(s->ring, gen, reason, now);
            aa_ring_connection_witness_publish(s->ring, 0, 0);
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
            (load(&s->release_queued) && (!projected || projected != media))) {
            store(&s->projection_generation, 0u);
            store(&s->projection_binding, 0u);
        }
        /* Only consecutive codec failures without a single intervening
         * receipt are rate-limited. Never limit the number of attempts. */
        int waiting = binding == s->rejected_binding && s->retry_after_ms &&
                      load(&s->credit_acks) == s->rejected_acks &&
                      now - s->rejected_at < s->retry_after_ms;
        if (binding && now && !waiting && !load(&s->disabled) && !load(&s->projection_binding) &&
            s->serial < UINT32_MAX)
            begin_generation(s, binding, now);
        store(&s->dispatching, 0u);
    }
    uint32_t sequence = __atomic_load_n(&s->setup_sequence, __ATOMIC_SEQ_CST);
    uint32_t confirmed = __atomic_load_n(&s->setup_witness_binding, __ATOMIC_SEQ_CST);
    uint32_t begin_ms = __atomic_load_n(&s->setup_begin_ms, __ATOMIC_SEQ_CST);
    if (!sequence || sequence & 1u || confirmed != binding ||
        sequence != __atomic_load_n(&s->setup_sequence, __ATOMIC_SEQ_CST) ||
        binding != load(&s->setup_binding) || binding <= load(&s->setup_witness_closed) ||
        binding != load(&s->live_binding) || !load(&s->generation))
        begin_ms = 0;
    aa_ring_connection_witness_publish(s->ring, binding, begin_ms);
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
    count(&s->dispatch_count);
    uint32_t gen = load(&s->generation);
    if (load(&s->projection_binding) == binding) {
        uint32_t projected = load(&s->projection_generation);
        uint32_t attempts = load(&s->release_attempted);
        int replay = projected && projected == load(&s->release_on_return);
        /* Bound retries to this retired binding. An accepted NATIVE may
         * only be repeated after an observed MAIN return while waiting
         * for this exact started session. Never replay media credits. */
        int retry = attempts && attempts < RELEASE_ATTEMPTS && now &&
                    (int32_t)(now - s->release_ms) >= (int32_t)RELEASE_RETRY_MS &&
                    (!load(&s->release_queued) || replay) &&
                    (!projected || projected != load(&s->phone_stop));
        if ((!gen || gen == load(&s->cancelled) || load(&s->disabled)) &&
            (!attempts || retry) && !load(&s->credit_dispatching) &&
            binding == load(&s->setup_binding)) {
            if (attempts)
                count(&s->release_retries);
            /* Consume the observed return before calling out, so an
             * inline MAIN indication survives for the next dispatch. */
            if (replay)
                store(&s->release_on_return, 0u);
            store(&s->release_attempted, attempts + 1u);
            s->release_ms = now;
            if (set_focus(R14_NATIVE)) {
                count(&s->releases);
                store(&s->release_queued, 1u);
            } else {
                count(&s->focus_failed);
                if (replay)
                    advance_watermark(&s->release_on_return, projected);
            }
        }
        goto done;
    }
    struct r14_focus_request request;
    uint32_t owner_epoch;
    struct owner_read owner;
    if (!gen || binding != load(&s->live_binding) || load(&s->disabled) ||
        gen == load(&s->cancelled) || command(s, gen, now, &request, &owner_epoch, &owner) != 1 ||
        owner_epoch != load(&s->controller_epoch) ||
        gen != load(&s->generation) || binding != load(&s->setup_binding))
        goto done;
    store(&s->release_attempted, 0u);
    store(&s->release_queued, 0u);
    store(&s->release_on_return, 0u);
    store(&s->projection_binding, binding);
    store(&s->projection_epoch, request.epoch);
    store(&s->projection_owner_epoch, owner_epoch);
    store(&s->projection_owner_sample, owner.sample);
    store(&s->focus_sample, request.stamp_ms);
    if (set_focus(R14_PROJECTED)) {
        store(&s->projection_generation, gen);
        count(&s->focuses);
        if (!same_projection_owner(s))
            cancel_detail(s, gen, AA_RING_REASON_STOP, R14_END_OWNER_CHANGED);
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
    /* Native queue marshaling may finish an already admitted ACK if its
     * owner and session still match. New admissions check the command TTLs. */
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

void r14_source_core_timing_epoch(struct r14_source_core *s, uint32_t epoch)
{
    store(&s->timing_epoch, epoch);
}

static void store_timing_word(uint32_t *word, uint32_t value)
{
    __atomic_store_n(word, value, __ATOMIC_RELAXED);
}

static uint32_t load_timing_word(const uint32_t *word)
{
    return __atomic_load_n(word, __ATOMIC_RELAXED);
}

static void publish_timing_stat(struct r14_credit_timing_stat_words *out,
                                const struct aa_debug_timing_stat *stat)
{
    store_timing_word(&out->count, stat->count);
    store_timing_word(&out->min_us, stat->min_us);
    store_timing_word(&out->max_us, stat->max_us);
    store_timing_word(&out->total_lo, (uint32_t)stat->total_us);
    store_timing_word(&out->total_hi, (uint32_t)(stat->total_us >> 32));
}

static struct aa_debug_timing_stat read_timing_stat(const struct r14_credit_timing_stat_words *stat)
{
    return (struct aa_debug_timing_stat){
        .count = load_timing_word(&stat->count),
        .min_us = load_timing_word(&stat->min_us),
        .max_us = load_timing_word(&stat->max_us),
        .total_us = ((uint64_t)load_timing_word(&stat->total_hi) << 32) |
                    load_timing_word(&stat->total_lo),
    };
}

static void publish_timing(struct r14_source_core *s)
{
    const struct r14_credit_timing *timing = &s->timing;
    struct r14_credit_timing_words *out = &s->timing_report;
    uint32_t seq = load(&s->timing_sequence);
    __atomic_store_n(&s->timing_sequence, seq + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    store_timing_word(&out->epoch, timing->epoch);
    store_timing_word(&out->generation, timing->generation);
    publish_timing_stat(&out->rx_ack, &timing->rx_ack);
    publish_timing_stat(&out->ack_call, &timing->ack_call);
    publish_timing_stat(&out->ack_next_rx, &timing->ack_next_rx);
    store_timing_word(&out->next_overlap, timing->next_overlap);
    store_timing_word(&out->last_ack_ticket, timing->last_ack_ticket);
    store_timing_word(&out->last_rx_ack_us, timing->last_rx_ack_us);
    store_timing_word(&out->last_ack_call_us, timing->last_ack_call_us);
    store_timing_word(&out->last_next_ticket, timing->last_next_ticket);
    store_timing_word(&out->last_next_us, timing->last_next_us);
    store_timing_word(&out->last_next_overlap, timing->last_next_overlap);
    store(&s->timing_sequence, seq + 2u);
}

int r14_source_core_timing(const struct r14_source_core *s, struct r14_credit_timing *out)
{
    uint32_t epoch = load(&s->timing_epoch);
    uint32_t seq = load(&s->timing_sequence);
    const struct r14_credit_timing_words *report = &s->timing_report;
    if (!epoch || (seq & 1u) || load_timing_word(&report->epoch) != epoch)
        return 0;
    struct r14_credit_timing timing = {
        .epoch = epoch,
        .generation = load_timing_word(&report->generation),
        .rx_ack = read_timing_stat(&report->rx_ack),
        .ack_call = read_timing_stat(&report->ack_call),
        .ack_next_rx = read_timing_stat(&report->ack_next_rx),
        .next_overlap = load_timing_word(&report->next_overlap),
        .last_ack_ticket = load_timing_word(&report->last_ack_ticket),
        .last_rx_ack_us = load_timing_word(&report->last_rx_ack_us),
        .last_ack_call_us = load_timing_word(&report->last_ack_call_us),
        .last_next_ticket = load_timing_word(&report->last_next_ticket),
        .last_next_us = load_timing_word(&report->last_next_us),
        .last_next_overlap = load_timing_word(&report->last_next_overlap),
    };
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (seq != load(&s->timing_sequence) || epoch != load(&s->timing_epoch) ||
        timing.generation != load(&s->generation))
        return 0;
    *out = timing;
    return 1;
}

static void publish_input_timing(struct r14_source_core *s)
{
    const struct r14_input_timing *timing = &s->input_timing;
    struct r14_input_timing_words *out = &s->input_timing_report;
    uint32_t seq = load(&s->input_timing_sequence);
    __atomic_store_n(&s->input_timing_sequence, seq + 1u, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    store_timing_word(&out->epoch, timing->epoch);
    store_timing_word(&out->generation, timing->generation);
    publish_timing_stat(&out->gap, &timing->gap);
    store_timing_word(&out->full_start, timing->full_start);
    store_timing_word(&out->full_end, timing->full_end);
    store_timing_word(&out->max_end_ms, timing->max_end_ms);
    store_timing_word(&out->max_ticket, timing->max_ticket);
    store_timing_word(&out->max_start_used, timing->max_start_used);
    store_timing_word(&out->max_end_used, timing->max_end_used);
    store(&s->input_timing_sequence, seq + 2u);
}

int r14_source_core_input_timing(const struct r14_source_core *s, struct r14_input_timing *out)
{
    uint32_t epoch = load(&s->timing_epoch);
    uint32_t seq = load(&s->input_timing_sequence);
    const struct r14_input_timing_words *report = &s->input_timing_report;
    if (!epoch || (seq & 1u) || load_timing_word(&report->epoch) != epoch)
        return 0;
    struct r14_input_timing timing = {
        .epoch = epoch,
        .generation = load_timing_word(&report->generation),
        .gap = read_timing_stat(&report->gap),
        .full_start = load_timing_word(&report->full_start),
        .full_end = load_timing_word(&report->full_end),
        .max_end_ms = load_timing_word(&report->max_end_ms),
        .max_ticket = load_timing_word(&report->max_ticket),
        .max_start_used = load_timing_word(&report->max_start_used),
        .max_end_used = load_timing_word(&report->max_end_used),
    };
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if (seq != load(&s->input_timing_sequence) || epoch != load(&s->timing_epoch) ||
        timing.generation != load(&s->generation))
        return 0;
    *out = timing;
    return 1;
}

static void record_input_timing(struct r14_source_core *s, uint32_t gen, uint32_t epoch,
                                uint32_t ticket, uint64_t received, uint32_t used)
{
    struct r14_input_timing *timing = &s->input_timing;
    uint64_t previous = s->input_previous_ns;
    uint32_t start_used = s->input_previous_used;
    /* Sample the FIFO at the admission check and include this frame in the
     * next gap's starting occupancy. ACK reserves its slot before queueing. */
    s->input_previous_ns = received;
    s->input_previous_used = used + 1u;
    if (timing->epoch != epoch || timing->generation != gen) {
        *timing = (struct r14_input_timing){.epoch = epoch, .generation = gen};
        return;
    }

    struct aa_debug_timing_stat *gap = &timing->gap;
    if (received < previous || gap->count == UINT32_MAX)
        return;
    /* A real input pause can exceed the ACK timing outlier limit. */
    uint64_t elapsed_us = (received - previous) / 1000u;
    uint32_t us = elapsed_us > UINT32_MAX ? UINT32_MAX : (uint32_t)elapsed_us;
    if (!gap->count || us < gap->min_us)
        gap->min_us = us;
    if (!gap->count || us > gap->max_us) {
        gap->max_us = us;
        timing->max_end_ms = (uint32_t)(received / 1000000u);
        timing->max_ticket = ticket;
        timing->max_start_used = start_used;
        timing->max_end_used = used;
    }
    ++gap->count;
    gap->total_us += us;
    timing->full_start += start_used >= R14_DIRECT_CREDIT_WINDOW;
    timing->full_end += used >= R14_DIRECT_CREDIT_WINDOW;
    publish_input_timing(s);
}

static uint32_t add_timing(struct aa_debug_timing_stat *stat, uint64_t elapsed_ns)
{
    uint64_t previous_total = stat->total_us;
    aa_debug_timing_add(stat, elapsed_ns);
    return (uint32_t)(stat->total_us - previous_total);
}

/* The next frame is visible in the FIFO before it has a codec receipt. If
 * it arrived during ACK queueing or in a burst, count the overlap. */
static int record_next_receive(struct r14_source_core *s, uint32_t gen, uint32_t epoch,
                               uint32_t ticket, uint64_t received)
{
    struct r14_credit_timing *timing = &s->timing;
    if (!s->timing_ack_done_ns || timing->generation != gen || timing->epoch != epoch)
        return 0;
    uint64_t ack_done = s->timing_ack_done_ns;
    s->timing_ack_done_ns = 0;
    if (!received)
        return 0;
    timing->last_next_ticket = ticket;
    timing->last_next_overlap = received < ack_done;
    timing->last_next_us = 0;
    if (timing->last_next_overlap) {
        if (timing->next_overlap != UINT32_MAX)
            ++timing->next_overlap;
    } else {
        timing->last_next_us = add_timing(&timing->ack_next_rx, received - ack_done);
    }
    return 1;
}

static int record_ack_timing(struct r14_source_core *s, uint32_t gen, uint32_t epoch,
                             uint32_t ticket, uint64_t received, uint64_t started,
                             uint64_t finished)
{
    if (started < received || finished < started ||
        epoch != load(&s->timing_epoch) || gen != load(&s->generation))
        return 0;
    struct r14_credit_timing *timing = &s->timing;
    if (timing->epoch != epoch || timing->generation != gen)
        *timing = (struct r14_credit_timing){.epoch = epoch, .generation = gen};
    timing->last_ack_ticket = ticket;
    timing->last_rx_ack_us = add_timing(&timing->rx_ack, finished - received);
    timing->last_ack_call_us = add_timing(&timing->ack_call, finished - started);
    s->timing_ack_done_ns = finished;
    return 1;
}

void r14_source_core_ack(struct r14_source_core *s, uint32_t binding, uint32_t now,
                         r14_ack_fn ack)
{
    if (!binding || !ack || !claim(&s->credit_dispatching))
        return;
    int timing_changed = 0;
    uint32_t gen = load(&s->generation);
    int session = (int32_t)load(&s->session);
    uint32_t tail = load(&s->credit_tail);
    if (!r14_source_core_pending(s, gen) || !r14_source_core_ack_owner(s, binding, gen, session))
        goto done;
    unsigned slot = tail % AA_RING_COMPLETION_DEPTH;
    uint32_t ticket = s->credit_tickets[slot];
    uint32_t epoch = load(&s->timing_epoch);
    uint64_t received = 0;
    if (epoch) {
        if (s->credit_timing_epoch[slot] == epoch)
            received = s->credit_received_ns[slot];
        timing_changed = record_next_receive(s, gen, epoch, ticket, received);
    }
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
    if (command(s, gen, now, &request, &owner_epoch, NULL) != 1 ||
        owner_epoch != load(&s->controller_epoch) || request.epoch != load(&s->projection_epoch) ||
        aa_ring_snapshot(s->ring, &state) != AA_RING_OK || state.generation != gen ||
        state.state != AA_RING_ACTIVE || !r14_source_core_ack_owner(s, binding, gen, session))
        goto done;

    /* Reserve the freed FIFO slot before invoking native queueing. The peer
     * may send the next frame on the same stack. On ACK failure retire the
     * generation, including any inline frame. Never retry an ambiguous ACK. */
    store(&s->credit_tail, tail + 1u);
    uint64_t started = received && s->clock_ns ? s->clock_ns() : 0;
    int error = ack(binding, gen, session);
    if (error) {
        store(&s->credit_error, (uint32_t)error);
        count(&s->credit_failed);
        cancel(s, gen, AA_RING_REASON_INTERRUPTED);
    } else {
        uint64_t finished = started ? s->clock_ns() : 0;
        count(&s->credit_acks);
        if (finished)
            timing_changed |= record_ack_timing(s, gen, epoch, ticket, received, started, finished);
    }
done:
    if (timing_changed)
        publish_timing(s);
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
                cancel_detail(s, gen, AA_RING_REASON_CORRUPT, R14_END_SESSION);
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
        if (event == SECONDARY_FRAME && size > AA_RING_INPUT_PAYLOAD - AAS2_HEADER_SIZE) {
            cancel_detail(s, gen, AA_RING_REASON_CORRUPT, R14_END_OVERSIZE);
            goto done;
        }
        if (!bytes || !size || (event == SECONDARY_CONFIG && size > R14_CONFIG_LIMIT) ||
            (event == SECONDARY_FRAME && !mono)) {
            cancel_detail(s, gen, AA_RING_REASON_CORRUPT, R14_END_INVALID_DATA);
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
                uint32_t used = head - load(&s->credit_tail);
                if (used >= AA_RING_COMPLETION_DEPTH) {
                    count(&s->credit_overrun);
                    cancel(s, gen, AA_RING_REASON_OVERLOAD);
                    goto done;
                }
                uint32_t ticket;
                uint32_t epoch = load(&s->timing_epoch);
                result = publish(s, gen, 3, 0, bytes, size, stamp, mono, &ticket);
                if (result) {
                    unsigned slot = head % AA_RING_COMPLETION_DEPTH;
                    s->credit_tickets[slot] = ticket;
                    s->credit_timing_epoch[slot] = epoch;
                    if (epoch)
                        s->credit_received_ns[slot] = mono;
                    store(&s->credit_head, head + 1u);
                    count(&s->frames);
                    if (epoch)
                        record_input_timing(s, gen, epoch, ticket, mono, used);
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
