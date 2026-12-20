/* settings.c - load/save settings.ini. */
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *settings_path(void)
{
    char *dir = plat_config_dir();
    if (!dir)
        return NULL;
    const char *name = "settings.ini";
    char *p = malloc(strlen(dir) + strlen(name) + 1);
    if (p) {
        strcpy(p, dir);
        strcat(p, name);
    }
    free(dir);
    return p;
}

void settings_load(Settings *s)
{
    memset(s, 0, sizeof *s);
    s->line_numbers = -1;

    char *path = settings_path();
    char *text = NULL;
    size_t len = 0;
    if (!path || plat_read_file(path, &text, &len) != FILE_OK) {
        free(path);
        return;
    }
    free(path);

    int wx = 0, wy = 0, ww = 0, wh = 0, wmax = 0, have = 0;
    for (char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#' || line[0] == ';')
            continue;
        *eq = '\0';
        const char *key = line, *val = eq + 1;
        int iv = atoi(val);

        if (strcmp(key, "window_x") == 0)          { wx = iv; have |= 1; }
        else if (strcmp(key, "window_y") == 0)     { wy = iv; have |= 2; }
        else if (strcmp(key, "window_w") == 0)     { ww = iv; have |= 4; }
        else if (strcmp(key, "window_h") == 0)     { wh = iv; have |= 8; }
        else if (strcmp(key, "window_maximized") == 0) wmax = iv;
        else if (strcmp(key, "font_height") == 0)  s->font_height = iv;
        else if (strcmp(key, "theme") == 0)        snprintf(s->theme, sizeof s->theme, "%s", val);
        else if (strcmp(key, "line_numbers") == 0) s->line_numbers = iv ? 1 : 0;
        else if (strcmp(key, "sidebar_width") == 0) s->sidebar_w = iv;
    }
    if (have == 15) {
        s->has_window = true;
        s->window = (WindowRect){ wx, wy, ww, wh, wmax != 0 };
    }
    free(text);
}

void settings_save(const Settings *s)
{
    char *path = settings_path();
    if (!path)
        return;

    char text[1024];
    int n = snprintf(text, sizeof text,
                     "# cedit settings (written automatically)\n"
                     "window_x=%d\nwindow_y=%d\nwindow_w=%d\nwindow_h=%d\nwindow_maximized=%d\n"
                     "font_height=%d\ntheme=%s\nline_numbers=%d\nsidebar_width=%d\n",
                     s->window.x, s->window.y, s->window.w, s->window.h, s->window.maximized ? 1 : 0,
                     s->font_height, s->theme, s->line_numbers > 0 ? 1 : 0, s->sidebar_w);
    char err[256];
    if (n > 0 && (size_t)n < sizeof text)
        plat_write_file_atomic(path, text, (size_t)n, err, sizeof err);
    free(path);
}
