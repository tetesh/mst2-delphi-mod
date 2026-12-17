#ifndef CARPLAY_VIDEO_PROFILE_H
#define CARPLAY_VIDEO_PROFILE_H

#include "r22_layout.h"

/* Stream 111 is passed through to the same MOST output raster as AA. */
#define CP_VIDEO_WIDTH R22_LAYOUT_OUTPUT_WIDTH
#define CP_VIDEO_HEIGHT R22_LAYOUT_OUTPUT_HEIGHT
#define CP_VIDEO_CODED_WIDTH R22_LAYOUT_CODED_WIDTH
#define CP_VIDEO_CODED_HEIGHT R22_LAYOUT_CODED_HEIGHT
#define CP_VIDEO_FPS 25u

#if AID_VIDEO_800X480
/* Approximate the existing AID10 raster's mm per pixel (244/1010,
 * 91/376). These values describe the advertised viewport and require
 * physical validation. */
#define CP_VIDEO_WIDTH_MM 193u
#define CP_VIDEO_HEIGHT_MM 116u
#else
#define CP_VIDEO_WIDTH_MM 244u
#define CP_VIDEO_HEIGHT_MM 91u
#endif

#endif
