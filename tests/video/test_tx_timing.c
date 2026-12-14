#define _POSIX_C_SOURCE 200809L
#include "tx_executor.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>

static atomic_uint ticks;
static atomic_int held;
static const struct timespec pause = {.tv_nsec = 1000000};

static uint64_t clock_ns(void)
{
    return (atomic_fetch_add(&ticks, 1) + 1) * UINT64_C(1000000);
}

static int driver(struct tx_job *job, const void *bytes)
{
    assert(((const unsigned char *)bytes)[0] == 0xa5);
    while (atomic_load(&held))
        nanosleep(&pause, NULL);
    if (job->id == 3)
        return AA_PERM_TX_EXPIRED;
    if (job->timing.epoch)
        job->timing.call_ns = clock_ns();
    return 1;
}

static struct tx_job run_job(struct tx_executor *executor, unsigned id, unsigned epoch)
{
    unsigned char data[AA_PERM_BLOCK_BYTES] = {0xa5};
    assert(tx_executor_submit(executor, 1, id, 2, -1, data, sizeof(data), NULL, epoch));
    assert(tx_executor_wait(executor, 500) == 0);
    struct tx_job job;
    assert(tx_executor_collect(executor, &job));
    assert(job.id == id && job.timing.epoch == epoch);
    return job;
}

int main(void)
{
    struct tx_executor *executor = tx_executor_start(driver, clock_ns);
    assert(executor);
#ifdef __QNXNTO__
    struct tx_priority wp = tx_executor_priority(executor);
    assert(wp.error == 0 && wp.after == wp.before + TX_PRIORITY_DELTA);
#endif
    struct tx_job job = run_job(executor, 1, 0);
    assert(job.result == 1 && atomic_load(&ticks) == 0);
    job = run_job(executor, 2, 7);
    assert(job.result == 1 && job.timing.queued_ns == 1000000 && job.timing.entered_ns == 2000000);
    assert(job.timing.call_ns == 3000000 && job.timing.returned_ns == 4000000);
    job = run_job(executor, 3, 8);
    assert(job.result == AA_PERM_TX_EXPIRED && job.timing.queued_ns == 5000000);
    assert(job.timing.entered_ns == 6000000 && !job.timing.call_ns && job.timing.returned_ns == 7000000);
    unsigned char data[AA_PERM_BLOCK_BYTES] = {0xa5};
    atomic_store(&held, 1);
    assert(tx_executor_submit(executor, 1, 4, 2, -1, data, sizeof(data), NULL, 0));
    assert(tx_executor_wait(executor, 2) == 0 && !tx_executor_collect(executor, &job));
    atomic_store(&held, 0);
    assert(tx_executor_wait(executor, 500) == 0 && tx_executor_collect(executor, &job));
    assert(job.id == 4 && job.result == 1 && atomic_load(&ticks) == 7);
    const struct aa_perm_tx_fence final_aa = {.record_accepted_aa = 1};
    assert(tx_executor_submit(executor, 1, 5, 2, -1, data, sizeof(data), &final_aa, 0));
    assert(tx_executor_wait(executor, 500) == 0 && tx_executor_collect(executor, &job));
    assert(job.id == 5 && job.result == 1 && job.timing.returned_ns == 8000000);
    assert(!job.timing.epoch && !job.timing.queued_ns && !job.timing.entered_ns && !job.timing.call_ns);
    assert(atomic_load(&ticks) == 8);
    assert(tx_executor_stop(executor));
    puts("PASS TX timestamps correlate with one job and accepted final AA gets one sample with debug disabled");
    puts("PASS TX completion wakes the controller; a pending driver keeps the short timeout");
}
