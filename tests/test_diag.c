/* test_diag.c - inline error messages (diag.c) and line differences (linediff.c). */
#include "../src/build.h"
#include "../src/diag.h"
#include "../src/linediff.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...) \
    do { if (!(cond)) { failures++; printf("line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void parse(DiagList *l, const char *out, char *missing)
{
    memset(l, 0, sizeof *l);
    diag_parse(l, out, strlen(out), "check-7.c", missing, 100);
}

static void want(const DiagList *l, size_t line, int kind, const char *msg)
{
    const Diag *d = diag_at(l, line);
    CHECK(d && d->kind == kind && strcmp(d->msg, msg) == 0, "line %zu: got [%s] want [%s]", line,
          d ? d->msg : "nothing", msg);
}

static void test_messages(void)
{
    DiagList l;
    char miss[100];
    parse(&l,
          "C:/x/check-7.c: In function 'main':\n"
          "C:/x/check-7.c:3:3: error: expected ',' or ';' before 'return'\r\n"
          "    3 |   return y;\n      |   ^~~~~~\n"
          "C:/x/check-7.c:2:7: warning: unused variable 'x' [-Wunused-variable]\n"
          "C:/x/check-7.c:9:7: warning: first\n"
          "C:/x/check-7.c:9:8: error: worse\n"
          "C:/x/check-7.c:9:9: error: later\n"
          "C:/x/check-7.c:9:9: note: each undeclared identifier is reported only once\n"
          "C:/x/other.h:5:1: warning: not ours\n", miss);
    CHECK(l.n == 3, "%d messages", l.n);
    CHECK(!miss[0], "missing [%s]", miss);
    want(&l, 2, LOC_ERROR, "expected ',' or ';' before 'return'");
    want(&l, 1, LOC_WARNING, "unused variable 'x'");
    want(&l, 8, LOC_ERROR, "worse");
    CHECK(!diag_at(&l, 4), "line 5 is clean");
    diag_edit(&l, 1, 0, 2); /* two line breaks typed on line 2 */
    want(&l, 1, LOC_WARNING, "unused variable 'x'");
    want(&l, 4, LOC_ERROR, "expected ',' or ';' before 'return'");
    want(&l, 10, LOC_ERROR, "worse");
    diag_edit(&l, 3, 2, 0); /* lines 5 and 6 joined to line 4 */
    CHECK(l.n == 2, "%d left", l.n);
    want(&l, 8, LOC_ERROR, "worse");
    diag_clear(&l);

    parse(&l, "In file included from /tmp/b.h:2,\n                 from /tmp/check-7.c:4:\n"
              "/tmp/a.h:12:1: error: unknown type name 'foo'\n", miss);
    want(&l, 3, LOC_ERROR, "a.h:12: unknown type name 'foo'");
    diag_clear(&l);

    parse(&l, "check-7.c:1:10: fatal error: nope.h: No such file or directory\ncompilation terminated.\n", miss);
    CHECK(strcmp(miss, "nope.h") == 0, "missing [%s]", miss);
    diag_clear(&l);
    parse(&l, "check-7.c:1:10: fatal error: 'sub/nope.h' file not found\n", miss);
    CHECK(strcmp(miss, "sub/nope.h") == 0, "missing [%s]", miss);
    diag_clear(&l);

    parse(&l, "Traceback (most recent call last):\n  File \"<string>\", line 1, in <module>\n"
              "  File \"/usr/lib/python3/ast.py\", line 50, in parse\n    return compile()\n"
              "  File \"/tmp/check-7.c\", line 6\n    x = (\n        ^\nSyntaxError: '(' was never closed\n", miss);
    CHECK(l.n == 1, "%d python messages", l.n);
    want(&l, 5, LOC_ERROR, "SyntaxError: '(' was never closed");
    diag_clear(&l);
}

/* Line i of text, and the number of lines. */
static size_t lines_of(const char *s, const char **at, size_t *len)
{
    size_t n = 0;
    for (;;) {
        const char *e = strchr(s, '\n');
        at[n] = s;
        len[n++] = e ? (size_t)(e - s) : strlen(s);
        if (!e)
            return n;
        s = e + 1;
    }
}

/* Everything outside the hunks must be equal, hunks in order and not touching. */
static int check_diff(const char *a, const char *b)
{
    static const char *pa[4000], *pb[4000];
    static size_t na[4000], nb[4000];
    size_t n = lines_of(a, pa, na), m = lines_of(b, pb, nb), i = 0, j = 0;
    LineHunk *h;
    int nh, edits = 0;
    CHECK(linediff(a, strlen(a), b, strlen(b), &h, &nh), "out of memory");
    for (int k = 0; k <= nh; k++) {
        size_t a0 = k < nh ? h[k].a0 : n, b0 = k < nh ? h[k].b0 : m;
        CHECK(a0 >= i && a0 - i == b0 - j && (k == 0 || k == nh || a0 > i), "hunk %d out of step", k);
        for (; i < a0 && j < b0; i++, j++)
            CHECK(na[i] == nb[j] && memcmp(pa[i], pb[j], na[i]) == 0, "lines %zu/%zu differ outside a hunk", i, j);
        if (k < nh) {
            edits += (int)(h[k].a1 - a0 + h[k].b1 - b0);
            CHECK(h[k].a1 > a0 || h[k].b1 > b0, "empty hunk");
            i = h[k].a1;
            j = h[k].b1;
        }
    }
    free(h);
    return edits;
}

/* The fewest inserted + deleted lines, by the slow textbook method. */
static int slow_edits(const char *a, const char *b)
{
    static const char *pa[4000], *pb[4000];
    static size_t na[4000], nb[4000];
    static int t[64][64];
    size_t n = lines_of(a, pa, na), m = lines_of(b, pb, nb);
    for (size_t i = 0; i <= n; i++)
        for (size_t j = 0; j <= m; j++) {
            if (!i || !j)
                t[i][j] = (int)(i + j);
            else if (na[i - 1] == nb[j - 1] && memcmp(pa[i - 1], pb[j - 1], na[i - 1]) == 0)
                t[i][j] = t[i - 1][j - 1];
            else
                t[i][j] = 1 + (t[i - 1][j] < t[i][j - 1] ? t[i - 1][j] : t[i][j - 1]);
        }
    return t[n][m];
}

static void random_text(char *s, int max_lines, int kinds)
{
    int n = rand() % max_lines;
    for (int i = 0; i < n; i++) {
        *s++ = (char)('a' + rand() % kinds);
        *s++ = '\n';
    }
    *s = '\0';
}

static void test_diff(void)
{
    LineHunk *h;
    int n;
    linediff("a\nb\nc\n", 6, "a\nX\nc\nd\n", 8, &h, &n);
    CHECK(n == 2 && h[0].a0 == 1 && h[0].a1 == 2 && h[0].b0 == 1 && h[0].b1 == 2, "changed line");
    CHECK(n == 2 && h[1].a0 == 3 && h[1].a1 == 3 && h[1].b0 == 3 && h[1].b1 == 4, "added line");
    free(h);
    linediff("a\nb\nc\n", 6, "a\nc\n", 4, &h, &n);
    CHECK(n == 1 && h[0].a0 == 1 && h[0].a1 == 2 && h[0].b0 == 1 && h[0].b1 == 1, "deleted line");
    free(h);
    linediff("a\n", 2, "a\n", 2, &h, &n);
    CHECK(n == 0 && !h, "no difference");
    linediff("", 0, "a", 1, &h, &n);
    CHECK(n == 1, "from empty");
    free(h);

    srand(1);
    static char a[8000], b[8000];
    for (int i = 0; i < 20000 && !failures; i++) {
        random_text(a, 40, 1 + rand() % 8);
        random_text(b, 40, 1 + rand() % 8);
        int got = check_diff(a, b), best = slow_edits(a, b);
        CHECK(got == best, "%d edits, %d would do:\n%s--\n%s", got, best, a, b);
    }
    for (int i = 0; i < 20; i++) { /* past the limit on how much may differ */
        random_text(a, 3900, 26);
        random_text(b, 3900, 26);
        check_diff(a, b);
    }
}

int main(void)
{
    test_messages();
    test_diff();
    if (failures) {
        printf("%d diag test(s) failed\n", failures);
        return 1;
    }
    printf("diag tests passed\n");
    return 0;
}
