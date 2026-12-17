#ifndef CP111_TRACE_H
#define CP111_TRACE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* A bounded, per-session trace. The caller serializes access on the owner
 * thread and hands the snapshot to the existing diagnostics collector. */
enum cp111_phase {
    CP111_READY, CP111_OFFER, CP111_SETUP, CP111_PEER, CP111_SPS, CP111_FIRST_IDR,
    CP111_MOST_READY, CP111_FIRST_TX, CP111_TEARDOWN, CP111_PHASE_COUNT
};
enum cp111_status { CP111_PASS, CP111_FAIL, CP111_SKIPPED };

struct cp111_stage_record {
    uint64_t monotonic_ms;
    uint32_t sequence;
    enum cp111_phase phase;
    enum cp111_status status;
    int32_t reason;
    uint32_t detail1, detail2;
};

struct cp111_trace {
    uint32_t session_generation;
    struct cp111_stage_record latest[CP111_PHASE_COUNT];
    struct cp111_stage_record first_failure;
    uint64_t last_ms;
    uint32_t updates;
};

void cp111_trace_init(struct cp111_trace *, uint32_t generation);
int cp111_trace_mark(struct cp111_trace *, uint32_t generation, uint64_t monotonic_ms,
                    enum cp111_phase, enum cp111_status, int32_t reason,
                    uint32_t detail1, uint32_t detail2);
int cp111_trace_write(const struct cp111_trace *, FILE *output);

#endif
