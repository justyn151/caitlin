/* font.h - built-in 1-bit bitmap fonts (baked by tools/fontbake.c). */
#ifndef CEDIT_FONT_H
#define CEDIT_FONT_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *name;
    int width, height;          /* cell size in pixels at 1x (width <= 16) */
    int count;                  /* number of glyphs */
    const uint32_t *codepoints; /* sorted ascending */
    const uint8_t *rows;        /* per glyph: height rows of FONT_ROW_BYTES(f) bytes,
                                   bit 7 of the first byte = leftmost pixel */
} Font;

#define FONT_ROW_BYTES(f) (((f)->width + 7) / 8)

extern const Font font_xga_12x20;
extern const Font font_ter_8x14, font_ter_8x16, font_ter_10x18, font_ter_10x20;
extern const Font font_ter_11x22, font_ter_12x24, font_ter_14x28, font_ter_16x32;

/* Index of the glyph for codepoint cp, or -1 if the font doesn't have it. */
int font_glyph_index(const Font *f, uint32_t cp);

/* Is pixel (x, y) of glyph g set? */
static inline int font_pixel(const Font *f, int g, int x, int y)
{
    int bpr = FONT_ROW_BYTES(f);
    uint8_t byte = f->rows[((size_t)g * (size_t)f->height + (size_t)y) * (size_t)bpr + (size_t)(x / 8)];
    return (byte >> (7 - x % 8)) & 1;
}

#endif
