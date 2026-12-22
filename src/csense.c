/* csense.c - completion queries over parsed C files (see csense.h). */
#include "csense.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GUARD 16 /* typedef chains, expression nesting */

static bool name_is(const char *nm, const char *name, size_t n)
{
    return nm && strncmp(nm, name, n) == 0 && nm[n] == '\0';
}

static bool is_p(const CTok *t, int c)
{
    return t->kind == CT_PUNCT && t->punct == c;
}

/* The function body containing pos, if any. */
static const CBody *body_at(const CFile *f, size_t pos)
{
    int lo = 0, hi = f->nbodies;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (f->bodies[mid].open < pos)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo == 0)
        return NULL;
    const CBody *b = &f->bodies[lo - 1];
    return pos <= b->close ? b : NULL;
}

/* ---- scopes and lookups ---- */

void cs_scope_open(CScope *sc, const CSense *s, size_t pos)
{
    memset(sc, 0, sizeof *sc);
    sc->s = s;
    const CBody *b = s->cur ? body_at(s->cur, pos) : NULL;
    if (b) {
        sc->fn = &s->cur->decls[b->fn];
        cparse_locals(s->text, s->len, b, sc->fn, pos, &sc->locals);
    }
}

void cs_scope_close(CScope *sc)
{
    cfile_free(&sc->locals);
    sc->fn = NULL;
}

const CDecl *cs_lookup(const CScope *sc, const char *name, size_t n)
{
    for (int i = sc->locals.ndecls - 1; i >= 0; i--)
        if (name_is(sc->locals.decls[i].name, name, n))
            return &sc->locals.decls[i];
    if (sc->fn)
        for (int i = 0; i < sc->fn->nparams; i++)
            if (name_is(sc->fn->params[i].name, name, n))
                return &sc->fn->params[i];
    /* the current file, then the others. A macro with the same name as a real
     * declaration is usually an alias (#define SDL_malloc malloc): it comes
     * last, as does something static in another file. */
    const CSense *s = sc->s;
    const CDecl *fallback = NULL;
    for (int i = -1; i < s->nfiles; i++) {
        const CFile *f = i < 0 ? s->cur : s->files[i];
        if (!f)
            continue;
        for (const CDecl *d = cfile_find(f, name, n); d; d = cfile_next(f, d)) {
            bool weak = d->kind == CK_MACRO || (i >= 0 && d->is_static);
            if (!weak)
                return d;
            if (!fallback)
                fallback = d;
        }
    }
    return fallback;
}

void cs_each_local(const CScope *sc, void (*fn)(const CDecl *d, void *ctx), void *ctx)
{
    for (int i = sc->locals.ndecls - 1; i >= 0; i--)
        if (sc->locals.decls[i].name)
            fn(&sc->locals.decls[i], ctx);
    if (sc->fn)
        for (int i = 0; i < sc->fn->nparams; i++)
            if (sc->fn->params[i].name)
                fn(&sc->fn->params[i], ctx);
}

static const CDecl *typedef_in(const CFile *f, const char *name, size_t n)
{
    for (const CDecl *d = cfile_find(f, name, n); d; d = cfile_next(f, d))
        if (d->kind == CK_TYPEDEF)
            return d;
    return NULL;
}

static const CDecl *find_typedef(const CScope *sc, const char *name, size_t n)
{
    for (int i = sc->locals.ndecls - 1; i >= 0; i--)
        if (sc->locals.decls[i].kind == CK_TYPEDEF && name_is(sc->locals.decls[i].name, name, n))
            return &sc->locals.decls[i];
    const CSense *s = sc->s;
    const CDecl *d = s->cur ? typedef_in(s->cur, name, n) : NULL;
    for (int i = 0; !d && i < s->nfiles; i++)
        d = typedef_in(s->files[i], name, n);
    return d;
}

static const CAgg *find_tag(const CScope *sc, const char *tag)
{
    const CAgg *a = cfile_find_tag(&sc->locals, tag);
    if (!a && sc->s->cur)
        a = cfile_find_tag(sc->s->cur, tag);
    if (a)
        return a;
    /* defined in several headers: a public, opaque version and the full one
     * (SDL: #ifndef SDL_INTERNAL struct SDL_Texture {4 fields}): take the fullest */
    for (int i = 0; i < sc->s->nfiles; i++) {
        const CAgg *b = cfile_find_tag(sc->s->files[i], tag);
        if (b && (!a || b->nfields > a->nfields))
            a = b;
    }
    return a;
}

/* The struct/union a type names, following typedefs. */
static const CAgg *resolve(const CScope *sc, const char *type, const CAgg *agg)
{
    for (int guard = 0; guard < GUARD; guard++) {
        if (agg)
            return agg->is_enum ? NULL : agg;
        if (!type)
            return NULL;
        if (strncmp(type, "struct ", 7) == 0 || strncmp(type, "union ", 6) == 0) {
            const CAgg *a = find_tag(sc, type);
            return a && !a->is_enum ? a : NULL;
        }
        const CDecl *td = find_typedef(sc, type, strlen(type));
        if (!td)
            return NULL;
        type = td->type;
        agg = td->agg;
    }
    return NULL;
}

static const CDecl *find_field(const CAgg *a, const char *name, size_t n, int depth)
{
    if (depth > GUARD)
        return NULL;
    for (int i = 0; i < a->nfields; i++) {
        const CDecl *f = &a->fields[i];
        if (f->name) {
            if (name_is(f->name, name, n))
                return f;
        } else if (f->agg) {
            const CDecl *g = find_field(f->agg, name, n, depth + 1);
            if (g)
                return g;
        }
    }
    return NULL;
}

static void each_field(const CAgg *a, void (*fn)(const CDecl *d, void *ctx), void *ctx, int depth)
{
    if (depth > GUARD)
        return;
    for (int i = 0; i < a->nfields; i++) {
        const CDecl *f = &a->fields[i];
        if (f->name)
            fn(f, ctx);
        else if (f->agg)
            each_field(f->agg, fn, ctx, depth + 1);
    }
}

/* ---- expressions ---- */

typedef struct {
    const char *type;
    const CAgg *agg;
    const CDecl *decl;  /* what the expression names, if it names something */
} TRef;

typedef struct {
    const CScope *sc;
    const char *src;
    const CTok *t;
    int n;
    char casts[4][96];
    int ncast;
} Ev;

static int kw(const Ev *e, const CTok *t)
{
    return t->kind == CT_IDENT ? ckeyword(e->src + t->off, t->len) : KW_NONE;
}

/* Index of the bracket opening the one closed at i, or -1. */
static int open_of(const Ev *e, int i)
{
    int depth = 0;
    for (int j = i; j >= 0; j--) {
        const CTok *t = &e->t[j];
        if (t->kind != CT_PUNCT)
            continue;
        if (t->punct == ')' || t->punct == ']' || t->punct == '}')
            depth++;
        else if ((t->punct == '(' || t->punct == '[' || t->punct == '{') && --depth == 0)
            return j;
    }
    return -1;
}

/* Something called like a function: the declaration holding its parameters. */
static const CDecl *callable(const CScope *sc, const TRef *c)
{
    if (c->decl && c->decl->is_func)
        return c->decl;
    const char *type = c->type;
    for (int guard = 0; guard < GUARD && type && !c->agg; guard++) {
        const CDecl *td = find_typedef(sc, type, strlen(type));
        if (!td || td->agg)
            return NULL;
        if (td->is_func)
            return td;
        type = td->type;
    }
    return NULL;
}

/* A type name in a cast, tokens [a, b): (Foo *), (struct bar *), (const char *). */
static bool cast_type(Ev *e, int a, int b, TRef *r)
{
    char *buf = e->casts[e->ncast++ % 4];
    size_t n = 0;
    const CTok *name = NULL;
    bool tag = false;
    buf[0] = '\0';
    for (int j = a; j < b; j++) {
        const CTok *t = &e->t[j];
        if (is_p(t, '*'))
            continue;
        if (t->kind != CT_IDENT)
            return false;
        int k = kw(e, t);
        if (k == KW_QUAL)
            continue;
        if (k == KW_AGG && j + 1 < b && e->t[j + 1].kind == CT_IDENT) {
            n = (size_t)snprintf(buf, 96, "%.*s %.*s", (int)t->len, e->src + t->off,
                                 (int)e->t[j + 1].len, e->src + e->t[j + 1].off);
            tag = true;
            j++;
        } else if (k == KW_TYPE && !tag) {
            if (n && n + 1 < 96)
                buf[n++] = ' ';
            n += (size_t)snprintf(buf + n, 96 - n, "%.*s", (int)t->len, e->src + t->off);
        } else if (k == KW_NONE && !name) {
            name = t;
        } else {
            return false;
        }
    }
    if (!n && name) {
        if (!find_typedef(e->sc, e->src + name->off, name->len))
            return false; /* (x) is not a cast */
        snprintf(buf, 96, "%.*s", (int)name->len, e->src + name->off);
        n = 1;
    }
    if (!n)
        return false;
    *r = (TRef){ buf, NULL, NULL };
    return true;
}

/* Types the postfix expression that ends with token end. */
static bool eval(Ev *e, int end, int depth, TRef *r)
{
    if (end < 0 || depth > GUARD)
        return false;
    const CTok *t = &e->t[end];
    if (t->kind == CT_IDENT) {
        if (kw(e, t) != KW_NONE)
            return false;
        const char *name = e->src + t->off;
        if (end >= 2 && (is_p(&e->t[end - 1], '.') || is_p(&e->t[end - 1], CP_ARROW))) {
            TRef base;
            if (!eval(e, end - 2, depth + 1, &base))
                return false;
            const CAgg *a = resolve(e->sc, base.type, base.agg);
            const CDecl *f = a ? find_field(a, name, t->len, 0) : NULL;
            if (!f)
                return false;
            *r = (TRef){ f->type, f->agg, f };
            return true;
        }
        const CDecl *d = cs_lookup(e->sc, name, t->len);
        if (!d || d->kind == CK_TYPEDEF)
            return false;
        *r = (TRef){ d->type, d->agg, d };
        return true;
    }
    if (is_p(t, ']')) { /* a[i]: same type as a, one level less of pointer */
        int o = open_of(e, end);
        if (o < 1 || !eval(e, o - 1, depth + 1, r))
            return false;
        r->decl = NULL;
        return true;
    }
    if (is_p(t, ')')) {
        int o = open_of(e, end);
        if (o < 0)
            return false;
        const CTok *before = o > 0 ? &e->t[o - 1] : NULL;
        if (before && ((before->kind == CT_IDENT && kw(e, before) == KW_NONE) ||
                       is_p(before, ')') || is_p(before, ']'))) { /* a call */
            TRef c;
            if (!eval(e, o - 1, depth + 1, &c))
                return false;
            const CDecl *fn = callable(e->sc, &c);
            if (!fn || fn->kind == CK_MACRO)
                return false;
            *r = (TRef){ fn->type, fn->agg, NULL };
            return true;
        }
        /* ((Foo *)p) */
        if (o + 1 < end && is_p(&e->t[o + 1], '(')) {
            int k = o + 1, depth2 = 0;
            for (; k < end; k++) {
                if (is_p(&e->t[k], '('))
                    depth2++;
                else if (is_p(&e->t[k], ')') && --depth2 == 0)
                    break;
            }
            if (k < end - 1 && cast_type(e, o + 2, k, r))
                return true;
        }
        /* (expr), (*p) */
        if (end - 1 > o && eval(e, end - 1, depth + 1, r)) {
            r->decl = NULL;
            return true;
        }
        return false;
    }
    return false;
}

/* Tokens of the code before end: from the start of the function it is in, or
 * a few lines back outside functions. */
static int region_tokens(const CSense *s, size_t end, CTok **out)
{
    const CBody *b = s->cur ? body_at(s->cur, end) : NULL;
    size_t from;
    if (b && end - b->open < 65536) {
        from = b->open + 1;
    } else { /* enough for a long initializer table */
        from = end > 16384 ? end - 16384 : 0;
        while (from > 0 && s->text[from - 1] != '\n')
            from--;
    }
    return ctokenize(s->text, from, end, out);
}

/* The { of the initializer that token i is directly in, or -1. */
static int brace_of(const Ev *e, int i)
{
    int depth = 0;
    for (int k = i; k >= 0; k--) {
        const CTok *t = &e->t[k];
        if (t->kind != CT_PUNCT)
            continue;
        if (t->punct == ')' || t->punct == ']' || t->punct == '}')
            depth++;
        else if (t->punct == '(' || t->punct == '[' || t->punct == '{') {
            if (depth == 0)
                return t->punct == '{' ? k : -1;
            depth--;
        } else if (t->punct == ';' && depth == 0)
            return -1;
    }
    return -1;
}

/* The type an initializer's { stands for:
 *   Foo x = {            the declared variable
 *   (Foo){               a compound literal
 *   .field = {           a member of the enclosing initializer
 *   Foo arr[] = { {      an element of an array */
static bool brace_type(Ev *e, int b, int depth, TRef *r)
{
    if (b < 1 || depth > GUARD)
        return false;
    const CTok *p = &e->t[b - 1];
    if (is_p(p, ')')) {
        int o = open_of(e, b - 1);
        return o >= 0 && cast_type(e, o + 1, b - 1, r);
    }
    int k = b - 1;
    if (is_p(p, '=')) {
        k = b - 2;
        while (k >= 0 && is_p(&e->t[k], ']')) /* arr[4] = {, or a [2] = designator */
            k = open_of(e, k) - 1;
        if (k < 0)
            return false;
        const CTok *nm = &e->t[k];
        if (nm->kind == CT_IDENT && !(k >= 1 && is_p(&e->t[k - 1], '.'))) {
            const CDecl *d = cs_lookup(e->sc, e->src + nm->off, nm->len);
            if (!d)
                return false;
            *r = (TRef){ d->type, d->agg, d };
            return true;
        }
        if (nm->kind == CT_IDENT) { /* .field = { */
            int ob = brace_of(e, k - 2);
            TRef outer;
            if (ob < 0 || !brace_type(e, ob, depth + 1, &outer))
                return false;
            const CAgg *a = resolve(e->sc, outer.type, outer.agg);
            const CDecl *f = a ? find_field(a, e->src + nm->off, nm->len, 0) : NULL;
            if (!f)
                return false;
            *r = (TRef){ f->type, f->agg, f };
            return true;
        }
    }
    /* { {  or  , {  or  [2] = { : an element of an array */
    if (k >= 0 && (is_p(&e->t[k], '{') || is_p(&e->t[k], ','))) {
        int ob = brace_of(e, k);
        TRef outer;
        if (ob < 0 || !brace_type(e, ob, depth + 1, &outer) || !outer.decl || outer.decl->ptr < 1)
            return false;
        *r = (TRef){ outer.type, outer.agg, NULL };
        return true;
    }
    return false;
}

bool cs_members(const CSense *s, size_t end, void (*fn)(const CDecl *d, void *ctx), void *ctx)
{
    CTok *t;
    int n = region_tokens(s, end, &t);
    if (n < 2 || !(is_p(&t[n - 1], '.') || is_p(&t[n - 1], CP_ARROW))) {
        free(t);
        return false;
    }
    CScope sc;
    cs_scope_open(&sc, s, end);
    Ev e = { .sc = &sc, .src = s->text, .t = t, .n = n };
    TRef r;
    const CAgg *a = NULL;
    if (is_p(&t[n - 1], '.') && (is_p(&t[n - 2], '{') || is_p(&t[n - 2], ','))) {
        int b = brace_of(&e, n - 2); /* a designated initializer: { .x = 1, .y = 2 } */
        if (b >= 0 && brace_type(&e, b, 0, &r))
            a = resolve(&sc, r.type, r.agg);
    } else if (eval(&e, n - 2, 0, &r)) {
        a = resolve(&sc, r.type, r.agg);
    }
    if (a)
        each_field(a, fn, ctx, 0);
    cs_scope_close(&sc);
    free(t);
    return a != NULL;
}

/* ---- signatures ---- */

static void add(char *buf, size_t cap, size_t *n, const char *s)
{
    size_t l = strlen(s);
    if (*n + l >= cap)
        l = cap - 1 - *n;
    memcpy(buf + *n, s, l);
    *n += l;
    buf[*n] = '\0';
}

static void sig_text(const CDecl *fn, const char *name, int arg, CSig *out)
{
    char *b = out->text;
    size_t cap = sizeof out->text, n = 0;
    b[0] = '\0';
    out->hl0 = out->hl1 = -1;
    if (fn->kind != CK_MACRO && fn->type_text && fn->type_text[0]) {
        add(b, cap, &n, fn->type_text);
        if (b[n - 1] != '*')
            add(b, cap, &n, " ");
    }
    add(b, cap, &n, name);
    add(b, cap, &n, "(");
    int cur = arg < fn->nparams ? arg : -1;
    if (cur < 0 && fn->nparams > 0 && !fn->params[fn->nparams - 1].name &&
        fn->params[fn->nparams - 1].text && strcmp(fn->params[fn->nparams - 1].text, "...") == 0)
        cur = fn->nparams - 1; /* variadic */
    for (int i = 0; i < fn->nparams; i++) {
        if (i)
            add(b, cap, &n, ", ");
        if (i == cur)
            out->hl0 = (int)n;
        add(b, cap, &n, fn->params[i].text ? fn->params[i].text : "?");
        if (i == cur)
            out->hl1 = (int)n;
    }
    if (fn->nparams == 0 && fn->kind != CK_MACRO)
        add(b, cap, &n, "void");
    add(b, cap, &n, ")");
}

bool cs_signature(const CSense *s, size_t pos, CSig *out)
{
    CTok *t;
    int n = region_tokens(s, pos, &t);
    if (n < 0)
        return false;
    int depth = 0, arg = 0, open = -1;
    for (int k = n - 1; k >= 0 && open < 0; k--) {
        const CTok *c = &t[k];
        if (c->kind != CT_PUNCT)
            continue;
        switch (c->punct) {
        case ')': case ']': case '}':
            depth++;
            break;
        case '(': case '[': case '{':
            if (depth == 0) {
                if (c->punct != '(')
                    k = -1; /* inside [ ] or { }: no call */
                else
                    open = k;
            } else
                depth--;
            break;
        case ';':
            if (depth == 0)
                k = -1;
            break;
        case ',':
            if (depth == 0)
                arg++;
            break;
        }
    }
    bool ok = false;
    if (open > 0) {
        const CTok *callee = &t[open - 1];
        bool name = callee->kind == CT_IDENT && ckeyword(s->text + callee->off, callee->len) == KW_NONE;
        if (name || is_p(callee, ')') || is_p(callee, ']')) {
            CScope sc;
            cs_scope_open(&sc, s, pos);
            Ev e = { .sc = &sc, .src = s->text, .t = t, .n = n };
            TRef c;
            if (eval(&e, open - 1, 0, &c)) {
                const CDecl *fn = callable(&sc, &c);
                if (fn) {
                    char nm[64];
                    if (name)
                        snprintf(nm, sizeof nm, "%.*s", (int)callee->len, s->text + callee->off);
                    else
                        snprintf(nm, sizeof nm, "%s", fn->name ? fn->name : "");
                    sig_text(fn, nm, arg, out);
                    out->arg = arg;
                    out->open = t[open].off;
                    ok = true;
                }
            }
            cs_scope_close(&sc);
        }
    }
    free(t);
    return ok;
}

void cs_detail(const CDecl *d, char *buf, size_t cap)
{
    const char *s;
    char tmp[256];
    if (d->kind == CK_MACRO) {
        s = d->is_func ? d->text + 8 : d->type_text; /* "NAME(a, b)" without "#define " */
    } else if (d->is_func) {
        s = d->text;
    } else if (d->kind == CK_TYPEDEF) {
        snprintf(tmp, sizeof tmp, "typedef %s", d->type_text ? d->type_text : "");
        s = tmp;
    } else {
        s = d->type_text;
    }
    snprintf(buf, cap, "%s", s ? s : "");
}

/* ---- go to definition ---- */

static bool in_decls(const CDecl *d, const CDecl *arr, int n)
{
    uintptr_t p = (uintptr_t)d, a = (uintptr_t)arr;
    return n > 0 && p >= a && p < a + (size_t)n * sizeof *arr;
}

/* Does d live in f (a declaration, a parameter of one, or a struct field)? */
static bool owns(const CFile *f, const CDecl *d)
{
    if (in_decls(d, f->decls, f->ndecls))
        return true;
    for (int i = 0; i < f->ndecls; i++)
        if (in_decls(d, f->decls[i].params, f->decls[i].nparams))
            return true;
    for (int i = 0; i < f->naggs; i++)
        if (in_decls(d, f->aggs[i]->fields, f->aggs[i]->nfields))
            return true;
    return false;
}

static const CFile *owner(const CSense *s, const CDecl *d)
{
    if (s->cur && owns(s->cur, d))
        return s->cur;
    for (int i = 0; i < s->nfiles; i++)
        if (owns(s->files[i], d))
            return s->files[i];
    return NULL;
}

/* A function declaration that has a body in f. */
static bool has_body(const CFile *f, const CDecl *d)
{
    if (!in_decls(d, f->decls, f->ndecls))
        return false;
    int idx = (int)(d - f->decls);
    for (int i = 0; i < f->nbodies; i++)
        if (f->bodies[i].fn == idx)
            return true;
    return false;
}

typedef struct {
    const char *name;
    size_t n;
    const CDecl *found;
} FieldFind;

static void field_find(const CDecl *d, void *ctx)
{
    FieldFind *ff = ctx;
    if (!ff->found && name_is(d->name, ff->name, ff->n))
        ff->found = d;
}

#define MAX_DEFS 16

static void add_def(CDef *defs, int *n, const CFile *f, size_t off)
{
    for (int i = 0; i < *n; i++)
        if (defs[i].file == f && defs[i].off == off)
            return;
    if (*n < MAX_DEFS)
        defs[(*n)++] = (CDef){ f, off };
}

bool cs_definition(const CSense *s, size_t start, size_t end, CDef *out)
{
    const char *name = s->text + start;
    size_t n = end - start;
    if (n == 0)
        return false;

    /* a member: after . or -> (spaces and line breaks allowed in between) */
    size_t p = start;
    while (p > 0 && (s->text[p - 1] == ' ' || s->text[p - 1] == '\t' || s->text[p - 1] == '\n' ||
                     s->text[p - 1] == '\r'))
        p--;
    if ((p >= 1 && s->text[p - 1] == '.') || (p >= 2 && s->text[p - 1] == '>' && s->text[p - 2] == '-')) {
        FieldFind ff = { name, n, NULL };
        if (!cs_members(s, p, field_find, &ff) || !ff.found)
            return false;
        const CFile *f = owner(s, ff.found);
        if (!f)
            return false;
        *out = (CDef){ f, ff.found->off };
        return true;
    }

    /* a local or a parameter: declared in this file */
    CScope sc;
    cs_scope_open(&sc, s, start);
    const CDecl *d = cs_lookup(&sc, name, n);
    if (d && (owns(&sc.locals, d) || (sc.fn && in_decls(d, sc.fn->params, sc.fn->nparams)))) {
        *out = (CDef){ s->cur, d->off };
        cs_scope_close(&sc);
        return true;
    }
    cs_scope_close(&sc);
    if (!d)
        return false;

    /* a global: bodies first, then what lookup found, then the other declarations */
    CDef defs[MAX_DEFS];
    int nd = 0;
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 1) {
            const CFile *f = owner(s, d);
            if (f)
                add_def(defs, &nd, f, d->off);
            continue;
        }
        for (int i = -1; i < s->nfiles; i++) {
            const CFile *f = i < 0 ? s->cur : s->files[i];
            if (!f)
                continue;
            for (const CDecl *c = cfile_find(f, name, n); c; c = cfile_next(f, c)) {
                if (c->kind == CK_LOCAL || c->kind == CK_PARAM || c->kind == CK_FIELD)
                    continue;
                if (i >= 0 && c->is_static && c != d)
                    continue; /* another file's own */
                if (pass == 0 ? has_body(f, c) : !has_body(f, c))
                    add_def(defs, &nd, f, c->off);
            }
        }
    }
    if (nd == 0)
        return false;
    int pick = 0;
    for (int i = 0; i < nd; i++)
        if (defs[i].file == s->cur && defs[i].off == start) {
            pick = (i + 1) % nd;
            break;
        }
    *out = defs[pick];
    return true;
}

/* ---- what a name refers to ---- */

static bool word_before(const char *text, size_t p, const char *w)
{
    size_t n = strlen(w);
    if (p < n || strncmp(text + p - n, w, n) != 0)
        return false;
    char c = p > n ? text[p - n - 1] : ' ';
    return !(c == '_' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
}

static const CDecl *decl_at(const CDecl *v, int n, size_t off, const char *name, size_t len)
{
    for (int i = 0; i < n; i++)
        if (v[i].off == off && name_is(v[i].name, name, len))
            return &v[i];
    return NULL;
}

/* The local that is declared right at start, if one is. The parser needs to see what
 * comes after the name to know a declaration. */
static bool local_declared_at(const CSense *s, size_t start, size_t end)
{
    for (int pass = 0; pass < 2; pass++) {
        const char *stops = pass ? ";" : ";=,)[";
        size_t p = end;
        while (p < s->len && !strchr(stops, s->text[p]) && s->text[p] != '\0')
            p++;
        if (p >= s->len)
            return false;
        CScope sc;
        cs_scope_open(&sc, s, p + 1);
        bool found = decl_at(sc.locals.decls, sc.locals.ndecls, start, s->text + start, end - start) != NULL;
        cs_scope_close(&sc);
        if (found)
            return true;
    }
    return false;
}

CRef cs_resolve(const CSense *s, size_t start, size_t end)
{
    CRef none = { CR_NONE, NULL, 0, NULL, false };
    const char *text = s->text, *name = text + start;
    size_t n = end - start, p = start, q = end;
    if (n == 0 || !s->cur)
        return none;
    while (p > 0 && strchr(" \t\r\n", text[p - 1]) && text[p - 1])
        p--;
    while (q < s->len && (text[q] == ' ' || text[q] == '\t'))
        q++;
    if (word_before(text, p, "struct") || word_before(text, p, "union") || word_before(text, p, "enum"))
        return (CRef){ CR_TAG, NULL, 0, NULL, false };
    char prev = p > 0 ? text[p - 1] : ';';
    if (word_before(text, p, "goto") || (q < s->len && text[q] == ':' && strchr(";{}:", prev)))
        return none; /* a label */

    if (prev == '.' || (prev == '>' && p >= 2 && text[p - 2] == '-')) {
        FieldFind ff = { name, n, NULL };
        const CFile *f = cs_members(s, p, field_find, &ff) && ff.found ? owner(s, ff.found) : NULL;
        if (!f)
            return (CRef){ CR_MEMBER, NULL, 0, NULL, false };
        return (CRef){ CR_FIELD, f, ff.found->off, ff.found, false };
    }

    /* the declaration of a member or a parameter */
    for (int i = 0; i < s->cur->naggs; i++) {
        const CAgg *a = s->cur->aggs[i];
        const CDecl *d = a->is_enum ? NULL : decl_at(a->fields, a->nfields, start, name, n);
        if (d)
            return (CRef){ CR_FIELD, s->cur, start, d, false };
        for (int k = 0; k < a->nfields; k++) /* of a function pointer */
            if ((d = decl_at(a->fields[k].params, a->fields[k].nparams, start, name, n)) != NULL)
                return (CRef){ CR_LOCAL, s->cur, start, d, false };
    }
    for (int i = 0; i < s->cur->ndecls; i++) {
        const CDecl *d = decl_at(s->cur->decls[i].params, s->cur->decls[i].nparams, start, name, n);
        if (d)
            return (CRef){ CR_LOCAL, s->cur, start, d, false };
    }

    if (body_at(s->cur, start)) {
        if (local_declared_at(s, start, end))
            return (CRef){ CR_LOCAL, s->cur, start, NULL, false };
        CScope sc;
        cs_scope_open(&sc, s, start);
        const CDecl *d = cs_lookup(&sc, name, n);
        bool local = d && (in_decls(d, sc.locals.decls, sc.locals.ndecls) ||
                           (sc.fn && in_decls(d, sc.fn->params, sc.fn->nparams)));
        size_t off = local ? d->off : 0;
        cs_scope_close(&sc);
        if (local)
            return (CRef){ CR_LOCAL, s->cur, off, NULL, false };
    }

    CRef r = { CR_GLOBAL, NULL, 0, NULL, false };
    CScope sc = { .s = s };
    r.decl = cs_lookup(&sc, name, n);
    if (r.decl) {
        r.file = owner(s, r.decl);
        r.off = r.decl->off;
    }
    for (const CDecl *d = cfile_find(s->cur, name, n); d; d = cfile_next(s->cur, d))
        r.is_private |= d->is_static && (d->kind == CK_FUNC || d->kind == CK_VAR);
    return r;
}
