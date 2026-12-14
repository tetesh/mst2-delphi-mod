/* Host-only generator for the AID widget glyph atlas. */
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { MAX_GLYPHS = 1400, MAX_BITMAP = UINT16_MAX + 1u };
struct glyph {
    unsigned code, offset, width, height, advance;
    int x, y;
};

static const unsigned coverage[][2] = {
    {0x20, 0x7e}, {0xa0, 0x17f}, {0x370, 0x52f}, {0x1ea0, 0x1ef9}, {0x2013, 0x2026},
    {0x20ac, 0x20ac}, {0xfffd, 0xfffd}
};
static const unsigned numerals[][2] = {
    {0x20, 0x20}, {0x2c, 0x2e}, {0x30, 0x39}, {0xfffd, 0xfffd}
};
static const unsigned status[][2] = {{0x20, 0x7e}, {0x2026, 0x2026}, {0xfffd, 0xfffd}};

_Noreturn static void fail(const char *reason)
{
    fprintf(stderr, "%s\n", reason);
    exit(1);
}

static FT_Face open_weight(FT_Library library, const char *path, unsigned weight)
{
    FT_Face face;
    FT_MM_Var *variables;
    if (FT_New_Face(library, path, 0, &face) || FT_Get_MM_Var(face, &variables))
        fail("cannot open variable font");
    if (variables->num_axis != 1 || variables->axis[0].tag != FT_MAKE_TAG('w', 'g', 'h', 't'))
        fail("expected a single weight axis");
    FT_Fixed coordinate = (FT_Fixed)weight * 65536;
    if (FT_Set_Var_Design_Coordinates(face, 1, &coordinate))
        fail("cannot select font weight");
    FT_Done_MM_Var(library, variables);
    return face;
}

static void emit_font(FT_Face primary, FT_Face fallback, unsigned width, unsigned height,
                      unsigned line_height, const char *name,
                      const unsigned (*ranges)[2], size_t ranges_count)
{
    if (FT_Set_Pixel_Sizes(primary, width, height) || FT_Set_Pixel_Sizes(fallback, width, height))
        fail("cannot select font size");

    static struct glyph glyphs[MAX_GLYPHS];
    static uint8_t bitmap[MAX_BITMAP];
    unsigned bytes = 0, count = 0;
    for (size_t r = 0; r < ranges_count; ++r) {
        for (unsigned code = ranges[r][0]; code <= ranges[r][1]; ++code) {
            FT_Face face = primary;
            unsigned index = FT_Get_Char_Index(face, code);
            if (!index) {
                face = fallback;
                index = FT_Get_Char_Index(face, code);
            }
            if (!index && code == 0xfffd)
                index = FT_Get_Char_Index(face, '?');
            if (!index)
                continue;
            if (FT_Load_Glyph(face, index, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_NORMAL) ||
                FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL))
                fail("cannot rasterize glyph");
            FT_GlyphSlot slot = face->glyph;
            FT_Bitmap pict = slot->bitmap;
            unsigned pixels = pict.width * pict.rows;
            if (count == MAX_GLYPHS || pixels > 65u * 65u || bytes > UINT16_MAX ||
                bytes + (pixels + 1u) / 2u > MAX_BITMAP ||
                pict.pixel_mode != FT_PIXEL_MODE_GRAY || pict.pitch < 0 ||
                slot->advance.x < 0 || slot->advance.x > 63 * 64 ||
                slot->bitmap_left < -63 || slot->bitmap_left > 63 ||
                slot->bitmap_top < -63 || slot->bitmap_top > 63)
                fail("glyph exceeds the atlas record");

            glyphs[count++] = (struct glyph){
                .code = code, .offset = bytes, .width = pict.width, .height = pict.rows,
                .advance = (unsigned)((slot->advance.x + 32) / 64),
                .x = slot->bitmap_left, .y = slot->bitmap_top
            };
            for (unsigned i = 0; i < pixels; ++i) {
                unsigned sample = pict.buffer[(i / pict.width) * (unsigned)pict.pitch + i % pict.width];
                unsigned level = (sample * 15u + 127u) / 255u;
                if (i & 1u)
                    bitmap[bytes++] |= (uint8_t)(level << 4);
                else
                    bitmap[bytes] = (uint8_t)level;
            }
            bytes += pixels & 1u;
        }
    }

    printf("static const struct widget_glyph %s_glyphs[] = {\n", name);
    for (unsigned i = 0; i < count; ++i) {
        const struct glyph *g = &glyphs[i];
        printf("    {0x%04x, %u, %u, %u, %u, %d, %d},\n",
               g->code, g->offset, g->width, g->height, g->advance, g->x, g->y);
    }
    puts("};");

    printf("static const uint8_t %s_bitmap[] = {\n", name);
    for (unsigned i = 0; i < bytes; ++i) {
        if (i % 16 == 0)
            printf("    ");
        printf("0x%02x,%s", bitmap[i], (i + 1) % 16 == 0 || i + 1 == bytes ? "\n" : " ");
    }
    puts("};");
    printf("static const struct widget_font %s = {%s_glyphs, %s_bitmap, %u, %u};\n\n",
           name, name, name, count, line_height);
}

int main(int argc, char **argv)
{
    if (argc != 5)
        fail("usage: widget_font_gen Manrope.ttf Onest.ttf DejaVuSans.ttf DejaVuSans-Bold.ttf");
    FT_Library library;
    FT_Face fallback, fallback_bold;
    if (FT_Init_FreeType(&library) ||
        FT_New_Face(library, argv[3], 0, &fallback) ||
        FT_New_Face(library, argv[4], 0, &fallback_bold))
        fail("cannot open the DejaVu inputs");
    FT_Face regular = open_weight(library, argv[1], 500);
    FT_Face artist = open_weight(library, argv[1], 450);
    FT_Face title = open_weight(library, argv[1], 675);
    FT_Face status_font = open_weight(library, argv[1], 725);
    FT_Face numbers = open_weight(library, argv[2], 780);
    puts("/* Generated AID glyph atlas. Manrope, Onest and DejaVu derived data."
         "\n * See widget_font.LICENSE and widget_font.NOTES. */");
    emit_font(regular, fallback, 14, 15, 17, "widget_medium", coverage, sizeof(coverage) / sizeof(*coverage));
    emit_font(artist, fallback, 14, 14, 16, "widget_artist", coverage, sizeof(coverage) / sizeof(*coverage));
    emit_font(title, fallback_bold, 14, 16, 19, "widget_bold", coverage, sizeof(coverage) / sizeof(*coverage));
    emit_font(status_font, fallback_bold, 16, 16, 19, "widget_status", status, sizeof(status) / sizeof(*status));
    emit_font(numbers, fallback_bold, 37, 37, 37, "widget_large_digits", numerals, sizeof(numerals) / sizeof(*numerals));
    emit_font(numbers, fallback_bold, 29, 29, 29, "widget_medium_digits", numerals, sizeof(numerals) / sizeof(*numerals));
    emit_font(numbers, fallback_bold, 22, 22, 22, "widget_small_digits", numerals, sizeof(numerals) / sizeof(*numerals));
    emit_font(numbers, fallback_bold, 16, 16, 16, "widget_tiny_digits", numerals, sizeof(numerals) / sizeof(*numerals));
    FT_Done_Face(numbers);
    FT_Done_Face(status_font);
    FT_Done_Face(title);
    FT_Done_Face(artist);
    FT_Done_Face(regular);
    FT_Done_Face(fallback_bold);
    FT_Done_Face(fallback);
    FT_Done_FreeType(library);
    return 0;
}
