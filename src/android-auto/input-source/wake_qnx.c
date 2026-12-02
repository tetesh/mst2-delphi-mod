#include "wake.h"

#include <errno.h>
#include <semaphore.h>
#include <time.h>

static sem_t notification;

int aa_live_wake_init(void)
{
    return sem_init(&notification, 0, 0);
}

int aa_live_wake_post(void)
{
    int saved = errno;
    int result = sem_post(&notification);
    errno = saved;
    return result;
}

int aa_live_wake_wait(uint64_t deadline_ns)
{
    const uint64_t second = UINT64_C(1000000000);
    const struct timespec deadline = {
        .tv_sec = (time_t)(deadline_ns / second),
        .tv_nsec = (long)(deadline_ns % second)
    };
    if (!sem_timedwait_monotonic(&notification, &deadline))
        return 1;
    return errno == ETIMEDOUT || errno == EINTR ? 0 : -1;
}
