#define _POSIX_C_SOURCE 200809L

#include "ve_trace.h"
#include "core/ve_client.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <time.h>

int ve_now_ms(void *context, uint64_t *now)
{
    struct timespec ts;
    (void)context;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return VE_E_IO;
    *now = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
    return VE_OK;
}

int64_t ve_elapsed_ms(uint64_t started)
{
    uint64_t now;
    int saved_errno = errno;
    int result = ve_now_ms(NULL, &now);
    errno = saved_errno;
    if (result != VE_OK || started == UINT64_MAX || now < started)
        return -1;
    return (int64_t)(now - started);
}

#if HWVE_WORKER_DIAGNOSTICS
uint64_t ve_now_ns(void)
{
    const uint64_t ns_per_second = UINT64_C(1000000000);
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) || (uint64_t)ts.tv_nsec >= ns_per_second ||
        (uint64_t)ts.tv_sec >= UINT64_MAX / ns_per_second)
        return 0;
    return (uint64_t)ts.tv_sec * ns_per_second + (uint64_t)ts.tv_nsec;
}
#endif

void ve_trace(FILE *log, const char *format, ...)
{
    uint64_t now;
    va_list args;
    int saved_errno;

    if (!log)
        return;
    saved_errno = errno;
    if (ve_now_ms(NULL, &now) == VE_OK)
        fprintf(log, "VE_DIAG t_ms=%" PRIu64 " ", now);
    else
        fputs("VE_DIAG t_ms=unavailable ", log);
    va_start(args, format);
    vfprintf(log, format, args);
    va_end(args);
    fputc('\n', log);
    fflush(log);
    errno = saved_errno;
}
