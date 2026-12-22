/* test_fold.c - what can be folded, moving over folded lines, and edits next to them. */
#include "../src/fold.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

#define CHECK(cond, ...)                                \
    do {                                                \
        checks++;                                       \
        if (!(cond)) {                                  \
            printf("FAIL line %d: ", __LINE__);         \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
            failures++;                                 \
        }                                               \
    } while (0)

static const char *ranges(const char *name, const char *text)
{
    static char out[512];
    Folds f;
    fold_ranges(syntax_lang(name), text, strlen(text), 4, &f);
    size_t w = 0;
    out[0] = '\0';
    for (int i = 0; i < f.n; i++)
        w += (size_t)snprintf(out + w, sizeof out - w, "%s%zu-%zu", i ? " " : "", f.v[i].head, f.v[i].end);
    folds_free(&f);
    return out;
}

#define R(name, text, want) CHECK(strcmp(ranges(name, text), want) == 0, "%s: got %s", want, ranges(name, text))

static void test_ranges(void)
{
    R("a.c", "int f(void)\n{\n    if (x) {\n        y;\n    } else {\n        z;\n    }\n}\nint g;\n", "0-7 2-3 4-5");
    R("a.c", "int a;\n{\n    b;\n}\n", "1-2");
    R("a.c", "typedef struct\n{\n    int a;\n} Foo;\n", "0-2");
    R("a.c", "typedef struct {\n    int a;\n} Foo;\nint x[] = {\n    1,\n};\n", "0-1 3-4");
    R("a.c", "/* a\n\n   b */\nint x; /* c */\n// d\n// e\nf;\n", "0-2 4-5");
    R("a.c", "if (x) { y; }\nchar *s = \"{\";\nchar c = '{'; // {\n", "");
    R("a.c", "void f(void)\n{\n#if A\n    if (a) {\n#else\n    if (b) {\n#endif\n        c;\n    }\n}\nvoid g(void)\n{\n    d;\n}\n",
      "0-9 5-7 10-13");
    R("a.c", "    if (a &&\n        b) {\n        c;\n    }\n", "1-2");
    R("a.c", "#define X\n{\n    a;\n}\n", "1-2");
    R("a.c", "void f(void) {\n", "");
    R("a.py", "def f():\n    if x:\n        y\n\n    return\n\nz\n", "0-4 1-2");
    R("a.py", "def f():\n    \"\"\"a\nb\n    \"\"\"\n    return\n", "0-4 1-3");
    R("Makefile", "all: x\n\tcc\n\tld\n\nx:\n\ty\n", "0-2 4-5");
    R("a.md", "# A\ntext\n\n## B\nx\n\n# C\ny\n", "0-4 3-4 6-7");
    R("a.ini", "[a]\nx=1\n\n[b]\ny=2\n", "0-1 3-4");
    R("a.json", "{\n  \"a\": [\n    1\n  ],\n  \"b\": 2\n}\n", "0-4 1-2");
    R("a.txt", "a\n  b\n  c\nd\n", "0-2");
    R("a.txt", "", "");
}

static void test_view(void)
{
    Folds f = { 0 };
    CHECK(folds_move(&f, 5, -9, 10) == 0 && folds_move(&f, 5, 9, 10) == 9 && folds_move(&f, 5, 2, 10) == 7, "plain");
    folds_add(&f, 2, 6);
    folds_add(&f, 4, 5); /* inside */
    folds_add(&f, 8, 9);
    CHECK(folds_hiding(&f, 2) == SIZE_MAX && folds_hiding(&f, 3) == 2 && folds_hiding(&f, 5) == 2 &&
              folds_hiding(&f, 7) == SIZE_MAX, "hiding");
    CHECK(folds_move(&f, 2, 1, 10) == 7 && folds_move(&f, 7, -1, 10) == 2 && folds_move(&f, 0, 4, 10) == 8, "over a fold");
    CHECK(folds_move(&f, 8, 1, 10) == 8, "a fold at the end");
    CHECK(folds_rows(&f, 0, 10) == 5 && folds_rows(&f, 2, 7) == 1 && folds_rows(&f, 0, 3) == 3, "rows");
    folds_reveal(&f, 5);
    CHECK(f.n == 1 && f.v[0].head == 8, "reveal");
    folds_free(&f);

    /* moving and counting agree, whatever is folded */
    srand(3);
    for (int round = 0; round < 2000; round++) {
        Folds r = { 0 };
        for (size_t at = 0; at < 30; at += 1 + (size_t)(rand() % 6))
            if (rand() % 2) {
                size_t e = at + 1 + (size_t)(rand() % 5);
                folds_add(&r, at, e);
                if (e > at + 2)
                    folds_add(&r, at + 1, e - 1);
                at = e;
            }
        size_t rows = 0, line = 0;
        for (size_t l = 0; l < 40; l++) {
            if (folds_hiding(&r, l) != SIZE_MAX)
                continue;
            if (folds_rows(&r, 0, l) != rows || folds_move(&r, 0, (long long)rows, 40) != l ||
                folds_move(&r, l, -(long long)rows, 40) != 0 || (l && folds_move(&r, l, -1, 40) != line))
                CHECK(false, "round %d line %d", round, (int)l);
            line = l;
            rows++;
        }
        checks++;
        folds_free(&r);
    }
}

static const char *edited(size_t line, bool at_start, size_t removed, size_t added)
{
    static char out[64];
    Folds f = { 0 };
    folds_add(&f, 5, 9);
    folds_edit(&f, line, at_start, removed, added);
    if (f.n)
        snprintf(out, sizeof out, "%zu-%zu", f.v[0].head, f.v[0].end);
    else
        strcpy(out, "open");
    folds_free(&f);
    return out;
}

#define E(line, start, removed, added, want) \
    CHECK(strcmp(edited(line, start, removed, added), want) == 0, "%s: got %s", want, edited(line, start, removed, added))

static void test_edits(void)
{
    E(2, false, 0, 3, "8-12");  /* above */
    E(2, true, 2, 0, "3-7");
    E(4, false, 0, 1, "6-10");  /* Enter at the end of the line above */
    E(5, true, 0, 1, "6-10");   /* at the start of the head */
    E(5, false, 0, 1, "open");  /* in the head */
    E(5, true, 1, 0, "open");   /* the head deleted */
    E(4, false, 1, 0, "open");  /* joined with the line above */
    E(4, true, 1, 0, "4-8");
    E(7, false, 0, 2, "5-11");  /* inside */
    E(6, true, 4, 0, "open");   /* all that was hidden, and a bit more */
    E(6, true, 3, 0, "5-6");
    E(10, true, 0, 5, "5-9");   /* below */
    E(7, false, 0, 0, "5-9");   /* no line breaks */
    E(0, true, 20, 3, "open");
}

int main(void)
{
    test_ranges();
    test_view();
    test_edits();
    if (failures) {
        printf("test_fold: %d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("test_fold: all %d checks passed\n", checks);
    return 0;
}
