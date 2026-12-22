/* doc.c - documents: load, save, edit, syntax cache. */
#include "doc.h"
#include "platform.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void free_txn(UndoTxn *t);

static char *dup_str(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p)
        memcpy(p, s, n);
    return p;
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++)
        if ((*p == '/' || *p == '\\') && p[1])
            b = p + 1;
    return b;
}

/* Tabs if more lines are indented with tabs than with spaces. */
static bool detect_tabs(const char *t, size_t n)
{
    long tabs = 0, spaces = 0;
    bool at_start = true;
    for (size_t i = 0; i < n; i++) {
        if (at_start) {
            if (t[i] == '\t')
                tabs++;
            else if (t[i] == ' ' && i + 1 < n && t[i + 1] == ' ')
                spaces++;
        }
        at_start = t[i] == '\n';
    }
    return tabs > spaces;
}

/* Strips the BOM and turns CRLF into LF in place; returns the start of the text. */
static char *decode(char *text, size_t *len, bool *bom, bool *crlf)
{
    char *p = text;
    size_t n = *len;
    *bom = n >= 3 && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
           (unsigned char)p[2] == 0xBF;
    if (*bom) {
        p += 3;
        n -= 3;
    }
    /* line endings follow the first line break; "\r\n" becomes "\n" in memory */
    char *nl = memchr(p, '\n', n);
    *crlf = nl && nl > p && nl[-1] == '\r';
    size_t w = 0;
    for (size_t r = 0; r < n; r++) {
        if (p[r] == '\r' && r + 1 < n && p[r + 1] == '\n')
            continue;
        p[w++] = p[r];
    }
    *len = w;
    return p;
}

Doc *doc_open(const char *path, char *err, size_t errlen)
{
    Doc *d = calloc(1, sizeof *d);
    if (!d || !buf_init(&d->buf) || !(d->path = dup_str(path))) {
        snprintf(err, errlen, "out of memory");
        if (d)
            doc_close(d);
        return NULL;
    }
    d->name = base_name(d->path);
    d->lang = syntax_lang(d->name);
    d->is_c = d->lang == LANG_C;

    char *text = NULL;
    size_t len = 0;
    FileStatus st = plat_read_file(path, &text, &len);
    if (st == FILE_NOT_FOUND) {
        d->is_new = true;
        d->crlf = false;
#ifdef _WIN32
        d->crlf = true; /* new files on Windows get Windows line endings */
#endif
        return d;
    }
    if (st != FILE_OK) {
        snprintf(err, errlen, "Cannot read %s", path);
        doc_close(d);
        return NULL;
    }

    char *p = decode(text, &len, &d->bom, &d->crlf);
    d->disk_stamp = plat_file_mtime(path);
    d->indent_tabs = detect_tabs(p, len);
    bool ok = buf_set(&d->buf, p, len);
    free(text);
    if (!ok) {
        snprintf(err, errlen, "out of memory");
        doc_close(d);
        return NULL;
    }
    return d;
}

void doc_close(Doc *d)
{
    if (!d)
        return;
    buf_free(&d->buf);
    free(d->path);
    free(d->syn);
    for (int i = 0; i < d->nundo; i++)
        free_txn(&d->undo[i]);
    for (int i = 0; i < d->nredo; i++)
        free_txn(&d->redo[i]);
    free(d->undo);
    free(d->redo);
    free(d);
}

bool doc_save(Doc *d, char *err, size_t errlen)
{
    size_t len = buf_len(&d->buf);
    size_t extra = (d->bom ? 3 : 0) + (d->crlf ? buf_line_count(&d->buf) : 0);
    char *text = malloc(len + 1);
    char *out = malloc(len + extra + 1);
    if (!text || !out) {
        free(text);
        free(out);
        snprintf(err, errlen, "out of memory");
        return false;
    }
    buf_copy(&d->buf, 0, len, text);

    size_t n = 0;
    if (d->bom) {
        out[n++] = (char)0xEF;
        out[n++] = (char)0xBB;
        out[n++] = (char)0xBF;
    }
    for (size_t i = 0; i < len; i++) {
        if (d->crlf && text[i] == '\n')
            out[n++] = '\r';
        out[n++] = text[i];
    }
    free(text);

    bool ok = plat_write_file_atomic(d->path, out, n, err, errlen);
    free(out);
    if (ok) {
        d->saved_id = d->nundo ? d->undo[d->nundo - 1].id : 0;
        d->disk_stamp = plat_file_mtime(d->path);
        d->modified = false;
        d->is_new = false;
    }
    return ok;
}

/* ---- editing and undo ------------------------------------------------------------ */

static DocChangeHook g_hook;

void doc_set_change_hook(DocChangeHook fn)
{
    g_hook = fn;
}

static void update_modified(Doc *d)
{
    unsigned current = d->nundo ? d->undo[d->nundo - 1].id : 0;
    d->modified = current != d->saved_id;
}

static void syn_invalidate(Doc *d, size_t pos)
{
    size_t line = buf_line_of(&d->buf, pos);
    if (d->syn_valid > line + 1)
        d->syn_valid = line + 1;
}

/* The raw change, without undo recording. */
static bool apply(Doc *d, size_t pos, size_t ndel, const char *ins, size_t nins)
{
    syn_invalidate(d, pos);
    d->version++;
    if (nins && !buf_insert(&d->buf, pos + ndel, ins, nins))
        return false;
    buf_delete(&d->buf, pos, ndel);
    if (g_hook)
        g_hook(d, pos, ndel, nins);
    return true;
}

static void free_txn(UndoTxn *t)
{
    for (int i = 0; i < t->nops; i++) {
        free(t->ops[i].del);
        free(t->ops[i].ins);
    }
    free(t->ops);
    free(t->before);
    free(t->after);
    memset(t, 0, sizeof *t);
}

static void clear_redo(Doc *d)
{
    for (int i = 0; i < d->nredo; i++)
        free_txn(&d->redo[i]);
    d->nredo = 0;
}

static Sel *copy_sels(const Sel *s, int n)
{
    if (n <= 0)
        return NULL;
    Sel *c = malloc((size_t)n * sizeof *c);
    if (c)
        memcpy(c, s, (size_t)n * sizeof *c);
    return c;
}

static bool sels_equal(const Sel *a, int na, const Sel *b, int nb)
{
    return na == nb && (na == 0 || memcmp(a, b, (size_t)na * sizeof *a) == 0);
}

static bool push_txn(UndoTxn **stack, int *n, int *cap, UndoTxn *t)
{
    if (*n == *cap) {
        int nc = *cap ? *cap * 2 : 64;
        UndoTxn *s = realloc(*stack, (size_t)nc * sizeof *s);
        if (!s)
            return false;
        *stack = s;
        *cap = nc;
    }
    (*stack)[(*n)++] = *t;
    return true;
}

#define MERGE_MS 1500

void doc_begin(Doc *d, int kind, const Sel *sels, int nsels, uint64_t now)
{
    if (d->in_txn)
        return;
    d->in_txn = true;
    clear_redo(d);

    /* keep typing in the same undo step: same kind, soon after, cursors where it left them */
    if (kind != EDIT_OTHER && d->nundo > 0) {
        UndoTxn *top = &d->undo[d->nundo - 1];
        if (top->kind == kind && top->group == d->group && now - top->time < MERGE_MS &&
            top->id != d->saved_id && sels_equal(top->after, top->nafter, sels, nsels)) {
            top->time = now;
            return;
        }
    }

    UndoTxn t = {0};
    t.kind = kind;
    t.time = now;
    t.id = ++d->next_id;
    t.group = d->group;
    t.before = copy_sels(sels, nsels);
    t.nbefore = t.before ? nsels : 0;
    if (!push_txn(&d->undo, &d->nundo, &d->undo_cap, &t))
        free_txn(&t);
}

bool doc_replace(Doc *d, size_t pos, size_t ndel, const char *ins, size_t nins)
{
    size_t len = buf_len(&d->buf);
    if (pos > len)
        pos = len;
    if (ndel > len - pos)
        ndel = len - pos;
    if (ndel == 0 && nins == 0)
        return true;

    bool own_txn = !d->in_txn;
    if (own_txn)
        doc_begin(d, EDIT_OTHER, NULL, 0, 0);

    UndoOp op = { .pos = pos, .ndel = ndel, .nins = nins };
    op.del = ndel ? doc_text(d, pos, ndel) : NULL;
    op.ins = nins ? malloc(nins) : NULL;
    bool ok = (!ndel || op.del) && (!nins || op.ins) && apply(d, pos, ndel, ins, nins);
    if (ok && op.ins)
        memcpy(op.ins, ins, nins);

    UndoTxn *t = d->nundo ? &d->undo[d->nundo - 1] : NULL;
    if (ok && t) {
        if (t->nops == t->cap) {
            int nc = t->cap ? t->cap * 2 : 8;
            UndoOp *o = realloc(t->ops, (size_t)nc * sizeof *o);
            if (o) {
                t->ops = o;
                t->cap = nc;
            }
        }
        if (t->nops < t->cap) {
            t->ops[t->nops++] = op;
            op.del = op.ins = NULL;
        }
    }
    free(op.del);
    free(op.ins);

    if (own_txn)
        doc_end(d, NULL, 0);
    else
        update_modified(d);
    return ok;
}

void doc_end(Doc *d, const Sel *sels, int nsels)
{
    if (!d->in_txn)
        return;
    d->in_txn = false;
    if (d->nundo == 0)
        return;
    UndoTxn *t = &d->undo[d->nundo - 1];
    if (t->nops == 0) { /* nothing changed: no undo step */
        free_txn(t);
        d->nundo--;
    } else {
        free(t->after);
        t->after = copy_sels(sels, nsels);
        t->nafter = t->after ? nsels : 0;
    }
    update_modified(d);
}

static bool undo_one(Doc *d, const Sel **sels, int *nsels)
{
    if (d->in_txn || d->nundo == 0)
        return false;
    UndoTxn t = d->undo[d->nundo - 1];
    for (int i = t.nops - 1; i >= 0; i--) {
        const UndoOp *op = &t.ops[i];
        apply(d, op->pos, op->nins, op->del, op->ndel);
    }
    d->nundo--;
    if (!push_txn(&d->redo, &d->nredo, &d->redo_cap, &t)) {
        free_txn(&t);
        *sels = NULL;
        *nsels = 0;
    } else {
        *sels = d->redo[d->nredo - 1].before;
        *nsels = d->redo[d->nredo - 1].nbefore;
    }
    update_modified(d);
    return true;
}

static bool redo_one(Doc *d, const Sel **sels, int *nsels)
{
    if (d->in_txn || d->nredo == 0)
        return false;
    UndoTxn t = d->redo[d->nredo - 1];
    for (int i = 0; i < t.nops; i++) {
        const UndoOp *op = &t.ops[i];
        apply(d, op->pos, op->ndel, op->ins, op->nins);
    }
    d->nredo--;
    t.time = 0; /* a redone step never merges with new typing */
    if (!push_txn(&d->undo, &d->nundo, &d->undo_cap, &t)) {
        free_txn(&t);
        *sels = NULL;
        *nsels = 0;
    } else {
        *sels = d->undo[d->nundo - 1].after;
        *nsels = d->undo[d->nundo - 1].nafter;
    }
    update_modified(d);
    return true;
}

bool doc_undo(Doc *d, const Sel **sels, int *nsels)
{
    if (d->in_txn || d->nundo == 0)
        return false;
    unsigned g = d->undo[d->nundo - 1].group;
    undo_one(d, sels, nsels);
    while (g && d->nundo > 0 && d->undo[d->nundo - 1].group == g)
        undo_one(d, sels, nsels);
    return true;
}

bool doc_redo(Doc *d, const Sel **sels, int *nsels)
{
    if (d->in_txn || d->nredo == 0)
        return false;
    unsigned g = d->redo[d->nredo - 1].group;
    redo_one(d, sels, nsels);
    while (g && d->nredo > 0 && d->redo[d->nredo - 1].group == g)
        redo_one(d, sels, nsels);
    return true;
}

void doc_group(Doc *d, bool on)
{
    static unsigned next = 0;
    d->group = on ? ++next : 0;
}

char *doc_text(Doc *d, size_t pos, size_t n)
{
    size_t len = buf_len(&d->buf);
    if (pos > len)
        pos = len;
    if (n > len - pos)
        n = len - pos;
    char *s = malloc(n + 1);
    if (!s)
        return NULL;
    buf_copy(&d->buf, pos, n, s);
    s[n] = '\0';
    return s;
}

static bool match_at(const char *text, const char *needle, size_t n, bool icase)
{
    if (!icase)
        return memcmp(text, needle, n) == 0;
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)text[i]) != tolower((unsigned char)needle[i]))
            return false;
    return true;
}

size_t text_find(const char *text, size_t lo, size_t hi, const char *needle, size_t n, bool icase)
{
    unsigned char c0 = (unsigned char)needle[0];
    if (!icase || tolower(c0) == toupper(c0)) { /* jump between copies of the first byte */
        const char *end = text + hi + 1;
        for (const char *p = text + lo; p < end; p++) {
            p = memchr(p, c0, (size_t)(end - p));
            if (!p)
                break;
            if (match_at(p, needle, n, icase))
                return (size_t)(p - text);
        }
        return SIZE_MAX;
    }
    static unsigned char lower[256];
    if (!lower['A'])
        for (int c = 0; c < 256; c++)
            lower[c] = (unsigned char)tolower(c);
    unsigned char l0 = lower[c0];
    for (size_t i = lo; i <= hi; i++)
        if (lower[(unsigned char)text[i]] == l0 && match_at(text + i, needle, n, true))
            return i;
    return SIZE_MAX;
}

bool doc_find(Doc *d, const char *needle, size_t n, size_t from, bool forward, bool icase,
              size_t *found)
{
    size_t len = buf_len(&d->buf);
    if (n == 0 || n > len)
        return false;
    const char *text = buf_contiguous(&d->buf);
    size_t last = len - n; /* last possible match start */
    if (from > len)
        from = len;

    if (forward) {
        size_t i = from <= last ? text_find(text, from, last, needle, n, icase) : SIZE_MAX;
        if (i == SIZE_MAX && from > 0) /* wrap around */
            i = text_find(text, 0, from - 1 < last ? from - 1 : last, needle, n, icase);
        if (i != SIZE_MAX)
            return *found = i, true;
    } else {
        size_t start = from > 0 ? from - 1 : len;
        if (start > last)
            start = last;
        for (size_t i = start + 1; i-- > 0;)
            if (match_at(text + i, needle, n, icase))
                return *found = i, true;
        for (size_t i = last + 1; i-- > start + 1;)
            if (match_at(text + i, needle, n, icase))
                return *found = i, true;
    }
    return false;
}

SynState doc_syn_state(Doc *d, size_t line)
{
    if (!d->lang)
        return SYN_STATE_START;
    size_t nlines = buf_line_count(&d->buf);
    if (line >= nlines)
        line = nlines - 1;

    if (d->syn_cap < nlines + 1) {
        size_t cap = d->syn_cap ? d->syn_cap : 1024;
        while (cap < nlines + 1)
            cap *= 2;
        SynState *s = realloc(d->syn, cap * sizeof *s);
        if (!s)
            return SYN_STATE_START;
        d->syn = s;
        d->syn_cap = cap;
    }
    if (d->syn_valid == 0) {
        d->syn[0] = SYN_STATE_START;
        d->syn_valid = 1;
    }

    static char *text;
    static uint8_t *roles;
    static size_t cap;
    while (d->syn_valid <= line) {
        size_t i = d->syn_valid - 1;
        size_t start = buf_line_start(&d->buf, i);
        size_t len = buf_line_end(&d->buf, i) - start;
        if (len > cap) {
            size_t nc = cap ? cap : 256;
            while (nc < len)
                nc *= 2;
            char *t = realloc(text, nc);
            if (t)
                text = t;
            uint8_t *r = realloc(roles, nc);
            if (r)
                roles = r;
            if (!t || !r)
                return d->syn[i];
            cap = nc;
        }
        buf_copy(&d->buf, start, len, text);
        d->syn[i + 1] = syntax_line(d->lang, text, (int)len, d->syn[i], roles);
        d->syn_valid++;
    }
    return d->syn[line];
}

bool doc_set_path(Doc *d, const char *path)
{
    char *p = dup_str(path);
    if (!p)
        return false;
    free(d->path);
    d->path = p;
    d->name = base_name(p);
    Lang was = d->lang;
    d->lang = syntax_lang(d->name);
    d->is_c = d->lang == LANG_C;
    if (d->lang != was)
        d->syn_valid = 0;
    d->disk_stamp = plat_file_mtime(p);
    return true;
}

bool doc_reload(Doc *d, char *err, size_t errlen)
{
    char *text = NULL;
    size_t len = 0;
    if (plat_read_file(d->path, &text, &len) != FILE_OK) {
        snprintf(err, errlen, "Cannot read %s", d->path);
        return false;
    }
    char *p = decode(text, &len, &d->bom, &d->crlf);
    doc_begin(d, EDIT_OTHER, NULL, 0, 0);
    bool ok = doc_replace(d, 0, buf_len(&d->buf), p, len);
    doc_end(d, NULL, 0);
    free(text);
    if (!ok) {
        snprintf(err, errlen, "out of memory");
        return false;
    }
    d->saved_id = d->nundo ? d->undo[d->nundo - 1].id : 0;
    d->modified = false;
    d->is_new = false;
    d->disk_stamp = plat_file_mtime(d->path);
    return true;
}

bool doc_changed_on_disk(Doc *d)
{
    if (d->is_new)
        return false;
    int64_t now = plat_file_mtime(d->path);
    return now != 0 && now != d->disk_stamp;
}
