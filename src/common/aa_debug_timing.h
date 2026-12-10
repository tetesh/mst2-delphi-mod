#ifndef AA_DEBUG_TIMING_H
#define AA_DEBUG_TIMING_H

#include "aa_debug_timing_stats.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define AA_DEBUG_TIMING_LEASE_FORMAT "aa-permanent-native-%s-timing.lease"
#define AA_DEBUG_TIMING_LEASE_MS UINT64_C(1800)

struct aa_debug_timing_lease {
    uint64_t pulse_ms;
    uint32_t epoch, reserved;
};

static inline uint64_t aa_debug_timing_now_ns(void)
{
    struct timespec time;
    return clock_gettime(CLOCK_MONOTONIC, &time) == 0 ?
           (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec : 0;
}

static inline int aa_debug_timing_boot(const char *boot)
{
    return strlen(boot) == 16 && strspn(boot, "0123456789abcdefABCDEF") == 16;
}

/* Called only from the report loops. The collector does the SD checks. */
static inline uint32_t aa_debug_timing_epoch(const char *boot, uint64_t now_ns)
{
    if (!now_ns || !aa_debug_timing_boot(boot))
        return 0;
    char path[80];
    snprintf(path, sizeof(path), "/dev/shmem/" AA_DEBUG_TIMING_LEASE_FORMAT, boot);
    int flags = O_RDONLY | O_NONBLOCK;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags);
    if (fd < 0)
        return 0;
    struct stat status;
    struct aa_debug_timing_lease lease = {0};
    ssize_t size = fstat(fd, &status) == 0 && S_ISREG(status.st_mode) &&
                   status.st_size == sizeof(lease) ? read(fd, &lease, sizeof(lease)) : -1;
    close(fd);
    const uint64_t now_ms = now_ns / UINT64_C(1000000);
    if (size != sizeof(lease) || lease.reserved || !lease.pulse_ms ||
        (now_ms >= lease.pulse_ms ? now_ms - lease.pulse_ms > AA_DEBUG_TIMING_LEASE_MS :
                                   lease.pulse_ms - now_ms > 25))
        return 0;
    return lease.epoch;
}

#endif
