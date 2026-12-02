#ifndef AA_TX_EXECUTOR_H
#define AA_TX_EXECUTOR_H

#include "permanent_media.h"

/* TX_ENTERED means the worker owns the job. Its final fence can still
 * withhold the lower call. Only a result establishes actual submission. */
enum tx_job_state { TX_IDLE, TX_QUEUED, TX_ENTERED, TX_COMPLETE };

struct tx_job {
    uint32_t generation, id, view_epoch;
    int fd;
    int result;
    unsigned short size;
    struct aa_perm_tx_fence fence;
};
typedef int (*tx_driver_call)(const struct tx_job *, const void *);

struct tx_executor;
struct tx_executor *tx_executor_start(tx_driver_call driver);
int tx_executor_submit(struct tx_executor *, uint32_t generation, uint32_t id,
                       uint32_t view_epoch, int fd, const void *bytes, unsigned short size,
                       const struct aa_perm_tx_fence *);
int tx_executor_collect(struct tx_executor *, struct tx_job *);
void tx_executor_cancel_queued(struct tx_executor *);
enum tx_job_state tx_executor_state(struct tx_executor *);
int tx_executor_stop(struct tx_executor *);

#endif
