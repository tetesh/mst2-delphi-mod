#ifndef AA_R22_LAYOUT_PROFILE_H
#define AA_R22_LAYOUT_PROFILE_H

#include "r22_layout.h"

enum { AA_SECONDARY_DISPLAY_DPI = 134 };

typedef void (*aa_video_add_configuration_fn)(void *, int, int, int, int, int, int, int);

static inline void aa_r22_offer_secondary_layout(void *video,
                                                 aa_video_add_configuration_fn add_configuration)
{
    /* UI insets annotate only the serialized secondary VideoConfig. */
    add_configuration(video, 2, 2, R22_LAYOUT_MARGIN_WIDTH,
                      R22_LAYOUT_MARGIN_HEIGHT, AA_SECONDARY_DISPLAY_DPI, 3, 10000);
}

#endif
