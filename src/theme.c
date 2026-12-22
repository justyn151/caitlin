/* theme.c - the built-in themes. */
#include "theme.h"

/* Classic: Turbo C++ blue, using the 16-color CGA palette. */
const Theme theme_classic = {
    .name = "Classic",

    .bg = 0x000080,
    .text = 0xFFFF55,
    .keyword = 0xFFFFFF,
    .comment = 0xAAAAAA,
    .string = 0xFF5555,
    .number = 0x55FFFF,
    .preproc = 0x55FF55,
    .sel_bg = 0xAAAAAA,
    .sel_fg = 0x000080,
    .match_bg = 0x00AAAA,
    .match_fg = 0x000000,
    .bracket_bg = 0x00AA00,
    .bracket_fg = 0xFFFFFF,
    .cursor = 0xFFFFFF,
    .gutter = 0x5555FF,
    .bold_keywords = false,

    .frame_active = 0xFFFFFF,
    .frame_inactive = 0xAAAAAA,
    .tab_active = 0xFFFFFF,
    .tab_inactive = 0xAAAAAA,
    .info = 0xFFFFFF,
    .scroll_fg = 0x00AAAA,
    .scroll_bg = 0x000080,
    .scroll_thumb_fg = 0x000080,
    .scroll_thumb_bg = 0x00AAAA,

    .side_bg = 0x000080,
    .side_file = 0x55FFFF,
    .side_dir = 0xFFFFFF,
    .side_sel_bg = 0x00AAAA,
    .side_sel_fg = 0x000000,

    .dialog_bg = 0x00AAAA,
    .dialog_fg = 0x000000,
    .dialog_hint = 0x000080,

    .error = 0xFF5555,
    .warning = 0x55FFFF,

    .added = 0x55FF55,
    .changed = 0x55FFFF,
    .deleted = 0xFF5555,
};

/* Dark: black background, light gray text, white keywords. Soft accents
 * instead of full-strength CGA colors, so it is easy on the eyes. */
const Theme theme_dark = {
    .name = "Dark",

    .bg = 0x000000,
    .text = 0xC8C8C8,
    .keyword = 0xFFFFFF,
    .comment = 0x7F7F7F,
    .string = 0xE5C07B,
    .number = 0x56B6C2,
    .preproc = 0xC678DD,
    .sel_bg = 0x1C3F94,
    .sel_fg = 0xFFFFFF,
    .match_bg = 0x8A5A00,
    .match_fg = 0xFFFFFF,
    .bracket_bg = 0x2F5F5F,
    .bracket_fg = 0xFFFFFF,
    .cursor = 0xFFFFFF,
    .gutter = 0x5A5A5A,
    .bold_keywords = true,

    .frame_active = 0xC8C8C8,
    .frame_inactive = 0x5A5A5A,
    .tab_active = 0xFFFFFF,
    .tab_inactive = 0x8A8A8A,
    .info = 0xC8C8C8,
    .scroll_fg = 0x3A3A3A,
    .scroll_bg = 0x000000,
    .scroll_thumb_fg = 0x000000,
    .scroll_thumb_bg = 0x8A8A8A,

    .side_bg = 0x000000,
    .side_file = 0xB0B0B0,
    .side_dir = 0xFFFFFF,
    .side_sel_bg = 0x1C3F94,
    .side_sel_fg = 0xFFFFFF,

    .dialog_bg = 0xAAAAAA,
    .dialog_fg = 0x000000,
    .dialog_hint = 0x1C3F94,

    .error = 0xFF6B6B,
    .warning = 0xE5C07B,

    .added = 0x7EC07E,
    .changed = 0x5FA8D3,
    .deleted = 0xFF6B6B,
};

/* Visual C++: the look of Microsoft Visual C++ 4 to 6 on Windows 95, white paper in gray
 * panels. The grays, navy and green are the 16-color VGA ones those screens used. */
const Theme theme_visual = {
    .name = "Visual C++",

    .bg = 0xFFFFFF,
    .text = 0x000000,
    .keyword = 0x0000FF,
    .comment = 0x008000,
    .string = 0x000000,
    .number = 0x000000,
    .preproc = 0x0000FF,
    .sel_bg = 0x000080,
    .sel_fg = 0xFFFFFF,
    .match_bg = 0xFFE680,
    .match_fg = 0x000000,
    .bracket_bg = 0xC0C0C0,
    .bracket_fg = 0x000000,
    .cursor = 0x000000,
    .gutter = 0x808080,
    .bold_keywords = false,

    .frame_active = 0x000000,
    .frame_inactive = 0x808080,
    .tab_active = 0x000000,
    .tab_inactive = 0x808080,
    .info = 0x000000,
    .scroll_fg = 0xE0E0E0,
    .scroll_bg = 0xE0E0E0,
    .scroll_thumb_fg = 0x000000,
    .scroll_thumb_bg = 0xC0C0C0,

    .side_bg = 0xFFFFFF,
    .side_file = 0x000000,
    .side_dir = 0x000000,
    .side_sel_bg = 0x000080,
    .side_sel_fg = 0xFFFFFF,

    .dialog_bg = 0xC0C0C0,
    .dialog_fg = 0x000000,
    .dialog_hint = 0x606060,

    .error = 0xC00000,
    .warning = 0x7A6A00,

    .added = 0x008000,
    .changed = 0x0000FF,
    .deleted = 0xC00000,

    .windowed = true,
    .face = 0xC0C0C0,
    .light = 0xFFFFFF,
    .shadow = 0x808080,
    .dark = 0x000000,
    .desktop = 0x808080,
    .title_bg = 0x000080,
    .title_fg = 0xFFFFFF,
    .title_dim = 0xA6CAF0,
    .title_off_bg = 0x808080,
    .title_off_fg = 0xD8D8D8,
    .list_bg = 0xFFFFFF,
    .tip_bg = 0xFFFFE1,
    .tip_fg = 0x000000,
};

const Theme *const themes[THEME_COUNT] = { &theme_classic, &theme_dark, &theme_visual };
