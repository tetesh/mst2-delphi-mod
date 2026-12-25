#ifndef AA_R14_DIRECT_H
#define AA_R14_DIRECT_H

#include "events.h"

int r14_direct_enabled(void);
int r14_direct_start(const char *bootstrap, const char *tables, const char *status,
                     void (*dispatch_ack)(void));
int r14_direct_accepting(void);
#if AID10_SPEED_LIMIT
uint32_t r14_direct_speed_generation(void);
void r14_direct_speed_sign(unsigned kmh, unsigned red, uint64_t captured_ms, uint32_t generation);
void r14_direct_speed_limit(unsigned kmh, uint64_t captured_ms, uint32_t generation);
#endif
/* Stable after successful initialization. Same validated epoch as the ring. */
const char *r14_direct_boot_hex(void);
enum r14_video_focus_display { R14_FOCUS_MAIN, R14_FOCUS_CLUSTER };
void r14_direct_focus_observer_ready(int bound);
void r14_direct_focus_request_seen(enum r14_video_focus_display display, unsigned mode, unsigned reason);
void r14_direct_focus_indication_seen(enum r14_video_focus_display display, unsigned mode,
                                      unsigned unsolicited, int accepted);
void r14_direct_navigation_focus_seen(unsigned mode, int accepted);
void r14_direct_setup(uint32_t binding, uint32_t begin_ms);
void r14_direct_lost(uint32_t binding);
int r14_direct_main_focus(uint32_t binding, unsigned mode);
void r14_direct_dispatch(uint32_t binding, int (*set_focus)(int));
void r14_direct_ack(uint32_t binding, int (*ack)(uint32_t, uint32_t, int));
int r14_direct_ack_thread(void);
int r14_direct_ack_owner(uint32_t binding, uint32_t generation, int session);
void r14_direct_wait_ack(void);
void r14_direct_event(uint32_t binding, enum secondary_event, int session, uint64_t stamp,
                       const uint8_t *bytes, unsigned size);

#endif
