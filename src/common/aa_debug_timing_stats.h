#ifndef AA_DEBUG_TIMING_STATS_H
#define AA_DEBUG_TIMING_STATS_H

#include <stdint.h>

struct aa_debug_timing_stat {
    uint32_t count, min_us, max_us;
    uint64_t total_us;
};
static inline void aa_debug_timing_add(struct aa_debug_timing_stat *stat, uint64_t elapsed_ns)
{
    if (elapsed_ns > UINT64_C(10000000000) || stat->count == UINT32_MAX)
        return;
    uint32_t elapsed_us = (uint32_t)(elapsed_ns / 1000);
    if (!stat->count || elapsed_us < stat->min_us)
        stat->min_us = elapsed_us;
    if (elapsed_us > stat->max_us)
        stat->max_us = elapsed_us;
    stat->count++;
    stat->total_us += elapsed_us;
}

#endif
