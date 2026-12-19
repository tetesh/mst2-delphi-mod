#ifndef MU0867_NATIVE_RETIREMENT_H
#define MU0867_NATIVE_RETIREMENT_H

#include "../arbiter/arbiter.h"
#include "../local-drain/most_drain_state.h"
#include "../native-writer/native_writer_state.h"

/* Immutable, coherent host samples only. Neither observer ABI carries the
 * operation token. A supervisor must independently establish this association,
 * process lifetimes, sole producer, and a <2 GiB bound on the entire stream.
 * Never use this type as a shared-memory layout or copy live Most fields. */
struct native_sample {
    struct arbiter_token stream;
    uint32_t allocation;
    struct native_writer_state writer;
    struct most_drain_state reader;
};

struct native_retirement {
    struct native_sample before_first_write, after_close, after_drain;
    uint32_t nav_pid, most_pid;
    /* Independent evidence of a submission barrier through the last sample.
     * A closed descriptor, display switch or elapsed time cannot assert this. */
    int submissions_blocked;
};

/* Offline replay into a serialized host arbiter already holding Native Close.
 * Returns a modeled close request or quarantine. Performs no I/O or effects. */
struct arbiter_result replay_native_retirement(struct arbiter *a,
                                               const struct native_retirement *record);

#endif
