/* buffer.h - gap buffer of bytes with a line-start index.
 *
 * Text is stored as UTF-8 with '\n' line endings (the document layer converts
 * CRLF on load/save). Positions are byte offsets 0..len. Line i covers
 * [buf_line_start(i), buf_line_end(i)); the '\n' (if any) sits at line_end. */
#ifndef CEDIT_BUFFER_H
#define CEDIT_BUFFER_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *data;
    size_t cap;
    size_t gap_start, gap_end;  /* text = data[0, gap_start) + data[gap_end, cap) */
    size_t *lines;              /* lines[i] = position where line i starts; lines[0] = 0 */
    size_t nlines, lines_cap;
    /* lines[i] for i >= shift_from still need + shift_by (mod 2^N): applying a
     * shift lazily makes many edits close to each other cheap (indenting
     * 100000 lines doesn't touch every later line 100000 times) */
    size_t shift_from, shift_by;
} Buffer;

bool buf_init(Buffer *b);
void buf_free(Buffer *b);

/* Replaces the whole content. */
bool buf_set(Buffer *b, const char *text, size_t len);

size_t buf_len(const Buffer *b);
char buf_at(const Buffer *b, size_t pos);
/* Copies n bytes starting at pos into out (no terminator added). */
void buf_copy(const Buffer *b, size_t pos, size_t n, char *out);

/* Moves the gap to the end and returns the whole text as one block
 * (valid until the next edit). */
const char *buf_contiguous(Buffer *b);

bool buf_insert(Buffer *b, size_t pos, const char *s, size_t n);
void buf_delete(Buffer *b, size_t pos, size_t n);

size_t buf_line_count(const Buffer *b);
size_t buf_line_start(const Buffer *b, size_t line);
size_t buf_line_end(const Buffer *b, size_t line);   /* position of the line's '\n', or len */
size_t buf_line_of(const Buffer *b, size_t pos);     /* line containing pos */

#endif
