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

    .error = 0xFF5555,
    .warning = 0x55FFFF,
};

/* Phosphor: monochrome green screen; syntax shown by brightness only. */
const Theme theme_phosphor = {
    .name = "Phosphor",

    .bg = 0x000000,
    .text = 0x33FF33,
    .keyword = 0xAAFFAA,
    .comment = 0x1A8C1A,
    .string = 0x22CC22,
    .number = 0x33FF33,
    .preproc = 0x22CC22,
    .sel_bg = 0x33FF33,
    .sel_fg = 0x000000,
    .match_bg = 0x1A8C1A,
    .match_fg = 0x000000,
    .bracket_bg = 0x0F5F0F,
    .bracket_fg = 0xAAFFAA,
    .cursor = 0xAAFFAA,
    .gutter = 0x1A8C1A,
    .bold_keywords = true,

    .frame_active = 0x33FF33,
    .frame_inactive = 0x1A8C1A,
    .tab_active = 0xAAFFAA,
    .tab_inactive = 0x1A8C1A,
    .info = 0x33FF33,
    .scroll_fg = 0x1A8C1A,
    .scroll_bg = 0x000000,
    .scroll_thumb_fg = 0x000000,
    .scroll_thumb_bg = 0x33FF33,

    .side_bg = 0x000000,
    .side_file = 0x33FF33,
    .side_dir = 0xAAFFAA,
    .side_sel_bg = 0x33FF33,
    .side_sel_fg = 0x000000,

    .dialog_bg = 0x33FF33,
    .dialog_fg = 0x000000,

    .error = 0xCCFFCC,
    .warning = 0x88EE88,
};
