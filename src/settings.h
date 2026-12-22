/* settings.h - remembered between runs: window geometry, font size, theme...
 * Stored as key=value lines in <config dir>/settings.ini, which the user may edit. */
#ifndef CEDIT_SETTINGS_H
#define CEDIT_SETTINGS_H

#include "platform.h"

#include <stdbool.h>

typedef struct {
    bool has_window;
    WindowRect window;
    char font[32];      /* font name, "" = default */
    int font_height;    /* cell height in pixels, 0 = default for the display */
    char theme[32];     /* theme name, "" = default */
    int line_numbers;   /* 1/0, -1 = default */
    int sidebar_w;      /* explorer width in columns, 0 = automatic */
    int tab_width;      /* columns per tab stop, 0 = default (4) */
    int autocomplete;   /* 1/0, -1 = default (on) */
    int cursor_blink;   /* 1/0, -1 = default (on) */
    int restore_session; /* 1/0, -1 = default (on) */
    int crt;            /* CRT effect: 1/0, -1 = default (off) */
    int trim_whitespace; /* drop spaces at line ends when saving: 1/0, -1 = default (on) */
    int final_newline;  /* end the file with a line break when saving: 1/0, -1 = default (on) */
    int vim;            /* vim keys: 1/0, -1 = default (off) */
    int inline_errors;  /* errors next to the code while typing: 1/0, -1 = default (on) */
    int git_marks;      /* marks at lines changed since the last commit: 1/0, -1 = default (on) */
} Settings;

/* settings.ini's full path (malloc'd), or NULL. */
char *settings_file(void);
void settings_load(Settings *s);
void settings_save(const Settings *s);

/* Per-project values, e.g. the build command, stored in <config dir>/projects.ini
 * under a [project folder] heading. get returns a malloc'd value or NULL;
 * set with value NULL removes the key. */
char *settings_project_get(const char *project, const char *key);
bool settings_project_set(const char *project, const char *key, const char *value);

#endif
