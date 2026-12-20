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

void ui_vscroll(Screen *s, int x, int y, int h, int first, int visible, int total, const Theme *t)
{
    if (h < 3)
        return;
    int track = h - 2;
    for (int i = 0; i < track; i++)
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
    screen_put(s, x, y, CH_UP, t->scroll_thumb_fg, t->scroll_thumb_bg, 0);
    screen_put(s, x, y + 1 + thumb, CH_BLOCK, t->scroll_thumb_fg, t->scroll_thumb_bg, 0);
    screen_put(s, x, y + h - 1, CH_DOWN, t->scroll_thumb_fg, t->scroll_thumb_bg, 0);
}
