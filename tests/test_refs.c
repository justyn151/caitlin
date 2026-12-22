/* test_refs.c - uses of a name for Rename Symbol, and edits in files with CRLF and BOM. */
#include "../src/refs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

#define NFILES 2
static CFile g_f[NFILES];
static const char *const g_names[NFILES] = { "src/a.h", "src/b.c" };

static const char *path_of(const CFile *f, void *ctx)
{
    (void)ctx;
    for (int i = 0; i < NFILES; i++)
        if (f == &g_f[i])
            return g_names[i];
    return NULL;
}

typedef struct {
    size_t offs[64];
    bool sure[64];
    int n;
} Hits;

static Hits g_hits;

static void hit(size_t off, bool sure, void *ctx)
{
    (void)ctx;
    g_hits.offs[g_hits.n] = off;
    g_hits.sure[g_hits.n++] = sure;
}

/* files: two texts; the name to rename has | before it in one of them. The result shows
 * both with <name> where it is sure and ?name? where it isn't. */
static void check(const char *what, const char *const files[NFILES], const char *want)
{
    char *text[NFILES];
    int cur = 0;
    size_t pos = 0;
    for (int i = 0; i < NFILES; i++) {
        text[i] = malloc(strlen(files[i]) + 1);
        strcpy(text[i], files[i]);
        char *bar = strchr(text[i], '|');
        if (bar) {
            cur = i;
            pos = (size_t)(bar - text[i]);
            memmove(bar, bar + 1, strlen(bar));
        }
        cparse_file(text[i], strlen(text[i]), &g_f[i]);
    }
    size_t e = pos;
    while (e < strlen(text[cur]) && (text[cur][e] == '_' || (text[cur][e] >= 'a' && text[cur][e] <= 'z') ||
                                     (text[cur][e] >= 'A' && text[cur][e] <= 'Z')))
        e++;
    const CFile *other = &g_f[1 - cur];
    CSense s = { &other, 1, &g_f[cur], text[cur], strlen(text[cur]) };
    CRef r = cs_resolve(&s, pos, e);
    RefTarget t = { .kind = r.kind, .n = e - pos, .off = r.off };
    memcpy(t.name, text[cur] + pos, t.n);
    const char *p = r.file ? path_of(r.file, NULL) : g_names[cur];
    t.path = (char *)p;
    t.is_static = r.kind == CR_GLOBAL && r.decl && r.decl->is_static && p && strstr(p, ".c");
    t.is_type = r.decl && r.decl->kind == CK_TYPEDEF;

    char got[4096];
    size_t w = 0;
    for (int i = 0; i < NFILES; i++) {
        const CFile *o = &g_f[1 - i];
        CSense si = { &o, 1, &g_f[i], text[i], strlen(text[i]) };
        g_hits.n = 0;
        refs_find(&si, g_names[i], &t, path_of, hit, NULL);
        int k = 0;
        size_t len = strlen(text[i]);
        for (size_t c = 0; c < len; c++) {
            if (k < g_hits.n && c == g_hits.offs[k])
                got[w++] = g_hits.sure[k] ? '<' : '?';
            got[w++] = text[i][c];
            if (k < g_hits.n && c == g_hits.offs[k] + t.n - 1)
                got[w++] = g_hits.sure[k++] ? '>' : '?';
        }
        if (i == 0)
            got[w++] = '~';
    }
    got[w] = '\0';
    checks++;
    if (strcmp(got, want) != 0) {
        printf("FAIL %s\n--- got\n%s\n--- want\n%s\n", what, got, want);
        failures++;
    }
    for (int i = 0; i < NFILES; i++) {
        cfile_free(&g_f[i]);
        free(text[i]);
    }
}

#define T(what, a, b, want) check(what, (const char *const[]){ a, b }, want)

static void test_names(void)
{
    T("local", "extern int total;\n",
      "int total;\nint f(void)\n{\n    int |total = 1; /* total */\n    { int total = 2; total++; }\n    return total;\n}\nint g(void) { return total; }\n",
      "extern int total;\n~int total;\nint f(void)\n{\n    int <total> = 1; /* total */\n    { int total = 2; total++; }\n    return <total>;\n}\nint g(void) { return total; }\n");
    T("global", "extern int |total; /* the total */\n#define TWICE (total * 2) /* x */\n#define S \"total\"\n",
      "int total;\nint f(int total) { return total; }\nint g(void) { p.total = total; puts(\"total\"); return subtotal; }\n",
      "extern int <total>; /* the ?total? */\n#define TWICE (<total> * 2) /* x */\n#define S \"total\"\n~"
      "int <total>;\nint f(int total) { return total; }\nint g(void) { p.total = <total>; puts(\"total\"); return subtotal; }\n");
    T("parameter", "int f(int n);\n", "int f(int |n)\n{\n    return n + g(n);\n}\nint h(int n) { return n; }\n",
      "int f(int n);\n~int f(int <n>)\n{\n    return <n> + g(<n>);\n}\nint h(int n) { return n; }\n");
    T("member", "typedef struct { int |count; } Foo;\ntypedef struct { int count; } Bar;\n",
      "int f(Foo *a, Bar *b)\n{\n    int count = a->count + b->count + who()->count;\n    Foo c = { .count = 1 };\n    return count;\n}\n",
      "typedef struct { int <count>; } Foo;\ntypedef struct { int count; } Bar;\n~"
      "int f(Foo *a, Bar *b)\n{\n    int count = a-><count> + b->count + who()->?count?;\n    Foo c = { .<count> = 1 };\n    return count;\n}\n");
    T("member from a use", "typedef struct { int count; } Foo;\n", "int f(Foo *a) { return a->|count; }\n",
      "typedef struct { int <count>; } Foo;\n~int f(Foo *a) { return a-><count>; }\n");
    T("static function", "int help(void);\n", "static int |help(void) { return 1; }\nint g(void) { return help(); }\n",
      "int help(void);\n~static int <help>(void) { return 1; }\nint g(void) { return <help>(); }\n");
    T("global with another file's static", "int |help(void);\nint x(void) { return help(); }\n",
      "static int help(void) { return 1; }\nint g(void) { return help(); }\n",
      "int <help>(void);\nint x(void) { return <help>(); }\n~static int help(void) { return 1; }\nint g(void) { return help(); }\n");
    T("typedef", "typedef struct Foo { struct Foo *next; } |Foo;\n", "int f(Foo *a) { return sizeof(Foo); }\n",
      "typedef struct ?Foo? { struct ?Foo? *next; } <Foo>;\n~int f(<Foo> *a) { return sizeof(<Foo>); }\n");
    T("tag", "struct |Foo { struct Foo *next; };\n", "int f(struct Foo *a) { return Foo; }\n",
      "struct <Foo> { struct <Foo> *next; };\n~int f(struct <Foo> *a) { return Foo; }\n");
    T("macro", "#define |MAX 10\n#include \"MAX\"\n", "int a[MAX];\n#if MAX > 3\n#endif\n",
      "#define <MAX> 10\n#include \"MAX\"\n~int a[<MAX>];\n#if <MAX> > 3\n#endif\n");
}

static void test_apply(void)
{
    static const struct { const char *raw; size_t offs[3]; size_t n; const char *ins, *want; } c[] = {
        { "ab x ab\r\nab\n", { 0, 5, 8 }, 3, "long", "long x long\r\nlong\n" },
        { "\xEF\xBB\xBF""ab\r\n\r\nab", { 0, 4 }, 2, "", "\xEF\xBB\xBF""\r\n\r\n" },
        { "ab", { 0 }, 1, "ab", "ab" },
        { "x\rab\r\nab", { 5 }, 1, "Z", "x\rab\r\nZ" },
        { "nothing", { 0 }, 0, "Z", "nothing" },
    };
    for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
        size_t n;
        char *raw = malloc(strlen(c[i].raw));
        memcpy(raw, c[i].raw, strlen(c[i].raw));
        char *out = refs_apply(raw, strlen(c[i].raw), c[i].offs, c[i].n, 2, c[i].ins, strlen(c[i].ins), &n);
        checks++;
        if (n != strlen(c[i].want) || memcmp(out, c[i].want, n) != 0) {
            printf("FAIL apply %d: %.*s\n", (int)i, (int)n, out);
            failures++;
        }
        free(out);
        free(raw);
    }
    char t[] = "\xEF\xBB\xBF""a\r\nb\rc\r";
    checks += 4;
    failures += refs_to_lf(t, sizeof t - 1) != 6 || memcmp(t, "a\nb\rc\r", 6) != 0;
    failures += refs_valid_name("while") || refs_valid_name("1a") || refs_valid_name("a-b") || refs_valid_name("");
    failures += !refs_valid_name("_a1") || !refs_valid_name("total");
    failures += !refs_same_path("a/b", "a/b") || refs_same_path("a/b", "a/bc");
}

int main(void)
{
    test_names();
    test_apply();
    if (failures) {
        printf("test_refs: %d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("test_refs: all %d checks passed\n", checks);
    return 0;
}
