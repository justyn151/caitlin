/* linediff.h - which lines differ between two texts (Myers' algorithm). */
#ifndef CEDIT_LINEDIFF_H
#define CEDIT_LINEDIFF_H

#include <stdbool.h>
#include <stddef.h>

/* Lines [a0, a1) of the old text became lines [b0, b1) of the new one.
 * a0 == a1: lines were added; b0 == b1: lines were deleted before line b0. */
typedef struct {
    size_t a0, a1, b0, b1;
} LineHunk;

/* The differences in order (*out is malloc'd, NULL when there are none). Lines are
 * split at '\n'. Texts that differ too much give one hunk for the whole middle.
 * Returns false when out of memory. */
bool linediff(const char *a, size_t alen, const char *b, size_t blen, LineHunk **out, int *count);

#endif
