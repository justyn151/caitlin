/* syntax.c - syntax highlighting: C, Python, Makefiles, Markdown, JSON, INI, shell. */
#include "syntax.h"

#include <ctype.h>
#include <string.h>

enum {
    ST_NORMAL = 0,
    ST_BLOCK_COMMENT = 1,
    ST_PREPROC_CONT = 2, /* preprocessor line continued with backslash */
};

static const char *keywords[] = {
    "auto", "char", "const", "double", "enum", "extern", "float",
    "inline", "int", "long", "register", "restrict", "short",
    "signed", "sizeof", "static", "struct", "typedef", "union",
    "unsigned", "void", "volatile", "bool", "true", "false", "NULL",
    "_Bool", "_Static_assert", "_Alignas", "_Alignof", "_Noreturn",
    "_Thread_local", "_Generic", "static_assert", "alignas", "alignof",
    "nullptr", "constexpr", "thread_local", "typeof",
    NULL,
};

static const char *c_control[] = {
    "break", "case", "continue", "default", "do", "else", "for", "goto", "if", "return", "switch", "while",
    NULL,
};

static const char *c_std_types[] = {
    "size_t", "ssize_t", "ptrdiff_t", "intptr_t", "uintptr_t",
    "int8_t", "int16_t", "int32_t", "int64_t",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "FILE",
    NULL,
};

static int is_ident(int c)
{
    return isalnum(c) || c == '_';
}

static int in_list(const char **list, const char *s, int n)
{
    for (const char **k = list; *k; k++)
        if ((int)strlen(*k) == n && memcmp(*k, s, (size_t)n) == 0)
            return 1;
    return 0;
}

static int is_space(char c)
{
    return c == ' ' || c == '\t';
}

static int skip_spaces(const char *line, int len, int i)
{
    while (i < len && is_space(line[i]))
        i++;
    return i;
}

/* What the name line[a..b) in C code looks like: there is only this line to go by.
 * after_tag: it follows struct, union or enum. */
static int c_name_role(const char *line, int len, int a, int b, int after_tag)
{
    int p = a;
    while (p > 0 && is_space(line[p - 1]))
        p--;
    char prev = p > 0 ? line[p - 1] : 0;
    int k = skip_spaces(line, len, b);
    char next = k < len ? line[k] : 0;
    if (after_tag)
        return SYN_TYPE;

    int caps = 0, lower = 0;
    for (int i = a; i < b; i++) {
        caps += isupper((unsigned char)line[i]) != 0;
        lower += islower((unsigned char)line[i]) != 0;
    }
    if (caps && !lower && b - a > 1)
        return SYN_MACRO;
    if (next == '(')
        return SYN_FUNC;
    if (prev == '.' || (prev == '>' && p > 1 && line[p - 2] == '-'))
        return SYN_TEXT; /* a member */

    if (k > b && is_ident((unsigned char)next) && !isdigit((unsigned char)next)) { /* Name name */
        int e = k;
        while (e < len && is_ident((unsigned char)line[e]))
            e++;
        return in_list(keywords, line + k, e - k) || in_list(c_control, line + k, e - k) ? SYN_TEXT : SYN_TYPE;
    }
    int starts = prev == 0 || strchr("({,;", prev) != NULL || is_ident((unsigned char)prev);
    if (next == '*' && starts) { /* Name *name, (Name *) */
        int e = k;
        while (e < len && line[e] == '*')
            e++;
        if (e < len && k > b && is_ident((unsigned char)line[e]))
            return SYN_TYPE;
        e = skip_spaces(line, len, e);
        if (e < len && line[e] == ')')
            return SYN_TYPE;
    }
    if (prev == '(' && next == ')' && k + 1 < len && line[skip_spaces(line, len, k + 1) < len ? skip_spaces(line, len, k + 1) : k] == '{')
        return SYN_TYPE; /* (Name){ ... } */
    return SYN_TEXT;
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
    int after_tag = 0; /* the last word was struct, union or enum */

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
            const char *w = line + start;
            int n = i - start;
            int role = in_list(keywords, w, n) ? SYN_KEYWORD : in_list(c_control, w, n) ? SYN_CONTROL
                       : in_list(c_std_types, w, n) ? SYN_STDTYPE : c_name_role(line, len, start, i, after_tag);
            memset(roles + start, role, (size_t)n);
            after_tag = role == SYN_KEYWORD && ((n == 6 && memcmp(w, "struct", 6) == 0) ||
                                                (n == 5 && memcmp(w, "union", 5) == 0) ||
                                                (n == 4 && memcmp(w, "enum", 4) == 0));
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
    "False", "None", "True", "and", "class", "def", "del", "global", "in", "is", "lambda", "nonlocal",
    "not", "or", "self", "cls",
    NULL,
};

static const char *py_control[] = {
    "as", "assert", "async", "await", "break", "continue", "elif", "else", "except", "finally", "for",
    "from", "if", "import", "pass", "raise", "return", "try", "while", "with", "yield",
    NULL,
};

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
    int after_class = 0;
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
            int n = i - start, k = skip_spaces(line, len, i);
            int role = in_list(py_keywords, line + start, n) ? SYN_KEYWORD
                       : in_list(py_control, line + start, n) || py_soft_keyword(line, len, start, n) ? SYN_CONTROL
                       : after_class ? SYN_TYPE
                       : k < len && line[k] == '(' ? SYN_FUNC : SYN_TEXT;
            memset(roles + start, role, (size_t)n);
            after_class = n == 5 && memcmp(line + start, "class", 5) == 0;
            line_start = 0;
            continue;
        }
        if (c != ' ' && c != '\t')
            line_start = 0;
        roles[i++] = SYN_TEXT;
    }
    return PY_NORMAL;
}

/* ---- pieces the other languages share ---- */

static int put(uint8_t *roles, int from, int to, int role)
{
    if (to > from)
        memset(roles + from, role, (size_t)(to - from));
    return to;
}

static int put_rest(uint8_t *roles, int from, int len, int role)
{
    return put(roles, from, len, role);
}

/* A quoted string from line[i] (the quote) to its end, or the line's. esc: \ skips a
 * character. Returns the index after it; *open is set when the quote never came. */
static int quoted(const char *line, int len, int i, int esc, int *open)
{
    char q = line[i++];
    while (i < len) {
        if (esc && line[i] == '\\' && i + 1 < len) {
            i += 2;
            continue;
        }
        if (line[i++] == q)
            return *open = 0, i;
    }
    return *open = 1, len;
}

/* $X, $(X), ${X} in Makefiles and shell scripts: the index after it. Nested ones stay
 * inside the brackets of the first. */
static int variable(const char *line, int len, int i)
{
    if (++i >= len)
        return len;
    char o = line[i], c = o == '(' ? ')' : o == '{' ? '}' : 0;
    if (!c) {
        if (!is_ident((unsigned char)o))
            return i + 1; /* $@ $< $$ $? */
        while (i < len && is_ident((unsigned char)line[i]))
            i++;
        return i;
    }
    int depth = 0;
    for (; i < len; i++) {
        depth += line[i] == o;
        if (line[i] == c && --depth == 0)
            return i + 1;
    }
    return len;
}

static int number(const char *line, int len, int i)
{
    while (i < len && (is_ident((unsigned char)line[i]) || line[i] == '.' ||
                       ((line[i] == '+' || line[i] == '-') && (line[i - 1] == 'e' || line[i - 1] == 'E'))))
        i++;
    return i;
}

/* ---- Makefile ---- */

enum { MK_NORMAL = 0, MK_COMMENT = 1, MK_VALUE = 2 }; /* continued from the line above */

static const char *mk_words[] = {
    "ifeq", "ifneq", "ifdef", "ifndef", "else", "endif", "include", "define", "endef", "export",
    "unexport", "override", "private", "vpath", "undefine",
    NULL,
};

static int mk_text(const char *line, int len, int i, uint8_t *roles, int strings)
{
    while (i < len) {
        int open, e = i + 1;
        if (line[i] == '\\' && i + 1 < len) {
            i = put(roles, i, i + 2, SYN_TEXT);
        } else if (line[i] == '#') {
            return put_rest(roles, i, len, SYN_COMMENT), -1;
        } else if (line[i] == '$') {
            e = variable(line, len, i);
            i = put(roles, i, e, SYN_NUMBER);
        } else if (strings && (line[i] == '"' || line[i] == '\'')) {
            e = quoted(line, len, i, line[i] == '"', &open);
            i = put(roles, i, e, open ? SYN_TEXT : SYN_STRING);
        } else {
            roles[i++] = SYN_TEXT;
        }
    }
    return len;
}

static SynState syntax_make_line(const char *line, int len, SynState state, uint8_t *roles)
{
    int cont = len > 0 && line[len - 1] == '\\';
    if (state == MK_COMMENT) {
        put_rest(roles, 0, len, SYN_COMMENT);
        return cont ? MK_COMMENT : MK_NORMAL;
    }
    int recipe = len > 0 && line[0] == '\t', i = put(roles, 0, skip_spaces(line, len, 0), SYN_TEXT);
    if (state == MK_NORMAL && !recipe) {
        int a = i, w = i;
        if (w < len && line[w] == '-') /* -include */
            w++;
        while (w < len && islower((unsigned char)line[w]))
            w++;
        int n = w - a, dash = n > 0 && line[a] == '-';
        if (n > dash && (w == len || !is_ident((unsigned char)line[w])) && in_list(mk_words, line + a + dash, n - dash)) {
            i = put(roles, a, w, SYN_PREPROC);
        } else { /* target: ... , but not NAME := value */
            int depth = 0, c = a;
            for (; c < len && line[c] != '#' && !(depth == 0 && (line[c] == ':' || line[c] == '=')); c++)
                depth += line[c] == '(' || line[c] == '{' ? 1 : line[c] == ')' || line[c] == '}' ? -1 : 0;
            int assign = c < len && (line[c] == '=' || (c + 1 < len && line[c + 1] == '=') ||
                                     (c + 2 < len && line[c + 1] == ':' && line[c + 2] == '='));
            if (c < len && line[c] == ':' && !assign)
                for (; i < c;) {
                    int e = line[i] == '$' ? variable(line, c, i) : i + 1;
                    i = put(roles, i, e, line[i] == '$' ? SYN_NUMBER : SYN_KEYWORD);
                }
        }
    }
    if (mk_text(line, len, i, roles, recipe) < 0)
        return cont ? MK_COMMENT : MK_NORMAL;
    return cont ? MK_VALUE : MK_NORMAL;
}

/* ---- Markdown ---- */

enum { MD_NORMAL = 0, MD_TICKS = 1, MD_TILDES = 2, MD_COMMENT = 3 };

static SynState syntax_md_line(const char *line, int len, SynState state, uint8_t *roles)
{
    int i = skip_spaces(line, len, 0);
    int ticks = i + 2 < len && line[i] == '`' && line[i + 1] == '`' && line[i + 2] == '`';
    int tildes = i + 2 < len && line[i] == '~' && line[i + 1] == '~' && line[i + 2] == '~';
    if (state == MD_TICKS || state == MD_TILDES) {
        put_rest(roles, 0, len, SYN_STRING);
        return (state == MD_TICKS ? ticks : tildes) ? MD_NORMAL : state;
    }
    if (state == MD_NORMAL && (ticks || tildes)) {
        put_rest(roles, 0, len, SYN_STRING);
        return ticks ? MD_TICKS : MD_TILDES;
    }
    put(roles, 0, len, SYN_TEXT);
    if (state == MD_NORMAL && i < len) {
        int h = i;
        while (h < len && line[h] == '#')
            h++;
        if (h > i && h - i <= 6 && (h == len || is_space(line[h]))) {
            put_rest(roles, i, len, SYN_KEYWORD);
            return MD_NORMAL;
        }
        if (line[i] == '>') {
            put_rest(roles, i, len, SYN_COMMENT);
            return MD_NORMAL;
        }
        int d = i; /* list markers: - * + 1. */
        while (d < len && isdigit((unsigned char)line[d]))
            d++;
        if ((d > i && d + 1 < len && line[d] == '.' && line[d + 1] == ' ') ||
            (d == i && d + 1 < len && strchr("-*+", line[d]) && line[d + 1] == ' '))
            i = put(roles, i, d + 1, SYN_PREPROC);
    }
    while (i < len) {
        if (state == MD_COMMENT || (i + 3 < len && memcmp(line + i, "<!--", 4) == 0)) {
            state = MD_COMMENT;
            while (i < len && !(i + 2 < len && memcmp(line + i, "-->", 3) == 0))
                roles[i++] = SYN_COMMENT;
            if (i >= len)
                return MD_COMMENT;
            i = put(roles, i, i + 3, SYN_COMMENT);
            state = MD_NORMAL;
            continue;
        }
        if (line[i] == '\\') {
            i += 2;
            continue;
        }
        if (line[i] == '`') {
            int open, e = quoted(line, len, i, 0, &open);
            i = open ? i + 1 : put(roles, i, e, SYN_STRING);
            continue;
        }
        if (i + 1 < len && line[i] == '*' && line[i + 1] == '*') { /* **bold** */
            int e = i + 2;
            while (e + 1 < len && !(line[e] == '*' && line[e + 1] == '*'))
                e++;
            if (e + 1 < len && e > i + 2) {
                i = put(roles, i, e + 2, SYN_KEYWORD);
                continue;
            }
            i += 2;
            continue;
        }
        if (line[i] == '[') { /* [text](address): the address */
            int e = i + 1;
            while (e < len && line[e] != ']')
                e++;
            if (e + 1 < len && line[e + 1] == '(') {
                int c = e + 1;
                while (c < len && line[c] != ')')
                    c++;
                if (c < len) {
                    put(roles, e + 1, c + 1, SYN_NUMBER);
                    i = c + 1;
                    continue;
                }
            }
        }
        i++;
    }
    return state;
}

/* ---- JSON (comments too, for tsconfig.json and friends) ---- */

static SynState syntax_json_line(const char *line, int len, SynState state, uint8_t *roles)
{
    static const char *words[] = { "true", "false", "null", NULL };
    int i = 0;
    while (i < len) {
        if (state) { /* in a block comment */
            while (i < len && !(line[i] == '*' && i + 1 < len && line[i + 1] == '/'))
                roles[i++] = SYN_COMMENT;
            if (i >= len)
                return 1;
            i = put(roles, i, i + 2, SYN_COMMENT);
            state = 0;
            continue;
        }
        char c = line[i];
        if (c == '/' && i + 1 < len && line[i + 1] == '/')
            return put_rest(roles, i, len, SYN_COMMENT), 0;
        if (c == '/' && i + 1 < len && line[i + 1] == '*') {
            i = put(roles, i, i + 2, SYN_COMMENT);
            state = 1;
        } else if (c == '"') {
            int open, e = quoted(line, len, i, 1, &open), k = skip_spaces(line, len, e);
            i = put(roles, i, e, k < len && line[k] == ':' ? SYN_KEY : SYN_STRING);
        } else if (isdigit((unsigned char)c) || (c == '-' && i + 1 < len && isdigit((unsigned char)line[i + 1]))) {
            i = put(roles, i, number(line, len, i + 1), SYN_NUMBER);
        } else if (is_ident((unsigned char)c)) {
            int e = i;
            while (e < len && is_ident((unsigned char)line[e]))
                e++;
            i = put(roles, i, e, in_list(words, line + i, e - i) ? SYN_CONTROL : SYN_TEXT);
        } else {
            roles[i++] = SYN_TEXT;
        }
    }
    return state;
}

/* ---- INI, TOML ---- */

static SynState syntax_ini_line(const char *line, int len, uint8_t *roles)
{
    static const char *words[] = { "true", "false", "yes", "no", "on", "off", NULL };
    int i = put(roles, 0, skip_spaces(line, len, 0), SYN_TEXT);
    if (i >= len)
        return 0;
    if (line[i] == '#' || line[i] == ';')
        return put_rest(roles, i, len, SYN_COMMENT), 0;
    if (line[i] == '[') {
        int e = i;
        while (e < len && line[e] != ']')
            e++;
        while (e < len && line[e] == ']')
            e++;
        i = put(roles, i, e, SYN_KEYWORD);
    } else { /* the key, when there is one */
        int e = i;
        while (e < len && line[e] != '=')
            e++;
        if (e < len)
            i = put(roles, i, e, SYN_PREPROC);
    }
    while (i < len) {
        char c = line[i], prev = i > 0 ? line[i - 1] : ' ';
        if (c == '#' && is_space(prev))
            return put_rest(roles, i, len, SYN_COMMENT), 0;
        int open;
        if (c == '"' || (c == '\'' && !is_ident((unsigned char)prev))) {
            int e = quoted(line, len, i, c == '"', &open);
            i = open ? put(roles, i, i + 1, SYN_TEXT) : put(roles, i, e, SYN_STRING);
        } else if (is_ident((unsigned char)c)) {
            int e = number(line, len, i + 1), digit = isdigit((unsigned char)c);
            int whole = !is_ident((unsigned char)prev) && prev != '/' && prev != '\\';
            i = put(roles, i, e, !whole ? SYN_TEXT : digit ? SYN_NUMBER
                                 : in_list(words, line + i, e - i) ? SYN_CONTROL : SYN_TEXT);
        } else {
            roles[i++] = SYN_TEXT;
        }
    }
    return 0;
}

/* ---- shell ---- */

enum { SH_NORMAL = 0, SH_DQ = 1, SH_SQ = 2 }; /* inside a string that goes over lines */

static SynState syntax_sh_line(const char *line, int len, SynState state, uint8_t *roles)
{
    static const char *control[] = {
        "if", "then", "elif", "else", "fi", "for", "while", "until", "do", "done", "case", "esac", "in",
        "select", "return", "exit", "break", "continue", NULL };
    static const char *builtins[] = {
        "function", "local", "export", "readonly", "declare", "unset", "shift", "set", "source", "alias",
        "echo", "printf", "read", "cd", "eval", "exec", "trap", "test", "true", "false", NULL };
    int i = 0;
    while (i < len) {
        char c = line[i], prev = i > 0 ? line[i - 1] : ' ';
        if (state == SH_SQ) {
            roles[i++] = SYN_STRING;
            state = c == '\'' ? SH_NORMAL : SH_SQ;
        } else if (c == '\\' && i + 1 < len) {
            i = put(roles, i, i + 2, state ? SYN_STRING : SYN_TEXT);
        } else if (c == '$' && i + 1 < len && line[i + 1] != '"' && line[i + 1] != ' ' && line[i + 1] != '(') {
            i = put(roles, i, variable(line, len, i), SYN_NUMBER);
        } else if (c == '"') {
            roles[i++] = SYN_STRING;
            state = state ? SH_NORMAL : SH_DQ;
        } else if (state == SH_DQ) {
            roles[i++] = SYN_STRING;
        } else if (c == '\'') {
            roles[i++] = SYN_STRING;
            state = SH_SQ;
        } else if (c == '#' && (is_space(prev) || prev == ';' || prev == '(')) {
            return put_rest(roles, i, len, SYN_COMMENT), state;
        } else if (is_ident((unsigned char)c)) {
            int e = i;
            while (e < len && (is_ident((unsigned char)line[e]) || line[e] == '-'))
                e++;
            int word = (is_space(prev) || strchr(";(&|`{!", prev)) &&
                       (e == len || is_space(line[e]) || strchr(";)&|`", line[e]));
            int role = word && in_list(control, line + i, e - i) ? SYN_CONTROL
                       : word && in_list(builtins, line + i, e - i) ? SYN_KEYWORD
                       : e + 1 < len && line[e] == '(' && line[e + 1] == ')' ? SYN_FUNC : SYN_TEXT;
            i = put(roles, i, e, role);
        } else {
            roles[i++] = SYN_TEXT;
        }
    }
    return state;
}

/* ---- languages ---- */

static const struct {
    const char *end;    /* what the name ends with, or the whole name with whole set */
    int whole;
    Lang lang;
} g_names[] = {
    { ".c", 0, LANG_C }, { ".h", 0, LANG_C }, { ".cc", 0, LANG_C }, { ".cpp", 0, LANG_C },
    { ".hpp", 0, LANG_C }, { ".cxx", 0, LANG_C }, { ".inc", 0, LANG_C },
    { ".py", 0, LANG_PYTHON }, { ".pyw", 0, LANG_PYTHON }, { ".pyi", 0, LANG_PYTHON },
    { "Makefile", 1, LANG_MAKE }, { "makefile", 1, LANG_MAKE }, { "GNUmakefile", 1, LANG_MAKE },
    { ".mk", 0, LANG_MAKE }, { ".mak", 0, LANG_MAKE },
    { ".md", 0, LANG_MARKDOWN }, { ".markdown", 0, LANG_MARKDOWN },
    { ".json", 0, LANG_JSON }, { ".jsonc", 0, LANG_JSON },
    { ".ini", 0, LANG_INI }, { ".toml", 0, LANG_INI }, { ".cfg", 0, LANG_INI }, { ".conf", 0, LANG_INI },
    { ".editorconfig", 1, LANG_INI }, { ".gitconfig", 1, LANG_INI }, { ".gitmodules", 1, LANG_INI },
    { ".desktop", 0, LANG_INI },
    { ".sh", 0, LANG_SHELL }, { ".bash", 0, LANG_SHELL }, { ".zsh", 0, LANG_SHELL },
    { ".bashrc", 1, LANG_SHELL }, { ".bash_profile", 1, LANG_SHELL }, { ".profile", 1, LANG_SHELL },
    { ".zshrc", 1, LANG_SHELL },
};

Lang syntax_lang(const char *name)
{
    size_t n = strlen(name);
    for (size_t i = 0; i < sizeof g_names / sizeof *g_names; i++) {
        size_t m = strlen(g_names[i].end);
        if (g_names[i].whole ? strcmp(name, g_names[i].end) == 0 : n > m && strcmp(name + n - m, g_names[i].end) == 0)
            return g_names[i].lang;
    }
    return LANG_TEXT;
}

const char *syntax_lang_name(Lang lang)
{
    static const char *const names[] = {
        [LANG_TEXT] = "Text", [LANG_C] = "C", [LANG_PYTHON] = "Python", [LANG_MAKE] = "Makefile",
        [LANG_MARKDOWN] = "Markdown", [LANG_JSON] = "JSON", [LANG_INI] = "INI", [LANG_SHELL] = "Shell",
    };
    return names[lang];
}

SynState syntax_line(Lang lang, const char *line, int len, SynState state, uint8_t *roles)
{
    switch (lang) {
    case LANG_C:        return syntax_c_line(line, len, state, roles);
    case LANG_PYTHON:   return syntax_py_line(line, len, state, roles);
    case LANG_MAKE:     return syntax_make_line(line, len, state, roles);
    case LANG_MARKDOWN: return syntax_md_line(line, len, state, roles);
    case LANG_JSON:     return syntax_json_line(line, len, state, roles);
    case LANG_INI:      return syntax_ini_line(line, len, roles);
    case LANG_SHELL:    return syntax_sh_line(line, len, state, roles);
    case LANG_TEXT:     break;
    }
    if (len > 0)
        memset(roles, SYN_TEXT, (size_t)len);
    return SYN_STATE_START;
}
