/* test_build.c - compiler message parsing, placeholders, running commands. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L /* nanosleep */
#endif
#include "../src/build.h"
#include "../src/process.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#define sleep_ms(ms) Sleep(ms)
#else
#include <time.h>
static void sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}
#endif

static int failures;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        if (!(cond)) {                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
            failures++;                                     \
            return;                                         \
        }                                                   \
    } while (0)

static void expect_loc(const char *line, const char *file, long ln, long col, int kind)
{
    BuildLoc loc;
    bool ok = build_parse(line, &loc);
    CHECK(ok, "no location in [%s]", line);
    CHECK(loc.file_len == strlen(file) && strncmp(line + loc.file, file, loc.file_len) == 0,
          "file [%.*s] want [%s] in [%s]", (int)loc.file_len, line + loc.file, file, line);
    CHECK(loc.line == ln && loc.col == col, "line %ld:%ld want %ld:%ld in [%s]", loc.line, loc.col, ln, col, line);
    CHECK(loc.kind == kind, "kind %d want %d in [%s]", loc.kind, kind, line);
}

static void expect_none(const char *line)
{
    BuildLoc loc;
    CHECK(!build_parse(line, &loc), "unexpected location in [%s]", line);
}

static void test_parse(void)
{
    expect_loc("main.c:12:5: error: expected ';' before '}' token", "main.c", 12, 5, LOC_ERROR);
    expect_loc("src/app.c:3:10: fatal error: foo.h: No such file or directory", "src/app.c", 3, 10, LOC_ERROR);
    expect_loc("main.c:7:9: warning: unused variable 'x' [-Wunused-variable]", "main.c", 7, 9, LOC_WARNING);
    expect_loc("main.c:2:6: note: declared here", "main.c", 2, 6, LOC_NOTE);
    expect_loc("C:/proj/main.c:4:1: error: oops", "C:/proj/main.c", 4, 1, LOC_ERROR);
    expect_loc("C:\\proj dir\\main.c:4:1: warning: w", "C:\\proj dir\\main.c", 4, 1, LOC_WARNING);
    expect_loc("In file included from main.c:1:", "main.c", 1, 0, LOC_NOTE);
    expect_loc("                 from src/a.h:5,", "src/a.h", 5, 0, LOC_NOTE);
    expect_loc("Makefile:5: *** missing separator.  Stop.", "Makefile", 5, 0, LOC_ERROR);
    expect_loc("/usr/bin/ld: main.c:12: undefined reference to `foo'", "main.c", 12, 0, LOC_ERROR);
    expect_loc("main.c:12: error: old style", "main.c", 12, 0, LOC_ERROR);
    expect_loc("  File \"C:\\proj\\app.py\", line 12, in <module>", "C:\\proj\\app.py", 12, 0, LOC_INFO);
    expect_loc("  File \"lib/x y.py\", line 3", "lib/x y.py", 3, 0, LOC_INFO);
    expect_none("  File \"<frozen runpy>\", line 198, in _run_module_as_main");
    expect_none("  File \"<stdin>\", line");
    expect_none("main.c: In function 'main':");
    expect_none("make: *** [Makefile:5: all] Error 1");
    expect_none("gcc -Wall -o main main.c");
    expect_none("12:30:45 started");
    expect_none("main.c:(.text+0x1e): undefined reference to `foo'");
    expect_none("");
}

static void test_make_dir(void)
{
    const char *d;
    size_t n;
    CHECK(build_make_dir("make[1]: Entering directory '/home/a/b c'", &d, &n) == 1 && n == 11 &&
          strncmp(d, "/home/a/b c", n) == 0, "entering");
    CHECK(build_make_dir("make: Leaving directory `/x'", &d, &n) == -1 && n == 2 && strncmp(d, "/x", 2) == 0,
          "leaving");
    CHECK(build_make_dir("main.c:1: Entering directory", &d, &n) == 0, "not make");
}

static void expect_expand(const char *cmd, const char *file, bool win, const char *want)
{
    bool needs;
    char *got = build_expand(cmd, file, win, &needs);
    CHECK(got && strcmp(got, want) == 0, "[%s] -> [%s] want [%s]", cmd, got ? got : "(null)", want);
    free(got);
}

static void test_expand(void)
{
    expect_expand("gcc -Wall -o $dir/$name $file", "src/main.c", false, "gcc -Wall -o src/main src/main.c");
    expect_expand("gcc -o $dir/$name $file", "main.c", false, "gcc -o ./main main.c");
    expect_expand("$dir\\$name", "src/main.c", true, "src\\main");
    expect_expand("gcc $file", "my dir/a b.c", false, "gcc \"my dir/a b.c\"");
    expect_expand("echo $HOME $$ $filename", "a.c", false, "echo $HOME $ $filename");
    expect_expand("make", NULL, false, "make");
    expect_expand("run $name", ".bashrc", false, "run .bashrc");
    bool needs;
    char *r = build_expand("gcc $file", NULL, false, &needs);
    CHECK(!r && needs, "needs file");
}

static void test_clean(void)
{
    const char *in = "\x1b[01;31merror\x1b[m:\tx\r";
    char *s = build_clean_line(in, strlen(in));
    CHECK(s && strcmp(s, "error:  x") == 0, "clean [%s]", s ? s : "(null)");
    free(s);
}

/* Runs cmd to the end; returns its exit code, output in out. */
static int run(const char *cmd, char *out, size_t cap)
{
    char err[256];
    Proc *p = proc_start(cmd, NULL, err, sizeof err);
    if (!p) {
        printf("proc_start: %s\n", err);
        return -1000;
    }
    size_t n = 0;
    int code = -1;
    for (int i = 0; i < 1000; i++) {
        long r;
        while ((r = proc_read(p, out + n, cap - 1 - n)) > 0)
            n += (size_t)r;
        if (r < 0 && proc_exited(p, &code))
            break;
        sleep_ms(10);
    }
    out[n] = '\0';
    proc_free(p);
    return code;
}

static void test_process(void)
{
    char out[4096];
    int code = run("echo hello && echo oops 1>&2", out, sizeof out);
    CHECK(code == 0, "exit %d", code);
    CHECK(strstr(out, "hello") && strstr(out, "oops"), "output [%s]", out);
    code = run("exit 3", out, sizeof out);
    CHECK(code == 3, "exit %d want 3", code);
}

int main(void)
{
    test_parse();
    test_make_dir();
    test_expand();
    test_clean();
    test_process();
    if (failures) {
        printf("%d build test(s) failed\n", failures);
        return 1;
    }
    printf("build tests passed\n");
    return 0;
}
