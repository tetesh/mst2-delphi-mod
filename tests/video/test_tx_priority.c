#define _POSIX_C_SOURCE 200809L
#include "tx_executor.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>

static int mock_policy = SCHED_RR, mock_prio = 10, set_rc;
static int get_calls, set_calls, last_set_prio;

int mock_getschedparam(pthread_t t, int *policy, struct sched_param *p)
{
    (void)t; ++get_calls; *policy = mock_policy; p->sched_priority = mock_prio; return 0;
}
int mock_setschedparam(pthread_t t, int policy, const struct sched_param *p)
{
    (void)t;
    assert(policy == mock_policy);
    ++set_calls; last_set_prio = p->sched_priority;
    if (!set_rc) mock_prio = p->sched_priority;
    return set_rc;
}

static int driver(struct tx_job *job, const void *bytes)
{
    (void)job; (void)bytes; return 1;
}

int main(void)
{
    struct tx_priority pr;
#if defined(AA_MOST_TARGET_PRIORITY)
    assert(tx_priority_raise(TX_PRIORITY_DELTA, &pr) == 0);
    assert(pr.policy == SCHED_RR && pr.before == 10 && pr.after == AA_MOST_TARGET_PRIORITY);
    assert(set_calls == 1 && last_set_prio == AA_MOST_TARGET_PRIORITY);
    assert(tx_priority_raise(TX_PRIORITY_DELTA, &pr) == 0);
    assert(pr.before == AA_MOST_TARGET_PRIORITY && pr.after == AA_MOST_TARGET_PRIORITY);

    mock_prio = AA_MOST_TARGET_PRIORITY + 1;
    assert(tx_priority_raise(TX_PRIORITY_DELTA, &pr) == 0);
    assert(pr.before == mock_prio && pr.after == mock_prio && set_calls == 1);

    set_rc = EPERM; mock_prio = 10;
    assert(tx_priority_raise(TX_PRIORITY_DELTA, &pr) == EPERM);
    assert(pr.before == 10 && pr.after == 10 && pr.error == EPERM);
    assert(last_set_prio == AA_MOST_TARGET_PRIORITY);
    set_rc = 0;
    mock_prio = AA_MOST_TARGET_PRIORITY - 1;
#else
    assert(tx_priority_raise(2, &pr) == 0);
    assert(pr.policy == SCHED_RR && pr.before == 10 && pr.after == 12 && pr.error == 0);
    assert(set_calls == 1 && last_set_prio == 12);

    set_rc = EPERM; mock_prio = 10;
    assert(tx_priority_raise(2, &pr) == EPERM);
    assert(pr.before == 10 && pr.after == 10 && pr.error == EPERM);
    set_rc = 0;
#endif

    struct tx_executor *ex = tx_executor_start(driver, NULL);
    assert(ex);
    struct tx_priority wp = tx_executor_priority(ex);
#if defined(AA_MOST_TARGET_PRIORITY)
    assert(wp.error == 0 && wp.policy == mock_policy && wp.before == AA_MOST_TARGET_PRIORITY - 1);
    assert(wp.after == AA_MOST_TARGET_PRIORITY);
    assert(tx_executor_stop(ex));
    puts("PASS MOST target priority recorded; refusal and inherited >= target preserve the old priority");
#else
    assert(wp.error == 0 && wp.after == wp.before + TX_PRIORITY_DELTA);
    assert(tx_executor_stop(ex));
    puts("PASS MOST priority raise +2 recorded; refusal keeps old priority; worker raises itself");
#endif
}
