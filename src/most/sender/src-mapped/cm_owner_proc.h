#ifndef AA_CM_OWNER_PROC_H
#define AA_CM_OWNER_PROC_H

#include <stdint.h>

#define CM_PROC_MAX_AGE_MS 300u

enum cm_proc_state { CM_PROC_INVALID = -1, CM_PROC_PENDING, CM_PROC_VALID };

struct cm_proc_key {
    uint64_t boot, parent_start, child_start;
    uint32_t generation, parent_pid, child_pid;
};

/* Single controller, one queued or running procfs request. The controller
 * never waits for the worker. A stopped worker owns only static storage. */
int cm_proc_start(void);
enum cm_proc_state cm_proc_poll(const struct cm_proc_key *key, uint32_t now);
void cm_proc_stop(void);

#endif
