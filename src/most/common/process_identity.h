#ifndef AA_PROCESS_IDENTITY_H
#define AA_PROCESS_IDENTITY_H

#include <stdint.h>

enum process_identity_result { PROCESS_UNKNOWN, PROCESS_LIVE_SAME, PROCESS_DEAD, PROCESS_REUSED };

uint64_t process_identity_start(uint32_t pid);
enum process_identity_result process_identity_check(uint32_t pid, uint64_t start);

#endif
