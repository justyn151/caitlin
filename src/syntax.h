/* syntax.h - syntax highlighting, one line at a time. */
#ifndef CEDIT_SYNTAX_H
#define CEDIT_SYNTAX_H

#include <stdint.h>

typedef enum {
    SYN_TEXT,
    SYN_KEYWORD,
    SYN_COMMENT,
    SYN_STRING,
    SYN_NUMBER,
    SYN_PREPROC,        /* C preprocessor lines, Python decorators, Makefile directives */
    /* finer kinds; the older themes give them the color of a keyword or plain text */
    SYN_CONTROL,        /* if, for, return... */
    SYN_STDTYPE,        /* size_t, uint8_t, FILE */
    SYN_TYPE,           /* a name used as a type */
    SYN_FUNC,           /* a name being called or defined */
    SYN_MACRO,          /* ALL_CAPS */
    SYN_KEY,            /* JSON keys, with their quotes */
} SynRole;

typedef enum {
    LANG_TEXT,          /* no highlighting */
    LANG_C,
    LANG_PYTHON,
    LANG_MAKE,
    LANG_MARKDOWN,
    LANG_JSON,
    LANG_INI,           /* .ini, .toml, .cfg... */
    LANG_SHELL,
} Lang;

/* The language of a file, from its name. */
Lang syntax_lang(const char *name);

/* "C", "Python", "Makefile", ... "Text". */
const char *syntax_lang_name(Lang lang);

/* State carried from the end of one line to the start of the next. */
typedef uint8_t SynState;
#define SYN_STATE_START 0

/* Writes one SynRole per byte of line[0..len) into roles.
 * Returns the state at the end of the line (e.g. inside a block comment). */
SynState syntax_c_line(const char *line, int len, SynState state, uint8_t *roles);
SynState syntax_py_line(const char *line, int len, SynState state, uint8_t *roles);

/* The one for lang; LANG_TEXT marks everything SYN_TEXT. */
SynState syntax_line(Lang lang, const char *line, int len, SynState state, uint8_t *roles);

#endif
