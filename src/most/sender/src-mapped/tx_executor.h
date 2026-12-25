#ifndef AA_TX_EXECUTOR_H
#define AA_TX_EXECUTOR_H

#include "permanent_media.h"

/* TX_ENTERED means the worker owns the job. Its final fence can still
 * withhold the lower call. Only a result establishes actual submission. */
#define AA_TX_RESOURCES 1
enum tx_operation { TX_MEDIA, TX_OPEN, TX_CLOSE };
enum tx_job_state { TX_IDLE, TX_QUEUED, TX_ENTERED, TX_COMPLETE };

struct tx_timing {
    uint32_t epoch;
    uint64_t queued_ns, entered_ns, call_ns, returned_ns;
};

/* Scheduling priority of the event-driven MOST threads, raised above the
 * CPU-heavy decoder/VE so short submit/collect bursts are not queued behind
 * long decode slices on the single core. AA_MOST_TARGET_PRIORITY overrides
 * the relative increase with an absolute lower bound when defined. */
enum { TX_PRIORITY_DELTA = 1 };
struct tx_priority {
    int policy, before, after, error;
};
int tx_priority_raise(int delta, struct tx_priority *out);

struct tx_job {
    enum tx_operation operation;
    uint32_t generation, id, view_epoch;
    int fd;
    int result;
    unsigned short size;
    struct aa_perm_tx_fence fence;
    struct tx_timing timing;
};
/* For TX_OPEN, bytes=NULL: return 1 only when the resource entry fence
 * permits open now; otherwise return AA_PERM_TX_CANCELLED (no lower entry).
 * TX_CLOSE never invokes the forward-admission callback. */
typedef int (*tx_driver_call)(struct tx_job *, const void *);
typedef uint64_t (*tx_timing_clock)(void);

struct tx_executor;
struct tx_executor *tx_executor_start(tx_driver_call driver, tx_timing_clock clock);
int tx_executor_submit(struct tx_executor *, uint32_t generation, uint32_t id,
                       uint32_t view_epoch, int fd, const void *bytes, unsigned short size,
                       const struct aa_perm_tx_fence *, uint32_t timing_epoch);
/* Resource calls share the one executor and its ownership fence. OPEN results
 * transfer one FD to the controller; CLOSE returns fd=-1 only on success. */
int tx_executor_submit_resource(struct tx_executor *, enum tx_operation operation,
                                uint32_t generation, uint32_t id, int fd,
                                const struct aa_perm_tx_fence *entry);
int tx_executor_collect(struct tx_executor *, struct tx_job *);
/* Controller only. Return zero on completion or timeout; the result is collected separately. */
int tx_executor_wait(struct tx_executor *, unsigned timeout_ms);
struct tx_priority tx_executor_priority(struct tx_executor *);
void tx_executor_cancel_queued(struct tx_executor *);
enum tx_job_state tx_executor_state(struct tx_executor *);
int tx_executor_stop(struct tx_executor *);

#endif
