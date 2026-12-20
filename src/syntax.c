/* syntax.c - C syntax highlighting. */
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
