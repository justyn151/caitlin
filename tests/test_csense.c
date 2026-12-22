/* test_csense.c - the C parser and completion queries: struct members after
 * . and ->, locals and scopes, signatures, macros, attribute-heavy headers,
 * and real code (cedit's own sources, the SDL3 headers). */
#include "../src/csense.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int failures, checks;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
            failures++;                                     \
        }                                                   \
    } while (0)

/* ---- a document with | marking the cursor, plus headers ---- */

static CFile g_hdr[8];
static const CFile *g_hdrp[8];
static int g_nhdr;
static const char *g_hdrsrc[8];
static CFile g_cur;
static char g_text[1 << 16];
static size_t g_len, g_pos;

static void headers(const char *const *srcs, int n)
{
    for (int i = 0; i < g_nhdr; i++)
        cfile_free(&g_hdr[i]);
    g_nhdr = 0;
    for (int i = 0; i < n; i++) {
        cparse_file(srcs[i], strlen(srcs[i]), &g_hdr[i]);
        g_hdrp[i] = &g_hdr[i];
        g_hdrsrc[i] = srcs[i];
        g_nhdr++;
    }
}

static CSense doc(const char *src)
{
    g_len = 0;
    g_pos = 0;
    for (const char *s = src; *s; s++) {
        if (*s == '|')
            g_pos = g_len;
        else
            g_text[g_len++] = *s;
    }
    g_text[g_len] = '\0';
    cfile_free(&g_cur);
    cparse_file(g_text, g_len, &g_cur);
    return (CSense){ g_hdrp, g_nhdr, &g_cur, g_text, g_len };
}

static void collect(const CDecl *d, void *ctx)
{
    char *out = ctx;
    if (*out)
        strcat(out, ",");
    strcat(out, d->name);
}

/* The members offered at the cursor, comma separated ("?" when unknown). */
static const char *members(const char *src)
{
    static char out[4096];
    out[0] = '\0';
    CSense s = doc(src);
    if (!cs_members(&s, g_pos, collect, out))
        strcpy(out, "?");
    return out;
}

static const char *sig(const char *src, int *arg, char *hl)
{
    static CSig sg;
    CSense s = doc(src);
    if (!cs_signature(&s, g_pos, &sg))
        return "-";
    if (arg)
        *arg = sg.arg;
    if (hl) {
        if (sg.hl0 >= 0)
            sprintf(hl, "%.*s", sg.hl1 - sg.hl0, sg.text + sg.hl0);
        else
            strcpy(hl, "");
    }
    return sg.text;
}

#define MEMBERS(src, want) do { const char *got = members(src); \
    CHECK(strcmp(got, want) == 0, "members: got \"%s\", want \"%s\"", got, want); } while (0)

static const char *TYPES =
    "typedef struct { int x, y; } Point;\n"
    "struct Rect { Point pos; int w, h; };\n"
    "typedef struct Rect Rect;\n"
    "Rect *get_rect(int i);\n";

static void test_members(void)
{
    const char *h[] = { TYPES };
    headers(h, 1);
    MEMBERS("void f(Rect *r) { r->| }", "pos,w,h");
    MEMBERS("void f(Rect *r) { r->pos.| }", "x,y");
    MEMBERS("void f(Rect *r) { int n = r->pos.|x; }", "x,y");
    MEMBERS("void f(void) { Rect r; Point *pts[4]; pts[0]->| }", "x,y");
    MEMBERS("void f(void) { { Point p; } Rect p; p.| }", "pos,w,h");
    MEMBERS("void f(void) { Rect p; { Point p; p.| } }", "x,y");
    MEMBERS("void a(void) { Point p; }\nvoid b(void) { Rect p; p.| }", "pos,w,h");
    MEMBERS("void f(void) { get_rect(3)->| }", "pos,w,h");
    MEMBERS("void f(void) { get_rect(3)->pos.| }", "x,y");
    MEMBERS("void f(void *p) { ((Rect *)p)->| }", "pos,w,h");
    MEMBERS("void f(void *p) { ((struct Rect *)p)->pos.| }", "x,y");
    MEMBERS("void f(Rect **pp) { (*pp)->| }", "pos,w,h");
    MEMBERS("void f(int n) { for (int i = 0; i < n; i++) { Rect *r = get_rect(i); r->| } }", "pos,w,h");
    MEMBERS("void f(void) { Point a, *b, c[3]; b->| }", "x,y");
    MEMBERS("void f(void) { Point a, *b, c[3]; c[1].| }", "x,y");
    MEMBERS("void f(void) { const Rect *const r = 0; r->| }", "pos,w,h");
    MEMBERS("void f(void) { struct L { int q; } l; l.| }", "q");
    MEMBERS("struct S { Point pts[8]; };\nvoid f(struct S *s) { s->pts[2].| }", "x,y");
    MEMBERS("struct V { int kind; union { int i; float f; }; struct { int a; } named; };\n"
            "void f(struct V v) { v.| }", "kind,i,f,named");
    MEMBERS("struct V { int kind; union { int i; float f; }; struct { int a; } named; };\n"
            "void f(struct V v) { v.named.| }", "a");
    MEMBERS("static struct { int n; struct { bool open; int len; } find; } A;\n"
            "void f(void) { A.find.| }", "open,len");
    MEMBERS("static struct { int n; struct { bool open; int len; } find; } A;\n"
            "void f(void) { if (A.find.open) A.| }", "n,find");
    /* a function being typed: braces don't match yet */
    MEMBERS("void f(Rect *r) {\n    if (r) {\n        r->|\nvoid g(void) { }\n", "pos,w,h");
    /* globals, and code outside functions */
    MEMBERS("Rect g_r;\nvoid f(void) { g_r.| }", "pos,w,h");
    MEMBERS("Rect g_r;\nint n = sizeof g_r.|", "pos,w,h");
    /* unknown: nothing offered */
    MEMBERS("void f(void) { 1.| }", "?");
    MEMBERS("void f(void) { nothing->| }", "?");
    MEMBERS("void f(int x) { x.| }", "?");
    /* a struct body after a typedef of its pointer */
    MEMBERS("typedef struct Node *NodeRef;\nstruct Node { int val; NodeRef next; };\n"
            "void f(NodeRef n) { n->next->| }", "val,next");
    /* K&R-ish macros around a function don't hide its body */
    MEMBERS("#define API\nAPI void f(Rect *r) { r->| }", "pos,w,h");
    /* #if: 0 is skipped; an unknown condition reads the first branch */
    MEMBERS("#if 0\nstruct W { int no; };\n#endif\n#ifdef SOME_FEATURE\nstruct W { int first; };\n"
            "#else\nstruct W { int second; };\n#endif\nvoid f(struct W *w) { w->| }", "first");
    MEMBERS("#if 0\nstruct W { int no; };\n#else\nstruct W { int yes; };\n#endif\n"
            "void f(struct W *w) { w->| }", "yes");
    /* the platform cedit runs on decides _WIN32 / __linux__ / __APPLE__ branches */
#if defined(_WIN32)
    const char *host = "win";
#elif defined(__APPLE__)
    const char *host = "mac";
#else
    const char *host = "lin";
#endif
    MEMBERS("#ifdef _WIN32\nstruct W { int win; };\n#elif defined(__APPLE__) && defined(__MACH__)\n"
            "struct W { int mac; };\n#else\nstruct W { int lin; };\n#endif\nvoid f(struct W *w) { w->| }", host);
    MEMBERS("#if !defined(_WIN32) && !defined(__APPLE__)\nstruct W { int lin; };\n#elif defined _WIN32\n"
            "struct W { int win; };\n#else\nstruct W { int mac; };\n#endif\nvoid f(struct W *w) { w->| }", host);
    /* macros defined earlier in the file, values and #undef */
    MEMBERS("#define USE_FAST 0\n#if USE_FAST\nstruct W { int fast; };\n#else\nstruct W { int slow; };\n#endif\n"
            "void f(struct W *w) { w->| }", "slow");
    MEMBERS("#define LEVEL 3\n#if LEVEL >= 2 && LEVEL < 10\nstruct W { int hi; };\n#else\nstruct W { int lo; };\n#endif\n"
            "void f(struct W *w) { w->| }", "hi");
    MEMBERS("#define OPT\n#undef OPT\n#ifdef OPT\nstruct W { int on; };\n#else\nstruct W { int off; };\n#endif\n"
            "void f(struct W *w) { w->| }", "off");
    MEMBERS("#if !(!defined(__clang_analyzer__) && !defined(__cplusplus))\nstruct W { int tool; };\n#else\n"
            "struct W { int real; };\n#endif\nvoid f(struct W *w) { w->| }", "real");
    MEMBERS("#if __STDC_VERSION__ >= 201112L\nstruct W { int c11; };\n#else\nstruct W { int c89; };\n#endif\n"
            "void f(struct W *w) { w->| }", "c11");
    MEMBERS("#if 0\n#if 1\nstruct W { int a; };\n#else\nstruct W { int b; };\n#endif\n#else\n"
            "struct W { int c; };\n#endif\nvoid f(struct W *w) { w->| }", "c");
    /* designated initializers */
    MEMBERS("void f(void) { Rect r = { .| }", "pos,w,h");
    MEMBERS("void f(void) { Rect r = { .w = 1, .| }", "pos,w,h");
    MEMBERS("void f(void) { Rect r = { .pos = { .| }", "x,y");
    MEMBERS("void f(void) { Rect r = { .w = 2, .pos = { .x = 1, .| }", "x,y");
    MEMBERS("void f(void) { g((Point){ .| }", "x,y");
    MEMBERS("void f(void) { return (Rect){ .w = f(1, 2), .| }", "pos,w,h");
    MEMBERS("const Rect table[] = { { .w = 1 }, { .| }", "pos,w,h");
    MEMBERS("const Rect table[] = { [0] = { .| }", "pos,w,h");
    MEMBERS("static const Rect g_r = {\n    .w = 3,\n    .| }", "pos,w,h");
    MEMBERS("void f(void) { int a[] = { 1, 2 }; .| }", "?");
    /* bitfields, arrays of pointers, function pointers as members */
    MEMBERS("struct B { unsigned a : 3, b : 5; char *names[4]; void (*cb)(int); };\n"
            "void f(struct B *b) { b->| }", "a,b,names,cb");
    /* extern "C" blocks */
    MEMBERS("#ifdef __cplusplus\nextern \"C\" {\n#endif\nstruct E { int e; };\n"
            "#ifdef __cplusplus\n}\n#endif\nvoid f(struct E *e) { e->| }", "e");
}

#define SIG(src, want, want_arg, want_hl) do { int arg = -1; char hl[256] = ""; \
    const char *got = sig(src, &arg, hl); \
    CHECK(strcmp(got, want) == 0, "signature: got \"%s\", want \"%s\"", got, want); \
    if (strcmp(want, "-") != 0) { \
        CHECK(arg == (want_arg), "argument: got %d, want %d", arg, want_arg); \
        CHECK(strcmp(hl, want_hl) == 0, "highlight: got \"%s\", want \"%s\"", hl, want_hl); } } while (0)

static void test_signatures(void)
{
    const char *h[] = {
        TYPES,
        "int add(int a, int b);\n"
        "int printf(const char *fmt, ...);\n"
        "#define MAX(a, b) ((a) > (b) ? (a) : (b))\n"
        "typedef void (*Callback)(int code, void *user);\n"
        "struct Ops { int (*draw)(void *ctx, int x); Callback done; };\n"
        "void none(void);\n"
        "char *(*get_alloc(void))(size_t);\n",
    };
    headers(h, 2);
    SIG("void f(void) { add(|", "int add(int a, int b)", 0, "int a");
    SIG("void f(void) { add(1, |", "int add(int a, int b)", 1, "int b");
    SIG("void f(void) { add(g(1, 2), |", "int add(int a, int b)", 1, "int b");
    SIG("void f(void) { add(\"a,b\", |", "int add(int a, int b)", 1, "int b");
    SIG("void f(void) { add(x[1, 2], |", "int add(int a, int b)", 1, "int b");
    SIG("void f(void) { printf(\"%d %d\", add(1, 2), |", "int printf(const char *fmt, ...)", 2, "...");
    SIG("void f(void) { printf(\"%d\", add(1, |", "int add(int a, int b)", 1, "int b");
    SIG("void f(void) { MAX(1, |", "MAX(a, b)", 1, "b");
    SIG("void f(Callback cb) { cb(|", "void cb(int code, void *user)", 0, "int code");
    SIG("void f(struct Ops *o) { o->draw(0, |", "int draw(void *ctx, int x)", 1, "int x");
    SIG("void f(struct Ops *o) { o->done(|", "void done(int code, void *user)", 0, "int code");
    SIG("void f(void) { none(|", "void none(void)", 0, "");
    SIG("void f(void) { int (*fp)(char c) = 0; fp(|", "int fp(char c)", 0, "char c");
    SIG("void f(int a, int b) { if (|", "-", 0, "");
    SIG("void f(void) { add(1, 2); |", "-", 0, "");
    SIG("void f(void) { unknown(|", "-", 0, "");
    SIG("void f(void) { add(1, 2) + |", "-", 0, "");
    SIG("void f(void) { int x[] = { add(|", "int add(int a, int b)", 0, "int a");
    SIG("void f(void) { get_rect(add(1, |", "int add(int a, int b)", 1, "int b");
}

static void test_declarations(void)
{
    const char *h[] = {
        "#define SDL_DECLSPEC __attribute__((visibility(\"default\")))\n"
        "#define SDLCALL\n"
        "extern SDL_DECLSPEC bool SDLCALL SDL_Init(SDL_InitFlags flags);\n"
        "extern SDL_DECLSPEC SDL_Window * SDLCALL SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags);\n"
        "extern SDL_DECLSPEC int SDLCALL SDL_snprintf(SDL_OUT_Z_CAP(maxlen) char *text, size_t maxlen, "
        "SDL_PRINTF_FORMAT_STRING const char *fmt, ...) SDL_PRINTF_VARARG_FUNC(3);\n"
        "extern SDL_DECLSPEC SDL_MALLOC SDL_ALLOC_SIZE(1) void * SDLCALL SDL_malloc(size_t size);\n"
        "SDL_FORCE_INLINE bool SDL_size_mul_check_overflow(size_t a, size_t b, size_t *ret) { return a; }\n"
        "typedef struct SDL_Rect { int x, y; int w, h; } SDL_Rect;\n"
        "typedef union SDL_Event { Uint32 type; SDL_KeyboardEvent key; Uint8 padding[128]; } SDL_Event;\n"
        "typedef struct SDL_KeyboardEvent { SDL_EventType type; SDL_Keycode key; SDL_Keymod mod; bool down; } SDL_KeyboardEvent;\n"
        "__attribute__((noreturn)) void die(const char *msg);\n"
        "static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v; }\n"
        "enum Color { RED, GREEN = 5, BLUE };\n"
        "typedef enum { MODE_A, MODE_B } Mode;\n"
        "extern const char *const names[];\n"
        "int (*handlers[4])(int);\n"
        "static int counter = 0, *pcounter = &counter;\n"
        "_Static_assert(sizeof(int) == 4, \"int\");\n"
        "struct { int a; } anon_var;\n"
        "#define VERSION 3\n"
        "#define CONCAT(a, b) a##b\n"
        "#define LOG(fmt, ...) printf(fmt, __VA_ARGS__)\n"
        "int no_params();\n"
        "void takes_fn(void (*cb)(int, char *), int (*)(void));\n"
        "void takes_arr(int n, char buf[static 32], const struct SDL_Rect *rects);\n",
    };
    headers(h, 1);
    CSense s = doc("void f(void) { SDL_Event e; SDL_Rect r; e.key.| }");
    CScope sc;
    cs_scope_open(&sc, &s, g_pos);
    struct { const char *name; const char *detail; } want[] = {
        { "SDL_Init", "bool SDL_Init(SDL_InitFlags flags)" },
        { "SDL_CreateWindow", "SDL_Window *SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags)" },
        { "SDL_snprintf", "int SDL_snprintf(char *text, size_t maxlen, const char *fmt, ...)" },
        { "SDL_malloc", "void *SDL_malloc(size_t size)" },
        { "SDL_size_mul_check_overflow", "bool SDL_size_mul_check_overflow(size_t a, size_t b, size_t *ret)" },
        { "SDL_Rect", "typedef struct SDL_Rect" },
        { "die", "void die(const char *msg)" },
        { "clampi", "int clampi(int v, int lo, int hi)" },
        { "GREEN", "enum Color" },
        { "MODE_B", "enum" },
        { "Mode", "typedef enum {...}" },
        { "names", "const char *const[]" },
        { "counter", "int" },
        { "pcounter", "int *" },
        { "anon_var", "struct {...}" },
        { "VERSION", "3" },
        { "CONCAT", "CONCAT(a, b)" },
        { "LOG", "LOG(fmt, ...)" },
        { "no_params", "int no_params()" },
        { "takes_fn", "void takes_fn(void (*cb)(int, char *), int (*)(void))" },
        { "takes_arr", "void takes_arr(int n, char buf[static 32], const struct SDL_Rect *rects)" },
        { "e", "SDL_Event" },
        { "r", "SDL_Rect" },
    };
    for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
        const CDecl *d = cs_lookup(&sc, want[i].name, strlen(want[i].name));
        char det[256] = "(not found)";
        if (d)
            cs_detail(d, det, sizeof det);
        CHECK(strcmp(det, want[i].detail) == 0, "%s: got \"%s\", want \"%s\"", want[i].name, det, want[i].detail);
    }
    const CDecl *h4 = cs_lookup(&sc, "handlers", 8);
    CHECK(h4 && h4->is_func, "handlers is a function pointer array");
    const CDecl *sa = cs_lookup(&sc, "_Static_assert", 14);
    CHECK(!sa, "_Static_assert is not a declaration");
    cs_scope_close(&sc);
    MEMBERS("void f(void) { SDL_Event e; e.key.| }", "type,key,mod,down");
    MEMBERS("void f(void) { SDL_Event e; e.| }", "type,key,padding");
    MEMBERS("void f(SDL_Rect *r) { r->| }", "x,y,w,h");
    SIG("void f(void) { SDL_CreateWindow(\"t\", |",
        "SDL_Window *SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags)", 1, "int w");
    SIG("void f(void) { SDL_snprintf(buf, sizeof buf, \"%d\", |",
        "int SDL_snprintf(char *text, size_t maxlen, const char *fmt, ...)", 3, "...");
}

static void test_locals(void)
{
    const char *h[] = { TYPES };
    headers(h, 1);
    CSense s = doc("int g;\nvoid f(int a, Rect *r) {\n  int b = 1;\n  { int hidden; }\n"
                   "  for (int i = 0; i < 3; i++) { int inner; }\n  Point *p = 0, q;\n  |\n}\n");
    CScope sc;
    cs_scope_open(&sc, &s, g_pos);
    char names[256] = "";
    cs_each_local(&sc, collect, names);
    CHECK(strcmp(names, "q,p,b,a,r") == 0, "locals: got \"%s\"", names);
    const CDecl *d = cs_lookup(&sc, "g", 1);
    CHECK(d && d->kind == CK_VAR, "global g");
    d = cs_lookup(&sc, "p", 1);
    CHECK(d && d->kind == CK_LOCAL && d->ptr == 1 && strcmp(d->type, "Point") == 0, "p is Point *");
    d = cs_lookup(&sc, "q", 1);
    CHECK(d && d->ptr == 0 && strcmp(d->type, "Point") == 0, "q is Point");
    cs_scope_close(&sc);

    /* statements that aren't declarations */
    s = doc("void f(int x, int y) {\n  x * y;\n  foo(bar);\n  a = b;\n  return x;\n"
            "  label: x++;\n  Rect r;\n  |\n}\n");
    cs_scope_open(&sc, &s, g_pos);
    names[0] = '\0';
    cs_each_local(&sc, collect, names);
    CHECK(strcmp(names, "r,x,y") == 0, "locals: got \"%s\"", names);
    cs_scope_close(&sc);
}

/* ---- real code ---- */

static char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *s = malloc((size_t)n + 1);
    if (s && fread(s, 1, (size_t)n, f) != (size_t)n) {
        free(s);
        s = NULL;
    }
    if (s)
        s[n] = '\0';
    fclose(f);
    *len = (size_t)n;
    return s;
}

/* Offset just after the n-th occurrence of needle in text (after `in` if given). */
static size_t after(const char *text, const char *in, const char *needle)
{
    const char *from = in ? strstr(text, in) : text;
    const char *at = from ? strstr(from, needle) : NULL;
    return at ? (size_t)(at - text) + strlen(needle) : 0;
}

static bool has_member(const CSense *s, size_t end, const char *name)
{
    char out[8192] = "";
    if (!cs_members(s, end, collect, out))
        return false;
    char want[96];
    snprintf(want, sizeof want, ",%s,", name);
    char all[8200];
    snprintf(all, sizeof all, ",%s,", out);
    return strstr(all, want) != NULL;
}

static double now_s(void)
{
    return (double)clock() / CLOCKS_PER_SEC;
}

static void test_real_code(void)
{
    static const char *srcs[] = {
        "src/app.h", "src/buffer.h", "src/doc.h", "src/screen.h", "src/ui.h", "src/theme.h",
        "src/platform.h", "src/syntax.h", "src/explorer.h", "src/settings.h", "src/build.h",
        "src/process.h", "src/render.h", "src/cparse.h", "src/csense.h",
    };
    enum { NS = sizeof srcs / sizeof srcs[0] };
    static CFile files[NS + 200];
    static const CFile *fp[NS + 200];
    static char *texts[NS + 200];
    int nf = 0;
    size_t bytes = 0;
    double t0 = now_s();
    for (int i = 0; i < NS; i++) {
        size_t len;
        texts[nf] = read_file(srcs[i], &len);
        if (!texts[nf])
            continue;
        cparse_file(texts[nf], len, &files[nf]);
        fp[nf] = &files[nf];
        nf++;
        bytes += len;
    }
    size_t alen;
    char *app = read_file("src/app.c", &alen);
    CHECK(app != NULL, "src/app.c readable");
    if (!app)
        return;
    CFile cur;
    cparse_file(app, alen, &cur);
    bytes += alen;
    double t1 = now_s();
    CSense s = { fp, nf, &cur, app, alen };

    /* in ac_update: `Doc *d = tab_doc(t);` ... `AC.` */
    size_t pos = after(app, "static void ac_update(bool manual)", "Cur *c = primary(t);");
    CHECK(pos > 0, "found ac_update");
    size_t ac = after(app, "static void ac_update(bool manual)", "bool was_open = AC.");
    CHECK(has_member(&s, ac, "items") && has_member(&s, ac, "sel"), "AC. members");
    size_t c_ = after(app, "static void ac_update(bool manual)", "size_t head = c->");
    CHECK(has_member(&s, c_, "head") && has_member(&s, c_, "goal"), "c-> (Cur) members");
    size_t dbuf = after(app, "static void ac_update(bool manual)", "is_word_byte(buf_at(&d->");
    CHECK(has_member(&s, dbuf, "buf") && has_member(&s, dbuf, "is_c"), "d-> (Doc, from doc.h) members");
    size_t find = after(app, "static void draw_pane(Screen *s, int pi, bool focused)", "A.find.");
    CHECK(has_member(&s, find, "open") && has_member(&s, find, "pane"), "A.find. members");
    size_t rect = after(app, "static void draw_pane(Screen *s, int pi, bool focused)", "Rect r = p->");
    CHECK(has_member(&s, rect, "rect") && has_member(&s, rect, "tabs"), "p-> (Pane) members");
    size_t th = after(app, "static void draw_autocomplete(Screen *s, Pane *p, Tab *tab, int skip)", "t->dialog_fg, t->");
    CHECK(has_member(&s, th, "dialog_bg") && has_member(&s, th, "keyword"), "t-> (const Theme *) members");
    size_t ev = after(app, "bool app_handle(const Event *ev)", "if (ev->");
    CHECK(has_member(&s, ev, "type") && has_member(&s, ev, "key"), "ev-> (Event, platform.h) members");
    size_t panes = after(app, "static void draw_pane(Screen *s, int pi, bool focused)", "Pane *p = &A.panes[pi];");
    (void)panes;

    /* a call: screen_text(s, x + 2, ... */
    size_t call = after(app, "static void draw_autocomplete(Screen *s, Pane *p, Tab *tab, int skip)", "screen_text(s, x + 2, ");
    CSig sg = { 0 };
    CHECK(cs_signature(&s, call, &sg) && sg.arg == 2, "screen_text signature");
    CHECK(strstr(sg.text, "screen_text(Screen *s, int x, int y, int max_w, const char *utf8") != NULL,
          "screen_text text: %s", sg.text);

    /* every function in app.c has a body, and their count is plausible */
    int funcs = 0;
    for (int i = 0; i < cur.ndecls; i++)
        funcs += cur.decls[i].kind == CK_FUNC;
    CHECK(cur.nbodies >= 270 && funcs >= cur.nbodies, "app.c: %d bodies, %d functions", cur.nbodies, funcs);
    printf("   app.c: %d declarations, %d function bodies, %d structs/unions/enums\n",
           cur.ndecls, cur.nbodies, cur.naggs);

    /* the SDL3 headers */
    const char *sdl_dir = "vendor/SDL3/windows/x86_64-w64-mingw32/include/SDL3/";
    static const char *sdl[] = {
        "SDL_stdinc.h", "SDL_video.h", "SDL_events.h", "SDL_keyboard.h", "SDL_render.h",
        "SDL_rect.h", "SDL_surface.h", "SDL_pixels.h", "SDL_init.h", "SDL_audio.h",
        "SDL_gpu.h", "SDL_iostream.h", "SDL_filesystem.h", "SDL_mouse.h", "SDL_keycode.h",
        "SDL_scancode.h", "SDL_timer.h", "SDL_hints.h", "SDL_begin_code.h", "SDL_platform_defines.h",
    };
    int sdl_files = 0;
    double t2 = now_s();
    for (size_t i = 0; i < sizeof sdl / sizeof sdl[0]; i++) {
        char path[256];
        snprintf(path, sizeof path, "%s%s", sdl_dir, sdl[i]);
        size_t len;
        texts[nf] = read_file(path, &len);
        if (!texts[nf])
            continue;
        cparse_file(texts[nf], len, &files[nf]);
        fp[nf] = &files[nf];
        nf++;
        sdl_files++;
        bytes += len;
    }
    double t3 = now_s();
    if (sdl_files) {
        s.nfiles = nf;
        CSense t = s;
        static char code[] = "void f(SDL_Window *w) { SDL_Event e; SDL_Rect r; SDL_FRect fr; "
                             "e.key.|; r.|; e.motion.|; SDL_CreateWindow(\"x\", |";
        char *bars[4];
        size_t clen = 0;
        int nb = 0;
        static char ctext[512];
        for (char *c = code; *c; c++) {
            if (*c == '|')
                bars[nb++] = ctext + clen;
            else
                ctext[clen++] = *c;
        }
        ctext[clen] = '\0';
        CFile cf;
        cparse_file(ctext, clen, &cf);
        t.cur = &cf;
        t.text = ctext;
        t.len = clen;
        CHECK(has_member(&t, (size_t)(bars[0] - ctext), "scancode") &&
              has_member(&t, (size_t)(bars[0] - ctext), "mod"), "SDL_Event.key members");
        CHECK(has_member(&t, (size_t)(bars[1] - ctext), "w"), "SDL_Rect members");
        CHECK(has_member(&t, (size_t)(bars[2] - ctext), "xrel"), "SDL_Event.motion members");
        CHECK(cs_signature(&t, (size_t)(bars[3] - ctext), &sg) && sg.arg == 1, "SDL_CreateWindow signature");
        CHECK(strcmp(sg.text, "SDL_Window *SDL_CreateWindow(const char *title, int w, int h, SDL_WindowFlags flags)") == 0,
              "SDL_CreateWindow: %s", sg.text);
        CScope sc;
        cs_scope_open(&sc, &t, 0);
        static const char *fns[] = { "SDL_RenderTexture", "SDL_PollEvent", "SDL_GetWindowSize",
                                     "SDL_CreateGPUDevice", "SDL_malloc", "SDL_strlcpy", "SDL_snprintf" };
        for (size_t i = 0; i < sizeof fns / sizeof fns[0]; i++) {
            const CDecl *d = cs_lookup(&sc, fns[i], strlen(fns[i]));
            char det[256] = "(not found)";
            if (d)
                cs_detail(d, det, sizeof det);
            CHECK(d && d->kind == CK_FUNC && strstr(det, "SDL_DECLSPEC") == NULL && strstr(det, "SDLCALL") == NULL,
                  "%s: %s", fns[i], det);
            if (i < 3)
                printf("   %s\n", det);
        }
        cs_scope_close(&sc);
        cfile_free(&cf);
    }
    printf("   parsed %zu KB in %.0f ms (cedit sources %.0f ms, %d SDL headers %.0f ms)\n", bytes / 1024,
           (t1 - t0 + t3 - t2) * 1000, (t1 - t0) * 1000, sdl_files, (t3 - t2) * 1000);

    /* query speed: member list at the end of a long function */
    double q0 = now_s();
    for (int i = 0; i < 100; i++)
        has_member(&s, ev, "type");
    printf("   member query in app_handle: %.2f ms\n", (now_s() - q0) * 10);

    cfile_free(&cur);
    free(app);
    for (int i = 0; i < nf; i++) {
        cfile_free(&files[i]);
        free(texts[i]);
    }
}

/* ---- go to definition ---- */

static bool ident_char(char c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/* Where the name at the cursor is declared: "cur" or "h<n>", then ':' and the
 * rest of that line from the name on ("-" when not found). */
static const char *def_at(const char *src)
{
    static char out[256];
    CSense s = doc(src);
    size_t a = g_pos, b = g_pos;
    while (a > 0 && ident_char(g_text[a - 1]))
        a--;
    while (b < g_len && ident_char(g_text[b]))
        b++;
    CDef d;
    if (!cs_definition(&s, a, b, &d))
        return "-";
    const char *text = NULL;
    int n = snprintf(out, sizeof out, "cur:");
    if (d.file == &g_cur)
        text = g_text;
    for (int i = 0; i < g_nhdr && !text; i++)
        if (d.file == &g_hdr[i]) {
            text = g_hdrsrc[i];
            n = snprintf(out, sizeof out, "h%d:", i);
        }
    if (!text)
        return "?";
    const char *p = text + d.off;
    while (*p && *p != '\n' && n < (int)sizeof out - 1)
        out[n++] = *p++;
    out[n] = '\0';
    return out;
}

static void test_definitions(void)
{
    static const char *const hdr[] = {
        "typedef struct Point { int x, y; } Point;\n"
        "int area(const Point *p);\n"
        "extern int counter;\n"
        "#define MAX_POINTS 64\n",
    };
    headers(hdr, 1);
    g_hdrsrc[0] = hdr[0];

    /* a function: its body, then (asked on the body's name) the prototype */
    const char *body = "int area(const Point *p)\n{\n    return p->x * p->y;\n}\n";
    char src[512];
    snprintf(src, sizeof src, "%svoid f(void) { ar|ea(0); }\n", body);
    CHECK(strcmp(def_at(src), "cur:area(const Point *p)") == 0, "call -> body: %s", def_at(src));
    snprintf(src, sizeof src, "int ar|ea(const Point *p)\n{\n    return 0;\n}\n");
    CHECK(strcmp(def_at(src), "h0:area(const Point *p);") == 0, "body -> prototype: %s", def_at(src));

    /* a prototype only */
    CHECK(strcmp(def_at("void f(void) { ar|ea(0); }"), "h0:area(const Point *p);") == 0, "prototype: %s",
          def_at("void f(void) { ar|ea(0); }"));
    /* typedef, macro, extern variable */
    CHECK(strcmp(def_at("Po|int q;"), "h0:Point;") == 0, "typedef: %s", def_at("Po|int q;"));
    CHECK(strcmp(def_at("int a[MAX_PO|INTS];"), "h0:MAX_POINTS 64") == 0, "macro: %s",
          def_at("int a[MAX_PO|INTS];"));
    CHECK(strcmp(def_at("void f(void) { coun|ter++; }"), "h0:counter;") == 0, "extern: %s",
          def_at("void f(void) { coun|ter++; }"));

    /* members, after . and -> (also on the next line) */
    CHECK(strcmp(def_at("void f(Point *p) { p->|y = 1; }"), "h0:y; } Point;") == 0, "->: %s",
          def_at("void f(Point *p) { p->|y = 1; }"));
    CHECK(strcmp(def_at("void f(Point q) { q\n    .x| = 1; }"), "h0:x, y; } Point;") == 0, ".: %s",
          def_at("void f(Point q) { q\n    .x| = 1; }"));

    /* locals and parameters */
    CHECK(strcmp(def_at("void f(int count)\n{\n    int total = 0;\n    total += cou|nt;\n}\n"),
                 "cur:count)") == 0, "parameter");
    CHECK(strcmp(def_at("void f(int count)\n{\n    int total = 0;\n    to|tal += count;\n}\n"),
                 "cur:total = 0;") == 0, "local");
    /* a local hides a global of the same name */
    CHECK(strcmp(def_at("void f(void)\n{\n    int counter = 1;\n    coun|ter++;\n}\n"),
                 "cur:counter = 1;") == 0, "shadowing");

    /* unknown */
    CHECK(strcmp(def_at("void f(void) { nowh|ere(); }"), "-") == 0, "unknown: %s",
          def_at("void f(void) { nowh|ere(); }"));
}

/* The kind of the name at | (which must be inside or before the name), and the text at
 * its declaration for locals and members. */
static const char *ref_at(const char *src)
{
    static char out[64];
    static const char *kinds[] = { "none", "local", "field", "member", "global", "tag" };
    const char *bar = strchr(src, '|');
    size_t pos = (size_t)(bar - src), len = strlen(src) - 1;
    char *text = malloc(len + 1);
    memcpy(text, src, pos);
    memcpy(text + pos, bar + 1, len - pos + 1);
    CFile cur;
    cparse_file(text, len, &cur);
    size_t a = pos, b = pos;
    while (a > 0 && (isalnum((unsigned char)text[a - 1]) || text[a - 1] == '_'))
        a--;
    while (isalnum((unsigned char)text[b]) || text[b] == '_')
        b++;
    CSense s = { g_hdrp, g_nhdr, &cur, text, len };
    CRef r = cs_resolve(&s, a, b);
    int at = snprintf(out, sizeof out, "%s%s", kinds[r.kind], r.is_private ? " private" : "");
    if (r.kind == CR_LOCAL || r.kind == CR_FIELD) {
        const char *t = text;
        for (int i = 0; i < g_nhdr; i++)
            if (r.file == g_hdrp[i])
                t = g_hdrsrc[i];
        snprintf(out + at, sizeof out - (size_t)at, " %.8s", t + r.off);
    }
    cfile_free(&cur);
    free(text);
    return out;
}

#define REF(src, want) CHECK(strcmp(ref_at(src), want) == 0, "%s: got %s", src, ref_at(src))

static void test_refs(void)
{
    static const char *const h[] = { "typedef struct Foo { int count; struct Foo *next; } Foo;\nextern int total;\n"
                                     "static inline int twice(int v) { return v * 2; }\n" };
    headers(h, 1);
    REF("int f(int n1)\n{\n    return n|1;\n}\n", "local n1)\n{\n  ");
    REF("int f(int n|1)\n{\n    return n1;\n}\n", "local n1)\n{\n  ");
    REF("int x;\nint f(void)\n{\n    int |x = 1;\n    return x;\n}\n", "local x = 1;\n ");
    REF("int x;\nint f(void)\n{\n    int x = 1;\n    return |x;\n}\n", "local x = 1;\n ");
    REF("int x;\nint f(void)\n{\n    { int x = 1; }\n    return |x;\n}\n", "global");
    REF("int f(void)\n{\n    for (int |i = 0; i < 3; i++) ;\n}\n", "local i = 0; i");
    REF("int f(void)\n{\n    for (int i = 0; i < 3; |i++) ;\n}\n", "local i = 0; i");
    REF("int f(void)\n{\n    int a, *|bb, c;\n}\n", "local bb, c;\n}");
    REF("int f(Foo *p)\n{\n    return p->cou|nt;\n}\n", "field count; s");
    REF("int f(Foo *p)\n{\n    return p->next->cou|nt;\n}\n", "field count; s");
    REF("int f(void)\n{\n    Foo a = { .cou|nt = 1 };\n}\n", "field count; s");
    REF("int f(void)\n{\n    return what()->cou|nt;\n}\n", "member");
    REF("struct A { int cou|nt; };\n", "field count; }");
    REF("struct A { int count; };\nint count|er;\n", "global");
    REF("static int hel|per(void) { return 1; }\n", "global private");
    REF("static int helper(void) { return 1; }\nint g(void) { return hel|per(); }\n", "global private");
    REF("int g(void) { return tot|al; }\n", "global");
    REF("int g(void) { return twi|ce(1); }\n", "global");
    REF("int g(void) { return nowh|ere(1); }\n", "global");
    REF("int g(struct F|oo *p);\n", "tag");
    REF("int g(F|oo *p);\n", "global");
    REF("int g(void)\n{\n    goto ou|t;\nout:\n    return 0;\n}\n", "none");
    REF("int g(void)\n{\n    goto out;\nou|t:\n    return 0;\n}\n", "none");
    REF("enum { A|A, BB };\n", "global");
}

int main(void)
{
    test_refs();
    test_definitions();
    test_members();
    test_signatures();
    test_declarations();
    test_locals();
    test_real_code();
    for (int i = 0; i < g_nhdr; i++)
        cfile_free(&g_hdr[i]);
    cfile_free(&g_cur);
    if (failures) {
        printf("test_csense: %d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("test_csense: all %d checks passed\n", checks);
    return 0;
}
