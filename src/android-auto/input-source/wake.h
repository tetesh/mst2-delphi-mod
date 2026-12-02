#ifndef AA_LIVE_WAKE_H
#define AA_LIVE_WAKE_H

#include <stdint.h>

/* The source and its unnamed semaphore have process lifetime. */
int aa_live_wake_init(void);
int aa_live_wake_post(void);

/* Absolute CLOCK_MONOTONIC deadline. Return 1 for a taken notification,
 * 0 for timeout or interruption, and -1 for an unexpected wait error. */
int aa_live_wake_wait(uint64_t deadline_ns);

#endif
