#ifndef AA_R27_OBSERVER_VALUES_H
#define AA_R27_OBSERVER_VALUES_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define R27_CONTROLLER_STATUS_LIMIT 512u

/* Stamps and the clock share a wrapping 32-bit local monotonic timebase.
 * A future stamp or one outside the unambiguous half-range is unavailable. */
static inline uint32_t r27_observer_age_ms(uint32_t now, uint32_t stamp)
{
    uint32_t age = now - stamp;
    return now && stamp && age <= INT32_MAX ? age : UINT32_MAX;
}

static inline int r27_observer_matches_parent(const char *line, const char *boot,
                                              uint32_t pid, uint64_t start)
{
    if (!pid || !start)
        return 0;
    char boot_field[24], pid_field[20], start_field[25];
    snprintf(boot_field, sizeof(boot_field), " boot=%s ", boot);
    snprintf(pid_field, sizeof(pid_field), " parent=%u ", (unsigned)pid);
    snprintf(start_field, sizeof(start_field), " start=%016llx ", (unsigned long long)start);
    return strstr(line, boot_field) && strstr(line, pid_field) && strstr(line, start_field);
}

#endif
