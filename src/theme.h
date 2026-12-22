/* theme.h - color themes. All colors are 0xRRGGBB. */
#ifndef CEDIT_THEME_H
#define CEDIT_THEME_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const char *name;

    /* editor text */
    uint32_t bg, text, keyword, comment, string, number, preproc;
    uint32_t sel_bg, sel_fg;
    uint32_t match_bg, match_fg;     /* find results */
    uint32_t bracket_bg, bracket_fg; /* the bracket matching the one at the cursor */
    uint32_t cursor;
    uint32_t gutter;
    bool bold_keywords;

    /* pane frames */
    uint32_t frame_active, frame_inactive;
    uint32_t tab_active, tab_inactive;
    uint32_t info;                          /* line:col etc. in the bottom border */
    uint32_t scroll_fg, scroll_bg;          /* ▒ track */
    uint32_t scroll_thumb_fg, scroll_thumb_bg;

    /* explorer sidebar */
    uint32_t side_bg, side_file, side_dir;
    uint32_t side_sel_bg, side_sel_fg;

    /* dialogs (palette, prompts) */
    uint32_t dialog_bg, dialog_fg;
    uint32_t dialog_hint;                   /* secondary text: types in the completion list */

    /* output panel: compiler errors and warnings */
    uint32_t error, warning;

    /* lines changed since the last git commit, in the pane's left border */
    uint32_t added, changed, deleted;
} Theme;

extern const Theme theme_classic;
extern const Theme theme_dark;

#endif
