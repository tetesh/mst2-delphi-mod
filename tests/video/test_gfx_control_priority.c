#include "../../src/most/client/src/gfx_control_priority.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>

static int current, attempts, get_failure, set_failure;

int fixture_pthread_getschedparam(pthread_t thread, int *policy, struct sched_param *param)
{
    assert(pthread_equal(thread, pthread_self()));
    if (get_failure) return get_failure;
    *policy = SCHED_RR;
    param->sched_priority = current;
    return 0;
}

int fixture_pthread_setschedparam(pthread_t thread, int policy, const struct sched_param *param)
{
    assert(pthread_equal(thread, pthread_self()));
    assert(policy == SCHED_RR);
    ++attempts;
    if (set_failure) return set_failure;
    current = param->sched_priority;
    return 0;
}

int main(void)
{
    current = 10;
    struct gfx_control_priority r = gfx_control_raise_priority(12);
    assert(r.policy == SCHED_RR && r.before == 10 && r.after == 12 && r.error == 0);
    assert(attempts == 1);

    current = 13;
    r = gfx_control_raise_priority(12);
    assert(r.before == 13 && r.after == 13 && r.error == 0 && attempts == 1);

    current = 10;
    set_failure = EPERM;
    r = gfx_control_raise_priority(12);
    assert(r.before == 10 && r.after == 10 && r.error == EPERM && attempts == 2);

    get_failure = ESRCH;
    r = gfx_control_raise_priority(12);
    assert(r.before == -1 && r.after == -1 && r.error == ESRCH && attempts == 2);
    puts("PASS gfxclient managed-thread scheduling, policy preservation and refusal");
    return 0;
}
