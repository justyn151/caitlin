/* cparse.c - a small C parser for code completion (see cparse.h). */
#include "cparse.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- memory: every string and final array of a file lives in its arena ---- */

struct CArena {
    struct CArena *next;
    size_t used, cap;
    _Alignas(8) char data[];
};

static void *arena_alloc(CFile *f, size_t n)
{
    n = (n + 7) & ~(size_t)7;
    if (!f->arena || f->arena->used + n > f->arena->cap) {
        size_t cap = n > 32768 ? n : 32768;
        CArena *a = malloc(sizeof *a + cap);
        if (!a)
            return NULL;
        a->next = f->arena;
        a->used = 0;
        a->cap = cap;
        f->arena = a;
    }
    void *p = f->arena->data + f->arena->used;
    f->arena->used += n;
    return p;
}

static char *arena_str(CFile *f, const char *s, size_t n)
{
    char *p = arena_alloc(f, n + 1);
    if (p) {
        memcpy(p, s, n);
        p[n] = '\0';
    }
    return p;
}

/* ---- keywords ---- */

static const struct {
    const char *w;
    int k;
} g_kw[] = {
    {"void", KW_TYPE}, {"char", KW_TYPE}, {"short", KW_TYPE}, {"int", KW_TYPE},
    {"long", KW_TYPE}, {"float", KW_TYPE}, {"double", KW_TYPE}, {"signed", KW_TYPE},
    {"unsigned", KW_TYPE}, {"_Bool", KW_TYPE}, {"bool", KW_TYPE}, {"_Complex", KW_TYPE},
    {"const", KW_QUAL}, {"volatile", KW_QUAL}, {"restrict", KW_QUAL}, {"_Atomic", KW_QUAL},
    {"static", KW_STORAGE}, {"extern", KW_STORAGE}, {"inline", KW_STORAGE},
    {"register", KW_STORAGE}, {"auto", KW_STORAGE}, {"typedef", KW_STORAGE},
    {"_Thread_local", KW_STORAGE}, {"thread_local", KW_STORAGE}, {"_Noreturn", KW_STORAGE},
    {"noreturn", KW_STORAGE}, {"constexpr", KW_STORAGE},
    {"struct", KW_AGG}, {"union", KW_AGG}, {"enum", KW_AGG},
    {"return", KW_STMT}, {"if", KW_STMT}, {"else", KW_STMT}, {"while", KW_STMT},
    {"for", KW_STMT}, {"do", KW_STMT}, {"switch", KW_STMT}, {"case", KW_STMT},
    {"default", KW_STMT}, {"goto", KW_STMT}, {"break", KW_STMT}, {"continue", KW_STMT},
    {"sizeof", KW_STMT}, {"_Alignof", KW_STMT}, {"alignof", KW_STMT}, {"_Generic", KW_STMT},
    {"_Static_assert", KW_STMT}, {"static_assert", KW_STMT}, {"typeof", KW_STMT},
    {"true", KW_STMT}, {"false", KW_STMT}, {"nullptr", KW_STMT},
};

int ckeyword(const char *s, size_t n)
{
    if (n < 2 || n > 14)
        return KW_NONE;
    for (size_t i = 0; i < sizeof g_kw / sizeof g_kw[0]; i++)
        if (strlen(g_kw[i].w) == n && memcmp(g_kw[i].w, s, n) == 0)
            return g_kw[i].k;
    return KW_NONE;
}

/* ---- the parser state ---- */

struct PDef {               /* a #define or #undef seen so far, for #if */
    uint32_t off, len;
    bool undef, known;
    long long value;
};

typedef struct {
    const char *src;
    size_t len;
    CTok *t;
    int n, cap;
    int i;
    CFile *f;
    bool oom;
    struct PDef *defs;
    int ndefs, defs_cap;
} P;

enum { CTX_TOP, CTX_FIELD, CTX_LOCAL, CTX_PARAM };

static bool is_p(const CTok *t, int c)
{
    return t->kind == CT_PUNCT && t->punct == c;
}

static bool is_w(const P *p, const CTok *t, const char *w)
{
    size_t n = strlen(w);
    return t->kind == CT_IDENT && t->len == n && memcmp(p->src + t->off, w, n) == 0;
}

static int kw_of(const P *p, const CTok *t)
{
    return t->kind == CT_IDENT ? ckeyword(p->src + t->off, t->len) : KW_NONE;
}

/* An identifier that names something (not a keyword). */
static bool is_name(const P *p, const CTok *t)
{
    return t->kind == CT_IDENT && kw_of(p, t) == KW_NONE;
}

static bool all_caps(const P *p, const CTok *t)
{
    bool letter = false;
    for (uint32_t i = 0; i < t->len; i++) {
        char c = p->src[t->off + i];
        if (islower((unsigned char)c))
            return false;
        letter |= isupper((unsigned char)c) != 0;
    }
    return letter;
}

/* ---- tokenizer ---- */

static bool push_tok(P *p, int kind, int punct, size_t off, size_t len)
{
    if (p->n == p->cap) {
        int nc = p->cap ? p->cap * 2 : 1024;
        CTok *t = realloc(p->t, (size_t)nc * sizeof *t);
        if (!t) {
            p->oom = true;
            return false;
        }
        p->t = t;
        p->cap = nc;
    }
    p->t[p->n++] = (CTok){ (uint8_t)kind, punct, (uint32_t)off, (uint32_t)len, 0 };
    return true;
}

static bool ident_char(unsigned char c)
{
    return isalnum(c) || c == '_' || c >= 0x80;
}

static size_t skip_spaces(const char *s, size_t i, size_t end)
{
    while (i < end && (s[i] == ' ' || s[i] == '\t'))
        i++;
    return i;
}

/* Copies text[a, b) into buf with comments dropped and whitespace collapsed. */
static size_t squeeze(const char *s, size_t a, size_t b, char *buf, size_t cap)
{
    size_t n = 0;
    bool space = false;
    for (size_t i = a; i < b && n + 1 < cap; i++) {
        char c = s[i];
        if (c == '/' && i + 1 < b && s[i + 1] == '/')
            break;
        if (c == '/' && i + 1 < b && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < b && !(s[i] == '*' && s[i + 1] == '/'))
                i++;
            i++;
            space = true;
            continue;
        }
        if (c == '\\' || c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            space = true;
            continue;
        }
        if (space && n > 0)
            buf[n++] = ' ';
        space = false;
        if (n + 1 < cap)
            buf[n++] = c;
    }
    buf[n] = '\0';
    return n;
}

static CDecl *new_decl(P *p);

/* #define: records the macro. [a, b) is the text after "define". */
static void directive_define(P *p, size_t a, size_t b)
{
    const char *s = p->src;
    a = skip_spaces(s, a, b);
    size_t n0 = a;
    while (a < b && ident_char((unsigned char)s[a]))
        a++;
    if (a == n0)
        return;
    CDecl *d = new_decl(p);
    if (!d)
        return;
    d->kind = CK_MACRO;
    d->name = arena_str(p->f, s + n0, a - n0);
    d->off = n0;
    char buf[160];
    if (a < b && s[a] == '(') { /* function-like */
        size_t pe = a;
        while (pe < b && s[pe] != ')')
            pe++;
        CDecl params[32];
        int np = 0;
        for (size_t i = a + 1; i < pe && np < 32;) {
            i = skip_spaces(s, i, pe);
            size_t st = i;
            while (i < pe && s[i] != ',')
                i++;
            size_t en = i;
            while (en > st && (s[en - 1] == ' ' || s[en - 1] == '\t'))
                en--;
            if (en > st) {
                memset(&params[np], 0, sizeof params[np]);
                params[np].kind = CK_PARAM;
                params[np].text = arena_str(p->f, s + st, en - st);
                bool dots = en - st == 3 && memcmp(s + st, "...", 3) == 0;
                params[np].name = dots ? NULL : params[np].text;
                np++;
            }
            i++;
        }
        d = &p->f->decls[p->f->ndecls - 1]; /* new_decl may not move it, but be safe */
        d->is_func = true;
        d->nparams = np;
        d->params = np ? arena_alloc(p->f, (size_t)np * sizeof *d->params) : NULL;
        if (np && d->params)
            memcpy(d->params, params, (size_t)np * sizeof *params);
        else
            d->nparams = 0;
        squeeze(s, a, pe + 1 < b ? pe + 1 : b, buf, sizeof buf);
        char text[200];
        size_t tl = (size_t)snprintf(text, sizeof text, "#define %s%s", d->name, buf);
        d->text = arena_str(p->f, text, tl < sizeof text ? tl : sizeof text - 1);
        size_t bl = squeeze(s, pe + 1 < b ? pe + 1 : b, b, buf, 61);
        d->type_text = arena_str(p->f, buf, bl);
    } else {
        size_t bl = squeeze(s, a, b, buf, 61);
        d->type_text = arena_str(p->f, buf, bl);
        char text[200];
        size_t tl = (size_t)snprintf(text, sizeof text, "#define %s %s", d->name, buf);
        d->text = arena_str(p->f, text, tl < sizeof text ? tl : sizeof text - 1);
    }
}

static void directive_include(P *p, size_t a, size_t b)
{
    const char *s = p->src;
    a = skip_spaces(s, a, b);
    if (a >= b || (s[a] != '"' && s[a] != '<'))
        return;
    char close = s[a] == '"' ? '"' : '>';
    size_t e = a + 1;
    while (e < b && s[e] != close)
        e++;
    if (e >= b || e == a + 1)
        return;
    CFile *f = p->f;
    if (f->nincs == f->incs_cap) {
        int nc = f->incs_cap ? f->incs_cap * 2 : 16;
        CInclude *v = realloc(f->incs, (size_t)nc * sizeof *v);
        if (!v)
            return;
        f->incs = v;
        f->incs_cap = nc;
    }
    f->incs[f->nincs].path = arena_str(f, s + a + 1, e - a - 1);
    f->incs[f->nincs].angle = close == '>';
    if (f->incs[f->nincs].path)
        f->nincs++;
}

/* ---- #if conditions ----
 *
 * Conditions are evaluated with three-valued logic: true, false or unknown.
 * Known: the platform cedit runs on (_WIN32 on Windows, __linux__ on Linux...),
 * macros that a normal C build never defines (C++, analyzers, doc generators;
 * SDL hides `#define SDL_malloc malloc` under __clang_analyzer__), and macros
 * #defined earlier in the same file. Of a chain whose conditions are unknown,
 * the first branch is read. */

typedef struct {
    const char *name;
    long long value;
} Predef;

static const Predef g_predef[] = {
    {"__STDC__", 1}, {"__STDC_VERSION__", 201710}, {"__STDC_HOSTED__", 1}, {"__GNUC__", 13},
#if defined(_WIN32)
    {"_WIN32", 1}, {"_WIN64", 1}, {"WIN32", 1}, {"__WIN32__", 1},
#elif defined(__APPLE__)
    {"__APPLE__", 1}, {"__MACH__", 1},
#else
    {"__linux__", 1}, {"__linux", 1}, {"linux", 1}, {"__unix__", 1}, {"__unix", 1}, {"unix", 1},
    {"__gnu_linux__", 1},
#endif
};

static const char *const g_undefined[] = {
    "__cplusplus", "__clang_analyzer__", "__OBJC__", "__INTELLISENSE__", "__DOXYGEN__",
    "DOXYGEN", "DOXYGEN_SHOULD_IGNORE_THIS", "SDL_WIKI_DOCUMENTATION_SECTION", "_MSC_VER",
    "__ANDROID__", "__EMSCRIPTEN__", "__CYGWIN__", "__HAIKU__", "__FreeBSD__", "__OpenBSD__",
    "__NetBSD__",
#if defined(_WIN32)
    "__linux__", "__linux", "linux", "__unix__", "__unix", "unix", "__APPLE__", "__MACH__",
#elif defined(__APPLE__)
    "_WIN32", "_WIN64", "WIN32", "__WIN32__", "__linux__", "__linux", "linux", "__MINGW32__", "__MINGW64__",
#else
    "_WIN32", "_WIN64", "WIN32", "__WIN32__", "__APPLE__", "__MACH__", "__MINGW32__", "__MINGW64__",
#endif
};

typedef struct {
    bool known;
    long long v;
} XV;

static const XV X_UNKNOWN = { false, 0 };

static XV xk(long long v)
{
    return (XV){ true, v };
}

typedef struct {
    const P *p;
    const char *s;
    size_t i, e;
} X;

static bool name_eq(const char *a, size_t n, const char *b)
{
    return strlen(b) == n && memcmp(a, b, n) == 0;
}

/* Is the macro defined? 1, 0, or -1 when that isn't known. *value: its value if it is a number. */
static int macro_state(const P *p, const char *s, size_t n, XV *value)
{
    *value = X_UNKNOWN;
    for (int i = p->ndefs - 1; i >= 0; i--) /* the latest #define / #undef */
        if (p->defs[i].len == n && memcmp(p->src + p->defs[i].off, s, n) == 0) {
            if (p->defs[i].undef)
                return 0;
            if (p->defs[i].known)
                *value = xk(p->defs[i].value);
            return 1;
        }
    for (size_t i = 0; i < sizeof g_predef / sizeof g_predef[0]; i++)
        if (name_eq(s, n, g_predef[i].name)) {
            *value = xk(g_predef[i].value);
            return 1;
        }
    for (size_t i = 0; i < sizeof g_undefined / sizeof g_undefined[0]; i++)
        if (name_eq(s, n, g_undefined[i]))
            return 0;
    return -1;
}

static void x_space(X *x)
{
    for (;;) {
        while (x->i < x->e && (x->s[x->i] == ' ' || x->s[x->i] == '\t' || x->s[x->i] == '\\' ||
                               x->s[x->i] == '\r' || x->s[x->i] == '\n'))
            x->i++;
        if (x->i + 1 < x->e && x->s[x->i] == '/' && x->s[x->i + 1] == '*') {
            x->i += 2;
            while (x->i + 1 < x->e && !(x->s[x->i] == '*' && x->s[x->i + 1] == '/'))
                x->i++;
            x->i += 2;
            continue;
        }
        if (x->i + 1 < x->e && x->s[x->i] == '/' && x->s[x->i + 1] == '/')
            x->i = x->e;
        return;
    }
}

static bool x_eat(X *x, const char *op)
{
    x_space(x);
    size_t n = strlen(op);
    if (x->i + n <= x->e && memcmp(x->s + x->i, op, n) == 0) {
        x->i += n;
        return true;
    }
    return false;
}

static size_t x_ident(X *x)
{
    x_space(x);
    size_t st = x->i;
    if (x->i < x->e && (isalpha((unsigned char)x->s[x->i]) || x->s[x->i] == '_'))
        while (x->i < x->e && ident_char((unsigned char)x->s[x->i]))
            x->i++;
    return x->i - st;
}

static XV x_or(X *x);

static XV x_unary(X *x)
{
    x_space(x);
    if (x->i >= x->e)
        return X_UNKNOWN;
    char c = x->s[x->i];
    if (c == '!' && !(x->i + 1 < x->e && x->s[x->i + 1] == '=')) {
        x->i++;
        XV v = x_unary(x);
        return v.known ? xk(!v.v) : v;
    }
    if (c == '-' || c == '+') {
        x->i++;
        XV v = x_unary(x);
        return v.known ? xk(c == '-' ? -v.v : v.v) : v;
    }
    if (c == '(') {
        x->i++;
        XV v = x_or(x);
        return x_eat(x, ")") ? v : X_UNKNOWN;
    }
    if (isdigit((unsigned char)c)) {
        char *end;
        long long v = strtoll(x->s + x->i, &end, 0);
        x->i = (size_t)(end - x->s);
        while (x->i < x->e && isalpha((unsigned char)x->s[x->i])) /* 1L, 2u */
            x->i++;
        return xk(v);
    }
    size_t st = x->i, n = x_ident(x);
    if (n == 0) {
        x->i = x->e; /* something this evaluator doesn't know */
        return X_UNKNOWN;
    }
    XV value;
    if (name_eq(x->s + st, n, "defined")) {
        bool paren = x_eat(x, "(");
        size_t ns = (x_space(x), x->i), nn = x_ident(x);
        if (paren && !x_eat(x, ")"))
            return X_UNKNOWN;
        int st2 = macro_state(x->p, x->s + ns, nn, &value);
        return st2 < 0 ? X_UNKNOWN : xk(st2);
    }
    x_space(x);
    if (x->i < x->e && x->s[x->i] == '(') { /* a function-like macro: unknown */
        int depth = 0;
        for (; x->i < x->e; x->i++) {
            if (x->s[x->i] == '(')
                depth++;
            else if (x->s[x->i] == ')' && --depth == 0) {
                x->i++;
                break;
            }
        }
        return X_UNKNOWN;
    }
    int state = macro_state(x->p, x->s + st, n, &value);
    return state == 0 ? xk(0) : value; /* an undefined name is 0 in #if */
}

static XV x_mul(X *x)
{
    XV a = x_unary(x);
    for (;;) {
        char op = (x_space(x), x->i < x->e ? x->s[x->i] : 0);
        if (op != '*' && op != '/' && op != '%')
            return a;
        x->i++;
        XV b = x_unary(x);
        if (!a.known || !b.known || (op != '*' && b.v == 0))
            a = X_UNKNOWN;
        else
            a = xk(op == '*' ? a.v * b.v : op == '/' ? a.v / b.v : a.v % b.v);
    }
}

static XV x_add(X *x)
{
    XV a = x_mul(x);
    for (;;) {
        char op = (x_space(x), x->i < x->e ? x->s[x->i] : 0);
        if ((op != '+' && op != '-') || (x->i + 1 < x->e && x->s[x->i + 1] == op))
            return a;
        x->i++;
        XV b = x_mul(x);
        a = a.known && b.known ? xk(op == '+' ? a.v + b.v : a.v - b.v) : X_UNKNOWN;
    }
}

static XV x_rel(X *x)
{
    XV a = x_add(x);
    for (;;) {
        int op;
        if (x_eat(x, "<="))
            op = 1;
        else if (x_eat(x, ">="))
            op = 2;
        else if (x_eat(x, "=="))
            op = 5;
        else if (x_eat(x, "!="))
            op = 6;
        else if (x->i < x->e && x->s[x->i] == '<' && !(x->i + 1 < x->e && x->s[x->i + 1] == '<'))
            op = 3, x->i++;
        else if (x->i < x->e && x->s[x->i] == '>' && !(x->i + 1 < x->e && x->s[x->i + 1] == '>'))
            op = 4, x->i++;
        else
            return a;
        XV b = x_add(x);
        if (!a.known || !b.known)
            a = X_UNKNOWN;
        else
            a = xk(op == 1 ? a.v <= b.v : op == 2 ? a.v >= b.v : op == 3 ? a.v < b.v
                 : op == 4 ? a.v > b.v : op == 5 ? a.v == b.v : a.v != b.v);
    }
}

static XV x_and(X *x)
{
    XV a = x_rel(x);
    while (x_eat(x, "&&")) {
        XV b = x_rel(x);
        if ((a.known && !a.v) || (b.known && !b.v))
            a = xk(0);
        else if (a.known && b.known)
            a = xk(1);
        else
            a = X_UNKNOWN;
    }
    return a;
}

static XV x_or(X *x)
{
    XV a = x_and(x);
    while (x_eat(x, "||")) {
        XV b = x_and(x);
        if ((a.known && a.v) || (b.known && b.v))
            a = xk(1);
        else if (a.known && b.known)
            a = xk(0);
        else
            a = X_UNKNOWN;
    }
    return a;
}

/* Should the branch under this condition be read? kind: 0 #if/#elif, 1 #ifdef, 2 #ifndef */
static bool cond_true(const P *p, size_t a, size_t b, int kind)
{
    X x = { p, p->src, a, b };
    XV v;
    if (kind) {
        size_t st = (x_space(&x), x.i), n = x_ident(&x);
        int state = macro_state(p, p->src + st, n, &v);
        v = state < 0 ? X_UNKNOWN : xk(kind == 1 ? state : !state);
    } else {
        v = x_or(&x);
        x_space(&x);
        if (x.i < x.e)
            v = X_UNKNOWN; /* something left over: don't trust it */
    }
    return !v.known || v.v != 0;
}

/* Remembers a #define (with its value, if it is a number) or #undef for later #ifs. */
static void note_define(P *p, size_t a, size_t b, bool undef)
{
    const char *s = p->src;
    a = skip_spaces(s, a, b);
    size_t n0 = a;
    while (a < b && ident_char((unsigned char)s[a]))
        a++;
    if (a == n0)
        return;
    if (p->ndefs == p->defs_cap) {
        int nc = p->defs_cap ? p->defs_cap * 2 : 64;
        void *v = realloc(p->defs, (size_t)nc * sizeof *p->defs);
        if (!v)
            return;
        p->defs = v;
        p->defs_cap = nc;
    }
    struct PDef *d = &p->defs[p->ndefs++];
    memset(d, 0, sizeof *d);
    d->off = (uint32_t)n0;
    d->len = (uint32_t)(a - n0);
    d->undef = undef;
    if (!undef && a < b && s[a] != '(') { /* object-like: a plain number? */
        X x = { p, s, a, b };
        XV v = x_or(&x);
        x_space(&x);
        if (v.known && x.i >= x.e) {
            d->known = true;
            d->value = v.v;
        }
    }
}

typedef struct {
    bool on, taken, parent;
} Cond;

/* Tokenizes text[from, to). record: collect macros and includes into p->f. */
static void tokenize(P *p, size_t from, size_t to, bool record)
{
    const char *s = p->src;
    Cond cs[64];
    int nc = 0, extra = 0; /* extra: nesting beyond cs */
    bool on = true;
    bool line_start = from == 0 || s[from - 1] == '\n';
    size_t i = from;
    while (i < to && !p->oom) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\n') {
            line_start = true;
            i++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            i++;
            continue;
        }
        if (c == '\\' && i + 1 < to && (s[i + 1] == '\n' || s[i + 1] == '\r')) {
            i += 2;
            continue;
        }
        if (c == '/' && i + 1 < to && s[i + 1] == '/') {
            while (i < to && s[i] != '\n')
                i++;
            continue;
        }
        if (c == '/' && i + 1 < to && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < to && !(s[i] == '*' && s[i + 1] == '/'))
                i++;
            i += 2;
            continue;
        }
        if (c == '#' && line_start) {
            /* the logical line: continuations, comments that run past the line end */
            size_t a = i + 1, e = a;
            while (e < to && s[e] != '\n') {
                if (s[e] == '\\' && e + 1 < to && (s[e + 1] == '\n' || s[e + 1] == '\r')) {
                    e += s[e + 1] == '\r' && e + 2 < to && s[e + 2] == '\n' ? 3 : 2;
                    continue;
                }
                if (s[e] == '/' && e + 1 < to && s[e + 1] == '*') {
                    e += 2;
                    while (e + 1 < to && !(s[e] == '*' && s[e + 1] == '/'))
                        e++;
                    e += 2;
                    continue;
                }
                if (s[e] == '/' && e + 1 < to && s[e + 1] == '/') {
                    while (e < to && s[e] != '\n')
                        e++;
                    break;
                }
                e++;
            }
            if (e > to)
                e = to;
            a = skip_spaces(s, a, e);
            size_t w0 = a;
            while (a < e && isalpha((unsigned char)s[a]))
                a++;
            size_t wl = a - w0;
            const char *w = s + w0;
#define DIRECTIVE(name) (wl == sizeof name - 1 && memcmp(w, name, wl) == 0)
            if (DIRECTIVE("if") || DIRECTIVE("ifdef") || DIRECTIVE("ifndef")) {
                bool cond = !on || cond_true(p, a, e, DIRECTIVE("ifdef") ? 1 : DIRECTIVE("ifndef") ? 2 : 0);
                if (nc < 64) {
                    cs[nc] = (Cond){ on && cond, cond, on };
                    on = cs[nc++].on;
                } else
                    extra++;
            } else if (DIRECTIVE("elif") || DIRECTIVE("elifdef") || DIRECTIVE("elifndef")) {
                if (nc > 0 && !extra) {
                    Cond *t = &cs[nc - 1];
                    if (t->taken)
                        t->on = false;
                    else {
                        bool cond = !t->parent ||
                                    cond_true(p, a, e, DIRECTIVE("elifdef") ? 1 : DIRECTIVE("elifndef") ? 2 : 0);
                        t->on = t->parent && cond;
                        t->taken = cond;
                    }
                    on = t->on;
                }
            } else if (DIRECTIVE("else")) {
                if (nc > 0 && !extra) {
                    Cond *t = &cs[nc - 1];
                    t->on = t->parent && !t->taken;
                    t->taken = true;
                    on = t->on;
                }
            } else if (DIRECTIVE("endif")) {
                if (extra)
                    extra--;
                else if (nc > 0) {
                    nc--;
                    on = nc ? cs[nc - 1].on : true;
                }
            } else if (on) {
                if (DIRECTIVE("define") || DIRECTIVE("undef"))
                    note_define(p, a, e, DIRECTIVE("undef"));
                if (record && p->f) {
                    if (DIRECTIVE("define"))
                        directive_define(p, a, e);
                    else if (DIRECTIVE("include") || DIRECTIVE("import"))
                        directive_include(p, a, e);
                }
            }
#undef DIRECTIVE
            i = e;
            continue;
        }
        line_start = false;
        size_t st = i;
        if (isalpha(c) || c == '_' || c >= 0x80) {
            while (i < to && ident_char((unsigned char)s[i]))
                i++;
            if (on)
                push_tok(p, CT_IDENT, 0, st, i - st);
        } else if (isdigit(c) || (c == '.' && i + 1 < to && isdigit((unsigned char)s[i + 1]))) {
            while (i < to && (ident_char((unsigned char)s[i]) || s[i] == '.' ||
                              ((s[i] == '+' || s[i] == '-') && (s[i - 1] == 'e' || s[i - 1] == 'E' ||
                                                                s[i - 1] == 'p' || s[i - 1] == 'P'))))
                i++;
            if (on)
                push_tok(p, CT_NUM, 0, st, i - st);
        } else if (c == '"' || c == '\'') {
            i++;
            while (i < to && s[i] != (char)c && s[i] != '\n') {
                if (s[i] == '\\' && i + 1 < to)
                    i++;
                i++;
            }
            if (i < to && s[i] == (char)c)
                i++;
            if (on)
                push_tok(p, c == '"' ? CT_STR : CT_CHAR, 0, st, i - st);
        } else if (c == '-' && i + 1 < to && s[i + 1] == '>') {
            i += 2;
            if (on)
                push_tok(p, CT_PUNCT, CP_ARROW, st, 2);
        } else if (c == '.' && i + 2 < to && s[i + 1] == '.' && s[i + 2] == '.') {
            i += 3;
            if (on)
                push_tok(p, CT_PUNCT, CP_ELLIPSIS, st, 3);
        } else {
            i++;
            if (on)
                push_tok(p, CT_PUNCT, c, st, 1);
        }
    }
}

int ctokenize(const char *text, size_t from, size_t to, CTok **out)
{
    P p = { .src = text, .len = to };
    tokenize(&p, from, to, false);
    free(p.defs);
    if (p.oom) {
        free(p.t);
        *out = NULL;
        return -1;
    }
    *out = p.t;
    return p.n;
}

/* ---- token lists ---- */

typedef struct {
    CTok *v;
    int n, cap;
} TV;

static bool tv_push(P *p, TV *tv, CTok t)
{
    if (tv->n == tv->cap) {
        int nc = tv->cap ? tv->cap * 2 : 32;
        CTok *v = realloc(tv->v, (size_t)nc * sizeof *v);
        if (!v) {
            p->oom = true;
            return false;
        }
        tv->v = v;
        tv->cap = nc;
    }
    tv->v[tv->n++] = t;
    return true;
}

static bool opener(const CTok *t)
{
    return t->kind == CT_PUNCT && (t->punct == '(' || t->punct == '[' || t->punct == '{');
}

static bool closer(const CTok *t)
{
    return t->kind == CT_PUNCT && (t->punct == ')' || t->punct == ']' || t->punct == '}');
}

/* Index of the bracket closing the one at i, or b if it isn't closed before b. */
static int close_of(const CTok *v, int i, int b)
{
    int depth = 0;
    for (int j = i; j < b; j++) {
        if (opener(&v[j]))
            depth++;
        else if (closer(&v[j]) && --depth == 0)
            return j;
    }
    return b;
}

/* Moves past the bracket group starting at p->i. Returns true if it was closed. */
static bool skip_group(P *p)
{
    int depth = 0;
    for (; p->i < p->n; p->i++) {
        const CTok *t = &p->t[p->i];
        if (opener(t))
            depth++;
        else if (closer(t) && --depth == 0) {
            p->i++;
            return true;
        }
    }
    return false;
}

/* ---- text for display ---- */

typedef struct {
    char s[256];
    size_t n;
} Str;

static void str_add(Str *b, const char *s, size_t n)
{
    if (b->n + n >= sizeof b->s)
        n = sizeof b->s - 1 - b->n;
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = '\0';
}

static void str_cat(Str *b, const char *s)
{
    str_add(b, s, strlen(s));
}

static bool wordy(const CTok *t)
{
    return t->kind != CT_PUNCT;
}

static const char *agg_name(const CAgg *a)
{
    if (a->tag)
        return a->tag;
    return a->is_enum ? "enum {...}" : a->is_union ? "union {...}" : "struct {...}";
}

/* Appends tokens v[a, b) (except index skip) with C-like spacing. */
static void render(P *p, Str *b, const CTok *v, int a, int c, int skip)
{
    const CTok *prev = NULL;
    for (int j = a; j < c; j++) {
        if (j == skip)
            continue;
        const CTok *t = &v[j];
        if (b->n > 0 && b->s[b->n - 1] != ' ') {
            bool sp = false;
            if (!prev) /* first token after text already in b */
                sp = wordy(t) || is_p(t, '*') || is_p(t, '(') || is_p(t, '[');
            else if (wordy(prev) && (wordy(t) || is_p(t, '*')))
                sp = true;
            else if (is_p(prev, ',') || is_p(prev, '=') || is_p(t, '='))
                sp = true;
            else if (is_p(t, '(') && j + 1 < c && (is_p(&v[j + 1], '*') || is_p(&v[j + 1], '^')) &&
                     wordy(prev))
                sp = true;
            else if (is_p(prev, '*') && t->kind == CT_IDENT && kw_of(p, t) == KW_QUAL)
                sp = false;
            if (sp)
                str_add(b, " ", 1);
        }
        if (t->kind == CT_AGG)
            str_cat(b, agg_name(p->f->aggs[t->aux]));
        else
            str_add(b, p->src + t->off, t->len);
        prev = t;
    }
}

/* ---- declarations ---- */

static CDecl *new_decl(P *p)
{
    CFile *f = p->f;
    if (f->ndecls == f->cap) {
        int nc = f->cap ? f->cap * 2 : 256;
        CDecl *v = realloc(f->decls, (size_t)nc * sizeof *v);
        if (!v) {
            p->oom = true;
            return NULL;
        }
        f->decls = v;
        f->cap = nc;
    }
    CDecl *d = &f->decls[f->ndecls++];
    memset(d, 0, sizeof *d);
    return d;
}

static bool add_field(P *p, CAgg *a, const CDecl *d)
{
    if (a->nfields == a->cap) {
        int nc = a->cap ? a->cap * 2 : 8;
        CDecl *v = realloc(a->fields, (size_t)nc * sizeof *v);
        if (!v) {
            p->oom = true;
            return false;
        }
        a->fields = v;
        a->cap = nc;
    }
    a->fields[a->nfields++] = *d;
    return true;
}

typedef struct {
    const char *type;
    CAgg *agg;
    char disp[96];
    bool is_typedef, is_static, has_type;
} Spec;

/* Reads declaration specifiers v[a, b): the base type and storage class.
 * Attribute-like macros (SDL_DECLSPEC, SDLCALL, WINAPI...) are told apart from
 * the type by a guess: with a built-in type word they are all noise; otherwise
 * the type is the first name that isn't ALL_CAPS (or the first one). */
static void make_spec(P *p, const CTok *v, int a, int b, Spec *sp)
{
    memset(sp, 0, sizeof *sp);
    Str words = {0};
    const CTok *names[4];
    int nnames = 0;
    bool is_const = false, is_volatile = false;
    for (int j = a; j < b; j++) {
        const CTok *t = &v[j];
        if (t->kind == CT_AGG) {
            sp->agg = p->f->aggs[t->aux];
            sp->type = sp->agg->tag;
            continue;
        }
        if (opener(t)) {
            j = close_of(v, j, b);
            continue;
        }
        if (t->kind != CT_IDENT)
            continue;
        int k = kw_of(p, t);
        if (k == KW_AGG) {
            if (j + 1 < b && is_name(p, &v[j + 1])) {
                char tag[96];
                int n = snprintf(tag, sizeof tag, "%.*s %.*s", (int)t->len, p->src + t->off,
                                 (int)v[j + 1].len, p->src + v[j + 1].off);
                sp->type = arena_str(p->f, tag, (size_t)n < sizeof tag ? (size_t)n : sizeof tag - 1);
                j++;
            }
        } else if (k == KW_TYPE) {
            if (words.n)
                str_add(&words, " ", 1);
            str_add(&words, p->src + t->off, t->len);
        } else if (k == KW_QUAL) {
            is_const |= is_w(p, t, "const");
            is_volatile |= is_w(p, t, "volatile");
        } else if (k == KW_STORAGE) {
            sp->is_typedef |= is_w(p, t, "typedef");
            sp->is_static |= is_w(p, t, "static");
        } else if (k == KW_NONE && nnames < 4) {
            names[nnames++] = t;
        }
    }
    if (!sp->agg && !sp->type) {
        if (words.n) {
            sp->type = arena_str(p->f, words.s, words.n);
        } else if (nnames) {
            const CTok *pick = names[0];
            for (int i = 0; i < nnames; i++)
                if (!all_caps(p, names[i])) {
                    pick = names[i];
                    break;
                }
            sp->type = arena_str(p->f, p->src + pick->off, pick->len);
        }
    }
    sp->has_type = sp->agg || sp->type;
    snprintf(sp->disp, sizeof sp->disp, "%s%s%s", is_const ? "const " : "",
             is_volatile ? "volatile " : "",
             sp->agg ? agg_name(sp->agg) : sp->type ? sp->type : "");
}

typedef struct {
    int name;   /* index of the declared name, or -1 */
    int paren;  /* index of the ( of a declarator like (*name)(...), or -1 */
    int end;    /* where the declarator ends: an initializer's = or a bitfield's : */
} NI;

/* Could v[j] start a type (after a leading macro's arguments)? */
static bool typeish(P *p, const CTok *t)
{
    if (t->kind == CT_AGG || is_p(t, '*'))
        return true;
    if (t->kind != CT_IDENT)
        return false;
    int k = kw_of(p, t);
    return k == KW_TYPE || k == KW_QUAL || k == KW_AGG || k == KW_STORAGE || (k == KW_NONE && !all_caps(p, t));
}

static bool fn_candidate(P *p, const CTok *v, int j, int end)
{
    if (!is_name(p, &v[j]) || j + 1 >= end || !is_p(&v[j + 1], '('))
        return false;
    /* (*name) is a declarator, not a parameter list */
    return !(j + 2 < end && (is_p(&v[j + 2], '*') || is_p(&v[j + 2], '^')));
}

/* Finds the name a declarator declares in v[a, b). */
static NI find_name(P *p, const CTok *v, int a, int b)
{
    NI ni = { -1, -1, b };
    for (int j = a; j < b; j++) {
        /* an attribute macro after the name ends the declarator:
         *   SDL_TouchID id SDL_GUARDED_BY(lock);   int f(int) SDL_PRINTF_VARARG_FUNC(1);
         * but not a macro in front of more of the type: SDL_ALLOC_SIZE(1) void *f(...) */
        if (j > a && j + 1 < b && is_name(p, &v[j]) && all_caps(p, &v[j]) && is_p(&v[j + 1], '(') &&
            (is_name(p, &v[j - 1]) || is_p(&v[j - 1], ')') || is_p(&v[j - 1], ']'))) {
            int k = close_of(v, j + 1, b);
            if (!(k + 1 < b && typeish(p, &v[k + 1]))) {
                ni.end = j;
                break;
            }
        }
        if (opener(&v[j])) {
            j = close_of(v, j, b);
            continue;
        }
        if (is_p(&v[j], '=') || is_p(&v[j], ':')) {
            ni.end = j;
            break;
        }
    }
    int end = ni.end;

    /* name(params): a function, unless it is a macro in front of the real
     * declaration, followed by more of the type:
     *   SDL_ALLOC_SIZE(1) void *SDL_malloc(size_t size)
     *   SDL_OUT_Z_CAP(maxlen) char *text          (a parameter)
     * A trailing SDL_PRINTF_VARARG_FUNC(3) is ALL_CAPS, so not typeish. */
    for (int j = a; j < end; j++) {
        if (fn_candidate(p, v, j, end)) {
            int k = close_of(v, j + 1, end);
            if (k + 1 < end && typeish(p, &v[k + 1])) {
                j = k;
                continue;
            }
            ni.name = j;
            return ni;
        }
        if (opener(&v[j]))
            j = close_of(v, j, end);
    }
    /* (*name): pointer to function or array */
    for (int j = a; j < end; j++) {
        if (!opener(&v[j]))
            continue;
        int k = close_of(v, j, end);
        if (is_p(&v[j], '(') && j + 1 < k && (is_p(&v[j + 1], '*') || is_p(&v[j + 1], '^'))) {
            for (int m = j + 1; m < k; m++) {
                if (opener(&v[m]))
                    m = close_of(v, m, k);
                else if (is_name(p, &v[m])) {
                    ni.name = m;
                    ni.paren = j;
                    return ni;
                }
            }
            return ni;
        }
        j = k;
    }
    /* plain: the last name before any [ */
    for (int j = a; j < end; j++) {
        if (is_p(&v[j], '['))
            break;
        if (opener(&v[j])) {
            j = close_of(v, j, end);
            continue;
        }
        if (is_name(p, &v[j]))
            ni.name = j;
    }
    return ni;
}

/* Where the declarator starts: the name (or its paren) and the * before it.
 * A * may hide behind attribute macros: SDL_Window * SDLCALL SDL_CreateWindow(...) */
static int decl_start(P *p, const CTok *v, int a, NI ni)
{
    int ds = ni.paren >= 0 ? ni.paren : ni.name;
    int run = ds, star = -1;
    while (run > a && (is_p(&v[run - 1], '*') ||
                       (v[run - 1].kind == CT_IDENT && (kw_of(p, &v[run - 1]) == KW_QUAL ||
                                                        (is_name(p, &v[run - 1]) && all_caps(p, &v[run - 1])))))) {
        run--;
        if (is_p(&v[run], '*'))
            star = run;
    }
    if (star >= 0)
        return star;
    while (ds > a) {
        const CTok *q = &v[ds - 1];
        if (is_p(q, '*') || is_p(q, '^')) {
            ds--;
            continue;
        }
        if (q->kind == CT_IDENT && kw_of(p, q) == KW_QUAL && ds - 2 >= a && is_p(&v[ds - 2], '*')) {
            ds--;
            continue;
        }
        break;
    }
    return ds;
}

static int count_stars(const CTok *v, int a, int b)
{
    int n = 0;
    for (int j = a; j < b; j++) {
        if (opener(&v[j]))
            j = close_of(v, j, b);
        else if (is_p(&v[j], '*'))
            n++;
    }
    return n;
}

static bool parse_params(P *p, const CTok *v, int g, int gk, CDecl *d);

/* Fills d from the declarator v[ds, ni.end) with specifiers sp. */
static void declarator(P *p, const CTok *v, int ds, NI ni, const Spec *sp, CKind kind, int depth, CDecl *d)
{
    int end = ni.end;
    memset(d, 0, sizeof *d);
    d->kind = kind;
    d->type = sp->type;
    d->agg = sp->agg;
    d->is_static = sp->is_static;
    d->depth = depth;
    if (ni.name >= 0) {
        d->name = arena_str(p->f, p->src + v[ni.name].off, v[ni.name].len);
        d->off = v[ni.name].off;
    }

    int at = ni.paren >= 0 ? ni.paren : ni.name >= 0 ? ni.name : end;
    int stars = count_stars(v, ds, at);
    int after = -1;
    if (ni.paren >= 0) {
        int pk = close_of(v, ni.paren, end);
        after = pk + 1;
        if (after < end && is_p(&v[after], '(')) {
            d->is_func = true;
            parse_params(p, v, after, close_of(v, after, end), d);
        } else {
            stars += count_stars(v, ni.paren + 1, pk);
        }
    } else if (ni.name >= 0) {
        after = ni.name + 1;
        if (after < end && is_p(&v[after], '(')) {
            d->is_func = true;
            parse_params(p, v, after, close_of(v, after, end), d);
        }
    }
    int arrays = 0;
    if (!d->is_func && after >= 0)
        for (int j = after; j < end; j++)
            if (is_p(&v[j], '[')) {
                arrays++;
                j = close_of(v, j, end);
            }
    d->ptr = stars + arrays;

    Str t = {0};
    str_cat(&t, sp->disp);
    if (d->is_func && ni.paren < 0) { /* function: the return type, then "name(params)" */
        for (int j = 0; j < stars; j++)
            str_cat(&t, j == 0 && t.n ? " *" : "*");
        d->type_text = arena_str(p->f, t.s, t.n);
        if (t.n && t.s[t.n - 1] != '*')
            str_add(&t, " ", 1);
        if (d->name)
            str_cat(&t, d->name);
        str_add(&t, "(", 1);
        for (int i = 0; i < d->nparams; i++) {
            if (i)
                str_add(&t, ", ", 2);
            str_cat(&t, d->params[i].text ? d->params[i].text : "?");
        }
        str_add(&t, ")", 1);
        d->text = arena_str(p->f, t.s, t.n);
        return;
    }
    Str ty = t;
    render(p, &ty, v, ds, end, ni.name);
    d->type_text = arena_str(p->f, ty.s, ty.n);
    render(p, &t, v, ds, end, -1);
    d->text = arena_str(p->f, t.s, t.n);
    if (d->is_func) { /* function pointer: calling it gives the return type */
        Str r = {0};
        str_cat(&r, sp->disp);
        for (int j = 0; j < stars; j++)
            str_cat(&r, j == 0 && r.n ? " *" : "*");
        d->type_text = arena_str(p->f, r.s, r.n);
    }
}

/* One parameter v[a, b). */
static void param_decl(P *p, const CTok *v, int a, int b, CDecl *d)
{
    if (b - a == 1 && is_p(&v[a], CP_ELLIPSIS)) {
        memset(d, 0, sizeof *d);
        d->kind = CK_PARAM;
        d->text = "...";
        return;
    }
    NI ni = find_name(p, v, a, b);
    Spec sp;
    int ds;
    if (ni.name >= 0) {
        ds = decl_start(p, v, a, ni);
        make_spec(p, v, a, ds, &sp);
        if (!sp.has_type && ni.paren < 0) {
            /* `size_t` or `Foo *`: what looked like the name is the type */
            ds = ni.name + 1;
            ni.name = -1;
            make_spec(p, v, a, ds, &sp);
        }
    } else { /* unnamed: the declarator starts at the first * ( [ */
        for (ds = a; ds < ni.end; ds++)
            if (is_p(&v[ds], '*') || is_p(&v[ds], '(') || is_p(&v[ds], '['))
                break;
        make_spec(p, v, a, ds, &sp);
    }
    declarator(p, v, ds, ni, &sp, CK_PARAM, 0, d);
}

static bool parse_params(P *p, const CTok *v, int g, int gk, CDecl *d)
{
    CDecl params[64];
    int np = 0;
    int a = g + 1;
    if (gk - a == 1 && is_w(p, &v[a], "void"))
        a = gk;
    for (int j = a; j <= gk && a < gk && np < 64; j++) {
        if (j < gk && opener(&v[j])) {
            j = close_of(v, j, gk);
            continue;
        }
        if (j == gk || is_p(&v[j], ',')) {
            if (j > a)
                param_decl(p, v, a, j, &params[np++]);
            a = j + 1;
        }
    }
    d->nparams = np;
    d->params = np ? arena_alloc(p->f, (size_t)np * sizeof *params) : NULL;
    if (np && !d->params) {
        d->nparams = 0;
        return false;
    }
    if (np)
        memcpy(d->params, params, (size_t)np * sizeof *params);
    return true;
}

/* Drops what isn't part of the declaration: __attribute__((...)), __declspec(...),
 * other __names, [[attributes]], extern "C" and asm labels. */
static void clean(P *p, const TV *L, TV *C)
{
    C->n = 0;
    for (int j = 0; j < L->n; j++) {
        const CTok *t = &L->v[j];
        if (t->kind == CT_IDENT && ((t->len > 2 && p->src[t->off] == '_' && p->src[t->off + 1] == '_') ||
                                    is_w(p, t, "_Alignas") || is_w(p, t, "alignas") || is_w(p, t, "asm"))) {
            if (j + 1 < L->n && is_p(&L->v[j + 1], '('))
                j = close_of(L->v, j + 1, L->n);
            continue;
        }
        if (t->kind == CT_STR)
            continue;
        if (is_p(t, '[') && j + 1 < L->n && is_p(&L->v[j + 1], '[')) {
            j = close_of(L->v, j, L->n);
            continue;
        }
        tv_push(p, C, *t);
    }
}

/* Builds declarations from the tokens of one declaration (without its ;).
 * Returns the index in p->f->decls of the first one, or -1. */
static int process(P *p, const TV *L, int ctx, CAgg *agg, int depth)
{
    TV C = {0};
    clean(p, L, &C);
    int first = -1;
    const CTok *v = C.v;
    if (C.n == 0 || is_w(p, &v[0], "_Static_assert") || is_w(p, &v[0], "static_assert"))
        goto done;

    /* the first declarator */
    int segend = C.n;
    for (int j = 0; j < C.n; j++) {
        if (opener(&v[j]))
            j = close_of(v, j, C.n);
        else if (is_p(&v[j], ',')) {
            segend = j;
            break;
        }
    }
    NI ni = find_name(p, v, 0, segend);
    int ds = ni.name >= 0 ? decl_start(p, v, 0, ni) : segend;
    Spec sp;
    make_spec(p, v, 0, ds, &sp);
    if (ni.name < 0 || !sp.has_type) {
        if (ctx == CTX_FIELD && agg && ni.name < 0 && sp.agg && !sp.agg->tag && !sp.agg->is_enum) {
            CDecl d = { .kind = CK_FIELD, .agg = sp.agg, .text = agg_name(sp.agg),
                        .type_text = agg_name(sp.agg), .depth = depth };
            add_field(p, agg, &d);
        }
        goto done;
    }

    for (int a = 0; a < C.n;) {
        int b = C.n;
        for (int j = a; j < C.n; j++) {
            if (opener(&v[j]))
                j = close_of(v, j, C.n);
            else if (is_p(&v[j], ',')) {
                b = j;
                break;
            }
        }
        NI n = a == 0 ? ni : find_name(p, v, a, b);
        if (n.name >= 0) {
            int s = a == 0 ? ds : a;
            CKind kind = sp.is_typedef ? CK_TYPEDEF
                       : ctx == CTX_FIELD ? CK_FIELD
                       : ctx == CTX_LOCAL ? CK_LOCAL
                       : CK_VAR;
            CDecl d;
            declarator(p, v, s, n, &sp, kind, depth, &d);
            if (kind == CK_VAR && d.is_func && n.paren < 0)
                d.kind = CK_FUNC;
            if (ctx == CTX_FIELD && agg && kind == CK_FIELD) {
                add_field(p, agg, &d);
            } else {
                CDecl *nd = new_decl(p);
                if (nd) {
                    *nd = d;
                    if (first < 0)
                        first = p->f->ndecls - 1;
                }
            }
        }
        a = b + 1;
    }
done:
    free(C.v);
    return first;
}

static void parse_decl(P *p, int ctx, CAgg *agg, int depth);

static void parse_enum(P *p, CAgg *a, int depth)
{
    while (p->i < p->n && !is_p(&p->t[p->i], '}')) {
        const CTok *t = &p->t[p->i];
        if (!is_name(p, t)) {
            p->i++;
            continue;
        }
        int name = p->i++;
        int v0 = p->i, v1 = p->i;
        if (p->i < p->n && is_p(&p->t[p->i], '=')) {
            v0 = ++p->i;
            while (p->i < p->n && !is_p(&p->t[p->i], ',') && !is_p(&p->t[p->i], '}')) {
                if (opener(&p->t[p->i]))
                    p->i = close_of(p->t, p->i, p->n);
                p->i++;
            }
            v1 = p->i;
        }
        CDecl *d = new_decl(p);
        if (!d)
            return;
        d->kind = CK_ENUMC;
        d->name = arena_str(p->f, p->src + p->t[name].off, p->t[name].len);
        d->off = p->t[name].off;
        d->type = a->tag ? a->tag : "int";
        d->agg = a;
        d->type_text = a->tag ? a->tag : "enum";
        d->depth = depth;
        Str s = {0};
        str_cat(&s, d->name);
        if (v1 > v0) {
            str_add(&s, " =", 2);
            render(p, &s, p->t, v0, v1 < v0 + 12 ? v1 : v0 + 12, -1);
        }
        d->text = arena_str(p->f, s.s, s.n);
        if (p->i < p->n && is_p(&p->t[p->i], ','))
            p->i++;
    }
}

/* The struct/union/enum keyword that a { at the end of L opens, or -1:
 * "struct {" or "struct Tag {". */
static int agg_start(P *p, const TV *L)
{
    if (L->n >= 1 && kw_of(p, &L->v[L->n - 1]) == KW_AGG)
        return L->n - 1;
    if (L->n >= 2 && is_name(p, &L->v[L->n - 1]) && kw_of(p, &L->v[L->n - 2]) == KW_AGG)
        return L->n - 2;
    return -1;
}

/* Parses the body at p->i ({ ... }) of the aggregate whose keyword is L->v[ak],
 * and puts a CT_AGG token in its place. */
static void parse_agg(P *p, TV *L, int ak, int depth)
{
    CFile *f = p->f;
    const CTok *kw = &L->v[ak];
    CAgg *a = arena_alloc(f, sizeof *a);
    if (!a) {
        p->oom = true;
        return;
    }
    memset(a, 0, sizeof *a);
    a->is_union = is_w(p, kw, "union");
    a->is_enum = is_w(p, kw, "enum");
    if (ak + 1 < L->n) {
        char tag[96];
        int n = snprintf(tag, sizeof tag, "%.*s %.*s", (int)kw->len, p->src + kw->off,
                         (int)L->v[ak + 1].len, p->src + L->v[ak + 1].off);
        a->tag = arena_str(f, tag, (size_t)n < sizeof tag ? (size_t)n : sizeof tag - 1);
    }
    if (f->naggs == f->aggs_cap) {
        int nc = f->aggs_cap ? f->aggs_cap * 2 : 32;
        CAgg **v = realloc(f->aggs, (size_t)nc * sizeof *v);
        if (!v) {
            p->oom = true;
            return;
        }
        f->aggs = v;
        f->aggs_cap = nc;
    }
    int ai = f->naggs++;
    f->aggs[ai] = a;

    p->i++; /* { */
    if (a->is_enum) {
        parse_enum(p, a, depth);
    } else {
        while (p->i < p->n && !is_p(&p->t[p->i], '}') && !p->oom) {
            if (is_p(&p->t[p->i], ';')) {
                p->i++;
                continue;
            }
            int before = p->i;
            parse_decl(p, CTX_FIELD, a, depth);
            if (p->i == before)
                p->i++;
        }
    }
    if (p->i < p->n)
        p->i++; /* } */
    CTok at = { CT_AGG, 0, kw->off, 0, ai };
    L->n = ak;
    tv_push(p, L, at);
}

static bool has_top(P *p, const TV *L, int c)
{
    for (int j = 0; j < L->n; j++) {
        if (is_p(&L->v[j], c))
            return true;
        if (opener(&L->v[j]))
            j = close_of(L->v, j, L->n);
    }
    (void)p;
    return false;
}

static void add_body(P *p, size_t open, size_t close, int fn)
{
    CFile *f = p->f;
    if (f->nbodies == f->bodies_cap) {
        int nc = f->bodies_cap ? f->bodies_cap * 2 : 64;
        CBody *v = realloc(f->bodies, (size_t)nc * sizeof *v);
        if (!v) {
            p->oom = true;
            return;
        }
        f->bodies = v;
        f->bodies_cap = nc;
    }
    f->bodies[f->nbodies++] = (CBody){ open, close, fn };
}

/* One declaration (or function definition) starting at p->i. */
static void parse_decl(P *p, int ctx, CAgg *agg, int depth)
{
    TV L = {0};
    while (p->i < p->n && !p->oom) {
        const CTok *t = &p->t[p->i];
        if (t->kind == CT_PUNCT) {
            if (t->punct == ';') {
                p->i++;
                break;
            }
            if (t->punct == '}')
                break;
            if (t->punct == '{') {
                int ak = agg_start(p, &L);
                if (ak >= 0) {
                    parse_agg(p, &L, ak, depth);
                    continue;
                }
                if (has_top(p, &L, '=')) { /* initializer */
                    skip_group(p);
                    continue;
                }
                if (ctx == CTX_TOP && L.n == 2 && is_w(p, &L.v[0], "extern") && L.v[1].kind == CT_STR) {
                    p->i++; /* extern "C" { : its contents are top level */
                    free(L.v);
                    return;
                }
                if (ctx == CTX_TOP && has_top(p, &L, '(')) { /* function definition */
                    int fn = process(p, &L, ctx, agg, depth);
                    size_t open = t->off;
                    bool closed = skip_group(p);
                    size_t close = closed ? p->t[p->i - 1].off : p->len;
                    if (fn >= 0 && p->f->decls[fn].is_func)
                        add_body(p, open, close, fn);
                    free(L.v);
                    return;
                }
                if (ctx != CTX_LOCAL)
                    skip_group(p); /* something else: skip it and what came before */
                free(L.v);
                return;
            }
        }
        tv_push(p, &L, *t);
        p->i++;
    }
    if (!p->oom)
        process(p, &L, ctx, agg, depth);
    free(L.v);
}

/* ---- files ---- */

static unsigned hash_name(const char *s, size_t n)
{
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h;
}

static bool build_hash(CFile *f)
{
    int cap = 64;
    while (cap < f->ndecls * 2)
        cap *= 2;
    f->hbucket = malloc((size_t)cap * sizeof *f->hbucket);
    f->hnext = malloc((size_t)(f->ndecls ? f->ndecls : 1) * sizeof *f->hnext);
    if (!f->hbucket || !f->hnext)
        return false;
    f->hcap = cap;
    for (int i = 0; i < cap; i++)
        f->hbucket[i] = -1;
    for (int i = f->ndecls - 1; i >= 0; i--) { /* backwards: chains keep file order */
        const char *nm = f->decls[i].name;
        f->hnext[i] = -1;
        if (!nm)
            continue;
        unsigned h = hash_name(nm, strlen(nm)) & (unsigned)(cap - 1);
        f->hnext[i] = f->hbucket[h];
        f->hbucket[h] = i;
    }
    return true;
}

bool cparse_file(const char *text, size_t len, CFile *f)
{
    memset(f, 0, sizeof *f);
    P p = { .src = text, .len = len, .f = f };
    tokenize(&p, 0, len, true);
    while (p.i < p.n && !p.oom) {
        const CTok *t = &p.t[p.i];
        if (is_p(t, ';') || is_p(t, '}')) { /* a } here closes extern "C" { */
            p.i++;
            continue;
        }
        int before = p.i;
        parse_decl(&p, CTX_TOP, NULL, 0);
        if (p.i == before)
            p.i++;
    }
    free(p.t);
    free(p.defs);
    if (p.oom || !build_hash(f)) {
        cfile_free(f);
        return false;
    }
    return true;
}

void cfile_free(CFile *f)
{
    for (int i = 0; i < f->naggs; i++)
        free(f->aggs[i]->fields);
    free(f->decls);
    free(f->aggs);
    free(f->bodies);
    free(f->incs);
    free(f->hbucket);
    free(f->hnext);
    for (CArena *a = f->arena; a;) {
        CArena *next = a->next;
        free(a);
        a = next;
    }
    memset(f, 0, sizeof *f);
}

const CDecl *cfile_find(const CFile *f, const char *name, size_t n)
{
    if (!f->hcap)
        return NULL;
    unsigned h = hash_name(name, n) & (unsigned)(f->hcap - 1);
    for (int i = f->hbucket[h]; i >= 0; i = f->hnext[i]) {
        const char *nm = f->decls[i].name;
        if (strncmp(nm, name, n) == 0 && nm[n] == '\0')
            return &f->decls[i];
    }
    return NULL;
}

const CDecl *cfile_next(const CFile *f, const CDecl *d)
{
    for (int i = f->hnext[d - f->decls]; i >= 0; i = f->hnext[i])
        if (strcmp(f->decls[i].name, d->name) == 0)
            return &f->decls[i];
    return NULL;
}

const CAgg *cfile_find_tag(const CFile *f, const char *tag)
{
    for (int i = 0; i < f->naggs; i++)
        if (f->aggs[i]->tag && strcmp(f->aggs[i]->tag, tag) == 0)
            return f->aggs[i];
    return NULL;
}

/* ---- locals ---- */

/* Is the name t a variable here (a parameter or a local), so not a type? */
static bool is_variable(P *p, const CTok *t, const CDecl *fn)
{
    const char *s = p->src + t->off;
    for (int i = 0; fn && i < fn->nparams; i++) {
        const char *nm = fn->params[i].name;
        if (nm && strlen(nm) == t->len && memcmp(nm, s, t->len) == 0)
            return true;
    }
    for (int i = 0; i < p->f->ndecls; i++) {
        const CDecl *d = &p->f->decls[i];
        if (d->kind != CK_TYPEDEF && d->name && strlen(d->name) == t->len && memcmp(d->name, s, t->len) == 0)
            return true;
    }
    return false;
}

/* At a statement start: does a declaration begin at p->t[i]? */
static bool looks_like_decl(P *p, int i, const CDecl *fn)
{
    const CTok *t = &p->t[i];
    if (t->kind != CT_IDENT)
        return false;
    int k = kw_of(p, t);
    if (k == KW_TYPE || k == KW_QUAL || k == KW_STORAGE || k == KW_AGG)
        return true;
    if (k != KW_NONE || i + 1 >= p->n)
        return false;
    const CTok *u = &p->t[i + 1];
    if (u->kind == CT_IDENT) /* Foo x, Foo const x */
        return kw_of(p, u) == KW_NONE || kw_of(p, u) == KW_QUAL;
    if (!is_p(u, '*') || is_variable(p, t, fn)) /* x * y; multiplies */
        return false;
    int j = i + 1; /* Foo *x =  Foo **x;  Foo *const x, */
    while (j < p->n && (is_p(&p->t[j], '*') || kw_of(p, &p->t[j]) == KW_QUAL))
        j++;
    if (j >= p->n || !is_name(p, &p->t[j]))
        return false;
    if (j + 1 >= p->n)
        return true; /* the cursor is right after the name */
    const CTok *w = &p->t[j + 1];
    return is_p(w, '=') || is_p(w, ';') || is_p(w, ',') || is_p(w, '[') || is_p(w, ')');
}

bool cparse_locals(const char *text, size_t len, const CBody *b, const CDecl *fn, size_t pos, CFile *scope)
{
    memset(scope, 0, sizeof *scope);
    P p = { .src = text, .len = len, .f = scope };
    size_t to = pos < b->close ? pos : b->close;
    if (to > len)
        to = len;
    if (b->open + 1 < to)
        tokenize(&p, b->open + 1, to, false);
    int depth = 0;
    bool stmt = true;
    while (p.i < p.n && !p.oom) {
        const CTok *t = &p.t[p.i];
        if (t->kind == CT_PUNCT) {
            int c = t->punct;
            if (c == '{')
                depth++;
            else if (c == '}') {
                while (scope->ndecls && scope->decls[scope->ndecls - 1].depth >= depth)
                    scope->ndecls--;
                if (depth > 0)
                    depth--;
            }
            stmt = c == '{' || c == '}' || c == ';' || c == ':';
            p.i++;
            continue;
        }
        if (is_w(&p, t, "for") && p.i + 1 < p.n && is_p(&p.t[p.i + 1], '(')) {
            p.i += 2;
            if (p.i < p.n && looks_like_decl(&p, p.i, fn))
                parse_decl(&p, CTX_LOCAL, NULL, depth + 1);
            stmt = false;
            continue;
        }
        if (stmt && looks_like_decl(&p, p.i, fn)) {
            int before = p.i;
            parse_decl(&p, CTX_LOCAL, NULL, depth);
            if (p.i == before)
                p.i++;
            stmt = p.i > 0 && is_p(&p.t[p.i - 1], ';');
            continue;
        }
        stmt = false;
        p.i++;
    }
    free(p.t);
    free(p.defs);
    if (p.oom) {
        cfile_free(scope);
        return false;
    }
    return true;
}
