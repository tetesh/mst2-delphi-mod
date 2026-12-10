#include "gfx_control_priority.h"

#include <pthread.h>
#include <sched.h>

struct gfx_control_priority gfx_control_raise_priority(int target)
{
    struct gfx_control_priority result = {.policy = -1, .before = -1, .after = -1};
    const pthread_t self = pthread_self();
    struct sched_param params;
    result.error = pthread_getschedparam(self, &result.policy, &params);
    if (result.error)
        return result;

    result.before = result.after = params.sched_priority;
    if (params.sched_priority >= target)
        return result;

    params.sched_priority = target;
    result.error = pthread_setschedparam(self, result.policy, &params);
    if (!result.error) {
        result.after = -1;
        result.error = pthread_getschedparam(self, &result.policy, &params);
        if (!result.error)
            result.after = params.sched_priority;
    }
    return result;
}
