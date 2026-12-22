/* build.c - command placeholders and compiler message parsing (see build.h). */
#include "build.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static bool starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* Could s..e be a file name? Rules out make's "*** [x" and plain numbers. */
static bool plausible_file(const char *s, const char *e)
{
    if (e <= s || *s == ' ')
        return false;
    bool letter = false;
    for (const char *p = s; p < e; p++) {
        if (strchr("*[]()<>\"|?", *p))
            return false;
        letter |= isalpha((unsigned char)*p) != 0;
    }
    return letter;
}

static int kind_of(const char *msg)
{
    while (*msg == ' ')
        msg++;
    if (starts_with(msg, "fatal error") || starts_with(msg, "error") || starts_with(msg, "***") ||
        strstr(msg, "undefined reference") || strstr(msg, "multiple definition"))
        return LOC_ERROR;
    if (starts_with(msg, "warning"))
        return LOC_WARNING;
    if (starts_with(msg, "note"))
        return LOC_NOTE;
    return LOC_INFO;
}

bool build_parse(const char *line, BuildLoc *loc)
{
    const char *p = line;
    while (*p == ' ' || *p == '\t')
        p++;

    /* a Python traceback frame or syntax error: File "x.py", line 12, in f */
    if (starts_with(p, "File \"")) {
        const char *name = p + 6, *q = strchr(name, '"');
        if (q && q > name && *name != '<' && starts_with(q, "\", line ") && isdigit((unsigned char)q[8])) {
            loc->file = (size_t)(name - line);
            loc->file_len = (size_t)(q - name);
            loc->line = strtol(q + 8, NULL, 10);
            loc->col = 0;
            loc->kind = LOC_INFO;
            return loc->line > 0;
        }
        return false;
    }

    bool included = false; /* "In file included from a.c:3:" and its "from b.h:5," */
    if (starts_with(p, "In file included from ")) {
        p += strlen("In file included from ");
        included = true;
    } else if (starts_with(p, "from ") && p > line) {
        p += strlen("from ");
        included = true;
    }

    /* "ld: main.c:12: undefined ..." puts the location after a tool name: try
     * again after each ": " */
    for (int tries = 0; tries < 4 && *p; tries++) {
        const char *q = p;
        if (isalpha((unsigned char)q[0]) && q[1] == ':' && (q[2] == '/' || q[2] == '\\'))
            q += 2; /* the colon of a drive letter isn't a separator */
        const char *colon = strchr(q, ':');
        if (!colon)
            return false;
        if (plausible_file(p, colon) && isdigit((unsigned char)colon[1])) {
            char *end;
            long ln = strtol(colon + 1, &end, 10), col = 0;
            if (*end == ':' && isdigit((unsigned char)end[1]))
                col = strtol(end + 1, &end, 10);
            if (ln > 0 && (*end == ':' || *end == ',' || *end == '\0')) {
                loc->file = (size_t)(p - line);
                loc->file_len = (size_t)(colon - p);
                loc->line = ln;
                loc->col = col;
                loc->kind = included ? LOC_NOTE : *end ? kind_of(end + 1) : LOC_INFO;
                return true;
            }
        }
        if (colon[1] != ' ')
            return false;
        p = colon + 2;
    }
    return false;
}

int build_make_dir(const char *line, const char **dir, size_t *len)
{
    const char *m = strstr(line, ": Entering directory ");
    int kind = 1;
    if (!m) {
        m = strstr(line, ": Leaving directory ");
        kind = -1;
    }
    if (!m || !strstr(line, "make"))
        return 0;
    const char *q = strchr(m + 2, ' ');
    q = q ? strchr(q + 1, ' ') : NULL; /* after "directory" */
    if (!q || (q[1] != '\'' && q[1] != '`'))
        return 0;
    const char *s = q + 2, *e = strrchr(s, '\'');
    if (!e || e < s)
        return 0;
    *dir = s;
    *len = (size_t)(e - s);
    return kind;
}

typedef struct {
    char *p;
    size_t n, cap;
    bool ok;
} Str;

static void put(Str *s, const char *t, size_t n)
{
    if (!s->ok)
        return;
    if (s->n + n + 1 > s->cap) {
        size_t cap = (s->n + n + 1) * 2;
        char *np = realloc(s->p, cap);
        if (!np) {
            s->ok = false;
            return;
        }
        s->p = np;
        s->cap = cap;
    }
    memcpy(s->p + s->n, t, n);
    s->n += n;
    s->p[s->n] = '\0';
}

static void put_value(Str *s, const char *v, size_t n, bool windows)
{
    bool quote = memchr(v, ' ', n) != NULL;
    if (quote)
        put(s, "\"", 1);
    for (size_t i = 0; i < n; i++) {
        char c = v[i];
        if (windows && c == '/')
            c = '\\';
        put(s, &c, 1);
    }
    if (quote)
        put(s, "\"", 1);
}

char *build_expand(const char *cmd, const char *file, bool windows, bool *needs_file)
{
    *needs_file = false;
    const char *base = file, *dot = NULL;
    for (const char *p = file; p && *p; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    for (const char *p = base; p && *p; p++)
        if (*p == '.')
            dot = p;
    if (dot == base)
        dot = NULL; /* ".bashrc" has no extension */

    Str s = { NULL, 0, 0, true };
    put(&s, "", 0);
    for (const char *p = cmd; *p;) {
        static const char *names[] = { "file", "name", "dir" };
        int which = -1;
        size_t nl = 0;
        if (*p == '$' && p[1] == '$') {
            put(&s, "$", 1);
            p += 2;
            continue;
        }
        if (*p == '$')
            for (int i = 0; i < 3; i++) {
                nl = strlen(names[i]);
                if (strncmp(p + 1, names[i], nl) == 0 && !isalnum((unsigned char)p[1 + nl]) && p[1 + nl] != '_') {
                    which = i;
                    break;
                }
            }
        if (which < 0) {
            put(&s, p, 1);
            p++;
            continue;
        }
        if (!file) {
            *needs_file = true;
            free(s.p);
            return NULL;
        }
        if (which == 0)
            put_value(&s, file, strlen(file), windows);
        else if (which == 1)
            put_value(&s, base, dot ? (size_t)(dot - base) : strlen(base), windows);
        else if (base == file)
            put_value(&s, ".", 1, windows);
        else
            put_value(&s, file, (size_t)(base - file - 1), windows);
        p += 1 + nl;
    }
    if (!s.ok) {
        free(s.p);
        return NULL;
    }
    return s.p;
}

char *build_clean_line(const char *s, size_t n)
{
    Str o = { NULL, 0, 0, true };
    put(&o, "", 0);
    int col = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0x1B) { /* ESC [ ... letter: a color or cursor code */
            if (i + 1 < n && s[i + 1] == '[') {
                i += 2;
                while (i < n && !isalpha((unsigned char)s[i]))
                    i++;
            }
            continue;
        }
        if (c == '\r')
            continue;
        if (c == '\t') {
            do
                put(&o, " ", 1);
            while (++col % 8);
            continue;
        }
        if (c < 0x20)
            continue;
        put(&o, (const char *)&s[i], 1);
        if ((c & 0xC0) != 0x80)
            col++;
    }
    if (!o.ok) {
        free(o.p);
        return NULL;
    }
    return o.p;
}
