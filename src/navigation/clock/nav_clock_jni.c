#include "nav_monotonic.h"
extern int clock_gettime(int,void*);
/* ARM JNI jlong = signed 64 bit. No JNI table access, no allocation,
 * no initialization hooks and no hardware access outside the libc clock. */
__attribute__((visibility("default")))
long long Java_aidnav_NavMonotonicClock_readMillis(void *env,void *type){
 (void)env;(void)type;
 uint64_t ms;
 return nav_monotonic_read(clock_gettime,&ms)?(long long)ms:-1;
}
