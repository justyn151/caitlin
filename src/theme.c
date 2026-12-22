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
