#ifndef AA_R22_LAYOUT_H
#define AA_R22_LAYOUT_H

#ifndef AID_VIDEO_800X480
#define AID_VIDEO_800X480 0
#endif
#ifndef AID10_INPUT_480P
#define AID10_INPUT_480P 0
#endif

#ifndef AID10_WIDGETS
#define AID10_WIDGETS 0
#endif
#if AID10_WIDGETS && !AID10_INPUT_480P
#error "AID10 widgets require the experimental 480p phone stream"
#endif

#if AID_VIDEO_800X480 && AID10_INPUT_480P
#error "AID10 480p input requires the AID10 output format"
#endif

#if AID10_INPUT_480P || AID_VIDEO_800X480
#define R22_LAYOUT_INPUT_WIDTH 800u
#define R22_LAYOUT_INPUT_HEIGHT 480u
#else
#define R22_LAYOUT_INPUT_WIDTH 1280u
#define R22_LAYOUT_INPUT_HEIGHT 720u
#endif

#if AID_VIDEO_800X480
#define R22_LAYOUT_MARGIN_WIDTH 0
#define R22_LAYOUT_MARGIN_HEIGHT 0
#define R22_LAYOUT_SOURCE_X 0u
#define R22_LAYOUT_SOURCE_Y 0u
#define R22_LAYOUT_CONTENT_WIDTH R22_LAYOUT_INPUT_WIDTH
#define R22_LAYOUT_CONTENT_HEIGHT R22_LAYOUT_INPUT_HEIGHT
#define R22_LAYOUT_DEST_CONTENT_WIDTH R22_LAYOUT_CONTENT_WIDTH
#define R22_LAYOUT_DEST_CONTENT_HEIGHT R22_LAYOUT_CONTENT_HEIGHT
#define R22_LAYOUT_OUTPUT_WIDTH 800u
#define R22_LAYOUT_OUTPUT_HEIGHT 480u
#define R22_LAYOUT_CODED_WIDTH 800u
#define R22_LAYOUT_CODED_HEIGHT 480u
#define R22_LAYOUT_DEST_X 0u
#define R22_LAYOUT_DEST_Y 0u
#define R22_LAYOUT_PAD_TOP 0u
#define R22_LAYOUT_PAD_BOTTOM 0u
#define R22_LAYOUT_UI_SIDE_INSET 127
#define R22_LAYOUT_UI_TOP_INSET 52
#define R22_LAYOUT_UI_BOTTOM_INSET 82
#else
#if AID10_WIDGETS
/* Copy the centered map at native scale. The overlay compositor feathers
 * the shoulders of the panels into the map below its top edge. */
#define R22_LAYOUT_MARGIN_WIDTH 96
#define R22_LAYOUT_MARGIN_HEIGHT 182
#define R22_LAYOUT_SOURCE_X 48u
#define R22_LAYOUT_SOURCE_Y 91u
#define R22_LAYOUT_CONTENT_WIDTH 704u
#define R22_LAYOUT_CONTENT_HEIGHT 298u
#define R22_LAYOUT_UI_SIDE_INSET 222
#define R22_LAYOUT_DEST_X 154u
#elif AID10_INPUT_480P
/* Copy the centered phone viewport at native size, with black side fields. */
#define R22_LAYOUT_MARGIN_WIDTH 0
#define R22_LAYOUT_MARGIN_HEIGHT 182
#define R22_LAYOUT_SOURCE_X 0u
#define R22_LAYOUT_SOURCE_Y 91u
#define R22_LAYOUT_CONTENT_WIDTH 800u
#define R22_LAYOUT_CONTENT_HEIGHT 298u
#define R22_LAYOUT_UI_SIDE_INSET 270
#define R22_LAYOUT_DEST_X 106u
#else
/* The phone renders a centered viewport. The VE composition copies luma
 * directly and interpolates chroma across adjacent rows at odd source Y. */
#define R22_LAYOUT_MARGIN_WIDTH 272
#define R22_LAYOUT_MARGIN_HEIGHT 422
#define R22_LAYOUT_SOURCE_X 136u
#define R22_LAYOUT_SOURCE_Y 211u
#define R22_LAYOUT_CONTENT_WIDTH 1008u
#define R22_LAYOUT_CONTENT_HEIGHT 298u
#define R22_LAYOUT_UI_SIDE_INSET 374
#define R22_LAYOUT_DEST_X 2u
#endif
#define R22_LAYOUT_DEST_CONTENT_WIDTH R22_LAYOUT_CONTENT_WIDTH
#define R22_LAYOUT_DEST_CONTENT_HEIGHT R22_LAYOUT_CONTENT_HEIGHT
#define R22_LAYOUT_OUTPUT_WIDTH 1010u
#define R22_LAYOUT_OUTPUT_HEIGHT 376u
#define R22_LAYOUT_CODED_WIDTH 1024u
#define R22_LAYOUT_CODED_HEIGHT 384u
#define R22_LAYOUT_DEST_Y 38u
#define R22_LAYOUT_PAD_TOP 38u
#define R22_LAYOUT_PAD_BOTTOM 40u
#define R22_LAYOUT_UI_TOP_INSET 0
#define R22_LAYOUT_UI_BOTTOM_INSET 0
#endif
#define R22_LAYOUT_BLACK_Y 16u
#define R22_LAYOUT_BLACK_UV 128u

#if R22_LAYOUT_DEST_X + R22_LAYOUT_DEST_CONTENT_WIDTH > R22_LAYOUT_OUTPUT_WIDTH
#error "R22 horizontal content must fit the visible output"
#endif
#if R22_LAYOUT_OUTPUT_WIDTH > R22_LAYOUT_CODED_WIDTH || R22_LAYOUT_OUTPUT_HEIGHT > R22_LAYOUT_CODED_HEIGHT
#error "R22 visible output must fit the coded raster"
#endif
#if R22_LAYOUT_DEST_Y != R22_LAYOUT_PAD_TOP || R22_LAYOUT_DEST_Y + R22_LAYOUT_DEST_CONTENT_HEIGHT + R22_LAYOUT_PAD_BOTTOM != R22_LAYOUT_OUTPUT_HEIGHT
#error "R22 vertical fields must exactly fill the visible output"
#endif
#if R22_LAYOUT_SOURCE_X * 2u != R22_LAYOUT_MARGIN_WIDTH || R22_LAYOUT_MARGIN_WIDTH + R22_LAYOUT_CONTENT_WIDTH != R22_LAYOUT_INPUT_WIDTH
#error "R22 AA horizontal content must match the declared margins"
#endif
#if R22_LAYOUT_SOURCE_Y * 2u != R22_LAYOUT_MARGIN_HEIGHT || R22_LAYOUT_MARGIN_HEIGHT + R22_LAYOUT_CONTENT_HEIGHT != R22_LAYOUT_INPUT_HEIGHT
#error "R22 AA vertical content must match the declared margins"
#endif
#if (R22_LAYOUT_SOURCE_X | R22_LAYOUT_DEST_X | R22_LAYOUT_DEST_Y | R22_LAYOUT_CONTENT_WIDTH | R22_LAYOUT_CONTENT_HEIGHT | R22_LAYOUT_DEST_CONTENT_WIDTH | R22_LAYOUT_DEST_CONTENT_HEIGHT) & 1u
#error "R25 horizontal source, destination and sizes must be chroma aligned"
#endif
#if AID10_INPUT_480P && (R22_LAYOUT_SOURCE_Y & 1u) == 0
#error "Centered 800x298 crop requires its odd source Y phase correction"
#endif
#if (R22_LAYOUT_SOURCE_Y / 2u + R22_LAYOUT_CONTENT_HEIGHT / 2u + (R22_LAYOUT_SOURCE_Y & 1u)) > R22_LAYOUT_INPUT_HEIGHT / 2u
#error "R25 chroma interpolation must stay within the source plane"
#endif
#endif
