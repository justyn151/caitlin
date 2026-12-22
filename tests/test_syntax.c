/* test_syntax.c - highlighting: one letter per byte is checked against the expected roles.
 * . text  k keyword  c comment  s string  n number  p preprocessor/directive  C control
 * t standard type  T type name  f function  M macro  K JSON key */
#include "../src/syntax.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

static const char letters[] = ".kcsnpCtTfMK";

/* Highlights text (lines split at \n) and compares each line's roles. Spaces in want
 * match anything. */
static void check(const char *name, const char *text, const char *want)
{
    Lang lang = syntax_lang(name);
    SynState st = SYN_STATE_START;
    while (*text) {
        const char *nl = strchr(text, '\n'), *wl = strchr(want, '\n');
        int len = nl ? (int)(nl - text) : (int)strlen(text), wn = wl ? (int)(wl - want) : (int)strlen(want);
        uint8_t roles[512];
        char got[513];
        memset(roles, 0xEE, sizeof roles);
        st = syntax_line(lang, text, len, st, roles);
        for (int i = 0; i < len; i++)
            got[i] = roles[i] < sizeof letters - 1 ? letters[roles[i]] : '!';
        got[len] = '\0';
        checks++;
        bool ok = wn == len && roles[len] == 0xEE; /* nothing written past the end */
        for (int i = 0; ok && i < len; i++)
            ok = want[i] == ' ' || want[i] == got[i];
        if (!ok) {
            printf("FAIL %s\n  %.*s\n  got  %s\n  want %.*s\n", name, len, text, got, wn, want);
            failures++;
        }
        text += len + (nl != NULL);
        want += wn + (wl != NULL);
    }
}

/* Any bytes, in any state: every role gets written and nothing beyond. */
static void fuzz(void)
{
    static const char *const names[] = { "a.c", "a.py", "Makefile", "a.md", "a.json", "a.ini", "a.sh", "a.txt" };
    static const char bits[] = "ab_9 \t\\\"'`#$(){}[]*/<>!-=:;.,~+eE\xC3\x80";
    srand(1);
    for (int i = 0; i < 400000; i++) {
        int n = rand() % 24;
        char *line = malloc((size_t)n + 1); /* exact size, so a checker sees reads past it */
        uint8_t *roles = malloc((size_t)n + 1);
        for (int k = 0; k < n; k++)
            line[k] = bits[rand() % (int)(sizeof bits - 1)];
        memset(roles, 0xEE, (size_t)n + 1);
        line[n] = 'x';
        syntax_line(syntax_lang(names[i % 8]), line, n, (SynState)(rand() % 5), roles);
        bool ok = roles[n] == 0xEE;
        for (int k = 0; k < n; k++)
            ok &= roles[k] < sizeof letters - 1;
        checks++;
        if (!ok) {
            printf("FAIL fuzz %s: %.*s\n", names[i % 8], n, line);
            failures++;
        }
        free(line);
        free(roles);
        if (failures > 10)
            return;
    }
}

int main(void)
{
    check("a.c", "static int foo(Rect r, const Theme *t)", "kkkkkk.kkk.fff.TTTT....kkkkk.TTTTT....");
    check("a.c", "    return x * MAX_N; // hi", "....CCCCCC.....MMMMM..ccccc");
    check("a.c", "struct Foo *p = (Foo *)q;", "kkkkkk.TTT.......TTT.....");
    check("a.c", "size_t n = a->len * b;", "tttttt................");
    check("a.c", "x = (Rect){ 1, 0x1F };", ".....TTTT...n..nnnn...");
    check("a.c", "/* a\nb */ if (x) \"s\\\"\" + 'c'", "cccc\ncccc.CC.....sssss...sss");
    check("a.c", "#define A \\\n  b\nint x;", "ppppppppppp\nppp\nkkk...");
    check("a.py", "class Foo(Bar):", "kkkkk.TTT......");
    check("a.py", "    def go(self): return f\"x\"", "....kkk.ff.kkkk...CCCCCC.ssss");
    check("Makefile", "CC := gcc # hi", "..........cccc");
    check("Makefile", "all: $(OBJ) x.o\n\t$(CC) \"a b\" -o $@", "kkk..nnnnnn....\n.nnnnn.sssss....nn");
    check("Makefile", "ifeq ($(A),b)\n-include x.d", "pppp..nnnn...\npppppppp....");
    check("Makefile", "$(OUT)/a.o: b.c\n# x \\\ny\nz: w", "nnnnnnkkkk.....\nccccc\nc\nk...");
    check("Makefile", "X = a:b", ".......");
    check("rules.mk", "a:", "k.");
    check("a.md", "## Title\ntext `code` **b** [x](y)", "kkkkkkkk\n.....ssssss.kkkkk....nnn");
    check("a.md", "```c\nint x; # no\n```\n- item\n3. three", "ssss\nsssssssssss\nsss\np.....\npp......");
    check("a.md", "a <!-- b\nc --> d\n> quote", "..cccccc\nccccc..\nccccccc");
    check("a.json", "{ \"a{\": [1, -2.5e+3, true], \"b\": \"c\\\"d\" }",
          "..KKKK...n..nnnnnnn..CCCC...KKK..ssssss..");
    check("a.json", "// x\n1 /* a\nb */ null", "cccc\nn.cccc\ncccc.CCCC");
    check("a.ini", "; c\n[sec]\nkey = 12 # no\nname=it's a/b2 true", "ccc\nkkkkk\npppp..nn.cccc\npppp...........CCCC");
    check("a.toml", "[[x]]\ns = \"a # b\" # c", "kkkkk\npp..sssssss.ccc");
    check("a.sh", "if [ \"$x\" = 'a' ]; then # c", "CC...snns...sss....CCCC.ccc");
    check("a.sh", "go() { local a=${b#c}; }\necho \"a\nb $c\" d", "ff.....kkkkk...nnnnnn...\nkkkk.ss\nssnns..");
    check("a.txt", "if x", "....");

    static const struct { const char *name; Lang lang; } names[] = {
        { "x.C", LANG_TEXT }, { "Makefile.txt", LANG_TEXT }, { ".gitmodules", LANG_INI }, { ".bashrc", LANG_SHELL },
        { "a.b.md", LANG_MARKDOWN }, { ".c", LANG_TEXT }, { "c", LANG_TEXT }, { "settings.ini", LANG_INI },
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        checks++;
        if (syntax_lang(names[i].name) != names[i].lang) {
            printf("FAIL language of %s: %s\n", names[i].name, syntax_lang_name(syntax_lang(names[i].name)));
            failures++;
        }
    }
    fuzz();
    if (failures) {
        printf("test_syntax: %d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    printf("syntax tests passed\n");
    return 0;
}
