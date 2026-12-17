#include "cp111_trace.h"

#include <inttypes.h>
#include <string.h>

static const char *const phases[] = {
    "stock_ready", "display_offer", "setup_111", "peer_connected", "sps", "first_idr",
    "most_ready", "first_tx", "teardown"
};
static const char *const statuses[] = {"pass", "fail", "skipped"};

void cp111_trace_init(struct cp111_trace *trace, uint32_t generation)
{
    memset(trace, 0, sizeof(*trace));
    trace->session_generation = generation;
}

int cp111_trace_mark(struct cp111_trace *trace, uint32_t generation, uint64_t monotonic_ms,
                    enum cp111_phase phase, enum cp111_status status, int32_t reason,
                    uint32_t detail1, uint32_t detail2)
{
    if (!trace || !generation || trace->session_generation != generation ||
        monotonic_ms < trace->last_ms || (unsigned)phase >= CP111_PHASE_COUNT ||
        (unsigned)status > CP111_SKIPPED || trace->updates == UINT32_MAX) return -1;

    struct cp111_stage_record record = {monotonic_ms, ++trace->updates, phase, status,
                                       reason, detail1, detail2};
    trace->latest[phase] = record;
    if (status == CP111_FAIL && !trace->first_failure.sequence) trace->first_failure = record;
    trace->last_ms = monotonic_ms;
    return 0;
}

static int write_record(FILE *output, const char *name, const struct cp111_stage_record *rec)
{
    if (!rec->sequence) return 0;
    return fprintf(output, "%s seq=%" PRIu32 " monotonic_ms=%" PRIu64 " phase=%s status=%s"
                   " reason=%" PRId32 " detail1=%" PRIu32 " detail2=%" PRIu32 "\n",
                   name, rec->sequence, rec->monotonic_ms, phases[rec->phase], statuses[rec->status],
                   rec->reason, rec->detail1, rec->detail2) < 0 ? -1 : 0;
}

int cp111_trace_write(const struct cp111_trace *trace, FILE *output)
{
    if (!trace || !output || !trace->session_generation) return -1;
    if (fprintf(output, "format=cp111-stages-v1 session_generation=%" PRIu32 " updates=%" PRIu32 "\n",
                trace->session_generation, trace->updates) < 0 ||
        write_record(output, "first_failure", &trace->first_failure)) return -1;
    for (unsigned i = 0; i < CP111_PHASE_COUNT; i++) {
        if (write_record(output, "latest", &trace->latest[i])) return -1;
    }
    return fflush(output) ? -1 : 0;
}
