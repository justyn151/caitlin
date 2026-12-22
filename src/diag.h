/* diag.h - compiler messages attached to the lines of one file, for showing
 * them next to the code. No I/O here. */
#ifndef CEDIT_DIAG_H
#define CEDIT_DIAG_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    size_t line;            /* 0-based */
    long col;               /* 1-based, 0 = unknown */
    int kind;               /* LOC_ERROR or LOC_WARNING (build.h) */
    char *msg;
} Diag;

typedef struct {
    Diag *v;                /* in line order; at most one per line, the most serious */
    int n, cap;
} DiagList;

void diag_clear(DiagList *l);
/* Keeps the first error of a line, or its first warning when it has no error. */
void diag_add(DiagList *l, size_t line, long col, int kind, const char *msg);
const Diag *diag_at(const DiagList *l, size_t line);

/* The document changed at `line`: `removed` line breaks went, `added` came. */
void diag_edit(DiagList *l, size_t line, size_t removed, size_t added);

/* The message part of a compiler line: without location, "error:" and "[-Wflag]". */
void diag_message(const char *text, char *buf, size_t cap);

/* Reads the output of a compiler (gcc, clang) or Python that checked the file
 * whose name ends with `base`. An error inside a header lands on the #include
 * that leads to it. When an #include can't be found, its name goes to missing
 * (else ""): the other messages can't be trusted then. */
void diag_parse(DiagList *l, const char *out, size_t len, const char *base, char *missing, size_t cap);

#endif
