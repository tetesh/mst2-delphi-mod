#ifndef AIDNAV_MONOTONIC_H
#define AIDNAV_MONOTONIC_H
#include <stdint.h>
/* Shared by the ARM/QNX producer and the J9 JNI clock: QNX 6 ARM32
 * timespec ABI and CLOCK_MONOTONIC=2. Never substitute a wall/TSD clock. */
static inline int nav_monotonic_read(int (*gettime)(int,void*),uint64_t *ms){
 struct {long s,ns;} ts;
 if(gettime(2,&ts)||ts.s<0||ts.ns<0||ts.ns>=1000000000l)return 0;
 *ms=(uint64_t)(unsigned long)ts.s*1000u+(unsigned long)ts.ns/1000000u;
 return 1;
}
#endif
