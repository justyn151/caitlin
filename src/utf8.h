/* utf8.h - minimal UTF-8 decoding. */
#ifndef CEDIT_UTF8_H
#define CEDIT_UTF8_H

#include <stdint.h>

#define UTF8_INVALID 0xFFFDu

/* Decodes one codepoint from *s (stopping at end) and advances *s.
 * Invalid or truncated sequences yield UTF8_INVALID and advance one byte. */
uint32_t utf8_next(const char **s, const char *end);

#endif
