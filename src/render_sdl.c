/* render_sdl.c - bitmap-font cell renderer on SDL3.
 *
 * Each font becomes one texture atlas (white glyphs, transparent elsewhere).
 * A frame is one SDL_RenderGeometry call: a background quad per cell (only
 * where it differs from the clear color), then a glyph quad per non-blank cell,
 * tinted with per-vertex colors. Nearest sampling + whole-number scales keep
 * every pixel sharp. */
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
} Atlas;

typedef struct {
    int atlas;  /* index into g_atlas */
    int scale;
} Step;

enum { F_EGA, F_VGA, F_XGA, FONT_COUNT };
static const Font *const g_fonts[FONT_COUNT] = { &font_ega_8x14, &font_vga_8x16, &font_xga_12x20 };
static Atlas g_atlas[FONT_COUNT];

/* Sizes, by cell height: every step is a whole-number scale of a real font,
 * and the three fonts interleave so no step jumps much. */
static const Step g_steps[] = {
    {F_EGA, 1}, /* 14 px */
    {F_VGA, 1}, /* 16 */
    {F_XGA, 1}, /* 20 */
    {F_EGA, 2}, /* 28 */
    {F_VGA, 2}, /* 32 */
    {F_XGA, 2}, /* 40 */
    {F_VGA, 3}, /* 48 */
    {F_EGA, 4}, /* 56 */
    {F_XGA, 3}, /* 60 */
    {F_VGA, 4}, /* 64 */
    {F_XGA, 4}, /* 80 */
    {F_VGA, 6}, /* 96 */
};
#define STEP_COUNT ((int)(sizeof g_steps / sizeof g_steps[0]))

static int g_step = 1;
static const char *g_capture_path;

static SDL_Vertex *g_verts;
static int *g_index;
static int g_nverts, g_nindex, g_cap_quads;

static void atlas_set(uint8_t *px, int tex_w, const Font *f, int slot, int x, int y)
{
    int sx = (slot % ATLAS_COLS) * f->width + x;
    int sy = (slot / ATLAS_COLS) * f->height + y;
    px[((size_t)sy * (size_t)tex_w + (size_t)sx) * 4 + 3] = 255;
}

static bool build_atlas(Atlas *a, const Font *f)
{
    int slots = f->count + SLOT_FIRST;
    int rows = (slots + ATLAS_COLS - 1) / ATLAS_COLS;
    int w = ATLAS_COLS * f->width, h = rows * f->height;

    uint8_t *px = calloc((size_t)w * (size_t)h, 4);
    if (!px)
        return false;
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
        px[i * 4 + 0] = px[i * 4 + 1] = px[i * 4 + 2] = 255;

    for (int y = 0; y < f->height; y++)
        for (int x = 0; x < f->width; x++)
            atlas_set(px, w, f, SLOT_SOLID, x, y);

    /* missing glyph: a small hollow box */
    int top = 2, bottom = f->height - 4, left = 1, right = f->width - 2;
    for (int y = top; y <= bottom; y++)
        for (int x = left; x <= right; x++)
            if (y == top || y == bottom || x == left || x == right)
                atlas_set(px, w, f, SLOT_MISSING, x, y);

    for (int g = 0; g < f->count; g++)
        for (int y = 0; y < f->height; y++)
            for (int x = 0; x < f->width; x++)
                if (font_pixel(f, g, x, y))
                    atlas_set(px, w, f, SLOT_FIRST + g, x, y);

    SDL_Texture *t = SDL_CreateTexture(sdl_renderer(), SDL_PIXELFORMAT_RGBA32,
                                       SDL_TEXTUREACCESS_STATIC, w, h);
    if (!t) {
        SDL_Log("Creating font atlas failed: %s", SDL_GetError());
        free(px);
        return false;
    }
    SDL_UpdateTexture(t, NULL, px, w * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
    free(px);

    a->font = f;
    a->tex = t;
    a->tex_w = w;
    a->tex_h = h;
    return true;
}

bool render_init(void)
{
    for (int i = 0; i < FONT_COUNT; i++)
        if (!build_atlas(&g_atlas[i], g_fonts[i]))
            return false;
    return true;
}

void render_shutdown(void)
{
    for (int i = 0; i < FONT_COUNT; i++) {
        if (g_atlas[i].tex)
            SDL_DestroyTexture(g_atlas[i].tex);
        g_atlas[i].tex = NULL;
    }
    free(g_verts);
    free(g_index);
    g_verts = NULL;
    g_index = NULL;
    g_cap_quads = 0;
}

int render_step_count(void)
{
    return STEP_COUNT;
}

int render_step(void)
{
    return g_step;
}

void render_set_step(int step)
{
    if (step < 0)
        step = 0;
    if (step >= STEP_COUNT)
        step = STEP_COUNT - 1;
    g_step = step;
}

int render_default_step(float display_scale)
{
    float target = 16.0f * display_scale;
    int best = 1;
    float best_diff = 1e9f;
    for (int i = 0; i < STEP_COUNT; i++) {
        float hgt = (float)(g_fonts[g_steps[i].atlas]->height * g_steps[i].scale);
        float diff = hgt > target ? hgt - target : target - hgt;
        if (diff < best_diff) {
            best_diff = diff;
            best = i;
        }
    }
    return best;
}

int render_step_height(int step)
{
    if (step < 0 || step >= STEP_COUNT)
        return 0;
    return g_fonts[g_steps[step].atlas]->height * g_steps[step].scale;
}

int render_step_for_height(int height)
{
    if (height <= 0)
        return -1;
    int best = 0; /* the nearest step: the value may be typed by hand */
    for (int i = 1; i < STEP_COUNT; i++)
        if (abs(render_step_height(i) - height) < abs(render_step_height(best) - height))
            best = i;
    return best;
}

const char *render_step_name(int step)
{
    static char buf[48];
    if (step < 0 || step >= STEP_COUNT)
        return "";
    const Font *f = g_fonts[g_steps[step].atlas];
    snprintf(buf, sizeof buf, "%s x%d (%d px)", f->name, g_steps[step].scale,
             f->height * g_steps[step].scale);
    return buf;
}

void render_cell_size(int *w, int *h)
{
    const Step *st = &g_steps[g_step];
    *w = g_fonts[st->atlas]->width * st->scale;
    *h = g_fonts[st->atlas]->height * st->scale;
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
 * (sub-rectangle sx..sx+sw, sy..sy+sh in font pixels). */
static void add_quad(const Atlas *a, float x, float y, float w, float h, int slot,
                     float sx, float sy, float sw, float sh, uint32_t rgb)
{
    const Font *f = a->font;
    float u0 = ((float)((slot % ATLAS_COLS) * f->width) + sx) / (float)a->tex_w;
    float v0 = ((float)((slot / ATLAS_COLS) * f->height) + sy) / (float)a->tex_h;
    float u1 = u0 + sw / (float)a->tex_w;
    float v1 = v0 + sh / (float)a->tex_h;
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

/* DOS underscore cursor: like the BIOS default (scanlines 13-14 of a 16-line
 * VGA cell), two font rows with one blank row below. In overwrite mode a lower
 * half block, as in Turbo. Drawn in the cell's text color. */
static void add_cursor(const Atlas *a, const Screen *s, int x, int y, int cw, int ch, int scale)
{
    const Font *f = a->font;
    const Cell *c = &s->cells[y * s->cols + x];
    float fw = (float)f->width;
    if (s->cursor_block) {
        float top = (float)(y * ch + (f->height / 2) * scale);
        add_quad(a, (float)(x * cw), top, (float)cw, (float)((f->height - f->height / 2) * scale),
                 SLOT_SOLID, 0, 0, fw, 2, c->fg);
    } else {
        float top = (float)(y * ch + (f->height - 3) * scale);
        add_quad(a, (float)(x * cw), top, (float)cw, 2.0f * (float)scale, SLOT_SOLID, 0, 0, fw, 2, c->fg);
    }
}

void render_screen(const Screen *s, uint32_t clear_rgb)
{
    SDL_Renderer *r = sdl_renderer();
    const Step *st = &g_steps[g_step];
    const Atlas *a = &g_atlas[st->atlas];
    const Font *f = a->font;
    int cw = f->width * st->scale, ch = f->height * st->scale;

    SDL_SetRenderDrawColor(r, (clear_rgb >> 16) & 0xFF, (clear_rgb >> 8) & 0xFF,
                           clear_rgb & 0xFF, 255);
    SDL_RenderClear(r);

    /* worst case per cell: background, glyph, bold copy, extra cursor; plus the cursor */
    if (!s->cells || !reserve(s->cols * s->rows * 4 + 1)) {
        SDL_RenderPresent(r);
        return;
    }
    g_nverts = g_nindex = 0;
    float fw = (float)f->width, fh = (float)f->height;

    for (int y = 0; y < s->rows; y++)
        for (int x = 0; x < s->cols; x++) {
            const Cell *c = &s->cells[y * s->cols + x];
            if (c->bg != clear_rgb)
                add_quad(a, (float)(x * cw), (float)(y * ch), (float)cw, (float)ch,
                         SLOT_SOLID, 0, 0, fw, fh, c->bg);
        }

    for (int y = 0; y < s->rows; y++)
        for (int x = 0; x < s->cols; x++) {
            const Cell *c = &s->cells[y * s->cols + x];
            if (c->ch == ' ' || c->ch == 0 || c->ch == 0xA0)
                continue;
            int g = font_glyph_index(f, c->ch);
            int slot = g >= 0 ? SLOT_FIRST + g : SLOT_MISSING;
            float px = (float)(x * cw), py = (float)(y * ch);
            add_quad(a, px, py, (float)cw, (float)ch, slot, 0, 0, fw, fh, c->fg);
            if (c->attr & ATTR_BOLD) /* fake bold: same glyph one font-pixel right */
                add_quad(a, px + (float)st->scale, py, (float)cw, (float)ch, slot, 0, 0, fw, fh, c->fg);
        }

    if (s->cursor_visible) {
        if (s->cursor_x >= 0 && s->cursor_x < s->cols && s->cursor_y >= 0 && s->cursor_y < s->rows)
            add_cursor(a, s, s->cursor_x, s->cursor_y, cw, ch, st->scale);
        /* extra cursors (multi-cursor editing) blink together with the main one */
        for (int y = 0; y < s->rows; y++)
            for (int x = 0; x < s->cols; x++)
                if (s->cells[y * s->cols + x].attr & ATTR_CURSOR)
                    add_cursor(a, s, x, y, cw, ch, st->scale);
    }

    if (g_nindex > 0)
        SDL_RenderGeometry(r, a->tex, g_verts, g_nverts, g_index, g_nindex);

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
