/* screen.c - the character-cell grid. */
#include "screen.h"
#include "utf8.h"

#include <stdlib.h>
#include <string.h>

bool screen_resize(Screen *s, int cols, int rows)
{
    if (cols < 1)
        cols = 1;
    if (rows < 1)
        rows = 1;
    if (s->cells && cols == s->cols && rows == s->rows)
        return true;
    Cell *cells = calloc((size_t)cols * (size_t)rows, sizeof *cells);
    if (!cells)
        return false;
    free(s->cells);
    s->cells = cells;
    s->cols = cols;
    s->rows = rows;
    return true;
}

void screen_free(Screen *s)
{
    free(s->cells);
    memset(s, 0, sizeof *s);
}

void screen_put(Screen *s, int x, int y, uint32_t ch, uint32_t fg, uint32_t bg, uint8_t attr)
{
    if (x < 0 || y < 0 || x >= s->cols || y >= s->rows)
        return;
    Cell *c = &s->cells[y * s->cols + x];
    c->ch = ch;
    c->fg = fg;
    c->bg = bg;
    c->attr = attr;
    c->detail = 0;
    c->edges = 0;
}

void screen_edge(Screen *s, int x, int y, uint16_t edges, uint16_t detail)
{
    if (x < 0 || y < 0 || x >= s->cols || y >= s->rows)
        return;
    Cell *c = &s->cells[y * s->cols + x];
    c->edges |= edges;
    c->detail |= detail;
}

void screen_fill(Screen *s, int x, int y, int w, int h, uint32_t ch, uint32_t fg, uint32_t bg)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            screen_put(s, i, j, ch, fg, bg, 0);
}

int screen_text(Screen *s, int x, int y, int max_w, const char *utf8,
                uint32_t fg, uint32_t bg, uint8_t attr)
{
    const char *p = utf8, *end = utf8 + strlen(utf8);
    int n = 0;
    while (p < end && n < max_w) {
        uint32_t cp = utf8_next(&p, end);
        screen_put(s, x + n, y, cp, fg, bg, attr);
        n++;
    }
    return n;
}
