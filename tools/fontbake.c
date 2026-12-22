/* fontbake.c - turns a pixel font into a 1-bit C array for cedit.
 *
 *   fontbake <font.ttf|font.bdf> <c_name> <display name> <cell_w> <cell_h> >> out.c
 *
 * A TTF must be a pixel-outline font (Ultimate Oldschool PC Font Pack "Px" fonts); its
 * glyphs are rasterized at the native size, one font pixel = one bitmap pixel. A BDF is
 * a bitmap font already. Each pixel row becomes (cell_w + 7) / 8 bytes, left to right,
 * bit 7 of the first byte = leftmost pixel. Cells up to 16 pixels wide are supported.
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

static int g_cw, g_ch;
static unsigned g_cps[0x10000];
static unsigned char *g_cells; /* per glyph: g_cw * g_ch bytes, 1 = set */
static int g_count;

/* Adds a blank glyph; codepoints must come in ascending order. */
static unsigned char *new_glyph(unsigned cp)
{
    size_t size = (size_t)(g_cw * g_ch);
    if (g_count && cp <= g_cps[g_count - 1]) {
        fprintf(stderr, "fontbake: codepoints out of order at U+%04X\n", cp);
        exit(1);
    }
    g_cells = realloc(g_cells, size * (size_t)(g_count + 1));
    if (!g_cells)
        exit(1);
    g_cps[g_count] = cp;
    return memset(g_cells + size * (size_t)g_count++, 0, size);
}

static void set_pixel(unsigned char *cell, int x, int y)
{
    if (x >= 0 && x < g_cw && y >= 0 && y < g_ch)
        cell[y * g_cw + x] = 1;
}

static int load_ttf(const unsigned char *ttf)
{
    stbtt_fontinfo info;
    if (!stbtt_InitFont(&info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0)))
        return 0;
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
    float scale = (float)g_ch / (float)(ascent - descent);
    int baseline = (int)(ascent * scale + 0.5f);

    for (int cp = 0x20; cp <= 0xFFFF; cp++) {
        if ((cp >= 0xD800 && cp <= 0xDFFF) || !stbtt_FindGlyphIndex(&info, cp))
            continue;
        unsigned char *cell = new_glyph((unsigned)cp);
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBox(&info, cp, scale, scale, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw <= 0 || gh <= 0)
            continue;
        unsigned char *g = calloc((size_t)(gw * gh), 1);
        stbtt_MakeCodepointBitmap(&info, g, gw, gh, gw, scale, scale, cp);
        for (int y = 0; y < gh; y++)
            for (int x = 0; x < gw; x++)
                if (g[y * gw + x] >= 128)
                    set_pixel(cell, x0 + x, baseline + y0 + y);
        free(g);
    }
    return g_count > 0;
}

static int load_bdf(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[512];
    int ascent = 0, cp = -1, w = 0, h = 0, xoff = 0, yoff = 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "FONT_ASCENT %d", &ascent) == 1 || sscanf(line, "ENCODING %d", &cp) == 1 ||
            sscanf(line, "BBX %d %d %d %d", &w, &h, &xoff, &yoff) == 4)
            continue;
        if (strncmp(line, "BITMAP", 6) != 0)
            continue;
        unsigned char *cell = cp >= 0x20 && cp <= 0xFFFF ? new_glyph((unsigned)cp) : NULL;
        for (int y = 0; y < h && fgets(line, sizeof line, f); y++) {
            unsigned long bits = strtoul(line, NULL, 16); /* padded to whole bytes */
            int nbits = (w + 7) / 8 * 8;
            for (int x = 0; x < w && cell; x++)
                if ((bits >> (nbits - 1 - x)) & 1)
                    set_pixel(cell, xoff + x, ascent - yoff - h + y);
        }
    }
    fclose(f);
    return g_count > 0;
}

int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "usage: fontbake font.ttf|font.bdf c_name \"Display Name\" cell_w cell_h\n");
        return 1;
    }
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY); /* LF line ends, like the rest of the tree */
#endif
    const char *path = argv[1], *cname = argv[2], *dname = argv[3];
    g_cw = atoi(argv[4]);
    g_ch = atoi(argv[5]);
    if (g_cw < 1 || g_cw > 16 || g_ch < 1 || g_ch > 64) {
        fprintf(stderr, "fontbake: bad cell size\n");
        return 1;
    }

    const char *ext = strrchr(path, '.');
    int ok;
    if (ext && strcmp(ext, ".bdf") == 0) {
        ok = load_bdf(path);
    } else {
        unsigned char *ttf = read_file(path);
        ok = ttf && load_ttf(ttf);
        free(ttf);
    }
    if (!ok) {
        fprintf(stderr, "fontbake: cannot load %s\n", path);
        return 1;
    }

    printf("\n/* %s: %d glyphs, %dx%d, from %s */\n", dname, g_count, g_cw, g_ch, path);
    printf("static const uint32_t %s_cp[%d] = {", cname, g_count);
    for (int i = 0; i < g_count; i++)
        printf("%s0x%04X,", i % 10 ? " " : "\n    ", g_cps[i]);
    printf("\n};\n");

    int bpr = (g_cw + 7) / 8; /* bytes per pixel row */
    printf("static const uint8_t %s_rows[%d] = {", cname, g_count * g_ch * bpr);
    for (int i = 0; i < g_count; i++) {
        const unsigned char *cell = g_cells + (size_t)i * (size_t)(g_cw * g_ch);
        printf("\n    /* U+%04X */", g_cps[i]);
        for (int y = 0; y < g_ch; y++) {
            for (int b = 0; b < bpr; b++) {
                unsigned byte = 0;
                for (int x = b * 8; x < g_cw && x < b * 8 + 8; x++)
                    if (cell[y * g_cw + x])
                        byte |= 0x80u >> (x - b * 8);
                printf(" 0x%02X,", byte);
            }
        }
    }
    printf("\n};\n");
    printf("const Font %s = { \"%s\", %d, %d, %d, %s_cp, %s_rows };\n",
           cname, dname, g_cw, g_ch, g_count, cname, cname);
    free(g_cells);
    return 0;
}
