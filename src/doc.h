/* doc.h - a document: a file's text in a Buffer, plus what's needed to save it
 * back exactly as it was (line endings, BOM), undo/redo, and a syntax cache.
 *
 * All edits go through doc_replace inside a transaction (doc_begin/doc_end);
 * one transaction is one undo step. */
#ifndef CEDIT_DOC_H
#define CEDIT_DOC_H

#include "buffer.h"
#include "syntax.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A selection: anchor is where it started, head is where the cursor is.
 * anchor == head means a plain cursor. */
typedef struct {
    size_t head, anchor;
} Sel;

typedef struct {
    size_t pos;
    char *del;          /* text that was removed at pos */
    size_t ndel;
    char *ins;          /* text that was inserted at pos */
    size_t nins;
} UndoOp;

/* Kinds of edit; consecutive TYPE (or DELETE) edits merge into one undo step. */
enum { EDIT_OTHER, EDIT_TYPE, EDIT_DELETE };

typedef struct {
    UndoOp *ops;
    int nops, cap;
    Sel *before, *after;    /* cursors before/after, restored by undo/redo */
    int nbefore, nafter;
    int kind;
    uint64_t time;
    unsigned id;
    unsigned group;         /* nonzero: undone and redone together with its neighbors */
} UndoTxn;

typedef struct Doc {
    Buffer buf;
    char *path;
    const char *name;   /* base name, points into path */
    bool crlf;          /* file uses CRLF line endings (converted to LF in memory) */
    bool bom;           /* file started with a UTF-8 byte order mark */
    Lang lang;          /* highlighting, indenting, comments */
    bool is_c;          /* lang == LANG_C: code sense */
    bool indent_tabs;   /* Tab key inserts '\t' (else spaces) */
    bool modified;      /* differs from the last save (follows undo/redo) */
    bool is_new;        /* file didn't exist yet; created on first save */
    int64_t disk_stamp; /* file's modification stamp when last read or saved */
    unsigned version;   /* changes with every edit (undo and redo too) */

    UndoTxn *undo, *redo;
    int nundo, undo_cap, nredo, redo_cap;
    bool in_txn;
    unsigned next_id, saved_id;
    unsigned group;     /* doc_group: the group new steps join (0 = none) */

    SynState *syn;      /* syn[i] = highlighter state at the start of line i */
    size_t syn_cap, syn_valid;
} Doc;

/* Called after every change to any document, so views can move their cursors:
 * at pos, ndel bytes were replaced by nins bytes. */
typedef void (*DocChangeHook)(Doc *d, size_t pos, size_t ndel, size_t nins);
void doc_set_change_hook(DocChangeHook fn);

/* Opens path. A missing file gives an empty new document (saved on Ctrl+S).
 * Returns NULL and fills err if the file can't be read. */
Doc *doc_open(const char *path, char *err, size_t errlen);
void doc_close(Doc *d);

/* Crash-safe save with the original line endings and BOM. */
bool doc_save(Doc *d, char *err, size_t errlen);

/* Transactions. `sels` are the editing view's cursors (for undo to restore). */
void doc_begin(Doc *d, int kind, const Sel *sels, int nsels, uint64_t now);
bool doc_replace(Doc *d, size_t pos, size_t ndel, const char *ins, size_t nins);
void doc_end(Doc *d, const Sel *sels, int nsels);

/* Undo/redo one transaction. *sels points at the cursors to restore
 * (owned by the document, valid until the next edit). */
bool doc_undo(Doc *d, const Sel **sels, int *nsels);
bool doc_redo(Doc *d, const Sel **sels, int *nsels);

/* Between doc_group(d, true) and doc_group(d, false), every step joins one group
 * that a single undo or redo takes back or redoes whole (a vim change: `ciw`, then
 * the typing). */
void doc_group(Doc *d, bool on);

/* Copies [pos, pos+n) into a new NUL-terminated string (free it). */
/* Points the document at another file (Save As, rename). */
bool doc_set_path(Doc *d, const char *path);

/* Reads the file again; the change is one undo step and the document counts as
 * saved. Returns false (with err) if the file can't be read. */
bool doc_reload(Doc *d, char *err, size_t errlen);

/* The file changed on disk since it was last read or saved. */
bool doc_changed_on_disk(Doc *d);

char *doc_text(Doc *d, size_t pos, size_t n);

/* Search for needle starting at `from`, wrapping around the end.
 * icase: ASCII case-insensitive. */
bool doc_find(Doc *d, const char *needle, size_t n, size_t from, bool forward, bool icase,
              size_t *found);

/* First match of needle starting in text[lo..hi] (inclusive), or SIZE_MAX. */
size_t text_find(const char *text, size_t lo, size_t hi, const char *needle, size_t n, bool icase);

/* Highlighter state at the start of line (computed lazily, cached). */
SynState doc_syn_state(Doc *d, size_t line);

#endif
