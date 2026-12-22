/* syntax.c - syntax highlighting: C, Python. */
#include "syntax.h"

#include <ctype.h>
#include <string.h>

enum {
    ST_NORMAL = 0,
    ST_BLOCK_COMMENT = 1,
    ST_PREPROC_CONT = 2, /* preprocessor line continued with backslash */
};

static const char *keywords[] = {
    "auto", "break", "case", "char", "const", "continue", "default", "do",
    "double", "else", "enum", "extern", "float", "for", "goto", "if",
    "inline", "int", "long", "register", "restrict", "return", "short",
    "signed", "sizeof", "static", "struct", "switch", "typedef", "union",
    "unsigned", "void", "volatile", "while", "bool", "true", "false", "NULL",
    "_Bool", "_Static_assert", "_Alignas", "_Alignof", "_Noreturn",
    "_Thread_local", "_Generic", "static_assert", "alignas", "alignof",
    "nullptr", "constexpr", "thread_local", "typeof",
    "size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t",
    "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "FILE",
    NULL,
};

static int is_ident(int c)
{
    return isalnum(c) || c == '_';
}

static int is_keyword(const char *s, int n)
{
    for (const char **k = keywords; *k; k++)
        if ((int)strlen(*k) == n && memcmp(*k, s, (size_t)n) == 0)
            return 1;
    return 0;
}

SynState syntax_c_line(const char *line, int len, SynState state, uint8_t *roles)
{
    int i = 0;
    int preproc = state == ST_PREPROC_CONT;

    if (!preproc && state != ST_BLOCK_COMMENT) {
        int j = 0;
        while (j < len && (line[j] == ' ' || line[j] == '\t'))
            j++;
        preproc = j < len && line[j] == '#';
    }
    int base = preproc ? SYN_PREPROC : SYN_TEXT;
    int in_comment = state == ST_BLOCK_COMMENT;

    while (i < len) {
        unsigned char c = (unsigned char)line[i];

        if (in_comment) {
            if (c == '*' && i + 1 < len && line[i + 1] == '/') {
                roles[i] = roles[i + 1] = SYN_COMMENT;
                i += 2;
                in_comment = 0;
            } else {
                roles[i++] = SYN_COMMENT;
            }
            continue;
        }

        if (c == '/' && i + 1 < len && line[i + 1] == '/') {
            while (i < len)
                roles[i++] = SYN_COMMENT;
            break;
        }
        if (c == '/' && i + 1 < len && line[i + 1] == '*') {
            roles[i] = roles[i + 1] = SYN_COMMENT;
            i += 2;
            in_comment = 1;
            continue;
        }
        if (preproc) {
            roles[i++] = (uint8_t)base;
            continue;
        }
        if (c == '"' || c == '\'') {
            unsigned char q = c;
            roles[i++] = SYN_STRING;
            while (i < len) {
                unsigned char d = (unsigned char)line[i];
                roles[i++] = SYN_STRING;
                if (d == '\\' && i < len)
                    roles[i++] = SYN_STRING;
                else if (d == q)
                    break;
            }
            continue;
        }
        if (isdigit(c) || (c == '.' && i + 1 < len && isdigit((unsigned char)line[i + 1]))) {
            if (i > 0 && is_ident((unsigned char)line[i - 1])) {
                roles[i++] = SYN_TEXT;
                continue;
            }
            while (i < len && (is_ident((unsigned char)line[i]) || line[i] == '.'))
                roles[i++] = SYN_NUMBER;
            continue;
        }
        if (is_ident(c)) {
            int start = i;
            while (i < len && is_ident((unsigned char)line[i]))
                i++;
            int role = is_keyword(line + start, i - start) ? SYN_KEYWORD : SYN_TEXT;
            memset(roles + start, role, (size_t)(i - start));
            continue;
        }
        roles[i++] = SYN_TEXT;
    }

    if (in_comment)
        return ST_BLOCK_COMMENT;
    if (preproc && len > 0 && line[len - 1] == '\\')
        return ST_PREPROC_CONT;
    return ST_NORMAL;
}

/* ---- Python ---- */

enum {
    PY_NORMAL = 0,
    PY_TRIPLE_DQ = 1,   /* inside """ ... """ */
    PY_TRIPLE_SQ = 2,   /* inside ''' ... ''' */
    PY_CONT_DQ = 3,     /* "..." continued with a backslash at the line end */
    PY_CONT_SQ = 4,
};

static const char *py_keywords[] = {
    "False", "None", "True", "and", "as", "assert", "async", "await", "break", "class",
    "continue", "def", "del", "elif", "else", "except", "finally", "for", "from", "global",
    "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise",
    "return", "try", "while", "with", "yield", "self", "cls",
    NULL,
};

static int in_list(const char **list, const char *s, int n)
{
    for (const char **k = list; *k; k++)
        if ((int)strlen(*k) == n && memcmp(*k, s, (size_t)n) == 0)
            return 1;
    return 0;
}

/* Is line[i..] a string prefix (r, b, f, u, rb, fr...) right before a quote? */
static int py_prefix(const char *line, int len, int i, int n)
{
    if (n < 1 || n > 2 || i + n >= len || (line[i + n] != '"' && line[i + n] != '\''))
        return 0;
    for (int k = 0; k < n; k++)
        if (!strchr("rRbBuUfF", line[i + k]))
            return 0;
    return 1;
}

/* Colors a string body from i up to and including its closing quote q
 * (tripled when triple). Returns the index after it, or len with *open set
 * when the string goes on past the line. */
static int py_string(const char *line, int len, int i, char q, int triple, uint8_t *roles, int *open)
{
    *open = 0;
    while (i < len) {
        char d = line[i];
        roles[i++] = SYN_STRING;
        if (d == '\\') {
            if (i < len)
                roles[i++] = SYN_STRING;
            else if (!triple)
                *open = 1; /* backslash at the line end: the string goes on */
            continue;
        }
        if (d == q && (!triple || (i + 1 < len && line[i] == q && line[i + 1] == q))) {
            if (triple) {
                roles[i] = roles[i + 1] = SYN_STRING;
                i += 2;
            }
            return i;
        }
    }
    if (triple)
        *open = 1;
    return len;
}

/* match and case are keywords only when they start a line that ends with ':'. */
static int py_soft_keyword(const char *line, int len, int start, int n)
{
    if (!((n == 5 && memcmp(line + start, "match", 5) == 0) || (n == 4 && memcmp(line + start, "case", 4) == 0)))
        return 0;
    for (int j = 0; j < start; j++)
        if (line[j] != ' ' && line[j] != '\t')
            return 0;
    if (start + n >= len || (line[start + n] != ' ' && line[start + n] != '('))
        return 0;
    int e = len;
    while (e > 0 && (line[e - 1] == ' ' || line[e - 1] == '\t'))
        e--;
    return e > start + n && line[e - 1] == ':';
}

SynState syntax_py_line(const char *line, int len, SynState state, uint8_t *roles)
{
    int i = 0, open = 0;
    if (state != PY_NORMAL) { /* the rest of a string from the line above */
        int triple = state == PY_TRIPLE_DQ || state == PY_TRIPLE_SQ;
        char q = state == PY_TRIPLE_DQ || state == PY_CONT_DQ ? '"' : '\'';
        i = py_string(line, len, 0, q, triple, roles, &open);
        if (open)
            return state;
    }

    int line_start = 1; /* nothing but spaces so far */
    while (i < len) {
        unsigned char c = (unsigned char)line[i];
        if (c == '#') {
            while (i < len)
                roles[i++] = SYN_COMMENT;
            break;
        }
        if (c == '"' || c == '\'') {
            int triple = i + 2 < len && line[i + 1] == (char)c && line[i + 2] == (char)c;
            roles[i++] = SYN_STRING;
            if (triple) {
                roles[i] = roles[i + 1] = SYN_STRING;
                i += 2;
            }
            i = py_string(line, len, i, (char)c, triple, roles, &open);
            if (open)
                return (SynState)(c == '"' ? (triple ? PY_TRIPLE_DQ : PY_CONT_DQ)
                                           : (triple ? PY_TRIPLE_SQ : PY_CONT_SQ));
            line_start = 0;
            continue;
        }
        if (c == '@' && line_start && i + 1 < len && (is_ident((unsigned char)line[i + 1]))) {
            roles[i++] = SYN_PREPROC; /* a decorator: @name.attr */
            while (i < len && (is_ident((unsigned char)line[i]) || line[i] == '.'))
                roles[i++] = SYN_PREPROC;
            line_start = 0;
            continue;
        }
        if (isdigit(c) || (c == '.' && i + 1 < len && isdigit((unsigned char)line[i + 1]))) {
            if (i > 0 && is_ident((unsigned char)line[i - 1])) {
                roles[i++] = SYN_TEXT;
                continue;
            }
            /* 12, 1_000, 0xFF, 3.14, 1e-5, 2j: the sign belongs to an exponent */
            int hex = c == '0' && i + 1 < len && (line[i + 1] == 'x' || line[i + 1] == 'X');
            int start = i;
            while (i < len && (is_ident((unsigned char)line[i]) || line[i] == '.' ||
                               (!hex && i > start && (line[i] == '+' || line[i] == '-') &&
                                (line[i - 1] == 'e' || line[i - 1] == 'E'))))
                roles[i++] = SYN_NUMBER;
            line_start = 0;
            continue;
        }
        if (is_ident(c) || c >= 0x80) {
            int start = i;
            while (i < len && (is_ident((unsigned char)line[i]) || (unsigned char)line[i] >= 0x80))
                i++;
            if (py_prefix(line, len, start, i - start)) {
                memset(roles + start, SYN_STRING, (size_t)(i - start));
                continue; /* the quote comes next */
            }
            int kw = in_list(py_keywords, line + start, i - start) ||
                     py_soft_keyword(line, len, start, i - start);
            memset(roles + start, kw ? SYN_KEYWORD : SYN_TEXT, (size_t)(i - start));
            line_start = 0;
            continue;
        }
        if (c != ' ' && c != '\t')
            line_start = 0;
        roles[i++] = SYN_TEXT;
    }
    return PY_NORMAL;
}

/* ---- languages ---- */

Lang syntax_lang(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot)
        return LANG_TEXT;
    static const char *c_exts[] = { ".c", ".h", ".cc", ".cpp", ".hpp", ".cxx", ".inc", NULL };
    static const char *py_exts[] = { ".py", ".pyw", ".pyi", NULL };
    for (const char **e = c_exts; *e; e++)
        if (strcmp(dot, *e) == 0)
            return LANG_C;
    for (const char **e = py_exts; *e; e++)
        if (strcmp(dot, *e) == 0)
            return LANG_PYTHON;
    return LANG_TEXT;
}

const char *syntax_lang_name(Lang lang)
{
    return lang == LANG_C ? "C" : lang == LANG_PYTHON ? "Python" : "Text";
}

SynState syntax_line(Lang lang, const char *line, int len, SynState state, uint8_t *roles)
{
    if (lang == LANG_C)
        return syntax_c_line(line, len, state, roles);
    if (lang == LANG_PYTHON)
        return syntax_py_line(line, len, state, roles);
    memset(roles, SYN_TEXT, (size_t)(len > 0 ? len : 0));
    return SYN_STATE_START;
}
