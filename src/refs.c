/* refs.c - uses of a C name, edits at a list of places (see refs.h). */
#include "refs.h"

#include "syntax.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static bool word_char(char c)
{
    return c == '_' || isalnum((unsigned char)c) || (unsigned char)c >= 0x80;
}

bool refs_same_path(const char *a, const char *b)
{
    for (;; a++, b++) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
#ifdef _WIN32
        x = x == '\\' ? '/' : tolower(x);
        y = y == '\\' ? '/' : tolower(y);
#endif
        if (x != y)
            return false;
        if (!x)
            return true;
    }
}

bool refs_valid_name(const char *s)
{
    size_t n = strlen(s);
    if (n == 0 || n >= sizeof((RefTarget *)0)->name || isdigit((unsigned char)*s) || ckeyword(s, n) != KW_NONE)
        return false;
    for (size_t i = 0; i < n; i++)
        if (!word_char(s[i]))
            return false;
    return true;
}

size_t refs_to_lf(char *text, size_t len)
{
    size_t r = len >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0, w = 0;
    for (; r < len; r++)
        if (text[r] != '\r' || r + 1 >= len || text[r + 1] != '\n')
            text[w++] = text[r];
    return w;
}

char *refs_apply(const char *raw, size_t len, const size_t *offs, size_t n, size_t ndel,
                 const char *ins, size_t nins, size_t *out_len)
{
    char *out = malloc(len + n * nins + 1);
    if (!out)
        return NULL;
    size_t r = len >= 3 && memcmp(raw, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0, w = r, at = 0, k = 0;
    memcpy(out, raw, r);
    while (r < len) {
        bool cr = raw[r] == '\r' && r + 1 < len && raw[r + 1] == '\n';
        if (!cr && k < n && at == offs[k] && ndel <= len - r) { /* what is replaced has no line breaks */
            memcpy(out + w, ins, nins);
            w += nins;
            r += ndel;
            at += ndel;
            k++;
            continue;
        }
        at += !cr;
        out[w++] = raw[r++];
    }
    *out_len = w;
    return out;
}

uint64_t refs_hash(const char *text, size_t len)
{
    uint64_t h = 14695981039346656037u; /* FNV-1a */
    for (size_t i = 0; i < len; i++)
        h = (h ^ (unsigned char)text[i]) * 1099511628211u;
    return h ^ len;
}

/* ---- uses of a name ---- */

/* In a preprocessor line: is line[at] inside a string? */
static bool in_string(const char *line, size_t at)
{
    char q = 0;
    for (size_t i = 0; i < at; i++) {
        if (line[i] == '\\')
            i++;
        else if (q)
            q = line[i] == q ? 0 : q;
        else if (line[i] == '"' || line[i] == '\'')
            q = line[i];
    }
    return q != 0;
}

static bool is_include(const char *line, size_t len)
{
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t'))
        i++;
    if (i >= len || line[i++] != '#')
        return false;
    while (i < len && (line[i] == ' ' || line[i] == '\t'))
        i++;
    return len - i >= 7 && memcmp(line + i, "include", 7) == 0;
}

/* Does the text right before `at` end with . or -> ? */
static bool after_member_op(const char *text, size_t at)
{
    while (at > 0 && (text[at - 1] == ' ' || text[at - 1] == '\t'))
        at--;
    return at > 0 && (text[at - 1] == '.' || (at > 1 && text[at - 1] == '>' && text[at - 2] == '-'));
}

/* 1 = this is the target, 0 = can't tell, -1 = something else */
static int judge(const CSense *s, const char *path, const RefTarget *t, RefPathFn path_of, void *ctx, size_t at)
{
    CRef r = cs_resolve(s, at, at + t->n);
    switch (t->kind) {
    case CR_LOCAL:
        return r.kind == CR_LOCAL && r.off == t->off ? 1 : -1;
    case CR_FIELD: {
        if (r.kind == CR_MEMBER || (r.kind == CR_GLOBAL && !r.decl)) /* offsetof(T, name) */
            return 0;
        if (r.kind != CR_FIELD || r.off != t->off)
            return -1;
        const char *p = r.file == s->cur ? path : path_of(r.file, ctx);
        return p && refs_same_path(p, t->path) ? 1 : -1;
    }
    case CR_GLOBAL:
        if (r.kind == CR_TAG)
            return t->is_type ? 0 : -1;
        return r.kind != CR_GLOBAL ? -1 : r.is_private && !(t->path && refs_same_path(path, t->path)) ? -1 : 1;
    case CR_TAG:
        return r.kind == CR_TAG ? 1 : -1;
    default:
        return -1;
    }
}

void refs_find(const CSense *s, const char *path, const RefTarget *t, RefPathFn path_of,
               void (*fn)(size_t off, bool sure, void *ctx), void *ctx)
{
    const char *text = s->text;
    if (t->kind == CR_LOCAL && !refs_same_path(path, t->path))
        return;
    if (t->is_static && !refs_same_path(path, t->path))
        return;
    /* a local can't be used after the end of its function */
    size_t end = s->len;
    if (t->kind == CR_LOCAL && s->cur)
        for (int i = 0; i < s->cur->nbodies; i++)
            if (s->cur->bodies[i].close >= t->off) {
                end = s->cur->bodies[i].close;
                break;
            }

    uint8_t *roles = NULL;
    size_t cap = 0;
    SynState st = SYN_STATE_START;
    for (size_t ls = 0; ls < s->len && ls <= end;) {
        const char *nl = memchr(text + ls, '\n', s->len - ls);
        size_t len = nl ? (size_t)(nl - (text + ls)) : s->len - ls;
        if (len > cap) {
            uint8_t *nr = realloc(roles, len * 2);
            if (!nr)
                break;
            roles = nr;
            cap = len * 2;
        }
        const char *line = text + ls;
        st = syntax_line(LANG_C, line, (int)len, st, roles);
        for (size_t i = 0; i + t->n <= len; i++) {
            if (line[i] != t->name[0] || (i > 0 && word_char(line[i - 1])) || memcmp(line + i, t->name, t->n) != 0 ||
                (i + t->n < len && word_char(line[i + t->n])))
                continue;
            int j = -1;
            if (roles[i] == SYN_COMMENT)
                j = t->kind == CR_GLOBAL || t->kind == CR_TAG ? 0 : -1;
            else if (roles[i] == SYN_PREPROC) { /* the parser doesn't look at these lines */
                if (!is_include(line, len) && !in_string(line, i)) {
                    bool member = after_member_op(line, i);
                    j = t->kind == CR_GLOBAL ? (member ? -1 : 1) : t->kind == CR_FIELD && member ? 0 : t->kind == CR_TAG ? 0 : -1;
                }
            } else if (roles[i] != SYN_STRING)
                j = judge(s, path, t, path_of, ctx, ls + i);
            if (j >= 0)
                fn(ls + i, j == 1, ctx);
            i += t->n - 1;
        }
        ls += len + 1;
    }
    free(roles);
}
