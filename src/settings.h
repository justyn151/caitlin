/* settings.h - remembered between runs: window geometry, font size, theme...
 * Stored as key=value lines in <config dir>/settings.ini. */
#ifndef CEDIT_SETTINGS_H
#define CEDIT_SETTINGS_H

#include "platform.h"

#include <stdbool.h>

typedef struct {
    bool has_window;
    WindowRect window;
    int font_height;    /* cell height in pixels, 0 = default for the display */
    char theme[32];     /* theme name, "" = default */
    int line_numbers;   /* 1/0, -1 = default */
    int sidebar_w;      /* explorer width in columns, 0 = automatic */
} Settings;

void settings_load(Settings *s);
void settings_save(const Settings *s);

#endif
