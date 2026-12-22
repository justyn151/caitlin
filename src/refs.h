/* refs.h - finding every use of a C name, and changing text at a list of places:
 * the parts of Rename Symbol and Replace in Files that don't need the editor. */
#ifndef CEDIT_REFS_H
#define CEDIT_REFS_H

#include "csense.h"

#include <stdint.h>

/* What is being renamed. */
typedef struct {
    CRefKind kind;      /* CR_LOCAL, CR_FIELD, CR_GLOBAL or CR_TAG */
    char name[128];
    size_t n;
    char *path;         /* the file with the declaration: for locals, members and is_static */
    size_t off;         /* the declaration there: locals and members */
    bool is_static;     /* a static of the .c file path: other files can't mean it */
    bool is_type;       /* a typedef: struct tags of the same name are listed, not sure */
} RefTarget;

/* The path of a file of the CSense, NULL for the built-in C library. */
typedef const char *(*RefPathFn)(const CFile *f, void *ctx);

/* Calls fn for every use of the target in s->cur, which is the file `path`, in order.
 * sure = false: the same name where it can't be told (a member of something unknown, a
 * comment, a macro's text for a member). */
void refs_find(const CSense *s, const char *path, const RefTarget *t, RefPathFn path_of,
               void (*fn)(size_t off, bool sure, void *ctx), void *ctx);

/* The same file: / and \ are equal, and on Windows upper and lower case. */
bool refs_same_path(const char *a, const char *b);

/* A name that could be a C variable: letters, digits, _, not a keyword. */
bool refs_valid_name(const char *s);

/* Text as the editor holds it: no byte order mark, LF line ends. Works in place,
 * returns the new length. */
size_t refs_to_lf(char *text, size_t len);

/* raw is a file as it is on disk; offs (ascending) are places in its refs_to_lf form.
 * Returns a malloc'd copy with ndel bytes at each replaced by ins; everything else,
 * line ends and byte order mark too, stays as it is. NULL when out of memory. */
char *refs_apply(const char *raw, size_t len, const size_t *offs, size_t n, size_t ndel,
                 const char *ins, size_t nins, size_t *out_len);

uint64_t refs_hash(const char *text, size_t len);

#endif
