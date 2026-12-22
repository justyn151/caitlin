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

/* A place where a name is declared. */
typedef struct {
    const CFile *file;          /* s->cur or one of s->files */
    size_t off;                 /* offset of the name in that file */
} CDef;

/* Where the name text[start, end) is declared, for "go to definition": a
 * member after . or ->, a local or parameter, or a global. For globals,
 * functions with a body come first, then the other declarations of the name
 * (prototypes, externs, the macro); when the name at start is itself one of
 * them, the next one is returned, so asking again cycles definition ->
 * prototype -> definition. */
bool cs_definition(const CSense *s, size_t start, size_t end, CDef *out);

/* What a name in the current file refers to, for renaming. */
typedef enum {
    CR_NONE,        /* a goto label, or nothing known */
    CR_LOCAL,       /* a local or parameter: file and off say which */
    CR_FIELD,       /* a struct or union member: file and off say which */
    CR_MEMBER,      /* a member, but the type of what is before . or -> isn't known */
    CR_GLOBAL,      /* anything at file level; decl is NULL when it isn't declared anywhere */
    CR_TAG,         /* after struct, union or enum */
} CRefKind;

typedef struct {
    CRefKind kind;
    const CFile *file;
    size_t off;
    const CDecl *decl;
    bool is_private;    /* CR_GLOBAL: the current file has its own static one */
} CRef;

CRef cs_resolve(const CSense *s, size_t start, size_t end);

/* A short description for completion lists: a variable's type, a function's prototype... */
void cs_detail(const CDecl *d, char *buf, size_t cap);

#endif
