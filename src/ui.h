/* ui.h - Turbo-style drawing helpers on top of the Screen. */
#ifndef CEDIT_UI_H
#define CEDIT_UI_H

#include "screen.h"
#include "theme.h"

#include <stdbool.h>

typedef struct {
    int x, y, w, h;
} Rect;

static inline bool rect_contains(Rect r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/* Box-drawing / symbol codepoints (all present in the IBM fonts). */
#define CH_H1   0x2500u /* ─ */
#define CH_V1   0x2502u /* │ */
#define CH_TL1  0x250Cu /* ┌ */
#define CH_TR1  0x2510u /* ┐ */
#define CH_BL1  0x2514u /* └ */
#define CH_BR1  0x2518u /* ┘ */
#define CH_H2   0x2550u /* ═ */
#define CH_V2   0x2551u /* ║ */
#define CH_TL2  0x2554u /* ╔ */
#define CH_TR2  0x2557u /* ╗ */
#define CH_BL2  0x255Au /* ╚ */
#define CH_BR2  0x255Du /* ╝ */
#define CH_SHADE 0x2592u /* ▒ */
#define CH_BLOCK 0x25A0u /* ■ */
#define CH_UP    0x25B2u /* ▲ */
#define CH_DOWN  0x25BCu /* ▼ */
#define CH_RIGHT 0x25BAu /* ► */
#define CH_MORE  0x00BBu /* » */

/* Frame around r, double lines when dbl (the focused window, like Turbo). */
void ui_frame(Screen *s, Rect r, bool dbl, uint32_t fg, uint32_t bg);

/* Frames in the theme's own style: like ui_frame, or in a windowed theme panels with a
 * title bar. Draw the frame, then what goes into the border, then ui_edges, which adds the
 * 3D lines (nothing in the other themes), then the scrollbar. */
typedef enum {
    UI_PANE,   /* the panels of the main window */
    UI_DIALOG, /* boxes on top, with a title */
    UI_POPUP,  /* a small list, no title */
} UiKind;
void ui_window(Screen *s, Rect r, UiKind kind, bool focused, const Theme *t);
void ui_edges(Screen *s, Rect r, UiKind kind, const Theme *t);

/* Colors for text in the top and bottom borders of a panel. */
typedef struct {
    uint32_t title_bg, title_fg, title_dim;
    uint32_t status_bg;
} UiBar;
UiBar ui_bar(const Theme *t, bool focused);

/* The current tab in the title bar of a windowed theme. */
void ui_tab(Screen *s, int x, int y, int w, const char *text, bool focused, const Theme *t);

/* A sunken box (windowed themes): around text in a bottom border, a text field, a button. */
void ui_status_box(Screen *s, int x, int y, int w, const Theme *t);
void ui_field(Screen *s, int x, int y, int w, const Theme *t);
void ui_button(Screen *s, int x, int y, int w, const Theme *t);

/* Vertical scrollbar in column x, rows y..y+h-1: ▲ ▒▒■▒▒ ▼ */
void ui_vscroll(Screen *s, int x, int y, int h, int first, int visible, int total, const Theme *t);

#endif
