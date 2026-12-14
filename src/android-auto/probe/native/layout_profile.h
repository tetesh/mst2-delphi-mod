#ifndef AA_R22_LAYOUT_PROFILE_H
#define AA_R22_LAYOUT_PROFILE_H

#include "r22_layout.h"

enum {
#if AID10_INPUT_480P || AID_VIDEO_800X480
    AA_SECONDARY_VIDEO_RESOLUTION = 1, /* VIDEO_800x480 */
#else
    AA_SECONDARY_VIDEO_RESOLUTION = 2, /* VIDEO_1280x720 */
#endif
    AA_SECONDARY_DISPLAY_DPI = AID10_INPUT_480P ? 130 : 134,
    AA_SECONDARY_VIDEO_FRAME_RATE = 2 /* 30 fps */
};

typedef void (*aa_video_add_configuration_fn)(void *, int, int, int, int, int, int, int);

static inline void aa_r22_offer_secondary_layout(void *video,
                                                 aa_video_add_configuration_fn add_configuration)
{
    /* UI insets annotate only the serialized secondary VideoConfig. */
    add_configuration(video, AA_SECONDARY_VIDEO_RESOLUTION, AA_SECONDARY_VIDEO_FRAME_RATE,
                      R22_LAYOUT_MARGIN_WIDTH, R22_LAYOUT_MARGIN_HEIGHT,
                      AA_SECONDARY_DISPLAY_DPI, 3, 10000);
}

#endif
