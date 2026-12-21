/* csense.h - code completion queries over parsed C files: what a name means at
 * a position, the members after `.` / `->`, and the signature of the call the
 * cursor is in. Expressions are typed by following declarations:
 *   p->rect.w   a->items[i].name   get_tab()->doc   ((Foo *)ptr)->x   (*pp)->y */
#ifndef CEDIT_CSENSE_H
#define CEDIT_CSENSE_H

#include "cparse.h"

typedef struct {
    const CFile *const *files;  /* the rest of the project (headers, other .c files) */
    int nfiles;
    const CFile *cur;           /* the document being edited, parsed from text */
    const char *text;
    size_t len;
} CSense;

/* Names visible at one position: locals and parameters, then files. */
typedef struct {
    const CSense *s;
    CFile locals;
    const CDecl *fn;            /* the function pos is in, or NULL */
} CScope;

void cs_scope_open(CScope *sc, const CSense *s, size_t pos);
void cs_scope_close(CScope *sc);
/* What name means here, or NULL. */
const CDecl *cs_lookup(const CScope *sc, const char *name, size_t n);
/* Calls fn for each local and parameter visible here (innermost first). */
void cs_each_local(const CScope *sc, void (*fn)(const CDecl *d, void *ctx), void *ctx);

/* Members that may follow text[..end), which ends with `.` or `->`: calls fn
 * for each (in declaration order, looking into anonymous inner structs/unions).
 * Returns false when the type of the expression before it isn't known. */
bool cs_members(const CSense *s, size_t end, void (*fn)(const CDecl *d, void *ctx), void *ctx);

typedef struct {
    char text[256];             /* "int foo(int a, char *b)" */
    int hl0, hl1;               /* the current argument: text[hl0, hl1), or -1 */
    int arg;                    /* the argument the cursor is in, from 0 */
    size_t open;                /* offset of the call's ( */
} CSig;

/* The call whose argument list contains pos. */
bool cs_signature(const CSense *s, size_t pos, CSig *out);

/* A short description for completion lists: a variable's type, a function's prototype... */
void cs_detail(const CDecl *d, char *buf, size_t cap);

#endif
