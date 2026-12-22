/* ui.c - Turbo-style drawing helpers. */
#include "ui.h"

void ui_frame(Screen *s, Rect r, bool dbl, uint32_t fg, uint32_t bg)
{
    if (r.w < 2 || r.h < 2)
        return;
    uint32_t h = dbl ? CH_H2 : CH_H1, v = dbl ? CH_V2 : CH_V1;
    int x1 = r.x + r.w - 1, y1 = r.y + r.h - 1;

    for (int x = r.x + 1; x < x1; x++) {
        screen_put(s, x, r.y, h, fg, bg, 0);
        screen_put(s, x, y1, h, fg, bg, 0);
    }
    for (int y = r.y + 1; y < y1; y++) {
        screen_put(s, r.x, y, v, fg, bg, 0);
        screen_put(s, x1, y, v, fg, bg, 0);
    }
    screen_put(s, r.x, r.y, dbl ? CH_TL2 : CH_TL1, fg, bg, 0);
    screen_put(s, x1, r.y, dbl ? CH_TR2 : CH_TR1, fg, bg, 0);
    screen_put(s, r.x, y1, dbl ? CH_BL2 : CH_BL1, fg, bg, 0);
    screen_put(s, x1, y1, dbl ? CH_BR2 : CH_BR1, fg, bg, 0);
}

void ui_window(Screen *s, Rect r, UiKind kind, bool focused, const Theme *t)
{
    if (!t->windowed) {
        if (kind == UI_PANE)
            ui_frame(s, r, focused, focused ? t->frame_active : t->frame_inactive, t->bg);
        else
            ui_frame(s, r, kind == UI_DIALOG, t->dialog_fg, t->dialog_bg);
        return;
    }
    if (r.w < 2 || r.h < 2)
        return;
    int x1 = r.x + r.w - 1, y1 = r.y + r.h - 1;
    if (t->flat && kind == UI_PANE) { /* the inside reaches the border on all sides but the top */
        screen_fill(s, r.x, r.y, r.w, r.h, ' ', t->text, t->bg);
        screen_fill(s, r.x, r.y, r.w, 1, ' ', t->text, t->title_bg);
        return;
    }
    uint32_t top = kind == UI_POPUP ? t->face : focused ? t->title_bg : t->title_off_bg;
    screen_fill(s, r.x, r.y, r.w, 1, ' ', t->dialog_fg, top);
    screen_fill(s, r.x, y1, r.w, 1, ' ', t->dialog_fg, t->face);
    screen_fill(s, r.x, r.y + 1, 1, r.h - 2, ' ', t->dialog_fg, t->face);
    screen_fill(s, x1, r.y + 1, 1, r.h - 2, ' ', t->dialog_fg, t->face);
}

void ui_edges(Screen *s, Rect r, UiKind kind, const Theme *t)
{
    if (!t->windowed || r.w < 2 || r.h < 2)
        return;
    int x1 = r.x + r.w - 1, y1 = r.y + r.h - 1;
    if (t->flat) { /* one thin line around it */
        int line = EDGE_THIN | (kind == UI_PANE ? EDGE_GAP : 0);
        for (int x = r.x; x <= x1; x++) {
            screen_edge(s, x, r.y, EDGE_T(line), TEXT_LOW);
            screen_edge(s, x, y1, EDGE_B(line), 0);
        }
        for (int y = r.y; y <= y1; y++) {
            screen_edge(s, r.x, y, EDGE_L(line), 0);
            screen_edge(s, x1, y, EDGE_R(line), 0);
        }
        return;
    }
    bool well = kind == UI_PANE; /* the inside is sunken */
    int gap = kind == UI_PANE ? EDGE_GAP : 0;
    int light = EDGE_LIGHT | gap, dark = EDGE_DARK | gap;

    for (int x = r.x; x <= x1; x++) {
        bool in = well && x > r.x && x < x1;
        screen_edge(s, x, r.y, (uint16_t)(EDGE_T(light) | (in ? EDGE_B(EDGE_DARK | EDGE_SLIM) : 0)), TEXT_LOW);
        screen_edge(s, x, y1, (uint16_t)(EDGE_B(dark | (well ? EDGE_SLIM : 0)) | (in ? EDGE_T(EDGE_LIGHT) : 0)), 0);
    }
    for (int y = r.y; y <= y1; y++) {
        bool in = well && y > r.y && y < y1;
        screen_edge(s, r.x, y, (uint16_t)(EDGE_L(light) | (in ? EDGE_R(EDGE_DARK) : 0)), 0);
        screen_edge(s, x1, y, (uint16_t)(EDGE_R(dark) | (in ? EDGE_L(EDGE_LIGHT) : 0)), 0);
    }
    if (well) {
        screen_edge(s, r.x, r.y, 0, CORNER_BR);
        screen_edge(s, x1, r.y, 0, CORNER_BL);
        screen_edge(s, r.x, y1, 0, CORNER_TR);
        screen_edge(s, x1, y1, 0, CORNER_TL);
    }
}

void ui_tab(Screen *s, int x, int y, int w, const char *text, bool focused, const Theme *t)
{
    if (!t->flat) {
        screen_text(s, x, y, w, text, t->dialog_fg, t->face, ATTR_BOLD);
        screen_edge(s, x, y, EDGE_L(EDGE_LIGHT), 0);
        screen_edge(s, x + w - 1, y, EDGE_R(EDGE_DARK), 0);
        return;
    }
    screen_text(s, x, y, w, text, focused ? t->title_fg : t->title_dim, t->bg, 0);
    for (int i = 0; i < w; i++)
        screen_edge(s, x + i, y, 0, focused ? TAB_ACCENT : 0);
    screen_edge(s, x, y, EDGE_L(EDGE_THIN), 0);
    screen_edge(s, x + w - 1, y, EDGE_R(EDGE_THIN), 0);
}

UiBar ui_bar(const Theme *t, bool focused)
{
    if (!t->windowed)
        return (UiBar){ t->bg, t->tab_active, t->tab_inactive, t->bg };
    if (focused)
        return (UiBar){ t->title_bg, t->title_fg, t->title_dim, t->flat ? t->bg : t->face };
    return (UiBar){ t->title_off_bg, t->title_off_fg, t->title_off_fg, t->flat ? t->bg : t->face };
}

void ui_status_box(Screen *s, int x, int y, int w, const Theme *t)
{
    for (int i = 0; t->windowed && !t->flat && i < w; i++)
        screen_edge(s, x + i, y, 0,
                    (uint16_t)(BOX_MID | (i == 0 ? BOX_LEFT : 0) | (i == w - 1 ? BOX_RIGHT : 0)));
}

/* One row of cells with the same lines around it. */
static void row_edges(Screen *s, int x, int y, int w, int tl, int br)
{
    for (int i = 0; i < w; i++)
        screen_edge(s, x + i, y, (uint16_t)(EDGE_T(tl) | EDGE_B(br) | (i == 0 ? EDGE_L(tl) : 0) |
                                            (i == w - 1 ? EDGE_R(br) : 0)), 0);
}

void ui_field(Screen *s, int x, int y, int w, const Theme *t)
{
    if (t->windowed)
        row_edges(s, x, y, w, EDGE_THIN, t->flat ? EDGE_THIN : EDGE_LIGHT);
}

void ui_button(Screen *s, int x, int y, int w, const Theme *t)
{
    if (t->windowed)
        row_edges(s, x, y, w, t->flat ? EDGE_THIN : EDGE_LIGHT, t->flat ? EDGE_THIN : EDGE_DARK);
}

/* A scrollbar cell in a windowed theme: keeps the lines of the frame it lies on. */
static void bar_cell(Screen *s, int x, int y, uint32_t ch, bool raised, const Theme *t)
{
    if (x < 0 || y < 0 || x >= s->cols || y >= s->rows)
        return;
    Cell *c = &s->cells[y * s->cols + x];
    c->ch = ch;
    c->fg = t->scroll_thumb_fg;
    c->bg = raised ? t->scroll_thumb_bg : t->scroll_bg;
    c->attr = 0;
    if (raised && !t->flat)
        screen_edge(s, x, y, (uint16_t)(EDGE_L(EDGE_LIGHT) | EDGE_T(EDGE_LIGHT) | EDGE_R(EDGE_DARK) |
                                        EDGE_B(EDGE_DARK)), 0);
}

void ui_vscroll(Screen *s, int x, int y, int h, int first, int visible, int total, const Theme *t)
{
    if (h < 3)
        return;
    int track = h - 2;
    for (int i = 0; i < track && !t->windowed; i++)
        screen_put(s, x, y + 1 + i, CH_SHADE, t->scroll_fg, t->scroll_bg, 0);

    int thumb = 0;
    int range = total - visible;
    if (range > 0 && track > 1) {
        if (first < 0)
            first = 0;
        if (first > range)
            first = range;
        thumb = (int)((long long)first * (track - 1) / range);
    }
    if (t->windowed) {
        for (int i = 0; i < track; i++)
            bar_cell(s, x, y + 1 + i, ' ', i == thumb, t);
        bar_cell(s, x, y, CH_UP, !t->flat, t);
        bar_cell(s, x, y + h - 1, CH_DOWN, !t->flat, t);
        return;
    }
    screen_put(s, x, y, CH_UP, t->scroll_thumb_fg, t->scroll_thumb_bg, 0);
    screen_put(s, x, y + 1 + thumb, CH_BLOCK, t->scroll_thumb_fg, t->scroll_thumb_bg, 0);
    screen_put(s, x, y + h - 1, CH_DOWN, t->scroll_thumb_fg, t->scroll_thumb_bg, 0);
}
