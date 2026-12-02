#ifndef AA_R22_LAYOUT_H
#define AA_R22_LAYOUT_H

/* The phone renders a 302-line viewport centered at odd input y=209.
 * The VE composition copies its luma and adjusts the chroma phase. */
#define R22_LAYOUT_INPUT_WIDTH 1280u
#define R22_LAYOUT_INPUT_HEIGHT 720u
#define R22_LAYOUT_MARGIN_WIDTH 272
#define R22_LAYOUT_MARGIN_HEIGHT 418
#define R22_LAYOUT_SOURCE_X 136u
#define R22_LAYOUT_SOURCE_Y 209u
#define R22_LAYOUT_CONTENT_WIDTH 1008u
#define R22_LAYOUT_CONTENT_HEIGHT 302u
#define R22_LAYOUT_OUTPUT_WIDTH 1010u
#define R22_LAYOUT_OUTPUT_HEIGHT 376u
#define R22_LAYOUT_DEST_X 2u
#define R22_LAYOUT_DEST_Y 34u
#define R22_LAYOUT_PAD_TOP 34u
#define R22_LAYOUT_PAD_BOTTOM 40u
#define R22_LAYOUT_BLACK_Y 16u
#define R22_LAYOUT_BLACK_UV 128u

#if R22_LAYOUT_DEST_Y != R22_LAYOUT_PAD_TOP || R22_LAYOUT_DEST_Y + R22_LAYOUT_CONTENT_HEIGHT + R22_LAYOUT_PAD_BOTTOM != R22_LAYOUT_OUTPUT_HEIGHT
#error "R22 vertical fields must exactly fill the visible output"
#endif
#if R22_LAYOUT_SOURCE_X * 2u != R22_LAYOUT_MARGIN_WIDTH || R22_LAYOUT_MARGIN_WIDTH + R22_LAYOUT_CONTENT_WIDTH != R22_LAYOUT_INPUT_WIDTH
#error "R22 AA horizontal content must match the declared margins"
#endif
#if R22_LAYOUT_SOURCE_Y * 2u != R22_LAYOUT_MARGIN_HEIGHT || R22_LAYOUT_MARGIN_HEIGHT + R22_LAYOUT_CONTENT_HEIGHT != R22_LAYOUT_INPUT_HEIGHT
#error "R22 AA vertical content must match the declared margins"
#endif
#if (R22_LAYOUT_SOURCE_X | R22_LAYOUT_DEST_X | R22_LAYOUT_DEST_Y | R22_LAYOUT_CONTENT_WIDTH | R22_LAYOUT_CONTENT_HEIGHT) & 1u
#error "R25 horizontal source, destination and sizes must be chroma aligned"
#endif
#if (R22_LAYOUT_SOURCE_Y / 2u + R22_LAYOUT_CONTENT_HEIGHT / 2u + (R22_LAYOUT_SOURCE_Y & 1u)) > R22_LAYOUT_INPUT_HEIGHT / 2u
#error "R25 chroma interpolation must stay within the source plane"
#endif
#endif
