#ifndef AA_R14_SOURCE_CORE_H
#define AA_R14_SOURCE_CORE_H

#include "events.h"
#include "../../common/aa_debug_timing_stats.h"
#include "../../common/bounded_ring.h"
#include "r14_focus_wire.h"

#define R14_CONFIG_LIMIT 16384u
#define OWNER_SAMPLE_TTL_MS 1000u
/* Keep an established generation pending this long while identity is rechecked.
 * The sample TTL still applies to every new grant and credit. */
#define OWNER_REFRESH_GRACE_MS 500u
/* The direct secondary VideoSink is configured with two credits in probe.c. */
#define R14_DIRECT_CREDIT_WINDOW 2u

enum r14_focus_mode { R14_PROJECTED = 1, R14_NATIVE = 2 };
/* Diagnostic codes 1..9 retain aa_ring_reason values. The shared INPUT
 * ABI keeps its original reason even when the status reports more detail. */
enum r14_end_detail {
    R14_END_OWNER_CHANGED = 10, R14_END_OWNER_STALE, R14_END_TARGET, R14_END_STOP,
    R14_END_EXPIRED, R14_END_EPOCH, R14_END_INCOHERENT, R14_END_OVERSIZE,
    R14_END_SESSION, R14_END_INVALID_DATA
};
typedef int (*r14_ack_fn)(uint32_t binding, uint32_t generation, int session);

struct r14_credit_timing {
    uint32_t epoch, generation;
    struct aa_debug_timing_stat rx_ack, ack_call, ack_next_rx;
    uint32_t next_overlap;
    uint32_t last_ack_ticket, last_rx_ack_us, last_ack_call_us;
    uint32_t last_next_ticket, last_next_us, last_next_overlap;
};

struct r14_input_timing {
    uint32_t epoch, generation;
    struct aa_debug_timing_stat gap;
    uint32_t full_start, full_end;
    uint32_t max_end_ms, max_ticket, max_start_used, max_end_used;
};

/* The report snapshot uses lock-free words on 32-bit ARM. */
struct r14_credit_timing_stat_words {
    uint32_t count, min_us, max_us, total_lo, total_hi;
};

struct r14_credit_timing_words {
    uint32_t epoch, generation;
    struct r14_credit_timing_stat_words rx_ack, ack_call, ack_next_rx;
    uint32_t next_overlap;
    uint32_t last_ack_ticket, last_rx_ack_us, last_ack_call_us;
    uint32_t last_next_ticket, last_next_us, last_next_overlap;
};

struct r14_input_timing_words {
    uint32_t epoch, generation;
    struct r14_credit_timing_stat_words gap;
    uint32_t full_start, full_end;
    uint32_t max_end_ms, max_ticket, max_start_used, max_end_used;
};

struct r14_source_core {
    struct aa_ring *ring;
    uint64_t boot;
    uint32_t pid;
    uint32_t (*clock_ms)(void);
    /* Lifecycle only. Request an asynchronous check and return nonzero only
     * for an explicit STOP matching the previously verified grant. */
    int (*refresh_owner)(uint32_t generation, uint32_t owner_epoch, uint32_t focus_epoch);
    uint64_t (*clock_ns)(void);
    /* The single identity observer owns mappings. It publishes only a seqlocked value snapshot. */
    uint32_t controller_sequence, controller_pid, controller_sample, controller_epoch;
    uint64_t controller_start; /* Identity observer only. */
    uint32_t focus_coherent, stale_age_ms;
    struct r14_focus_request focus_request;
    uint32_t setup_binding, live_binding, generation, cancelled, cancel_reason, disabled;
    uint32_t setup_sequence, setup_witness_binding, setup_begin_ms;
    uint32_t setup_witness_closed;
    uint32_t projection_generation, projection_binding, projection_epoch, projection_owner_epoch;
    uint32_t projection_owner_sample, focus_sample;
    uint32_t dispatching, release_attempted, release_queued, phone_stop;
    uint32_t release_ms; /* Only under dispatching. */
    uint32_t main_native_binding, release_on_return, main_returns, release_retries, dispatch_count;
    /* One atomic cause/time word per retired generation, indexed by (gen-1)%4. */
    uint32_t endings[4];
    uint32_t media_gate, media_generation, session;
    /* Single callback producer and single ACK consumer. The head publishes
     * an immutable ticket after the matching payload is copied into the ring. */
    uint32_t credit_head, credit_tail, credit_dispatching;
    uint32_t credit_tickets[AA_RING_COMPLETION_DEPTH];
    uint32_t credit_timing_epoch[AA_RING_COMPLETION_DEPTH];
    uint64_t credit_received_ns[AA_RING_COMPLETION_DEPTH];
    uint32_t timing_epoch, timing_sequence;
    struct r14_credit_timing_words timing_report;
    /* Written only by the ACK consumer under credit_dispatching. */
    struct r14_credit_timing timing;
    uint64_t timing_ack_done_ns;
    uint32_t input_timing_sequence;
    struct r14_input_timing_words input_timing_report;
    /* Written only by the frame producer under media_gate. */
    struct r14_input_timing input_timing;
    uint64_t input_previous_ns;
    uint32_t input_previous_used;
    uint32_t preconfig_generation, preconfig_size; /* Under media_gate. */
    uint8_t preconfig[R14_CONFIG_LIMIT];
    uint32_t last_generation;
    uint32_t serial, heartbeat; /* Lifecycle thread only. */
    uint32_t rejected_binding, rejected_acks, rejected_at, retry_after_ms; /* Lifecycle only. */
    uint32_t frames, configs, starts, full, contention, focuses, releases, focus_failed;
    uint32_t credit_acks, credit_rejected, credit_overrun, credit_failed, credit_error;
};

void r14_source_core_controller(struct r14_source_core *, const struct r14_focus_page *,
                                uint32_t pid, uint32_t now);
int r14_source_core_verified_controller(struct r14_source_core *, const struct r14_focus_page *,
                                        uint32_t pid, uint64_t start, uint32_t now);
void r14_source_core_tick(struct r14_source_core *, uint32_t now);
void r14_source_core_setup(struct r14_source_core *, uint32_t binding, uint32_t begin_ms);
void r14_source_core_lost(struct r14_source_core *, uint32_t binding);
void r14_source_core_disable(struct r14_source_core *);
int r14_source_core_main_focus(struct r14_source_core *, uint32_t binding, unsigned mode);
void r14_source_core_dispatch(struct r14_source_core *, uint32_t binding, uint32_t now,
                              int (*set_focus)(int));
uint32_t r14_source_core_pending(const struct r14_source_core *, uint32_t generation);
void r14_source_core_timing_epoch(struct r14_source_core *, uint32_t epoch);
int r14_source_core_timing(const struct r14_source_core *, struct r14_credit_timing *);
int r14_source_core_input_timing(const struct r14_source_core *, struct r14_input_timing *);
/* A successful delegate returns zero only after observing the native queue. */
void r14_source_core_ack(struct r14_source_core *, uint32_t binding, uint32_t now,
                         r14_ack_fn ack);
int r14_source_core_ack_owner(const struct r14_source_core *, uint32_t binding,
                              uint32_t generation, int session);
int r14_source_core_event(struct r14_source_core *, uint32_t binding, enum secondary_event,
                          int session, uint64_t stamp, uint64_t mono,
                          const uint8_t *bytes, unsigned size);

#endif
