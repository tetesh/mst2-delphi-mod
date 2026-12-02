#ifndef AIDNAV_NATIVE_STATE_H
#define AIDNAV_NATIVE_STATE_H
#include "nav_video_wire.h"
struct nav_native_state{uint64_t nonce;uint32_t context,sequence,token;uint16_t label,width,cm_sender;unsigned flags,pending_cm;};
void nav_native_init(struct nav_native_state*,uint64_t,uint32_t);
void nav_native_lease(struct nav_native_state*,uint32_t,uint16_t,uint16_t);
void nav_native_cm_begin(struct nav_native_state*,uint16_t);
int nav_native_cm(struct nav_native_state*,unsigned,uint32_t,unsigned,unsigned,unsigned,unsigned,const unsigned char*,size_t);
void nav_native_map(struct nav_native_state*,int);
void nav_native_retire(struct nav_native_state*);
size_t nav_native_frame(struct nav_native_state*,unsigned char*,size_t);
/* Timed state is advanced only when a native owner samples the authority.
 * Encoding/retrying the same observation cannot refresh its age. */
struct nav_native_observation{
 uint64_t at;
 uint32_t epoch,token;
 uint16_t label,width;
 unsigned available,seen;
};
size_t nav_native_sample_frame(struct nav_native_state*,struct nav_native_observation*,
 unsigned char*,size_t,uint64_t);
#endif
