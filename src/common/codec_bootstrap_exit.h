#ifndef AA_CODEC_BOOTSTRAP_EXIT_H
#define AA_CODEC_BOOTSTRAP_EXIT_H

#include <sys/wait.h>

enum { AA_CODEC_PRESTREAM_TIMEOUT = 5 };

static inline int aa_codec_can_retry_startup(int wait_status, int already_retried)
{
    return !already_retried && WIFEXITED(wait_status) &&
           WEXITSTATUS(wait_status) == AA_CODEC_PRESTREAM_TIMEOUT;
}

#endif
