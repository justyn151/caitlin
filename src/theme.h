/* theme.h - color themes. All colors are 0xRRGGBB. */
#ifndef CEDIT_THEME_H
#define CEDIT_THEME_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const char *name;

    /* editor text */
    uint32_t bg, text, keyword, comment, string, number, preproc;
    uint32_t control, std_type, type, func, macro, key; /* finer kinds, see SynRole */
    uint32_t sel_bg, sel_fg;
    uint32_t match_bg, match_fg;     /* find results */
    uint32_t bracket_bg, bracket_fg; /* the bracket matching the one at the cursor */
    uint32_t cursor;
    uint32_t gutter;
    uint32_t line_bg;                /* the cursor's line; same as bg = not marked */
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

    /* The windowed look: panels are gray and raised with thin 3D lines, titles are bars,
     * and list_bg, tip_* and bar_* below are used. false: box-drawing frames. */
    bool windowed;
    bool flat;                              /* windowed, but modern: thin borders, no 3D */
    uint32_t accent;                        /* flat: the focused tab and button */
    uint32_t face, light, shadow, dark;     /* the panel's gray and its 3D lines */
    uint32_t desktop;                       /* between the panels */
    uint32_t title_bg, title_fg, title_dim; /* focused title bar; dim: the tabs behind */
    uint32_t title_off_bg, title_off_fg;    /* the other title bars */
    uint32_t list_bg;                       /* lists in dialogs */
    uint32_t tip_bg, tip_fg;                /* parameter hints */
} Theme;

extern const Theme theme_classic;
extern const Theme theme_dark;
extern const Theme theme_visual;
extern const Theme theme_studio;

#define THEME_COUNT 4
extern const Theme *const themes[THEME_COUNT];

#endif
