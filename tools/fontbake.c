/* fontbake.c - turns a pixel-outline TTF (Ultimate Oldschool PC Font Pack "Px"
 * fonts) into a 1-bit C array for cedit.
 *
 *   fontbake <font.ttf> <c_name> <display name> <cell_w> <cell_h> [<fallback.ttf> <fallback_h>] >> out.c
 *
 * Rasterizes every glyph at its native size (one font pixel = one bitmap pixel)
 * and writes each pixel row as (cell_w + 7) / 8 bytes, left to right, bit 7 of
 * the first byte = leftmost pixel. Cells up to 16 pixels wide are supported.
 * A fallback font (same cell width) fills in the glyphs the font lacks, on its baseline.
 */
#define STB_TRUETYPE_IMPLEMENTATION
#include "../vendor/stb/stb_truetype.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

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

typedef struct {
    unsigned char *ttf;
    stbtt_fontinfo info;
    float scale;
    int baseline;
} Src;

static int load(Src *s, const char *path, int ch)
{
    s->ttf = read_file(path);
    if (!s->ttf || !stbtt_InitFont(&s->info, s->ttf, stbtt_GetFontOffsetForIndex(s->ttf, 0))) {
        fprintf(stderr, "fontbake: cannot load %s\n", path);
        return 0;
    }
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&s->info, &ascent, &descent, &gap);
    s->scale = (float)ch / (float)(ascent - descent);
    s->baseline = (int)(ascent * s->scale + 0.5f);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 6 && argc != 8) {
        fprintf(stderr, "usage: fontbake font.ttf c_name \"Display Name\" cell_w cell_h"
                        " [fallback.ttf fallback_h]\n");
        return 1;
    }
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY); /* LF line ends, like the rest of the tree */
#endif
    const char *cname = argv[2], *dname = argv[3];
    int cw = atoi(argv[4]), ch = atoi(argv[5]);
    if (cw < 1 || cw > 16 || ch < 1 || ch > 64) {
        fprintf(stderr, "fontbake: bad cell size\n");
        return 1;
    }

    /* the font, and optionally a second one that fills in the glyphs it lacks (same cell
     * width, drawn at its own size on the same baseline) */
    Src src[2];
    int nsrc = argc == 8 ? 2 : 1;
    if (!load(&src[0], argv[1], ch) || (nsrc == 2 && !load(&src[1], argv[6], atoi(argv[7]))))
        return 1;

    static unsigned cps[0x10000];
    static unsigned char from[0x10000];
    int count = 0, borrowed = 0;
    for (unsigned cp = 0x20; cp <= 0xFFFF; cp++) {
        if (cp >= 0xD800 && cp <= 0xDFFF)
            continue;
        for (int k = 0; k < nsrc; k++) {
            if (stbtt_FindGlyphIndex(&src[k].info, (int)cp)) {
                from[count] = (unsigned char)k;
                cps[count++] = cp;
                borrowed += k;
                break;
            }
        }
    }

    if (nsrc == 2)
        printf("\n/* %s: %d glyphs (%d from %s), %dx%d, from %s */\n", dname, count, borrowed,
               argv[6], cw, ch, argv[1]);
    else
        printf("\n/* %s: %d glyphs, %dx%d, from %s */\n", dname, count, cw, ch, argv[1]);
    printf("static const uint32_t %s_cp[%d] = {", cname, count);
    for (int i = 0; i < count; i++)
        printf("%s0x%04X,", i % 10 ? " " : "\n    ", cps[i]);
    printf("\n};\n");

    int bpr = (cw + 7) / 8; /* bytes per pixel row */
    printf("static const uint8_t %s_rows[%d] = {", cname, count * ch * bpr);
    unsigned char *cell = malloc((size_t)(cw * ch));
    for (int i = 0; i < count; i++) {
        const Src *s = &src[from[i]];
        memset(cell, 0, (size_t)(cw * ch));
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBox(&s->info, (int)cps[i], s->scale, s->scale, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            unsigned char *g = calloc((size_t)(gw * gh), 1);
            stbtt_MakeCodepointBitmap(&s->info, g, gw, gh, gw, s->scale, s->scale, (int)cps[i]);
            for (int y = 0; y < gh; y++) {
                for (int x = 0; x < gw; x++) {
                    int cx = x0 + x, cy = src[0].baseline + y0 + y;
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
    for (int k = 0; k < nsrc; k++)
        free(src[k].ttf);
    return 0;
}
