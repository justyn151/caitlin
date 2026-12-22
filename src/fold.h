/* fold.h - code folding: which lines can be folded away, and a view's folded ones.
 * A fold hides the lines after its head line, up to and including end. */
#ifndef CEDIT_FOLD_H
#define CEDIT_FOLD_H

#include "syntax.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    size_t head, end;
} Fold;

/* Sorted by head, one per head; two folds are apart or one lies inside the other. */
typedef struct {
    Fold *v;
    int n, cap;
} Folds;

void folds_free(Folds *f);
bool folds_copy(Folds *dst, const Folds *src);
bool folds_add(Folds *f, size_t head, size_t end); /* one with the same head: the larger stays */
void folds_remove(Folds *f, int i);

/* Everything in text that can be folded: { } blocks in C and JSON, indented blocks in the
 * other languages, sections in Markdown and INI files, comments over several lines. */
void fold_ranges(Lang lang, const char *text, size_t len, int tab_width, Folds *out);

/* The head line of the outermost fold that hides line, or SIZE_MAX when it is visible. */
size_t folds_hiding(const Folds *f, size_t line);
/* The line `by` visible lines after (before) line, stopping at the first and last. */
size_t folds_move(const Folds *f, size_t line, long long by, size_t nlines);
/* How many lines of [a, b) are visible. a must be. */
size_t folds_rows(const Folds *f, size_t a, size_t b);
/* Opens every fold that hides line. */
void folds_reveal(Folds *f, size_t line);
/* The folded head at line, or -1. */
int folds_at(const Folds *f, size_t line);

/* An edit in `line` (at its start, or later in it) took out `removed` line breaks and put
 * in `added`: folds move along; those whose edges it touched open. */
void folds_edit(Folds *f, size_t line, bool at_start, size_t removed, size_t added);

#endif
