/* cparse.h - a small C parser for code completion.
 *
 * It finds what a file declares (functions, variables, typedefs, structs and
 * unions with their fields, enum constants, macros, #includes) and where the
 * function bodies are, without a preprocessor or a full grammar:
 *   - macros are recorded but never expanded; of each #if/#elif/#else chain
 *     only the first branch is read (`#if 0` blocks are skipped)
 *   - attribute-like macros around declarations are recognized and dropped
 *     (SDL_DECLSPEC ... SDLCALL, __attribute__((...)), __declspec(...))
 *   - code it doesn't understand is skipped up to the next `;` or `}`
 * Function bodies are skipped; their locals are read on demand (cparse_locals). */
#ifndef CEDIT_CPARSE_H
#define CEDIT_CPARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CK_FUNC,        /* function (prototype or definition) */
    CK_VAR,         /* global variable */
    CK_TYPEDEF,
    CK_MACRO,
    CK_ENUMC,       /* enum constant */
    CK_FIELD,       /* struct/union member */
    CK_PARAM,       /* function parameter */
    CK_LOCAL,       /* local variable */
} CKind;

typedef struct CAgg CAgg;
typedef struct CDecl CDecl;

struct CDecl {
    const char *name;       /* NULL: anonymous struct/union member, unnamed parameter, "..." */
    const char *type;       /* base type, no qualifiers: "int", "unsigned char", "struct Foo", "Tab";
                               NULL when the type is an anonymous struct (see agg) */
    CAgg *agg;              /* the struct/union/enum defined inside this declaration, if any */
    int ptr;                /* pointer levels + array dimensions (functions: of the return type) */
    CKind kind;
    bool is_func;           /* function, function-like macro or function pointer: has params */
    bool is_static;
    CDecl *params;
    int nparams;            /* a "..." parameter has name NULL and text "..." */
    const char *text;       /* for display: "int foo(int a, char *b)", "const char *name" */
    const char *type_text;  /* the type alone: "const char *", "int [4]"; functions: return type */
    size_t off;             /* byte offset of the name in the file */
    int depth;              /* locals: block nesting depth */
};

struct CAgg {
    const char *tag;        /* "struct Foo", "union U", "enum E"; NULL when anonymous */
    bool is_union, is_enum;
    CDecl *fields;
    int nfields, cap;
};

typedef struct {
    size_t open, close;     /* offsets of the body's { and } (close = end of text if unterminated) */
    int fn;                 /* index of the function in decls */
} CBody;

typedef struct {
    const char *path;       /* as written: "foo.h" or "SDL3/SDL.h" */
    bool angle;             /* <...> */
} CInclude;

typedef struct CArena CArena;

typedef struct {
    CDecl *decls;
    int ndecls, cap;
    CAgg **aggs;            /* every struct/union/enum body, tagged or not */
    int naggs, aggs_cap;
    CBody *bodies;          /* sorted by position */
    int nbodies, bodies_cap;
    CInclude *incs;
    int nincs, incs_cap;
    int *hbucket, *hnext;   /* name lookup: decl index chains */
    int hcap;
    CArena *arena;
} CFile;

/* Parses text into f (zeroed first). Returns false only when out of memory. */
bool cparse_file(const char *text, size_t len, CFile *f);
void cfile_free(CFile *f);

/* Declarations named name[0..n): the first one, and the next with the same name. */
const CDecl *cfile_find(const CFile *f, const char *name, size_t n);
const CDecl *cfile_next(const CFile *f, const CDecl *d);
/* struct/union/enum with this tag ("struct Foo") that has a body, or NULL. */
const CAgg *cfile_find_tag(const CFile *f, const char *tag);

/* Locals visible at pos, which lies in body b of text: declarations from the
 * body's start up to pos, minus those in blocks already closed. The function's
 * parameters are not included. scope gets kind CK_LOCAL declarations. */
bool cparse_locals(const char *text, size_t len, const CBody *b, const CDecl *fn, size_t pos, CFile *scope);

/* ---- tokens, for the queries in csense.c ---- */

enum { CT_IDENT = 1, CT_NUM, CT_STR, CT_CHAR, CT_PUNCT, CT_AGG };
enum { CP_ARROW = 0x100, CP_ELLIPSIS };

typedef struct {
    uint8_t kind;
    int punct;              /* CT_PUNCT: the character, or CP_ARROW / CP_ELLIPSIS */
    uint32_t off, len;      /* CT_AGG: aux = index into the file's aggs */
    int aux;
} CTok;

/* Tokens of text[from, to), skipping comments and preprocessor lines.
 * *out is malloc'd. Returns the count, or -1 when out of memory. */
int ctokenize(const char *text, size_t from, size_t to, CTok **out);

/* Keyword classes. */
enum { KW_NONE, KW_TYPE, KW_QUAL, KW_STORAGE, KW_AGG, KW_STMT };
int ckeyword(const char *s, size_t n);

#endif
