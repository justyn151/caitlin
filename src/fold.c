/* fold.c - code folding (see fold.h). */
#include "fold.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

void folds_free(Folds *f)
{
    free(f->v);
    *f = (Folds){ 0 };
}

bool folds_copy(Folds *dst, const Folds *src)
{
    *dst = (Folds){ 0 };
    if (!src->n)
        return true;
    dst->v = malloc((size_t)src->n * sizeof *dst->v);
    if (!dst->v)
        return false;
    memcpy(dst->v, src->v, (size_t)src->n * sizeof *dst->v);
    dst->n = dst->cap = src->n;
    return true;
}

bool folds_add(Folds *f, size_t head, size_t end)
{
    if (end <= head)
        return false;
    int i = f->n;
    while (i > 0 && f->v[i - 1].head >= head)
        i--;
    if (i < f->n && f->v[i].head == head) {
        if (end > f->v[i].end)
            f->v[i].end = end;
        return true;
    }
    if (f->n == f->cap) {
        int cap = f->cap ? f->cap * 2 : 16;
        Fold *v = realloc(f->v, (size_t)cap * sizeof *v);
        if (!v)
            return false;
        f->v = v;
        f->cap = cap;
    }
    memmove(f->v + i + 1, f->v + i, (size_t)(f->n - i) * sizeof *f->v);
    f->v[i] = (Fold){ head, end };
    f->n++;
    return true;
}

void folds_remove(Folds *f, int i)
{
    memmove(f->v + i, f->v + i + 1, (size_t)(f->n - i - 1) * sizeof *f->v);
    f->n--;
}

/* ---- the view ---- */

size_t folds_hiding(const Folds *f, size_t line)
{
    for (int i = 0; i < f->n && f->v[i].head < line; i++)
        if (line <= f->v[i].end)
            return f->v[i].head;
    return SIZE_MAX;
}

int folds_at(const Folds *f, size_t line)
{
    for (int i = 0; i < f->n && f->v[i].head <= line; i++)
        if (f->v[i].head == line)
            return i;
    return -1;
}

size_t folds_move(const Folds *f, size_t line, long long by, size_t nlines)
{
    size_t last = nlines ? nlines - 1 : 0;
    if (!f->n) {
        if (by < 0)
            return line > (size_t)-by ? line - (size_t)-by : 0;
        return line < last && (size_t)by < last - line ? line + (size_t)by : last;
    }
    for (; by > 0; by--) {
        size_t next = line + 1;
        int i = folds_at(f, line);
        if (i >= 0)
            next = f->v[i].end + 1;
        if (next > last)
            break;
        line = next;
    }
    for (; by < 0 && line > 0; by++) {
        size_t h = folds_hiding(f, line - 1);
        line = h != SIZE_MAX ? h : line - 1;
    }
    return line;
}

size_t folds_rows(const Folds *f, size_t a, size_t b)
{
    if (b <= a)
        return 0;
    size_t n = b - a, from = a;
    for (int i = 0; i < f->n && f->v[i].head + 1 < b; i++) {
        size_t s = f->v[i].head + 1, e = f->v[i].end + 1; /* hidden: [s, e) */
        s = s < from ? from : s;
        e = e > b ? b : e;
        if (e > s) {
            n -= e - s;
            from = e;
        }
    }
    return n;
}

void folds_reveal(Folds *f, size_t line)
{
    for (int i = f->n; i-- > 0;)
        if (f->v[i].head < line && line <= f->v[i].end)
            folds_remove(f, i);
}

void folds_edit(Folds *f, size_t line, bool at_start, size_t removed, size_t added)
{
    if (removed == 0 && added == 0)
        return;
    size_t lo = at_start ? line : line + 1; /* the first line that isn't kept in place */
    for (int i = f->n; i-- > 0;) {
        Fold *v = &f->v[i];
        if (v->end < line)
            continue;
        if (v->head >= lo + removed) {
            v->head = v->head - removed + added;
            v->end = v->end - removed + added;
        } else if (v->head >= line || v->end < line + removed) {
            folds_remove(f, i);
        } else {
            v->end = v->end - removed + added;
            if (v->end <= v->head)
                folds_remove(f, i);
        }
    }
}

/* ---- what can be folded ---- */

typedef struct {
    size_t head;    /* the line the fold would start on */
    size_t line;    /* braces: the line with the { */
    int indent;     /* of that line; Markdown: the heading's level */
} Open;

typedef struct {
    Open *v;
    int n, cap;
} Stack;

static void push(Stack *s, Open o)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 32;
        Open *v = realloc(s->v, (size_t)cap * sizeof *v);
        if (!v)
            return;
        s->v = v;
        s->cap = cap;
    }
    s->v[s->n++] = o;
}

void fold_ranges(Lang lang, const char *text, size_t len, int tab_width, Folds *out)
{
    *out = (Folds){ 0 };
    bool braces = lang == LANG_C || lang == LANG_JSON, heads = lang == LANG_MARKDOWN || lang == LANG_INI;
    Stack st = { 0 };
    uint8_t *roles = NULL;
    size_t cap = 0;
    SynState syn = SYN_STATE_START;
    size_t last = SIZE_MAX;         /* the last line with text, SIZE_MAX = none yet */
    char last_code = 0;             /* and the last character of code in it */
    size_t com = SIZE_MAX, com_end = 0; /* a run of comment lines */
    size_t ls = 0;
    for (size_t li = 0;; li++) {
        const char *nl = ls < len ? memchr(text + ls, '\n', len - ls) : NULL;
        const char *line = text + ls;
        size_t n = nl ? (size_t)(nl - line) : len - ls;
        if (n + 1 > cap) {
            uint8_t *r = realloc(roles, (n + 1) * 2);
            if (!r)
                break;
            roles = r;
            cap = (n + 1) * 2;
        }
        SynState before = syn;
        if (lang)
            syn = syntax_line(lang, line, (int)n, syn, roles);
        else
            memset(roles, SYN_TEXT, n);

        size_t a = 0;
        int indent = 0;
        for (; a < n && (line[a] == ' ' || line[a] == '\t' || line[a] == '\r'); a++)
            indent = line[a] == '\t' ? indent + tab_width - indent % tab_width : indent + 1;
        bool blank = a == n;

        if (!blank && roles[a] == SYN_COMMENT) {
            if (com == SIZE_MAX)
                com = li;
            com_end = li;
        } else if (com != SIZE_MAX && !(blank && before)) {
            folds_add(out, com, com_end);
            com = SIZE_MAX;
        }

        if (!blank && braces) {
            bool first = true; /* only spaces before this */
            char code = 0;
            for (size_t i = a; i < n; i++) {
                if (line[i] == ' ' || line[i] == '\t' || line[i] == '\r' || roles[i] == SYN_COMMENT)
                    continue;
                code = line[i];
                bool is_code = roles[i] == SYN_TEXT;
                if (is_code && (code == '{' || (lang == LANG_JSON && code == '['))) {
                    /* { on a line of its own belongs to the line before: "int main(void)" */
                    bool own = first && lang == LANG_C && last != SIZE_MAX && last_code && !strchr(";{},:", last_code);
                    push(&st, (Open){ own ? last : li, li, indent });
                } else if (is_code && (code == '}' || (lang == LANG_JSON && code == ']')) && st.n) {
                    if (first && st.v[st.n - 1].indent != indent) { /* #if and #else both had a { */
                        int k = st.n - 1;
                        while (k >= 0 && st.v[k].indent != indent)
                            k--;
                        if (k >= 0)
                            st.n = k + 1;
                    }
                    Open o = st.v[--st.n];
                    size_t rest = i + 1;
                    while (rest < n && strchr(" \t\r;,", line[rest]) && line[rest])
                        rest++;
                    if (li > o.line)
                        folds_add(out, o.head, o.head < o.line && rest >= n ? li : li - 1);
                }
                first = false;
            }
            last_code = roles[a] == SYN_PREPROC ? ';' : code ? code : last_code;
            if (code)
                last = li;
        } else if (!blank && heads) {
            int level = 0;
            if (lang == LANG_INI && line[a] == '[')
                level = 1;
            else if (lang == LANG_MARKDOWN && line[a] == '#' && roles[a] == SYN_KEYWORD)
                while (a + (size_t)level < n && line[a + (size_t)level] == '#')
                    level++;
            if (level) {
                while (st.n && st.v[st.n - 1].indent >= level)
                    folds_add(out, st.v[--st.n].head, last);
                push(&st, (Open){ li, li, level });
            }
            last = li;
        } else if (!blank) {
            if (!before || lang == LANG_MAKE) /* not inside a string that goes over lines */
                while (st.n && st.v[st.n - 1].indent >= indent)
                    folds_add(out, st.v[--st.n].head, last);
            if (!before || lang == LANG_MAKE)
                push(&st, (Open){ li, li, indent });
            last = li;
        }

        if (!nl)
            break;
        ls += n + 1;
    }
    if (com != SIZE_MAX)
        folds_add(out, com, com_end);
    while (!braces && st.n)
        folds_add(out, st.v[--st.n].head, last);
    free(st.v);
    free(roles);
}
