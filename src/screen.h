/* screen.h - the character-cell grid everything is drawn into. */
#ifndef CEDIT_SCREEN_H
#define CEDIT_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

enum {
    ATTR_BOLD   = 1u << 0,
    ATTR_CURSOR = 1u << 1, /* an extra (multi-)cursor sits on this cell */
};

/* 3D lines at the sides of a cell, for themes with raised and sunken panels. Each side has
 * one of the first three, plus the flags. */
enum {
    EDGE_LIGHT = 1, /* white line */
    EDGE_DARK  = 2, /* black line with a gray one inside */
    EDGE_THIN  = 3, /* gray line */
    EDGE_GAP   = 4, /* flag: a strip of the desktop color outside the line */
    EDGE_SLIM  = 8, /* flag: EDGE_DARK without the gray line, where text needs the room */
};
#define EDGE_L(k) ((uint16_t)(k))
#define EDGE_T(k) ((uint16_t)((k) << 4))
#define EDGE_R(k) ((uint16_t)((k) << 8))
#define EDGE_B(k) ((uint16_t)((k) << 12))

enum { /* Cell.detail */
    CORNER_BR = 1u << 0, /* where two lines of the neighbors meet: dark */
    CORNER_BL = 1u << 1, /* light */
    CORNER_TR = 1u << 2, /* light */
    CORNER_TL = 1u << 3, /* light */
    BOX_MID   = 1u << 4, /* a sunken box a bit smaller than the cells: top and bottom */
    BOX_LEFT  = 1u << 5,
    BOX_RIGHT = 1u << 6,
    TEXT_LOW  = 1u << 7, /* the character a bit lower: centers it between a title bar's lines */
    TAB_ACCENT = 1u << 8, /* a thick line in edge_light along the top, over everything */
};

typedef struct {
    uint32_t ch;      /* Unicode codepoint */
    uint32_t fg, bg;  /* 0xRRGGBB */
    uint8_t attr;
    uint16_t detail;  /* CORNER_, BOX_, TEXT_LOW, TAB_ACCENT */
    uint16_t edges;   /* EDGE_L(..) | EDGE_T(..) | ... */
} Cell;

typedef struct {
    int cols, rows;
    Cell *cells;
    bool cursor_visible;
    bool cursor_block;  /* overwrite mode: half-block cursor instead of underscore */
    bool cursor_bar;    /* a thin upright line instead of the underscore */
    int cursor_x, cursor_y;
    uint32_t edge_light, edge_shadow, edge_dark, edge_gap; /* colors of the 3D lines */
} Screen;

bool screen_resize(Screen *s, int cols, int rows);
void screen_free(Screen *s);

/* All drawing functions clip to the screen. These replace the whole cell, 3D lines too. */
void screen_put(Screen *s, int x, int y, uint32_t ch, uint32_t fg, uint32_t bg, uint8_t attr);
void screen_fill(Screen *s, int x, int y, int w, int h, uint32_t ch, uint32_t fg, uint32_t bg);
/* Draws UTF-8 text, at most max_w cells. Returns the number of cells used. */
int screen_text(Screen *s, int x, int y, int max_w, const char *utf8,
                uint32_t fg, uint32_t bg, uint8_t attr);
/* Adds 3D lines to a cell that is already drawn. */
void screen_edge(Screen *s, int x, int y, uint16_t edges, uint16_t detail);

#endif
