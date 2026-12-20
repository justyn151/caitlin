/* screen.h - the character-cell grid everything is drawn into. */
#ifndef CEDIT_SCREEN_H
#define CEDIT_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

enum {
    ATTR_BOLD   = 1u << 0,
    ATTR_CURSOR = 1u << 1, /* an extra (multi-)cursor sits on this cell */
};

typedef struct {
    uint32_t ch;      /* Unicode codepoint */
    uint32_t fg, bg;  /* 0xRRGGBB */
    uint8_t attr;
} Cell;

typedef struct {
    int cols, rows;
    Cell *cells;
    bool cursor_visible;
    bool cursor_block;  /* overwrite mode: half-block cursor instead of underscore */
    int cursor_x, cursor_y;
} Screen;

bool screen_resize(Screen *s, int cols, int rows);
void screen_free(Screen *s);

/* All drawing functions clip to the screen. */
void screen_put(Screen *s, int x, int y, uint32_t ch, uint32_t fg, uint32_t bg, uint8_t attr);
void screen_fill(Screen *s, int x, int y, int w, int h, uint32_t ch, uint32_t fg, uint32_t bg);
/* Draws UTF-8 text, at most max_w cells. Returns the number of cells used. */
int screen_text(Screen *s, int x, int y, int max_w, const char *utf8,
                uint32_t fg, uint32_t bg, uint8_t attr);

#endif
