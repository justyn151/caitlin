/* settings.c - load/save settings.ini and projects.ini. */
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *config_file(const char *name)
{
    char *dir = plat_config_dir();
    if (!dir)
        return NULL;
    char *p = malloc(strlen(dir) + strlen(name) + 1);
    if (p) {
        strcpy(p, dir);
        strcat(p, name);
    }
    free(dir);
    return p;
}

char *settings_file(void)
{
    return config_file("settings.ini");
}

void settings_load(Settings *s)
{
    memset(s, 0, sizeof *s);
    s->line_numbers = -1;
    s->autocomplete = s->cursor_blink = s->restore_session = s->crt = -1;
    s->trim_whitespace = s->final_newline = s->vim = s->inline_errors = s->git_marks = -1;

    char *path = config_file("settings.ini");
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
        char *key = line, *val = eq + 1;
        while (*key == ' ' || *key == '\t') /* hand-edited: allow spaces around = */
            key++;
        for (char *e = eq; e > key && (e[-1] == ' ' || e[-1] == '\t');)
            *--e = '\0';
        while (*val == ' ' || *val == '\t')
            val++;
        for (char *e = val + strlen(val); e > val && (e[-1] == ' ' || e[-1] == '\t');)
            *--e = '\0';
        int iv = atoi(val);

        if (strcmp(key, "window_x") == 0)          { wx = iv; have |= 1; }
        else if (strcmp(key, "window_y") == 0)     { wy = iv; have |= 2; }
        else if (strcmp(key, "window_w") == 0)     { ww = iv; have |= 4; }
        else if (strcmp(key, "window_h") == 0)     { wh = iv; have |= 8; }
        else if (strcmp(key, "window_maximized") == 0) wmax = iv;
        else if (strcmp(key, "font_height") == 0)  s->font_height = iv;
        else if (strcmp(key, "font") == 0)         snprintf(s->font, sizeof s->font, "%s", val);
        else if (strcmp(key, "theme") == 0)        snprintf(s->theme, sizeof s->theme, "%s", val);
        else if (strcmp(key, "line_numbers") == 0) s->line_numbers = iv ? 1 : 0;
        else if (strcmp(key, "sidebar_width") == 0) s->sidebar_w = iv;
        else if (strcmp(key, "tab_width") == 0)    s->tab_width = iv;
        else if (strcmp(key, "autocomplete") == 0) s->autocomplete = iv ? 1 : 0;
        else if (strcmp(key, "cursor_blink") == 0) s->cursor_blink = iv ? 1 : 0;
        else if (strcmp(key, "restore_session") == 0) s->restore_session = iv ? 1 : 0;
        else if (strcmp(key, "crt_effect") == 0) s->crt = iv ? 1 : 0;
        else if (strcmp(key, "trim_trailing_whitespace") == 0) s->trim_whitespace = iv ? 1 : 0;
        else if (strcmp(key, "final_newline") == 0) s->final_newline = iv ? 1 : 0;
        else if (strcmp(key, "vim_mode") == 0) s->vim = iv ? 1 : 0;
        else if (strcmp(key, "inline_errors") == 0) s->inline_errors = iv ? 1 : 0;
        else if (strcmp(key, "git_marks") == 0) s->git_marks = iv ? 1 : 0;
    }
    if (have == 15) {
        s->has_window = true;
        s->window = (WindowRect){ wx, wy, ww, wh, wmax != 0 };
    }
    free(text);
}

void settings_save(const Settings *s)
{
    char *path = config_file("settings.ini");
    if (!path)
        return;

    char text[8192];
    int n = snprintf(text, sizeof text,
        "# cedit settings\n"
        "#\n"
        "# Change a value and save (Ctrl+S): it applies right away. Open this file with\n"
        "# F1 > \"Open Settings\". cedit also writes it when it closes (window position,\n"
        "# font size, theme...).\n"
        "\n"
        "# Classic (blue), Dark (black), Visual C++ (white, gray panels) or Visual Studio\n"
        "# (modern, dark). Ctrl+T switches.\n"
        "theme=%s\n"
        "\n"
        "# Font: IBM (classic PC) or Terminus (modern). F1 > \"Font\" switches too.\n"
        "font=%s\n"
        "\n"
        "# Text size: character height in pixels; the font's nearest size is used.\n"
        "# IBM: 20 40 60 80 100 120 are sharpest, 15 25 30 35 50 70 are smoothed.\n"
        "# Terminus, all sharp: 14 16 18 20 22 24 28 32 36 40 44 48 56 64 72 84 96 112.\n"
        "# Ctrl+Plus / Ctrl+Minus change it.\n"
        "font_height=%d\n"
        "\n"
        "# Line numbers: 1 = shown, 0 = hidden (Ctrl+Shift+L).\n"
        "line_numbers=%d\n"
        "\n"
        "# Columns per tab stop, and per indent level when a file is indented with spaces (1-8).\n"
        "tab_width=%d\n"
        "\n"
        "# Completion: 1 = pops up while you type (and after . and -> in C), 0 = only with\n"
        "# Ctrl+Space. Parameter hints show in calls either way (Esc hides one).\n"
        "autocomplete=%d\n"
        "\n"
        "# When saving: 1 = remove spaces and tabs at the ends of lines (not in Markdown\n"
        "# files, where two spaces mean a line break), 0 = keep them.\n"
        "trim_trailing_whitespace=%d\n"
        "\n"
        "# When saving: 1 = make sure the file ends with a line break, 0 = leave it.\n"
        "final_newline=%d\n"
        "\n"
        "# Vim keys: 1 = on (Esc for normal mode, i to type, : for commands), 0 = off.\n"
        "# F1 > \"Toggle Vim Mode\" switches too.\n"
        "vim_mode=%d\n"
        "\n"
        "# Errors next to the code while you type (C with gcc, Python): 1 = on, 0 = off.\n"
        "inline_errors=%d\n"
        "\n"
        "# Marks in the left border at lines changed since the last git commit: 1 = on, 0 = off.\n"
        "git_marks=%d\n"
        "\n"
        "# CRT effect: scanlines and a soft glow, like an old monitor. 1 = on, 0 = off.\n"
        "crt_effect=%d\n"
        "\n"
        "# Cursor: 1 = blinks, 0 = steady.\n"
        "cursor_blink=%d\n"
        "\n"
        "# Reopen the files you had open when you open a folder again: 1 = yes, 0 = no.\n"
        "restore_session=%d\n"
        "\n"
        "# Explorer width in columns, 0 = automatic (drag its edge to change it).\n"
        "sidebar_width=%d\n"
        "\n"
        "# Window position and size, saved when cedit closes.\n"
        "window_x=%d\nwindow_y=%d\nwindow_w=%d\nwindow_h=%d\nwindow_maximized=%d\n",
        s->theme[0] ? s->theme : "Classic", s->font[0] ? s->font : "IBM", s->font_height, s->line_numbers > 0 ? 1 : 0,
        s->tab_width > 0 ? s->tab_width : 4, s->autocomplete != 0 ? 1 : 0,
        s->trim_whitespace != 0 ? 1 : 0, s->final_newline != 0 ? 1 : 0, s->vim > 0 ? 1 : 0,
        s->inline_errors != 0 ? 1 : 0, s->git_marks != 0 ? 1 : 0,
        s->crt > 0 ? 1 : 0,
        s->cursor_blink != 0 ? 1 : 0,
        s->restore_session != 0 ? 1 : 0, s->sidebar_w,
        s->window.x, s->window.y, s->window.w, s->window.h, s->window.maximized ? 1 : 0);
    char err[256];
    if (n > 0 && (size_t)n < sizeof text)
        plat_write_file_atomic(path, text, (size_t)n, err, sizeof err);
    free(path);
}

/* ---- projects.ini: [folder] headings with key=value lines under them ---- */

/* The line after the next newline, or the end. */
static char *next_line(char *p)
{
    char *nl = strchr(p, '\n');
    return nl ? nl + 1 : p + strlen(p);
}

/* Is the line at p the heading "[project]"? */
static bool is_heading(const char *p, const char *project)
{
    size_t n = strlen(project);
    if (p[0] != '[' || strncmp(p + 1, project, n) != 0 || p[1 + n] != ']')
        return false;
    const char *e = p + 2 + n;
    while (*e == ' ' || *e == '\r')
        e++;
    return *e == '\n' || *e == '\0';
}

/* Is the line at p "key=..."? Returns the value's start, or NULL. */
static char *key_value(char *p, const char *key)
{
    size_t n = strlen(key);
    return strncmp(p, key, n) == 0 && p[n] == '=' ? p + n + 1 : NULL;
}

static bool find_section_at(char *text, const char *project, char **head, char **body, char **end);

/* Finds the project's section: *body = its first line, *end = the next heading (or the end). */
static bool find_section(char *text, const char *project, char **body, char **end)
{
    return find_section_at(text, project, NULL, body, end);
}

static bool find_section_at(char *text, const char *project, char **head, char **body, char **end)
{
    for (char *p = text; *p; p = next_line(p)) {
        if (!is_heading(p, project))
            continue;
        if (head)
            *head = p;
        *body = next_line(p);
        char *q = *body;
        while (*q && *q != '[')
            q = next_line(q);
        *end = q;
        return true;
    }
    return false;
}

char *settings_project_get(const char *project, const char *key)
{
    char *path = config_file("projects.ini"), *text = NULL, *out = NULL;
    size_t len;
    if (!path || plat_read_file(path, &text, &len) != FILE_OK) {
        free(path);
        return NULL;
    }
    char *body, *end;
    if (find_section(text, project, &body, &end))
        for (char *p = body; p < end; p = next_line(p)) {
            char *v = key_value(p, key);
            if (!v)
                continue;
            size_t n = strcspn(v, "\r\n");
            out = malloc(n + 1);
            if (out) {
                memcpy(out, v, n);
                out[n] = '\0';
            }
            break;
        }
    free(text);
    free(path);
    return out;
}

bool settings_project_set(const char *project, const char *key, const char *value)
{
    char *path = config_file("projects.ini"), *text = NULL;
    size_t len = 0;
    if (!path)
        return false;
    if (plat_read_file(path, &text, &len) != FILE_OK) {
        text = calloc(1, 1);
        len = 0;
    }
    size_t cap = len + strlen(project) + strlen(key) + (value ? strlen(value) : 0) + 64;
    char *out = text ? malloc(cap) : NULL;
    if (!out) {
        free(text);
        free(path);
        return false;
    }

    /* everything before the key, the new key line, everything after it */
    size_t n = 0;
    char *body, *end;
    if (find_section(text, project, &body, &end)) {
        char *at = end, *skip = end; /* where the key goes, and where the copy resumes */
        for (char *p = body; p < end; p = next_line(p))
            if (key_value(p, key)) {
                at = p;
                skip = next_line(p);
                break;
            }
        if (at == end) { /* new key: after the section's last non-blank line */
            while (at > body && (at[-1] == '\n' || at[-1] == '\r') && at - 1 > body &&
                   (at[-2] == '\n' || at[-2] == '\r'))
                at--;
            skip = at;
        }
        memcpy(out, text, (size_t)(at - text));
        n = (size_t)(at - text);
        if (n > 0 && out[n - 1] != '\n')
            out[n++] = '\n';
        if (value)
            n += (size_t)sprintf(out + n, "%s=%s\n", key, value);
        size_t rest = strlen(skip);
        memcpy(out + n, skip, rest);
        n += rest;
    } else if (value) {
        memcpy(out, text, len);
        n = len;
        if (n > 0 && out[n - 1] != '\n')
            out[n++] = '\n';
        n += (size_t)sprintf(out + n, "%s[%s]\n%s=%s\n", n > 0 ? "\n" : "", project, key, value);
    } else {
        free(out);
        free(text);
        free(path);
        return true; /* nothing to remove */
    }

    if (!value) { /* drop the heading of a section left empty */
        out[n] = '\0';
        char *head;
        if (find_section_at(out, project, &head, &body, &end) &&
            strspn(body, " \r\n") >= (size_t)(end - body)) {
            memmove(head, end, strlen(end) + 1);
            n = strlen(out);
        }
    }

    char err[256];
    bool ok = plat_write_file_atomic(path, out, n, err, sizeof err);
    free(out);
    free(text);
    free(path);
    return ok;
}
