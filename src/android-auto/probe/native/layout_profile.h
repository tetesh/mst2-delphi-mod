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

struct aa_cluster_layout {
    unsigned dpi, left, right, top, bottom;
};

static inline struct aa_cluster_layout aa_cluster_layout_defaults(void)
{
    return (struct aa_cluster_layout){
        AA_SECONDARY_DISPLAY_DPI, R22_LAYOUT_UI_SIDE_INSET, R22_LAYOUT_UI_SIDE_INSET,
        R22_LAYOUT_UI_TOP_INSET, R22_LAYOUT_UI_BOTTOM_INSET,
    };
}

static inline int aa_cluster_layout_valid(const struct aa_cluster_layout *layout)
{
    return layout->dpi >= 80 && layout->dpi <= 320 &&
           layout->left < R22_LAYOUT_CONTENT_WIDTH &&
           layout->right < R22_LAYOUT_CONTENT_WIDTH - layout->left &&
           layout->top < R22_LAYOUT_CONTENT_HEIGHT &&
           layout->bottom < R22_LAYOUT_CONTENT_HEIGHT - layout->top;
}

static inline void aa_r22_offer_secondary_layout(void *video,
                                                 aa_video_add_configuration_fn add_configuration,
                                                 const struct aa_cluster_layout *layout)
{
    /* UI insets annotate only the serialized secondary VideoConfig. */
    add_configuration(video, AA_SECONDARY_VIDEO_RESOLUTION, AA_SECONDARY_VIDEO_FRAME_RATE,
                      R22_LAYOUT_MARGIN_WIDTH, R22_LAYOUT_MARGIN_HEIGHT,
                      (int)layout->dpi, 3, 10000);
}

#endif
