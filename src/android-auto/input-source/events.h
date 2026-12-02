#ifndef AA_SECONDARY_NATIVE_OWNER_EVENTS_H
#define AA_SECONDARY_NATIVE_OWNER_EVENTS_H

#include <stdint.h>

enum secondary_event {
    SECONDARY_SETUP, SECONDARY_CONFIGURATION, SECONDARY_BEGIN, SECONDARY_CONFIG,
    SECONDARY_FRAME, SECONDARY_STOP, SECONDARY_FOCUS, SECONDARY_VIDEO_DESTROY,
};

typedef void (*secondary_notify)(void *, enum secondary_event, int, uint64_t,
                                 const uint8_t *, unsigned);

#ifdef __cplusplus
extern "C" {
#endif
void *secondary_make_video_callback(void *context, secondary_notify notify);
#ifdef __cplusplus
}
#endif

#endif
