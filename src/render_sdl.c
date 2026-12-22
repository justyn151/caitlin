/* render_sdl.c - bitmap-font cell renderer on SDL3.
 *
 * The current size's font becomes one texture atlas (white glyphs, transparent elsewhere).
 * A frame is one SDL_RenderGeometry call: a background quad per cell (only
 * where it differs from the clear color), then a glyph quad per non-blank cell,
 * tinted with per-vertex colors. Whole-number scales use nearest sampling, so every
 * pixel is sharp; in-between sizes are drawn into the atlas at their final size, with
 * smoothed edges. */
#include "render.h"
#include "font.h"
#include "sdl_internal.h"

#include <stdio.h>
#include <stdlib.h>

#define ATLAS_COLS   32
#define SLOT_SOLID   0  /* fully filled cell: backgrounds, cursor */
#define SLOT_MISSING 1  /* box shown for characters the font doesn't have */
#define SLOT_FIRST   2  /* glyph i lives in slot SLOT_FIRST + i */

typedef struct {
    const Font *font;
    SDL_Texture *tex;
    int tex_w, tex_h;
    int tile_w, tile_h; /* one glyph's size in the texture */
} Atlas;

/* A size: a bitmap font drawn with cells of `height` pixels. */
typedef struct {
    const Font *font;
    int height;
} Step;

/* IBM XGA: one design at every size. Multiples of 20 are pixel-sharp, the sizes between
 * are smoothed. All are multiples of 5, which keeps the 12:20 shape exact. */
static const Step g_ibm_steps[] = {
    {&font_xga_12x20, 15}, {&font_xga_12x20, 20}, {&font_xga_12x20, 25}, {&font_xga_12x20, 30},
    {&font_xga_12x20, 35}, {&font_xga_12x20, 40}, {&font_xga_12x20, 50}, {&font_xga_12x20, 60},
    {&font_xga_12x20, 70}, {&font_xga_12x20, 80}, {&font_xga_12x20, 100}, {&font_xga_12x20, 120},
};

/* Terminus: drawn by hand for each size up to 32, whole multiples above. Always sharp. */
static const Step g_terminus_steps[] = {
    {&font_ter_8x14, 14},  {&font_ter_8x16, 16},  {&font_ter_10x18, 18}, {&font_ter_10x20, 20},
    {&font_ter_11x22, 22}, {&font_ter_12x24, 24}, {&font_ter_14x28, 28}, {&font_ter_16x32, 32},
    {&font_ter_10x18, 36}, {&font_ter_10x20, 40}, {&font_ter_11x22, 44}, {&font_ter_12x24, 48},
    {&font_ter_14x28, 56}, {&font_ter_16x32, 64}, {&font_ter_12x24, 72}, {&font_ter_14x28, 84},
    {&font_ter_16x32, 96}, {&font_ter_14x28, 112},
};

static const struct {
    const char *name;
    const Step *steps;
    int count;
} g_families[] = {
    { "IBM", g_ibm_steps, (int)(sizeof g_ibm_steps / sizeof g_ibm_steps[0]) },
    { "Terminus", g_terminus_steps, (int)(sizeof g_terminus_steps / sizeof g_terminus_steps[0]) },
};
#define FAMILY_COUNT ((int)(sizeof g_families / sizeof g_families[0]))

static int g_family;
static int g_step = 1;
static Atlas g_atlas;          /* for g_atlas_step, made when first drawn */
static const Step *g_atlas_step;
static const char *g_capture_path;

/* CRT effect: the frame is drawn into g_frame, then composed onto the window
 * with a glow (a blurred copy, made by scaling down twice, added on top),
 * scanlines (lined up with the font's pixel rows) and a vignette. */
static bool g_crt;
static SDL_Texture *g_frame, *g_half, *g_quarter, *g_vignette;
static int g_frame_w, g_frame_h;
static SDL_FRect *g_lines;
static int g_nlines, g_lines_h, g_lines_scale;

static SDL_Vertex *g_verts;
static int *g_index;
static int g_nverts, g_nindex, g_cap_quads;

static bool step_sharp(const Step *st)
{
    return st->height % st->font->height == 0;
}

static int step_width(const Step *st)
{
    return (st->font->width * st->height + st->font->height / 2) / st->font->height;
}

/* Draws a glyph (fw x fh pixels, 1 = set) into an atlas slot. When the slot is a different
 * size, each of its pixels gets the share of its area that the glyph covers. */
static void atlas_draw(uint8_t *px, const Atlas *a, int slot, const uint8_t *glyph)
{
    int fw = a->font->width, fh = a->font->height, tw = a->tile_w, th = a->tile_h;
    int ox = (slot % ATLAS_COLS) * tw, oy = (slot / ATLAS_COLS) * th;
    for (int y = 0; y < th; y++)
        for (int x = 0; x < tw; x++) {
            /* in units of 1/tw and 1/th of a font pixel, so all of this is exact */
            int x0 = x * fw, x1 = x0 + fw, y0 = y * fh, y1 = y0 + fh, sum = 0;
            for (int gy = y0 / th; gy * th < y1; gy++)
                for (int gx = x0 / tw; gx * tw < x1; gx++) {
                    if (!glyph[gy * fw + gx])
                        continue;
                    int l = gx * tw > x0 ? gx * tw : x0, r = (gx + 1) * tw < x1 ? (gx + 1) * tw : x1;
                    int t = gy * th > y0 ? gy * th : y0, b = (gy + 1) * th < y1 ? (gy + 1) * th : y1;
                    sum += (r - l) * (b - t);
                }
            px[((size_t)(oy + y) * (size_t)a->tex_w + (size_t)(ox + x)) * 4 + 3] =
                (uint8_t)((sum * 255 + fw * fh / 2) / (fw * fh));
        }
}

static bool build_atlas(Atlas *a, const Step *st)
{
    const Font *f = st->font;
    int slots = f->count + SLOT_FIRST;
    int rows = (slots + ATLAS_COLS - 1) / ATLAS_COLS;
    a->font = f;
    a->tile_w = step_sharp(st) ? f->width : step_width(st);
    a->tile_h = step_sharp(st) ? f->height : st->height;
    a->tex_w = ATLAS_COLS * a->tile_w;
    a->tex_h = rows * a->tile_h;

    size_t npx = (size_t)a->tex_w * (size_t)a->tex_h;
    uint8_t *px = calloc(npx, 4);
    uint8_t *glyph = malloc((size_t)f->width * (size_t)f->height);
    if (!px || !glyph) {
        free(px);
        free(glyph);
        return false;
    }
    for (size_t i = 0; i < npx; i++)
        px[i * 4 + 0] = px[i * 4 + 1] = px[i * 4 + 2] = 255;

    /* missing glyph: a small hollow box */
    int top = 2, bottom = f->height - 4, left = 1, right = f->width - 2;
    for (int slot = 0; slot < slots; slot++) {
        for (int y = 0; y < f->height; y++)
            for (int x = 0; x < f->width; x++) {
                bool on;
                if (slot == SLOT_SOLID)
                    on = true;
                else if (slot == SLOT_MISSING)
                    on = y >= top && y <= bottom && x >= left && x <= right &&
                         (y == top || y == bottom || x == left || x == right);
                else
                    on = font_pixel(f, slot - SLOT_FIRST, x, y);
                glyph[y * f->width + x] = on;
            }
        atlas_draw(px, a, slot, glyph);
    }
    free(glyph);

    a->tex = SDL_CreateTexture(sdl_renderer(), SDL_PIXELFORMAT_RGBA32,
                               SDL_TEXTUREACCESS_STATIC, a->tex_w, a->tex_h);
    if (!a->tex) {
        SDL_Log("Creating font atlas failed: %s", SDL_GetError());
        free(px);
        return false;
    }
    SDL_UpdateTexture(a->tex, NULL, px, a->tex_w * 4);
    SDL_SetTextureBlendMode(a->tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(a->tex, SDL_SCALEMODE_NEAREST);
    free(px);
    return true;
}

/* The atlas for the current size. If making it fails, the previous one stays in use
 * (stretched), or NULL if there is none. */
static const Atlas *current_atlas(void)
{
    const Step *st = &g_families[g_family].steps[g_step];
    if (g_atlas_step != st) {
        Atlas a = { 0 };
        if (build_atlas(&a, st)) {
            if (g_atlas.tex)
                SDL_DestroyTexture(g_atlas.tex);
            g_atlas = a;
            g_atlas_step = st;
        }
    }
    return g_atlas.tex ? &g_atlas : NULL;
}

bool render_init(void)
{
    return current_atlas() != NULL;
}

static void crt_free_targets(void)
{
    SDL_Texture **t[] = { &g_frame, &g_half, &g_quarter };
    for (int i = 0; i < 3; i++) {
        if (*t[i])
            SDL_DestroyTexture(*t[i]);
        *t[i] = NULL;
    }
    g_frame_w = g_frame_h = 0;
}

void render_shutdown(void)
{
    if (g_atlas.tex)
        SDL_DestroyTexture(g_atlas.tex);
    g_atlas = (Atlas){ 0 };
    g_atlas_step = NULL;
    crt_free_targets();
    if (g_vignette)
        SDL_DestroyTexture(g_vignette);
    g_vignette = NULL;
    free(g_lines);
    g_lines = NULL;
    g_nlines = g_lines_h = 0;
    free(g_verts);
    free(g_index);
    g_verts = NULL;
    g_index = NULL;
    g_cap_quads = 0;
}

int render_font_count(void)
{
    return FAMILY_COUNT;
}

int render_font(void)
{
    return g_family;
}

const char *render_font_name(int font)
{
    return font >= 0 && font < FAMILY_COUNT ? g_families[font].name : "";
}

void render_set_font(int font)
{
    if (font < 0 || font >= FAMILY_COUNT || font == g_family)
        return;
    int height = render_step_height(g_step);
    g_family = font;
    g_step = render_step_for_height(height);
}

int render_font_by_name(const char *name)
{
    for (int i = 0; i < FAMILY_COUNT; i++)
        if (SDL_strcasecmp(g_families[i].name, name) == 0)
            return i;
    return 0;
}

int render_step(void)
{
    return g_step;
}

void render_set_step(int step)
{
    int n = g_families[g_family].count;
    g_step = step < 0 ? 0 : step >= n ? n - 1 : step;
}

int render_default_step(float display_scale)
{
    float target = 16.0f * display_scale;
    int best = 0;
    float best_diff = 1e9f;
    for (int i = 0; i < g_families[g_family].count; i++) {
        const Step *st = &g_families[g_family].steps[i];
        float diff = (float)st->height > target ? (float)st->height - target : target - (float)st->height;
        if (step_sharp(st) && diff < best_diff) {
            best_diff = diff;
            best = i;
        }
    }
    return best;
}

int render_step_height(int step)
{
    if (step < 0 || step >= g_families[g_family].count)
        return 0;
    return g_families[g_family].steps[step].height;
}

int render_step_for_height(int height)
{
    if (height <= 0)
        return -1;
    int best = 0; /* the nearest step: the value may be typed by hand, or from another font */
    for (int i = 1; i < g_families[g_family].count; i++)
        if (abs(render_step_height(i) - height) < abs(render_step_height(best) - height))
            best = i;
    return best;
}

void render_cell_size(int *w, int *h)
{
    const Step *st = &g_families[g_family].steps[g_step];
    *w = step_width(st);
    *h = st->height;
}

static bool reserve(int quads)
{
    if (quads <= g_cap_quads)
        return true;
    int cap = g_cap_quads ? g_cap_quads : 4096;
    while (cap < quads)
        cap *= 2;
    SDL_Vertex *v = realloc(g_verts, (size_t)cap * 4 * sizeof *v);
    if (!v)
        return false;
    g_verts = v;
    int *ix = realloc(g_index, (size_t)cap * 6 * sizeof *ix);
    if (!ix)
        return false;
    g_index = ix;
    g_cap_quads = cap;
    return true;
}

static SDL_FColor to_fcolor(uint32_t rgb)
{
    SDL_FColor c = {
        (float)((rgb >> 16) & 0xFF) / 255.0f,
        (float)((rgb >> 8) & 0xFF) / 255.0f,
        (float)(rgb & 0xFF) / 255.0f,
        1.0f,
    };
    return c;
}

/* Adds a quad at pixel rect (x, y, w, h) showing atlas slot `slot`
 * (the whole glyph cell). */
static void add_quad(const Atlas *a, float x, float y, float w, float h, int slot,
                     uint32_t rgb)
{
    float u0 = (float)((slot % ATLAS_COLS) * a->tile_w) / (float)a->tex_w;
    float v0 = (float)((slot / ATLAS_COLS) * a->tile_h) / (float)a->tex_h;
    float u1 = u0 + (float)a->tile_w / (float)a->tex_w;
    float v1 = v0 + (float)a->tile_h / (float)a->tex_h;
    SDL_FColor c = to_fcolor(rgb);

    SDL_Vertex *v = &g_verts[g_nverts];
    v[0] = (SDL_Vertex){ {x, y}, c, {u0, v0} };
    v[1] = (SDL_Vertex){ {x + w, y}, c, {u1, v0} };
    v[2] = (SDL_Vertex){ {x, y + h}, c, {u0, v1} };
    v[3] = (SDL_Vertex){ {x + w, y + h}, c, {u1, v1} };

    int *ix = &g_index[g_nindex];
    ix[0] = g_nverts + 0;
    ix[1] = g_nverts + 1;
    ix[2] = g_nverts + 2;
    ix[3] = g_nverts + 1;
    ix[4] = g_nverts + 3;
    ix[5] = g_nverts + 2;

    g_nverts += 4;
    g_nindex += 6;
}

static void add_line(const Atlas *a, int x, int y, int w, int h, uint32_t rgb)
{
    add_quad(a, (float)x, (float)y, (float)w, (float)h, SLOT_SOLID, rgb);
}

/* A strip along one side of a cell: from `off` to `off + n` pixels in from that side.
 * side: 0 left, 1 top, 2 right, 3 bottom. */
static void add_strip(const Atlas *a, int px, int py, int cw, int ch, int side, int off, int n,
                      uint32_t rgb)
{
    switch (side) {
    case 0: add_line(a, px + off, py, n, ch, rgb); break;
    case 1: add_line(a, px, py + off, cw, n, rgb); break;
    case 2: add_line(a, px + cw - off - n, py, n, ch, rgb); break;
    default: add_line(a, px, py + ch - off - n, cw, n, rgb); break;
    }
}

#define EDGE_QUADS 24 /* the most add_edges and add_box draw for a cell */

/* The 3D lines of a cell, t pixels thick. Light ones first: where they meet a dark one at
 * a corner, the dark one wins, like in Windows 95. */
static void add_edges(const Atlas *a, const Screen *s, const Cell *c, int px, int py, int cw,
                      int ch, int t)
{
    for (int pass = 0; pass < 4; pass++)
        for (int side = 0; side < 4; side++) {
            int e = (c->edges >> (side * 4)) & 15, kind = e & 3;
            int off = e & EDGE_GAP ? t : 0;
            if (pass == 0 && kind == EDGE_LIGHT)
                add_strip(a, px, py, cw, ch, side, off, t, s->edge_light);
            else if (pass == 1 && (kind == EDGE_THIN || (kind == EDGE_DARK && !(e & EDGE_SLIM))))
                add_strip(a, px, py, cw, ch, side, kind == EDGE_DARK ? off + t : off, t, s->edge_shadow);
            else if (pass == 2 && kind == EDGE_DARK)
                add_strip(a, px, py, cw, ch, side, off, t, s->edge_dark);
            else if (pass == 3 && (e & EDGE_GAP))
                add_strip(a, px, py, cw, ch, side, 0, t, s->edge_gap);
        }
    if (c->detail & CORNER_BR) {
        add_line(a, px + cw - 2 * t, py + ch - t, t, t, s->edge_shadow);
        add_line(a, px + cw - t, py + ch - t, t, t, s->edge_dark);
    }
    if (c->detail & CORNER_BL)
        add_line(a, px, py + ch - t, t, t, s->edge_light);
    if (c->detail & CORNER_TR)
        add_line(a, px + cw - 2 * t, py, 2 * t, t, s->edge_light);
    if (c->detail & CORNER_TL)
        add_line(a, px, py, t, t, s->edge_light);
    if (c->detail & TAB_ACCENT)
        add_line(a, px, py + t, cw, 2 * t, s->edge_light);
}

/* A sunken box around some cells of a panel's bottom border, clear of the border's lines. */
static void add_box(const Atlas *a, const Screen *s, const Cell *c, int px, int py, int cw,
                    int ch, int t)
{
    int top = py + 2 * t, h = ch - 4 * t;
    if (c->detail & BOX_MID) {
        add_line(a, px, top, cw, t, s->edge_shadow);
        add_line(a, px, top + h - t, cw, t, s->edge_light);
    }
    if (c->detail & BOX_LEFT)
        add_line(a, px, top, t, h, s->edge_shadow);
    if (c->detail & BOX_RIGHT)
        add_line(a, px + cw - t, top, t, h, s->edge_light);
}

/* DOS underscore cursor: like the BIOS default (scanlines 13-14 of a 16-line VGA cell),
 * an eighth of the cell high with a small gap below. In overwrite mode a lower half
 * block, as in Turbo. Drawn in the cell's text color. With cursor_bar, the thin upright
 * line of Windows instead of the underscore. */
static void add_cursor(const Atlas *a, const Screen *s, int x, int y, int cw, int ch)
{
    const Cell *c = &s->cells[y * s->cols + x];
    int top = ch / 2, h = ch - ch / 2;
    if (s->cursor_bar && !s->cursor_block) {
        int w = ch / 10 > 2 ? ch / 10 : 2;
        add_quad(a, (float)(x * cw), (float)(y * ch), (float)w, (float)ch, SLOT_SOLID, c->fg);
        return;
    }
    if (!s->cursor_block) {
        int gap = ch / 16 > 1 ? ch / 16 : 1;
        h = ch / 8 > 2 ? ch / 8 : 2;
        top = ch - gap - h;
    }
    add_quad(a, (float)(x * cw), (float)(y * ch + top), (float)cw, (float)h, SLOT_SOLID, c->fg);
}

void render_set_crt(bool on)
{
    g_crt = on;
    if (!on)
        crt_free_targets(); /* the memory goes back; made again when turned on */
}

bool render_crt(void)
{
    return g_crt;
}

static SDL_Texture *make_target(SDL_Renderer *r, int w, int h, SDL_ScaleMode mode)
{
    SDL_Texture *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                       w > 0 ? w : 1, h > 0 ? h : 1);
    if (t)
        SDL_SetTextureScaleMode(t, mode);
    return t;
}

/* The textures for a w x h window. */
static bool crt_targets(SDL_Renderer *r, int w, int h)
{
    if (g_frame && g_frame_w == w && g_frame_h == h)
        return true;
    crt_free_targets();
    g_frame = make_target(r, w, h, SDL_SCALEMODE_NEAREST);
    g_half = make_target(r, w / 2, h / 2, SDL_SCALEMODE_LINEAR);
    g_quarter = make_target(r, w / 4, h / 4, SDL_SCALEMODE_LINEAR);
    if (!g_frame || !g_half || !g_quarter) {
        SDL_Log("CRT effect unavailable: %s", SDL_GetError());
        crt_free_targets();
        return false;
    }
    SDL_SetTextureBlendMode(g_frame, SDL_BLENDMODE_NONE);
    SDL_SetTextureBlendMode(g_half, SDL_BLENDMODE_NONE);
    SDL_SetTextureBlendMode(g_quarter, SDL_BLENDMODE_ADD);
    g_frame_w = w;
    g_frame_h = h;

    if (!g_vignette) { /* black, transparent in the middle, darker toward the corners */
        enum { VS = 128 };
        uint8_t *px = calloc(VS * VS, 4);
        if (px) {
            for (int y = 0; y < VS; y++)
                for (int x = 0; x < VS; x++) {
                    float dx = ((float)x + 0.5f) / VS * 2 - 1, dy = ((float)y + 0.5f) / VS * 2 - 1;
                    float d = dx * dx * 0.6f + dy * dy * 0.8f; /* 0 center .. ~1.4 corners */
                    float v = d < 0.35f ? 0 : (d - 0.35f) / 1.05f;
                    px[(y * VS + x) * 4 + 3] = (uint8_t)(v > 1 ? 255 : v * v * 150);
                }
            g_vignette = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, VS, VS);
            if (g_vignette) {
                SDL_UpdateTexture(g_vignette, NULL, px, VS * 4);
                SDL_SetTextureBlendMode(g_vignette, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(g_vignette, SDL_SCALEMODE_LINEAR);
            }
            free(px);
        }
    }
    return true;
}

/* Scanlines: the lower part of every font pixel row is darkened. */
static void crt_scanlines(SDL_Renderer *r, int w, int h, int scale)
{
    int period = scale < 2 ? 2 : scale, dark = scale < 4 ? 1 : scale / 2;
    if (g_lines_h != h || g_lines_scale != scale || !g_lines) {
        free(g_lines);
        g_nlines = 0;
        g_lines = malloc(((size_t)h / (size_t)period + 1) * sizeof *g_lines);
        if (!g_lines)
            return;
        for (int y = period - dark; y < h; y += period)
            g_lines[g_nlines++] = (SDL_FRect){ 0, (float)y, (float)w, (float)dark };
        g_lines_h = h;
        g_lines_scale = scale;
    }
    for (int i = 0; i < g_nlines; i++)
        g_lines[i].w = (float)w;
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 0, 0, 0, scale < 2 ? 56 : 84);
    SDL_RenderFillRects(r, g_lines, g_nlines);
}

/* Composes the frame onto the window with the CRT look. */
static void crt_compose(SDL_Renderer *r, int w, int h, int scale)
{
    SDL_SetRenderTarget(r, g_half);
    SDL_RenderTexture(r, g_frame, NULL, NULL);
    SDL_SetRenderTarget(r, g_quarter);
    SDL_RenderTexture(r, g_half, NULL, NULL);
    SDL_SetRenderTarget(r, NULL);

    SDL_RenderTexture(r, g_frame, NULL, NULL);
    SDL_SetTextureColorModFloat(g_quarter, 0.28f, 0.28f, 0.28f); /* glow */
    SDL_RenderTexture(r, g_quarter, NULL, NULL);
    crt_scanlines(r, w, h, scale);
    if (g_vignette)
        SDL_RenderTexture(r, g_vignette, NULL, NULL);
}

void render_screen(const Screen *s, uint32_t clear_rgb)
{
    SDL_Renderer *r = sdl_renderer();
    const Atlas *a = current_atlas();
    int cw, ch;
    render_cell_size(&cw, &ch);

    int out_w = 0, out_h = 0;
    bool crt = false;
    if (g_crt && SDL_GetRenderOutputSize(r, &out_w, &out_h) && out_w > 0 && out_h > 0 &&
        crt_targets(r, out_w, out_h))
        crt = SDL_SetRenderTarget(r, g_frame);

    SDL_SetRenderDrawColor(r, (clear_rgb >> 16) & 0xFF, (clear_rgb >> 8) & 0xFF,
                           clear_rgb & 0xFF, 255);
    SDL_RenderClear(r);

    int edged = 0;
    for (int i = 0; s->cells && i < s->cols * s->rows; i++)
        edged += s->cells[i].edges || s->cells[i].detail;

    /* worst case per cell: background, glyph, bold copy, extra cursor; plus the cursor */
    if (!a || !s->cells || !reserve(s->cols * s->rows * 4 + 1 + edged * EDGE_QUADS)) {
        if (crt)
            SDL_SetRenderTarget(r, NULL);
        SDL_RenderPresent(r);
        return;
    }
    g_nverts = g_nindex = 0;
    const Font *f = a->font;
    int scale = (ch + f->height / 2) / f->height; /* window pixels per font pixel, about */
    if (scale < 1)
        scale = 1;
    int bold = f->height >= 24 ? 2 * scale : scale; /* the big fonts have thicker strokes */

    for (int y = 0; y < s->rows; y++)
        for (int x = 0; x < s->cols; x++) {
            const Cell *c = &s->cells[y * s->cols + x];
            if (c->bg != clear_rgb)
                add_quad(a, (float)(x * cw), (float)(y * ch), (float)cw, (float)ch,
                         SLOT_SOLID, c->bg);
        }

    int line = (ch + 8) / 20 > 1 ? (ch + 8) / 20 : 1; /* thickness of the 3D lines */
    for (int y = 0; edged && y < s->rows; y++)
        for (int x = 0; x < s->cols; x++) {
            const Cell *c = &s->cells[y * s->cols + x];
            if (c->detail)
                add_box(a, s, c, x * cw, y * ch, cw, ch, line);
        }

    for (int y = 0; y < s->rows; y++)
        for (int x = 0; x < s->cols; x++) {
            const Cell *c = &s->cells[y * s->cols + x];
            if (c->ch == ' ' || c->ch == 0 || c->ch == 0xA0)
                continue;
            int g = font_glyph_index(f, c->ch);
            int slot = g >= 0 ? SLOT_FIRST + g : SLOT_MISSING;
            float px = (float)(x * cw), py = (float)(y * ch);
            if ((c->detail & TEXT_LOW) && ch >= 18) /* smaller fonts fill the whole cell */
                py += 1;
            add_quad(a, px, py, (float)cw, (float)ch, slot, c->fg);
            if (c->attr & ATTR_BOLD) /* fake bold: the same glyph again, a bit right */
                add_quad(a, px + (float)bold, py, (float)cw, (float)ch, slot, c->fg);
        }

    for (int y = 0; edged && y < s->rows; y++) /* over the glyphs: marks and bold text can touch them */
        for (int x = 0; x < s->cols; x++) {
            const Cell *c = &s->cells[y * s->cols + x];
            if (c->edges || c->detail)
                add_edges(a, s, c, x * cw, y * ch, cw, ch, line);
        }

    if (s->cursor_visible) {
        if (s->cursor_x >= 0 && s->cursor_x < s->cols && s->cursor_y >= 0 && s->cursor_y < s->rows)
            add_cursor(a, s, s->cursor_x, s->cursor_y, cw, ch);
        /* extra cursors (multi-cursor editing) blink together with the main one */
        for (int y = 0; y < s->rows; y++)
            for (int x = 0; x < s->cols; x++)
                if (s->cells[y * s->cols + x].attr & ATTR_CURSOR)
                    add_cursor(a, s, x, y, cw, ch);
    }

    if (g_nindex > 0)
        SDL_RenderGeometry(r, a->tex, g_verts, g_nverts, g_index, g_nindex);
    if (crt)
        crt_compose(r, out_w, out_h, scale);

    if (g_capture_path) {
        SDL_Surface *shot = SDL_RenderReadPixels(r, NULL);
        if (shot) {
            if (!SDL_SavePNG(shot, g_capture_path))
                SDL_Log("Saving screenshot failed: %s", SDL_GetError());
            SDL_DestroySurface(shot);
        }
        g_capture_path = NULL;
    }
    SDL_RenderPresent(r);
}

void render_capture_next_frame(const char *png_path)
{
    g_capture_path = png_path;
}
