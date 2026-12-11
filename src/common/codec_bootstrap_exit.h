#ifndef AA_CODEC_BOOTSTRAP_EXIT_H
#define AA_CODEC_BOOTSTRAP_EXIT_H

#include <stdint.h>
#include <sys/wait.h>

enum { AA_CODEC_PRESTREAM_TIMEOUT = 5 };

static inline int aa_codec_can_retry_startup(int wait_status)
{
    return WIFEXITED(wait_status) && WEXITSTATUS(wait_status) == AA_CODEC_PRESTREAM_TIMEOUT;
}

static inline uint32_t aa_codec_next_retry_delay(uint32_t previous_ms)
{
    if (!previous_ms)
        return 1000u;
    return previous_ms < 6000u ? previous_ms * 2u : 12000u;
}

#endif
