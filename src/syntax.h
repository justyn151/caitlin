/* syntax.h - C syntax highlighting, one line at a time. */
#ifndef CEDIT_SYNTAX_H
#define CEDIT_SYNTAX_H

#include <stdint.h>

typedef enum {
    SYN_TEXT,
    SYN_KEYWORD,
    SYN_COMMENT,
    SYN_STRING,
    SYN_NUMBER,
    SYN_PREPROC,
} SynRole;

/* State carried from the end of one line to the start of the next. */
typedef uint8_t SynState;
#define SYN_STATE_START 0

/* Writes one SynRole per byte of line[0..len) into roles.
 * Returns the state at the end of the line (e.g. inside a block comment). */
SynState syntax_c_line(const char *line, int len, SynState state, uint8_t *roles);

#endif
