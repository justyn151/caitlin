/* diag.c - compiler messages by line (see diag.h). */
#include "diag.h"
#include "build.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_clear(DiagList *l)
{
    for (int i = 0; i < l->n; i++)
        free(l->v[i].msg);
    free(l->v);
    memset(l, 0, sizeof *l);
}

void diag_add(DiagList *l, size_t line, long col, int kind, const char *msg)
{
    int i = l->n;
    while (i > 0 && l->v[i - 1].line >= line)
        i--;
    bool same = i < l->n && l->v[i].line == line;
    if (same && l->v[i].kind >= kind)
        return;
    size_t n = strlen(msg) + 1;
    char *copy = malloc(n);
    if (!copy)
        return;
    memcpy(copy, msg, n);
    if (same) {
        free(l->v[i].msg);
    } else {
        if (l->n == l->cap) {
            int cap = l->cap ? l->cap * 2 : 16;
            Diag *v = realloc(l->v, (size_t)cap * sizeof *v);
            if (!v) {
                free(copy);
                return;
            }
            l->v = v;
            l->cap = cap;
        }
        memmove(&l->v[i + 1], &l->v[i], (size_t)(l->n - i) * sizeof *l->v);
        l->n++;
    }
    l->v[i] = (Diag){ line, col, kind, copy };
}

const Diag *diag_at(const DiagList *l, size_t line)
{
    int lo = 0, hi = l->n;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (l->v[mid].line < line)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < l->n && l->v[lo].line == line ? &l->v[lo] : NULL;
}

void diag_edit(DiagList *l, size_t line, size_t removed, size_t added)
{
    if (removed == added)
        return;
    int w = 0;
    for (int i = 0; i < l->n; i++) {
        Diag d = l->v[i];
        if (d.line > line && d.line <= line + removed) { /* its line was joined or deleted */
            free(d.msg);
            continue;
        }
        if (d.line > line)
            d.line = d.line - removed + added;
        l->v[w++] = d;
    }
    l->n = w;
}

static const char *skip_prefix(const char *s, const char *prefix)
{
    size_t n = strlen(prefix);
    return strncmp(s, prefix, n) == 0 ? s + n : s;
}

void diag_message(const char *text, char *buf, size_t cap)
{
    BuildLoc loc;
    const char *p = text;
    if (build_parse(text, &loc)) {
        p = text + loc.file + loc.file_len;
        while (*p == ':' || isdigit((unsigned char)*p))
            p++;
        while (*p == ' ')
            p++;
    }
    p = skip_prefix(p, "fatal ");
    p = skip_prefix(p, "error: ");
    p = skip_prefix(p, "warning: ");
    snprintf(buf, cap, "%s", p);
    size_t n = strlen(buf);
    char *flag = strstr(buf, " [-W");
    if (flag && n > 0 && buf[n - 1] == ']')
        *flag = '\0';
}

/* Is name[0..n) the file `base`, in any folder? */
static bool is_base(const char *name, size_t n, const char *base)
{
    size_t bn = strlen(base);
    if (n < bn || memcmp(name + n - bn, base, bn) != 0)
        return false;
    return n == bn || name[n - bn - 1] == '/' || name[n - bn - 1] == '\\';
}

/* "SyntaxError: invalid syntax", the last line of a Python traceback */
static bool python_error(const char *s)
{
    const char *p = s;
    while (isalpha((unsigned char)*p))
        p++;
    return p - s > 5 && strncmp(p - 5, "Error", 5) == 0 && p[0] == ':' && p[1] == ' ';
}

void diag_parse(DiagList *l, const char *out, size_t len, const char *base, char *missing, size_t cap)
{
    long included = 0, traced = 0; /* lines of the file: an #include, a traceback frame */
    char msg[400];
    missing[0] = '\0';
    for (size_t i = 0; i < len;) {
        const char *nl = memchr(out + i, '\n', len - i);
        size_t n = nl ? (size_t)(nl - out) - i : len - i;
        char *s = build_clean_line(out + i, n);
        i += n + 1;
        if (!s)
            return;
        BuildLoc loc;
        if (build_parse(s, &loc)) {
            bool ours = is_base(s + loc.file, loc.file_len, base);
            if (loc.file >= 5 && strncmp(s + loc.file - 5, "from ", 5) == 0) {
                if (ours)
                    included = loc.line;
            } else if (loc.kind == LOC_ERROR || loc.kind == LOC_WARNING) {
                diag_message(s, msg, sizeof msg);
                char *no = strstr(msg, ": No such file");
                if (!no)
                    no = strstr(msg, "' file not found"); /* clang: 'x.h' file not found */
                if (strstr(s, "fatal error: ") && no && !missing[0]) {
                    const char *name = msg[0] == '\'' ? msg + 1 : msg;
                    snprintf(missing, cap, "%.*s", (int)(no - name), name);
                }
                if (ours) {
                    diag_add(l, (size_t)loc.line - 1, loc.col, loc.kind, msg);
                } else if (loc.kind == LOC_ERROR && included > 0) {
                    const char *f = s + loc.file, *e = f + loc.file_len, *b = e;
                    while (b > f && b[-1] != '/' && b[-1] != '\\')
                        b--;
                    char in[500];
                    snprintf(in, sizeof in, "%.*s:%ld: %s", (int)(e - b), b, loc.line, msg);
                    diag_add(l, (size_t)included - 1, 0, LOC_ERROR, in);
                }
            } else if (ours && loc.kind == LOC_INFO) {
                traced = loc.line;
            }
        } else if (traced > 0 && python_error(s)) {
            diag_add(l, (size_t)traced - 1, 0, LOC_ERROR, s);
            traced = 0;
        }
        free(s);
    }
}
