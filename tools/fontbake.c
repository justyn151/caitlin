/* fontbake.c - turns a pixel-outline TTF (Ultimate Oldschool PC Font Pack "Px"
 * fonts) into a 1-bit C array for cedit.
 *
 *   fontbake <font.ttf> <c_name> <display name> <cell_w> <cell_h>   >> out.c
 *
 * Rasterizes every glyph at its native size (one font pixel = one bitmap pixel)
 * and writes each pixel row as (cell_w + 7) / 8 bytes, left to right, bit 7 of
 * the first byte = leftmost pixel. Cells up to 16 pixels wide are supported.
 */
#define STB_TRUETYPE_IMPLEMENTATION
#include "../vendor/stb/stb_truetype.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc((size_t)n);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    return buf;
}

int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "usage: fontbake font.ttf c_name \"Display Name\" cell_w cell_h\n");
        return 1;
    }
    const char *cname = argv[2], *dname = argv[3];
    int cw = atoi(argv[4]), ch = atoi(argv[5]);
    if (cw < 1 || cw > 16 || ch < 1 || ch > 64) {
        fprintf(stderr, "fontbake: bad cell size\n");
        return 1;
    }

    unsigned char *ttf = read_file(argv[1]);
    stbtt_fontinfo font;
    if (!ttf || !stbtt_InitFont(&font, ttf, stbtt_GetFontOffsetForIndex(ttf, 0))) {
        fprintf(stderr, "fontbake: cannot load %s\n", argv[1]);
        return 1;
    }

    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &gap);
    float scale = (float)ch / (float)(ascent - descent);
    int baseline = (int)(ascent * scale + 0.5f);

    static unsigned cps[0x10000];
    int count = 0;
    for (unsigned cp = 0x20; cp <= 0xFFFF; cp++) {
        if (cp >= 0xD800 && cp <= 0xDFFF)
            continue;
        if (stbtt_FindGlyphIndex(&font, (int)cp))
            cps[count++] = cp;
    }

    printf("\n/* %s: %d glyphs, %dx%d, from %s */\n", dname, count, cw, ch, argv[1]);
    printf("static const uint32_t %s_cp[%d] = {", cname, count);
    for (int i = 0; i < count; i++)
        printf("%s0x%04X,", i % 10 ? " " : "\n    ", cps[i]);
    printf("\n};\n");

    int bpr = (cw + 7) / 8; /* bytes per pixel row */
    printf("static const uint8_t %s_rows[%d] = {", cname, count * ch * bpr);
    unsigned char *cell = malloc((size_t)(cw * ch));
    for (int i = 0; i < count; i++) {
        memset(cell, 0, (size_t)(cw * ch));
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBox(&font, (int)cps[i], scale, scale, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char *g = calloc((size_t)(gw * gh), 1);
            stbtt_MakeCodepointBitmap(&font, g, gw, gh, gw, scale, scale, (int)cps[i]);
            for (int y = 0; y < gh; y++) {
                for (int x = 0; x < gw; x++) {
                    int cx = x0 + x, cy = baseline + y0 + y;
                    if (cx >= 0 && cx < cw && cy >= 0 && cy < ch && g[y * gw + x] >= 128)
                        cell[cy * cw + cx] = 1;
                }
            }
            free(g);
        }
        printf("\n    /* U+%04X */", cps[i]);
        for (int y = 0; y < ch; y++) {
            for (int b = 0; b < bpr; b++) {
                unsigned byte = 0;
                for (int x = b * 8; x < cw && x < b * 8 + 8; x++)
                    if (cell[y * cw + x])
                        byte |= 0x80u >> (x - b * 8);
                printf(" 0x%02X,", byte);
            }
        }
    }
    printf("\n};\n");
    printf("const Font %s = { \"%s\", %d, %d, %d, %s_cp, %s_rows };\n",
           cname, dname, cw, ch, count, cname, cname);

    free(cell);
    free(ttf);
    return 0;
}
