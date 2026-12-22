/* cindex.h - the project's C declarations, for code completion.
 *
 * The index holds every .c/.h file of the open folder (except build output and
 * vendored code: vendor/, third_party/, build/, ...), every header they
 * #include, found next to the including file or anywhere in the folder, vendored
 * code included (<SDL3/SDL.h> resolves to vendor/SDL3/.../SDL3/SDL.h), and the
 * C standard library's common declarations, built in. Files are parsed when
 * first needed and again when they change. */
#ifndef CEDIT_CINDEX_H
#define CEDIT_CINDEX_H

#include "csense.h"

#include <stdbool.h>
#include <stddef.h>

/* A new folder (NULL: none). Nothing is read until the first query. */
void cindex_open(const char *root);
void cindex_close(void);

/* Files were added, renamed or deleted: walk the folder again at the next query. */
void cindex_rescan(void);
/* Files may have changed outside cedit: check their times at the next query. */
void cindex_check(void);
/* path was saved from cedit: read it again at the next query. */
void cindex_saved(const char *path);

/* Everything needed for a query in a document: its live text (parsed again
 * when version changes) plus the index. key identifies the document. The
 * result stays valid until the next call. */
bool cindex_sense(const void *key, unsigned version, const char *path, const char *text, size_t len,
                  CSense *out);

/* The path of a file in the last cindex_sense result (with / separators), or
 * NULL for the built-in C library. */
const char *cindex_path(const CFile *f);

/* The header an #include in file `from` names (malloc'd, with / separators), or NULL
 * when it isn't in the folder. Uses the header list of the last cindex_sense. */
char *cindex_include(const char *from, const char *name, bool angle);

/* Calls fn once for each folder that the #includes of the last cindex_sense's document,
 * and of the headers they lead to, need in the compiler's search path. */
void cindex_include_dirs(void (*fn)(const char *dir, void *ctx), void *ctx);

#endif
