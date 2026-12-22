/* app.c - the workbench: explorer sidebar, editor panes, tabs and splits,
 * and the editing commands that act on the focused pane.
 *
 * Every view (tab) has one or more cursors. Each cursor is a selection
 * (anchor..head); a plain cursor has anchor == head. Editing commands work on
 * all cursors at once, as one undo step. */
#include "app.h"
#include "build.h"
#include "cindex.h"
#include "diag.h"
#include "doc.h"
#include "explorer.h"
#include "fold.h"
#include "linediff.h"
#include "process.h"
#include "refs.h"
#include "render.h"
#include "syntax.h"
#include "theme.h"
#include "ui.h"
#include "utf8.h"

#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DOCS      256
#define MAX_TABS      32
#define MAX_PANES     2
#define TAB_WIDTH     (A.tab_width) /* columns per tab stop: tab_width in settings */
#define SIDEBAR_MIN_W 16
#define SIDEBAR_MAX_W 30
#define MIN_PANE_COLS 10
#define MIN_PANE_ROWS 4
#define BLINK_MS      530  /* the Windows default caret blink rate */
#define FIND_MAX      255

typedef struct {
    size_t head, anchor;
    int goal;           /* column Up/Down try to stay in */
    bool primary;       /* the main cursor: the view follows it */
} Cur;

/* A tab is a view of a document; two tabs (e.g. in a split) can show the same
 * document with their own cursors and scroll position. */
typedef struct {
    int doc;            /* index into A.docs */
    Cur *curs;          /* sorted by position, never overlapping, at least one */
    int ncurs, curs_cap;
    size_t top;         /* first visible line */
    int left;           /* first visible column */
    bool follow;        /* scroll to show the main cursor at the next draw */
    Folds folds;        /* what is folded in this view */
    size_t fold_lines;  /* the document's line count, to see what an edit did to it */
} Tab;

typedef struct {
    int x0, x1;         /* screen columns of a tab label in the top border */
} TabHit;

typedef struct {
    Tab tabs[MAX_TABS];
    int ntabs, active;
    Rect rect;
    int body_h;         /* text rows */
    int text_x, text_y, text_w; /* where the text starts on screen (after the gutter) */
    TabHit hits[MAX_TABS];
    int nhits;
    int gutter_w;       /* line numbers, 0 = none */
} Pane;

enum { SPLIT_NONE, SPLIT_SIDE, SPLIT_STACK };
enum { DRAG_NONE, DRAG_SIDEBAR, DRAG_SPLIT, DRAG_SELECT, DRAG_OUTPUT };

static struct {
    char *root;

    bool sidebar;
    int side_sel, side_top;
    bool side_follow;   /* scroll the explorer to keep the selection visible */
    Rect side_rect;

    Doc *docs[MAX_DOCS]; /* NULL = free slot */

    Pane panes[MAX_PANES];
    int split;
    int focus;          /* -1 = explorer, else pane index */
    int last_pane;      /* pane that files opened from the explorer go to */

    /* layout: sizes survive window resizes */
    int cols, rows;     /* screen size at the last draw */
    Rect area;          /* where the panes go (screen minus explorer) */
    int side_w;         /* explorer width in columns, 0 = automatic */
    float split_frac;   /* share of the area that pane 0 gets */
    int drag;           /* DRAG_*: a border or a selection being dragged */
    int drag_off;       /* grab offset from the border being dragged */
    int drag_pane;      /* pane of a selection drag */

    bool win_focused;
    uint64_t blink_epoch;
    bool overwrite;     /* Insert key: overwrite mode */
    unsigned edit_serial; /* changes with every edit of any document */
    int tab_width;      /* settings: columns per tab stop */
    bool blink;         /* settings: the cursor blinks */
    bool autocomplete;  /* settings: the completion list opens by itself */
    bool restore_session; /* settings: reopen a folder's files */
    bool trim_whitespace; /* settings: drop spaces at line ends when saving */
    bool final_newline; /* settings: end files with a line break when saving */
    bool inline_errors; /* settings: check the code in the background, errors next to it */
    bool git_marks;     /* settings: mark lines changed since the last commit */
    bool quit;          /* the Quit command was chosen */
    char note[96];      /* a short message in the focused pane's bottom border, until the next key */

    /* find bar */
    struct {
        bool open;
        bool focused;   /* typing goes into the find field */
        bool fresh;     /* the first key typed replaces the prefilled text */
        int pane;
        char text[FIND_MAX + 1];
        int len;
        size_t origin;  /* where the search started (incremental search) */
        bool replace;   /* the Replace field is shown (Ctrl+H) */
        int field;      /* 0 = find field, 1 = replace field */
        char rtext[FIND_MAX + 1];
        int rlen;
        char status[32]; /* e.g. "Replaced 5", until the next key */
    } find;

    const Theme *theme;
    bool line_numbers;
    float wheel_acc, wheel_acc_x;
    char *line_clip;    /* clipboard text of the last whole-line copy (no selection) */

    char *line;         /* scratch copy of one line */
    size_t line_cap;
    uint8_t *roles;     /* syntax role per byte of a line */
    uint8_t *marks;     /* selection/match flags per byte of a line */
    size_t roles_cap;
} A;

enum { MARK_SEL = 1, MARK_MATCH = 2, MARK_BRACKET = 4 };

/* The output panel under the panes: what F9 (build) and Ctrl+F9 (run) print. */
#define OUT_MAX_LINES 20000
#define OUT_MAX_DIRS  16
enum { OUT_IDLE, OUT_BUILD, OUT_RUN, OUT_SEARCH };
enum { OUTK_CMD = 100, OUTK_DONE, OUTK_FAIL }; /* line kinds besides LOC_* */

typedef struct {
    char *text;
    int kind;           /* LOC_* or OUTK_* */
    char *file;         /* full path, when the line names a place in a file */
    long line, col;

    bool hit;           /* a place that Replace in Files or Rename Symbol will change */
    bool skip;          /* but not this one */
    size_t off;         /* where, in the file's text as the editor holds it */
    uint64_t hash;      /* of that whole text: a file that changed since is left alone */
} OutLine;

static struct {
    bool open, focused;
    int h;              /* rows with the frame, 0 = automatic */
    Rect rect;
    OutLine *lines;
    int n, cap;
    int sel, top, left; /* sel -1 = none */
    bool tail;          /* keep the newest line in view */
    bool sel_pending;   /* the selected line was not visited yet: F8 goes there first */
    bool follow;        /* scroll to the selection at the next draw */

    Proc *proc;
    int phase;          /* OUT_*: what is running */
    int shown;          /* OUT_BUILD or OUT_RUN: what the panel shows */
    bool run_after;     /* Ctrl+F9: run once the build succeeds */
    bool stopped;
    uint64_t started;
    char *dirs[OUT_MAX_DIRS]; /* make's "Entering directory" folders */
    int ndirs;
    char *partial;      /* output after the last newline */
    size_t plen, pcap;
    int errors, warnings;
    char status[96];    /* in the top border */

    char *build_cmd, *run_cmd; /* this project's commands, NULL = default */
} O;

/* Replace in Files, Rename Symbol: the change that the places in the output panel wait for. */
static struct {
    bool active;
    bool rename;
    char old[1024], with[1024];
} CH;

/* Recently opened files and folders, newest first (recent_files.txt, recent_folders.txt). */
#define RECENT_MAX 50
static struct {
    char *files[RECENT_MAX], *dirs[RECENT_MAX];
    int nfiles, ndirs;
} R;

static void dlg_close(void);
static void draw_output(Screen *s);
static void recent_push(char **list, int *n, const char *path);
static void out_clear(void);
static void find_in_files(const char *query, const char *with);
static void replace_ask_with(const char *query);
static void rename_accept(const char *name);
static void rename_symbol(Tab *t);
static void fold_tab(Tab *t);
static void unfold_tab(Tab *t);
static void fold_all_tab(Tab *t);
static void unfold_all_tab(Tab *t);
static void change_apply(void);
static void change_toggle(int i, bool whole_file);
static void reload_doc(int di);
static void undo_redo(Tab *t, bool redo);
static char g_search_last[1024];
static void swap_changed(Doc *d);
static void swap_forget(int i);
static void swap_tick(void);
static void swap_recover(void);
static void recent_file_opened(const char *path);
static void marks_opened(int i);
static void marks_forget(int i);
static void marks_edited(Doc *d, size_t pos);
static void marks_check_soon(int i, int delay);
static void marks_refresh_git(void);
static void marks_from_build(int i);
static bool marks_tick(void);
static int marks_timeout(uint64_t now);
static void marks_shutdown(void);
static const Diag *marks_diag(int i, size_t line);
static int marks_hunks(int i, const LineHunk **out);
static uint32_t marks_change(const LineHunk *h, int n, size_t line, size_t nlines, uint32_t *color);
static void set_inline_errors(bool on);
static void goto_diag(Tab *t, bool forward);
static bool goto_include(Tab *t);
static void recent_load(const char *name, char **list, int *n);
static void recent_free(void);
static char *normalize_root(const char *root);
static void set_title(void);

/* ---- small helpers -------------------------------------------------------------- */

/* Files were created, renamed or deleted: the explorer and the code index look again. */
static void files_changed(void)
{
    explorer_refresh();
    cindex_rescan();
}

static int pane_count(void)
{
    return A.split == SPLIT_NONE ? 1 : 2;
}

static int clampi(int v, int lo, int hi)
{
    if (hi < lo)
        hi = lo;
    return v < lo ? lo : v > hi ? hi : v;
}

static char *dup_str(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p)
        memcpy(p, s, n);
    return p;
}

static int text_width(const char *s)
{
    const char *end = s + strlen(s);
    int n = 0;
    while (s < end) {
        utf8_next(&s, end);
        n++;
    }
    return n;
}

/* ---- message boxes: questions and errors, Turbo-style --------------------------------- */

#define MB_MAX_BUTTONS 4

static struct {
    bool open;
    const char *title;
    char msg[2048];
    const char *const *buttons;
    int n, sel;
    int bx[MB_MAX_BUTTONS], bw[MB_MAX_BUTTONS], by; /* where the buttons are, for clicks */
    bool eat_text;      /* a letter answered the box: don't type it into the editor too */
} MB;

static void (*g_redraw)(void);

void app_set_redraw(void (*fn)(void))
{
    g_redraw = fn;
}

static void pixel_to_cell(int px, int py, int *cx, int *cy);

/* Asks the user and waits for the answer: returns the index of the chosen
 * button. Enter picks the highlighted one (the first, at the start), Esc or
 * closing the window the last one, a letter the button starting with it. */
static int ask(const char *title, const char *msg, const char *const *buttons, int n)
{
#ifdef CEDIT_DEBUG
    /* test hook: CEDIT_ANSWERS="0,2" answers the boxes in order;
     * CEDIT_ASK_SHOT=out.png saves a picture of the first one */
    const char *answers = getenv("CEDIT_ANSWERS");
    if (answers) {
        static int asked;
        const char *p = answers;
        for (int i = 0; i < asked && p; i++) {
            p = strchr(p, ',');
            p = p ? p + 1 : NULL;
        }
        const char *shot = getenv("CEDIT_ASK_SHOT");
        if (shot && asked == 0 && g_redraw) {
            MB.open = true;
            MB.title = title;
            snprintf(MB.msg, sizeof MB.msg, "%s", msg);
            MB.buttons = buttons;
            MB.n = n;
            MB.sel = 0;
            render_capture_next_frame(shot);
            g_redraw();
            MB.open = false;
        }
        asked++;
        printf("ask: %s\n", title);
        return p ? clampi(atoi(p), 0, n - 1) : n - 1;
    }
#endif
    if (!g_redraw || n < 1 || n > MB_MAX_BUTTONS)
        return plat_message_box(title, msg, buttons, n);

    MB.open = true;
    MB.title = title;
    snprintf(MB.msg, sizeof MB.msg, "%s", msg);
    MB.buttons = buttons;
    MB.n = n;
    MB.sel = 0;
    int result = -1;
    while (result < 0) {
        g_redraw();
        Event ev;
        if (!plat_wait_event(&ev, app_timeout_ms())) {
            app_poll(); /* a build keeps running behind the box */
            continue;
        }
        switch (ev.type) {
        case EV_QUIT:
            result = n - 1;
            break;
        case EV_FOCUS:
            A.win_focused = ev.focused;
            break;
        case EV_KEY:
            if (ev.key == KEY_ESCAPE)
                result = n - 1;
            else if (ev.key == KEY_ENTER || ev.key == ' ') {
                result = MB.sel;
                MB.eat_text = ev.key == ' ';
            } else if (ev.key == KEY_LEFT || ev.key == KEY_UP || (ev.key == KEY_TAB && (ev.mods & MOD_SHIFT)))
                MB.sel = (MB.sel + n - 1) % n;
            else if (ev.key == KEY_RIGHT || ev.key == KEY_DOWN || ev.key == KEY_TAB)
                MB.sel = (MB.sel + 1) % n;
            else if (ev.key < 128 && isalpha(ev.key) && !(ev.mods & (MOD_CTRL | MOD_ALT)))
                for (int i = 0; i < n; i++)
                    if (tolower((unsigned char)buttons[i][0]) == ev.key) {
                        result = i;
                        MB.eat_text = true;
                        break;
                    }
            break;
        case EV_MOUSE_DOWN: {
            int cx, cy;
            pixel_to_cell(ev.x, ev.y, &cx, &cy);
            if (ev.button == MOUSE_LEFT && cy == MB.by)
                for (int i = 0; i < n; i++)
                    if (cx >= MB.bx[i] && cx < MB.bx[i] + MB.bw[i])
                        result = i;
            break;
        }
        default:
            break;
        }
    }
    MB.open = false;
    A.blink_epoch = plat_ticks_ms();
    return result;
}

static void error_box(const char *title, const char *msg)
{
    const char *ok[] = { "OK" };
    ask(title, msg, ok, 1);
}

static Pane *focused_pane(void)
{
    return A.focus >= 0 ? &A.panes[A.focus] : NULL;
}

static Tab *focused_tab(void)
{
    Pane *p = focused_pane();
    return p && p->ntabs ? &p->tabs[p->active] : NULL;
}

static Doc *tab_doc(const Tab *t)
{
    return A.docs[t->doc];
}

/* Copies line `line` of d into the scratch buffer; returns its length. */
static size_t get_line(Doc *d, size_t line, const char **out)
{
    size_t start = buf_line_start(&d->buf, line);
    size_t len = buf_line_end(&d->buf, line) - start;
    if (len + 1 > A.line_cap) {
        size_t cap = A.line_cap ? A.line_cap : 256;
        while (cap < len + 1)
            cap *= 2;
        char *p = realloc(A.line, cap);
        if (!p) {
            *out = "";
            return 0;
        }
        A.line = p;
        A.line_cap = cap;
    }
    buf_copy(&d->buf, start, len, A.line);
    A.line[len] = '\0';
    *out = A.line;
    return len;
}

/* ---- columns and positions ------------------------------------------------------ */

static int advance_col(int col, uint32_t cp)
{
    return cp == '\t' ? col + TAB_WIDTH - col % TAB_WIDTH : col + 1;
}

/* Display column of byte position pos (tabs expanded, one column per character). */
static int col_of(Doc *d, size_t pos)
{
    size_t line = buf_line_of(&d->buf, pos);
    const char *text;
    get_line(d, line, &text);
    const char *p = text, *end = text + (pos - buf_line_start(&d->buf, line));
    int col = 0;    while (p < end)
        col = advance_col(col, utf8_next(&p, end));
    return col;
}

/* Byte position of the character at display column col on line (clamped to the line end). */
static size_t pos_at_col(Doc *d, size_t line, int col)
{
    const char *text;
    size_t len = get_line(d, line, &text);
    const char *p = text, *end = text + len;
    int c = 0;
    while (p < end) {
        const char *here = p;
        int next = advance_col(c, utf8_next(&p, end));
        if (next > col)
            return buf_line_start(&d->buf, line) + (size_t)(here - text);
        c = next;
    }
    return buf_line_start(&d->buf, line) + len;
}

static size_t next_char(Doc *d, size_t pos)
{
    size_t len = buf_len(&d->buf);
    if (pos >= len)
        return len;
    pos++;
    while (pos < len && ((unsigned char)buf_at(&d->buf, pos) & 0xC0) == 0x80)
        pos++;
    return pos;
}

static size_t prev_char(Doc *d, size_t pos)
{
    if (pos == 0)
        return 0;
    pos--;
    while (pos > 0 && ((unsigned char)buf_at(&d->buf, pos) & 0xC0) == 0x80)
        pos--;
    return pos;
}

/* 0 = space, 1 = word (letters, digits, _, non-ASCII), 2 = punctuation, 3 = newline */
static int char_class(char c)
{
    unsigned char u = (unsigned char)c;
    if (c == ' ' || c == '\t')
        return 0;
    if (c == '\n')
        return 3;
    if (isalnum(u) || c == '_' || u >= 0x80)
        return 1;
    return 2;
}

static size_t word_right(Doc *d, size_t pos)
{
    size_t len = buf_len(&d->buf);
    if (pos < len && buf_at(&d->buf, pos) == '\n')
        return pos + 1;
    while (pos < len && char_class(buf_at(&d->buf, pos)) == 0)
        pos++;
    if (pos < len) {
        int cls = char_class(buf_at(&d->buf, pos));
        if (cls != 3)
            while (pos < len && char_class(buf_at(&d->buf, pos)) == cls)
                pos++;
    }
    return pos;
}

static size_t word_left(Doc *d, size_t pos)
{
    if (pos > 0 && buf_at(&d->buf, pos - 1) == '\n')
        return pos - 1;
    while (pos > 0 && char_class(buf_at(&d->buf, pos - 1)) == 0)
        pos--;
    if (pos > 0) {
        int cls = char_class(buf_at(&d->buf, pos - 1));
        if (cls != 3)
            while (pos > 0 && char_class(buf_at(&d->buf, pos - 1)) == cls)
                pos--;
    }
    return pos;
}

/* The word (letters/digits/_) around pos, if any. */
static bool word_at(Doc *d, size_t pos, size_t *start, size_t *end)
{
    size_t len = buf_len(&d->buf), s = pos, e = pos;
    while (s > 0 && char_class(buf_at(&d->buf, s - 1)) == 1)
        s--;
    while (e < len && char_class(buf_at(&d->buf, e)) == 1)
        e++;
    *start = s;
    *end = e;
    return e > s;
}

/* End of the leading whitespace of line. */
static size_t indent_end(Doc *d, size_t line)
{
    size_t p = buf_line_start(&d->buf, line), end = buf_line_end(&d->buf, line);
    while (p < end && (buf_at(&d->buf, p) == ' ' || buf_at(&d->buf, p) == '\t'))
        p++;
    return p;
}

/* ---- brackets ------------------------------------------------------------------------- */

#define MATCH_MAX_LINES 5000 /* how far bracket matching looks */

/* A line with its syntax roles, for bracket scanning (own scratch: callers may
 * be using A.line). roles is NULL for plain text. */
static struct {
    char *text;
    uint8_t *roles;
    size_t cap;
} M;

static bool load_line(Doc *d, size_t line, size_t *len, const uint8_t **roles)
{
    size_t start = buf_line_start(&d->buf, line);
    size_t n = buf_line_end(&d->buf, line) - start;
    if (n + 1 > M.cap) {
        size_t cap = M.cap ? M.cap : 256;
        while (cap < n + 1)
            cap *= 2;
        char *t = realloc(M.text, cap);
        if (t)
            M.text = t;
        uint8_t *r = realloc(M.roles, cap);
        if (r)
            M.roles = r;
        if (!t || !r)
            return false;
        M.cap = cap;
    }
    buf_copy(&d->buf, start, n, M.text);
    *len = n;
    *roles = NULL;
    if (d->lang) {
        syntax_line(d->lang, M.text, (int)n, doc_syn_state(d, line), M.roles);
        *roles = M.roles;
    }
    return true;
}

static bool in_code(const uint8_t *roles, size_t i)
{
    return !roles || (roles[i] != SYN_COMMENT && roles[i] != SYN_STRING && roles[i] != SYN_KEY);
}

/* Scans from byte `from` (inclusive) forward or backward for `partner` that
 * isn't balanced by `same`; brackets in comments and strings don't count. */
static bool scan_bracket(Doc *d, size_t from, bool forward, char same, char partner, size_t *out)
{
    size_t nlines = buf_line_count(&d->buf);
    size_t line = buf_line_of(&d->buf, from);
    size_t off = from - buf_line_start(&d->buf, line);
    int depth = 0;
    for (int n = 0; n < MATCH_MAX_LINES; n++) {
        size_t len;
        const uint8_t *roles;
        if (!load_line(d, line, &len, &roles))
            return false;
        if (n > 0)
            off = forward ? 0 : len;
        else if (!forward)
            off++; /* backward loops run i = off-1 .. 0 */
        if (forward) {
            for (size_t i = off; i < len; i++) {
                char c = M.text[i];
                if ((c != same && c != partner) || !in_code(roles, i))
                    continue;
                if (c == same)
                    depth++;
                else if (depth-- == 0)
                    return *out = buf_line_start(&d->buf, line) + i, true;
            }
            if (++line >= nlines)
                return false;
        } else {
            for (size_t i = off > len ? len : off; i-- > 0;) {
                char c = M.text[i];
                if ((c != same && c != partner) || !in_code(roles, i))
                    continue;
                if (c == same)
                    depth++;
                else if (depth-- == 0)
                    return *out = buf_line_start(&d->buf, line) + i, true;
            }
            if (line-- == 0)
                return false;
        }
    }
    return false;
}

/* If there's a bracket at pos (in code), finds its partner. */
static bool match_bracket(Doc *d, size_t pos, size_t *out)
{
    static const char pairs[] = "(){}[]";
    if (pos >= buf_len(&d->buf))
        return false;
    char c = buf_at(&d->buf, pos);
    const char *p = c ? strchr(pairs, c) : NULL;
    if (!p)
        return false;
    size_t line = buf_line_of(&d->buf, pos), len;
    const uint8_t *roles;
    if (!load_line(d, line, &len, &roles) || !in_code(roles, pos - buf_line_start(&d->buf, line)))
        return false;
    int k = (int)(p - pairs);
    bool opening = k % 2 == 0;
    char partner = pairs[opening ? k + 1 : k - 1];
    if (opening)
        return scan_bracket(d, pos + 1, true, c, partner, out);
    return pos > 0 && scan_bracket(d, pos - 1, false, c, partner, out);
}

/* The bracket next to a cursor (the one after it first, then the one before)
 * and its partner. */
static bool bracket_pair(Doc *d, size_t head, size_t *a, size_t *b)
{
    if (match_bracket(d, head, b)) {
        *a = head;
        return true;
    }
    if (head > 0 && match_bracket(d, head - 1, b)) {
        *a = head - 1;
        return true;
    }
    return false;
}

/* The indentation (text) of line, and one indent level of the file. */
static size_t line_indent(Doc *d, size_t line, size_t *start)
{
    *start = buf_line_start(&d->buf, line);
    return indent_end(d, line) - *start;
}

static const char *indent_unit(Doc *d, size_t *n)
{
    *n = d->indent_tabs ? 1 : (size_t)TAB_WIDTH;
    return d->indent_tabs ? "\t" : "        ";
}

/* ---- cursors -------------------------------------------------------------------------- */

static size_t cur_min(const Cur *c)
{
    return c->head < c->anchor ? c->head : c->anchor;
}

static size_t cur_max(const Cur *c)
{
    return c->head > c->anchor ? c->head : c->anchor;
}

static bool cur_empty(const Cur *c)
{
    return c->head == c->anchor;
}

static Cur *primary(Tab *t)
{
    for (int i = 0; i < t->ncurs; i++)
        if (t->curs[i].primary)
            return &t->curs[i];
    t->curs[t->ncurs - 1].primary = true;
    return &t->curs[t->ncurs - 1];
}

static bool reserve_curs(Tab *t, int n)
{
    if (n <= t->curs_cap)
        return true;
    int cap = t->curs_cap ? t->curs_cap * 2 : 4;
    while (cap < n)
        cap *= 2;
    Cur *c = realloc(t->curs, (size_t)cap * sizeof *c);
    if (!c)
        return false;
    t->curs = c;
    t->curs_cap = cap;
    return true;
}

static void set_single(Tab *t, size_t anchor, size_t head)
{
    t->ncurs = 1;
    t->curs[0] = (Cur){ .head = head, .anchor = anchor, .goal = col_of(tab_doc(t), head), .primary = true };
    t->follow = true;
}

/* Adds a cursor and makes it the main one. */
static void add_cur(Tab *t, size_t anchor, size_t head)
{
    if (!reserve_curs(t, t->ncurs + 1))
        return;
    for (int i = 0; i < t->ncurs; i++)
        t->curs[i].primary = false;
    t->curs[t->ncurs++] = (Cur){ .head = head, .anchor = anchor, .goal = col_of(tab_doc(t), head), .primary = true };
    t->follow = true;
}

static int cmp_cur(const void *a, const void *b)
{
    size_t x = cur_min(a), y = cur_min(b);
    return x < y ? -1 : x > y;
}

/* Sorts cursors and merges ones that overlap or sit on the same spot. */
static void normalize(Tab *t)
{
    if (t->ncurs > 1)
        qsort(t->curs, (size_t)t->ncurs, sizeof *t->curs, cmp_cur);
    int w = 0;
    for (int i = 0; i < t->ncurs; i++) {
        Cur c = t->curs[i];
        if (w > 0) {
            Cur *p = &t->curs[w - 1];
            bool same = cur_min(&c) == cur_min(p) && cur_max(&c) == cur_max(p);
            if (cur_min(&c) < cur_max(p) || same) {
                size_t lo = cur_min(p), hi = cur_max(&c) > cur_max(p) ? cur_max(&c) : cur_max(p);
                bool forward = p->head >= p->anchor;
                p->anchor = forward ? lo : hi;
                p->head = forward ? hi : lo;
                p->primary |= c.primary;
                continue;
            }
        }
        t->curs[w++] = c;
    }
    t->ncurs = w;
    primary(t);
}

static Sel *sels_of(Tab *t)
{
    Sel *s = malloc((size_t)t->ncurs * sizeof *s);
    if (s)
        for (int i = 0; i < t->ncurs; i++)
            s[i] = (Sel){ t->curs[i].head, t->curs[i].anchor };
    return s;
}

/* Puts back cursors saved by undo/redo; the last one becomes the main cursor. */
static void restore_sels(Tab *t, const Sel *s, int n)
{
    if (n <= 0 || !s || !reserve_curs(t, n))
        return;
    Doc *d = tab_doc(t);
    size_t len = buf_len(&d->buf);
    for (int i = 0; i < n; i++) {
        size_t h = s[i].head > len ? len : s[i].head, a = s[i].anchor > len ? len : s[i].anchor;
        t->curs[i] = (Cur){ .head = h, .anchor = a, .goal = col_of(d, h), .primary = i == n - 1 };
    }
    t->ncurs = n;
    normalize(t);
    t->follow = true;
}

/* Every change to a document moves the cursors of all its views. */
static size_t map_pos(size_t p, size_t pos, size_t ndel, size_t nins)
{
    if (p <= pos)
        return p;
    if (p >= pos + ndel)
        return p - ndel + nins;
    return pos;
}

static void on_doc_change(Doc *d, size_t pos, size_t ndel, size_t nins)
{
    for (int p = 0; p < MAX_PANES; p++)
        for (int i = 0; i < A.panes[p].ntabs; i++) {
            Tab *t = &A.panes[p].tabs[i];
            if (A.docs[t->doc] != d)
                continue;
            for (int k = 0; k < t->ncurs; k++) {
                t->curs[k].head = map_pos(t->curs[k].head, pos, ndel, nins);
                t->curs[k].anchor = map_pos(t->curs[k].anchor, pos, ndel, nins);
            }
            if (t->folds.n) {
                size_t line = buf_line_of(&d->buf, pos), now = buf_line_count(&d->buf);
                size_t added = buf_line_of(&d->buf, pos + nins) - line;
                folds_edit(&t->folds, line, pos == buf_line_start(&d->buf, line), t->fold_lines + added - now, added);
                t->fold_lines = now;
            }
        }
    A.edit_serial++;
    marks_edited(d, pos);
    swap_changed(d);
}

/* ---- documents and tabs -------------------------------------------------------------- */

static int find_doc(const char *path)
{
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] && strcmp(A.docs[i]->path, path) == 0)
            return i;
    return -1;
}

static int open_doc_raw(const char *path);

/* Opens path (made absolute, so every path in cedit has one spelling). */
static int open_doc(const char *path)
{
    char *full = plat_full_path(path);
    int i = open_doc_raw(full ? full : path);
    if (i >= 0)
        recent_file_opened(A.docs[i]->path);
    free(full);
    return i;
}

static int open_doc_raw(const char *path)
{
    int i = find_doc(path);
    if (i >= 0)
        return i;
    for (i = 0; i < MAX_DOCS && A.docs[i]; i++)
        ;
    if (i == MAX_DOCS) {
        error_box("cedit", "Too many open files.");
        return -1;
    }
    char err[512];
    Doc *d = doc_open(path, err, sizeof err);
    if (!d) {
        error_box("Cannot open file", err);
        return -1;
    }
    A.docs[i] = d;
    marks_opened(i);
    return i;
}

static int views_of(int doc)
{
    int n = 0;
    for (int p = 0; p < MAX_PANES; p++)
        for (int t = 0; t < A.panes[p].ntabs; t++)
            if (A.panes[p].tabs[t].doc == doc)
                n++;
    return n;
}

static bool tab_init(Tab *t, int doc)
{
    memset(t, 0, sizeof *t);
    t->doc = doc;
    if (!reserve_curs(t, 1))
        return false;
    t->ncurs = 1;
    t->curs[0] = (Cur){ .primary = true };
    return true;
}

static void tab_free(Tab *t)
{
    free(t->curs);
    t->curs = NULL;
    folds_free(&t->folds);
}

static bool tab_clone(Tab *dst, const Tab *src)
{
    *dst = *src;
    dst->curs = NULL;
    dst->curs_cap = 0;
    folds_copy(&dst->folds, &src->folds);
    if (!reserve_curs(dst, src->ncurs))
        return false;
    memcpy(dst->curs, src->curs, (size_t)src->ncurs * sizeof *src->curs);
    return true;
}

/* Shows doc in pane: switches to its tab, or adds a new tab. */
static void open_in_pane(int pane, int doc)
{
    Pane *p = &A.panes[pane];
    for (int i = 0; i < p->ntabs; i++)
        if (p->tabs[i].doc == doc) {
            p->active = i;
            return;
        }
    if (p->ntabs == MAX_TABS) {
        error_box("cedit", "Too many tabs in this pane.");
        return;
    }
    if (!tab_init(&p->tabs[p->ntabs], doc))
        return;
    p->active = p->ntabs++;
}

static void reload_settings(void);
static bool is_settings_file(const char *path);

/* A view of d (for the cursors an undo step remembers), or NULL. */
static Tab *view_of(Doc *d)
{
    for (int p = 0; p < MAX_PANES; p++)
        for (int i = 0; i < A.panes[p].ntabs; i++)
            if (A.docs[A.panes[p].tabs[i].doc] == d)
                return &A.panes[p].tabs[i];
    return NULL;
}

static bool is_markdown(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot && (strcmp(dot, ".md") == 0 || strcmp(dot, ".markdown") == 0);
}

/* Removes spaces and tabs at the ends of lines (trim) and adds a line break
 * at the end of the file (final_nl), as one undo step. Does nothing, and leaves
 * redo alone, when there is nothing to change. Returns the number of lines trimmed. */
static int tidy_doc(Doc *d, bool trim, bool final_nl)
{
    size_t len = buf_len(&d->buf);
    bool add_nl = final_nl && len > 0 && buf_at(&d->buf, len - 1) != '\n';
    size_t *cut = NULL; /* pairs: start, length */
    size_t ncut = 0, cap = 0;
    if (trim && len > 0) {
        const char *text = buf_contiguous(&d->buf);
        for (size_t i = 0; i <= len; i++) {
            if (i < len && text[i] != '\n')
                continue;
            size_t j = i;
            while (j > 0 && (text[j - 1] == ' ' || text[j - 1] == '\t'))
                j--;
            if (j == i)
                continue;
            if (ncut == cap) {
                size_t nc = cap ? cap * 2 : 64;
                size_t *v = realloc(cut, nc * 2 * sizeof *v);
                if (!v)
                    break;
                cut = v;
                cap = nc;
            }
            cut[2 * ncut] = j;
            cut[2 * ncut + 1] = i - j;
            ncut++;
        }
    }
    if (ncut == 0 && !add_nl) {
        free(cut);
        return 0;
    }
    Tab *t = view_of(d);
    Sel *before = t ? sels_of(t) : NULL;
    doc_begin(d, EDIT_OTHER, before, before ? t->ncurs : 0, plat_ticks_ms());
    if (add_nl)
        doc_replace(d, len, 0, "\n", 1);
    for (size_t k = ncut; k-- > 0;) /* from the end, so earlier offsets stay valid */
        doc_replace(d, cut[2 * k], cut[2 * k + 1], NULL, 0);
    Sel *after = t ? sels_of(t) : NULL;
    doc_end(d, after, after ? t->ncurs : 0);
    free(after);
    free(before);
    free(cut);
    return (int)ncut;
}

/* Saves exactly what is in the editor. */
static bool save_doc_as_is(Doc *d)
{
    char err[512];
    if (doc_save(d, err, sizeof err)) {
        for (int i = 0; i < MAX_DOCS; i++)
            if (A.docs[i] == d) {
                swap_forget(i);
                marks_check_soon(i, 0);
            }
        if (is_settings_file(d->path))
            reload_settings();
        cindex_saved(d->path);
        return true;
    }
    char msg[1024];
    snprintf(msg, sizeof msg, "Could not save %s.\n\n%s\n\nThe file on disk was not changed.", d->path, err);
    error_box("Save failed", msg);
    return false;
}

static bool save_doc(Doc *d)
{
    if (A.trim_whitespace || A.final_newline)
        tidy_doc(d, A.trim_whitespace && !is_markdown(d->path), A.final_newline);
    return save_doc_as_is(d);
}

/* Removes a tab; asks about unsaved changes if it's the document's last view.
 * Returns false if the user cancelled. */
static bool close_tab(int pane, int idx)
{
    Pane *p = &A.panes[pane];
    int doc = p->tabs[idx].doc;
    Doc *d = A.docs[doc];

    if (d->modified && views_of(doc) == 1) {
        char msg[600];
        snprintf(msg, sizeof msg, "Save changes to %s?", d->name);
        const char *buttons[] = { "Save", "Don't Save", "Cancel" };
        int r = ask("Unsaved changes", msg, buttons, 3);
        if (r == 0) {
            if (!save_doc(d))
                return false;
        } else if (r != 1) {
            return false;
        }
    }

    tab_free(&p->tabs[idx]);
    memmove(&p->tabs[idx], &p->tabs[idx + 1], (size_t)(p->ntabs - idx - 1) * sizeof p->tabs[0]);
    p->ntabs--;
    if (p->active >= p->ntabs)
        p->active = p->ntabs > 0 ? p->ntabs - 1 : 0;
    else if (p->active > idx)
        p->active--;

    if (views_of(doc) == 0) {
        swap_forget(doc);
        marks_forget(doc);
        doc_close(d);
        A.edit_serial++; /* cached find counts may point at it */
        A.docs[doc] = NULL;
    }
    if (A.find.open && A.find.pane == pane && p->ntabs == 0)
        A.find.open = false;
    return true;
}

/* ---- editing ----------------------------------------------------------------------- */

typedef struct {
    size_t start, end;  /* range to replace */
    const char *text;   /* replacement */
    size_t n;
    char *owned;        /* freed afterwards (if text was allocated) */
    bool has_caret;     /* put the cursor at text + caret instead of after the text */
    size_t caret;
} Edit;

typedef void (*EditFn)(Tab *t, Cur *c, int index, Edit *e, void *ctx);
static bool dedent_close_brace(Doc *d, Cur *c, Edit *e, char close);
static bool py_dedent_colon(Doc *d, Cur *c, Edit *e);
static bool line_blank(Doc *d, size_t line);

/* Runs one edit per cursor as a single undo step. Edits are applied from the
 * last cursor to the first so earlier positions stay valid. */
static void apply_edits(Tab *t, int kind, EditFn fn, void *ctx)
{
    Doc *d = tab_doc(t);
    normalize(t);
    int n = t->ncurs;
    Edit *e = calloc((size_t)n, sizeof *e);
    Sel *before = sels_of(t);
    if (!e || !before) {
        free(e);
        free(before);
        return;
    }
    for (int i = 0; i < n; i++)
        fn(t, &t->curs[i], i, &e[i], ctx);

    doc_begin(d, kind, before, n, plat_ticks_ms());
    size_t limit = SIZE_MAX;
    for (int i = n - 1; i >= 0; i--) {
        size_t s = e[i].start, en = e[i].end;
        if (en > limit)
            en = limit; /* two cursors' ranges overlap: don't delete twice */
        if (s > en)
            s = en;
        if (!doc_replace(d, s, en - s, e[i].text, e[i].n))
            error_box("cedit", "Out of memory: the edit could not be completed.");
        Cur *c = &t->curs[i];
        c->head = c->anchor = s + (e[i].has_caret ? e[i].caret : e[i].n);
        limit = s;
        free(e[i].owned);
    }
    free(e);
    free(before);

    for (int i = 0; i < t->ncurs; i++)
        t->curs[i].goal = col_of(d, t->curs[i].head);
    normalize(t);
    Sel *after = sels_of(t);
    doc_end(d, after, after ? t->ncurs : 0);
    free(after);
    t->follow = true;
    A.blink_epoch = plat_ticks_ms();
}

/* typing */
typedef struct {
    const char *s;
    size_t n;
} TypeCtx;

static void type_fn(Tab *t, Cur *c, int i, Edit *e, void *ctx)
{
    (void)i;
    const TypeCtx *tc = ctx;
    Doc *d = tab_doc(t);
    e->start = cur_min(c);
    e->end = cur_max(c);
    e->text = tc->s;
    e->n = tc->n;
    /* a closing brace (Python: any bracket) typed alone lines up with its opening line */
    char ch = tc->n == 1 ? tc->s[0] : 0;
    if ((ch == '}' || (d->lang == LANG_PYTHON && (ch == ')' || ch == ']'))) && cur_empty(c) && !A.overwrite &&
        dedent_close_brace(d, c, e, ch))
        return;
    if (tc->n == 1 && tc->s[0] == ':' && d->lang == LANG_PYTHON && cur_empty(c) && !A.overwrite &&
        py_dedent_colon(d, c, e))
        return;
    if (A.overwrite && cur_empty(c)) {
        /* replace as many characters as are typed, but never the line break */
        size_t line_end = buf_line_end(&d->buf, buf_line_of(&d->buf, c->head));
        const char *p = tc->s, *end = tc->s + tc->n;
        while (p < end && e->end < line_end) {
            utf8_next(&p, end);
            e->end = next_char(d, e->end);
        }
    }
}

static void type_text(Tab *t, const char *s, size_t n)
{
    bool word = n > 0;
    for (size_t i = 0; i < n; i++)
        if (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')
            word = false;
    TypeCtx tc = { s, n };
    apply_edits(t, word ? EDIT_TYPE : EDIT_OTHER, type_fn, &tc);
}

/* Backspace / Delete, by character or word */
typedef struct {
    bool forward, word;
} DelCtx;

static void del_fn(Tab *t, Cur *c, int i, Edit *e, void *ctx)
{
    (void)i;
    const DelCtx *dc = ctx;
    Doc *d = tab_doc(t);
    e->start = cur_min(c);
    e->end = cur_max(c);
    if (!cur_empty(c))
        return;
    if (dc->forward) {
        e->end = dc->word ? word_right(d, c->head) : next_char(d, c->head);
        return;
    }
    e->start = dc->word ? word_left(d, c->head) : prev_char(d, c->head);

    /* Backspace in indentation made of spaces: back to the previous tab stop */
    size_t ls = buf_line_start(&d->buf, buf_line_of(&d->buf, c->head));
    if (dc->word || c->head == ls)
        return;
    for (size_t p = ls; p < c->head; p++)
        if (buf_at(&d->buf, p) != ' ')
            return;
    size_t col = c->head - ls;
    e->start = c->head - (col % (size_t)TAB_WIDTH ? col % (size_t)TAB_WIDTH : (size_t)TAB_WIDTH);
}

static void delete_chars(Tab *t, bool forward, bool word)
{
    bool any_sel = false;
    for (int i = 0; i < t->ncurs; i++)
        any_sel |= !cur_empty(&t->curs[i]);
    DelCtx dc = { forward, word };
    apply_edits(t, any_sel || word ? EDIT_OTHER : EDIT_DELETE, del_fn, &dc);
}

/* Python: a statement after which the block ends (the next line goes one level out). */
static bool py_block_ends(Doc *d, size_t from, size_t to)
{
    static const char *words[] = { "return", "pass", "break", "continue", "raise" };
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        size_t n = strlen(words[i]);
        if (to - from < n)
            continue;
        size_t k = 0;
        while (k < n && buf_at(&d->buf, from + k) == words[i][k])
            k++;
        char next = from + n < to ? buf_at(&d->buf, from + n) : ' ';
        if (k == n && next != '_' && !isalnum((unsigned char)next))
            return true;
    }
    return false;
}

/* Enter: new line that keeps the current line's indentation, one level deeper
 * after `{` (Python: after `:` or an open bracket; one level out after return,
 * pass, break...). Between `{` and `}` the `}` goes to its own line below. */
static void enter_fn(Tab *t, Cur *c, int i, Edit *e, void *ctx)
{
    (void)i;
    (void)ctx;
    Doc *d = tab_doc(t);
    e->start = cur_min(c);
    e->end = cur_max(c);
    size_t line = buf_line_of(&d->buf, e->start);
    size_t start = buf_line_start(&d->buf, line);
    size_t ind = indent_end(d, line);
    if (ind > e->start)
        ind = e->start;
    size_t n = ind - start;

    /* last character before the cursor, ignoring spaces (and in Python, comments) */
    size_t p = e->start;
    while (p > start && (buf_at(&d->buf, p - 1) == ' ' || buf_at(&d->buf, p - 1) == '\t'))
        p--;
    size_t un;
    const char *unit = indent_unit(d, &un);
    char last = p > start ? buf_at(&d->buf, p - 1) : 0;
    bool deeper = last == '{', after_open = last == '{';
    char close = '}';
    if (d->lang == LANG_PYTHON) {
        size_t len;
        const uint8_t *roles;
        if (load_line(d, line, &len, &roles) && roles) {
            size_t q = e->start - start;
            while (q > 0 && (M.text[q - 1] == ' ' || M.text[q - 1] == '\t' || roles[q - 1] == SYN_COMMENT))
                q--;
            last = q > 0 && roles[q - 1] != SYN_STRING ? M.text[q - 1] : 0;
        }
        const char *opens = "([{", *closes = ")]}";
        const char *o = last ? strchr(opens, last) : NULL;
        after_open = o != NULL;
        close = o ? closes[o - opens] : 0;
        deeper = last == ':' || after_open;
        if (!deeper && n >= un && py_block_ends(d, ind, p))
            n -= un;
    }
    bool before_close = after_open && e->end < buf_len(&d->buf) && buf_at(&d->buf, e->end) == close;
    if (after_open)
        e->start = p; /* drop spaces left at the end of the line */

    size_t total = 1 + n + (deeper ? un : 0) + (before_close ? 1 + n : 0);
    e->owned = malloc(total);
    if (!e->owned)
        return;
    char *o = e->owned;
    *o++ = '\n';
    buf_copy(&d->buf, start, n, o);
    o += n;
    if (deeper) {
        memcpy(o, unit, un);
        o += un;
    }
    if (before_close) {
        e->has_caret = true;
        e->caret = (size_t)(o - e->owned);
        *o++ = '\n';
        buf_copy(&d->buf, start, n, o);
        o += n;
    }
    e->text = e->owned;
    e->n = total;
}

/* Typing a closing bracket (`}`, or in Python also `)` `]`) on a line that is blank
 * before the cursor lines it up with the line of its opening bracket. */
static bool dedent_close_brace(Doc *d, Cur *c, Edit *e, char close)
{
    size_t line = buf_line_of(&d->buf, c->head);
    size_t ls = buf_line_start(&d->buf, line);
    if (c->head == ls || indent_end(d, line) < c->head)
        return false;
    size_t open;
    char opener = close == ')' ? '(' : close == ']' ? '[' : '{';
    if (!scan_bracket(d, c->head - 1, false, close, opener, &open))
        return false;
    size_t ostart;
    size_t n = line_indent(d, buf_line_of(&d->buf, open), &ostart);
    e->owned = malloc(n + 1);
    if (!e->owned)
        return false;
    buf_copy(&d->buf, ostart, n, e->owned);
    e->owned[n] = close;
    e->start = ls;
    e->end = c->head;
    e->text = e->owned;
    e->n = n + 1;
    return true;
}

/* Python: typing the `:` of else, elif, except or finally while the line is still
 * indented like the block above moves it one level out, to its `if` or `try`. */
static bool py_dedent_colon(Doc *d, Cur *c, Edit *e)
{
    size_t line = buf_line_of(&d->buf, c->head);
    size_t ls = buf_line_start(&d->buf, line), ind = indent_end(d, line);
    if (line == 0 || ind >= c->head || ind == ls)
        return false;
    size_t wn = c->head - ind; /* the text before the cursor, after the indentation */
    char w[16];
    if (wn >= sizeof w)
        wn = sizeof w - 1;
    buf_copy(&d->buf, ind, wn, w);
    w[wn] = '\0';
    while (wn > 0 && w[wn - 1] == ' ')
        w[--wn] = '\0';
    bool kw = strcmp(w, "else") == 0 || strcmp(w, "finally") == 0 || strcmp(w, "except") == 0 ||
              strncmp(w, "elif ", 5) == 0 || strncmp(w, "except ", 7) == 0 || strncmp(w, "elif(", 5) == 0;
    if (!kw)
        return false;

    /* the line above with text in it: the block's last line, not its header */
    size_t pl = line;
    while (pl > 0 && line_blank(d, pl - 1))
        pl--;
    if (pl == 0)
        return false;
    pl--;
    size_t pe = buf_line_end(&d->buf, pl);
    while (pe > buf_line_start(&d->buf, pl) && (buf_at(&d->buf, pe - 1) == ' ' || buf_at(&d->buf, pe - 1) == '\t'))
        pe--;
    if (pe > buf_line_start(&d->buf, pl) && buf_at(&d->buf, pe - 1) == ':')
        return false;
    if (col_of(d, ind) < col_of(d, indent_end(d, pl)))
        return false; /* already out of the block */

    size_t un;
    indent_unit(d, &un);
    size_t n = ind - ls;
    if (n < un)
        return false;
    size_t rest = c->head - ind, keep = n - un;
    e->owned = malloc(keep + rest + 1);
    if (!e->owned)
        return false;
    buf_copy(&d->buf, ls, keep, e->owned);
    buf_copy(&d->buf, ind, rest, e->owned + keep);
    e->owned[keep + rest] = ':';
    e->start = ls;
    e->end = c->head;
    e->text = e->owned;
    e->n = keep + rest + 1;
    return true;
}

/* Tab: a tab character or spaces to the next tab stop, following the file */
static void tab_fn(Tab *t, Cur *c, int i, Edit *e, void *ctx)
{
    (void)i;
    (void)ctx;
    Doc *d = tab_doc(t);
    e->start = cur_min(c);
    e->end = cur_max(c);
    if (d->indent_tabs) {
        e->text = "\t";
        e->n = 1;
    } else {
        e->text = "        ";
        e->n = (size_t)(TAB_WIDTH - col_of(d, e->start) % TAB_WIDTH);
    }
}

/* ---- whole-line commands (indent, outdent, comment) ---- */

/* The lines covered by the cursors, ascending, each once. A selection ending at
 * the very start of a line doesn't include that line. Returns NULL on failure. */
static size_t *cursor_lines(Tab *t, size_t *count)
{
    Doc *d = tab_doc(t);
    size_t total = 0;
    for (int i = 0; i < t->ncurs; i++) {
        Cur *c = &t->curs[i];
        size_t a = buf_line_of(&d->buf, cur_min(c)), b = buf_line_of(&d->buf, cur_max(c));
        if (b > a && cur_max(c) == buf_line_start(&d->buf, b))
            b--;
        total += b - a + 1;
    }
    size_t *lines = malloc(total * sizeof *lines);
    if (!lines)
        return NULL;
    size_t n = 0;
    for (int i = 0; i < t->ncurs; i++) { /* cursors are sorted, so lines come out sorted */
        Cur *c = &t->curs[i];
        size_t a = buf_line_of(&d->buf, cur_min(c)), b = buf_line_of(&d->buf, cur_max(c));
        if (b > a && cur_max(c) == buf_line_start(&d->buf, b))
            b--;
        for (size_t l = a; l <= b; l++)
            if (n == 0 || lines[n - 1] < l)
                lines[n++] = l;
    }
    *count = n;
    return lines;
}

static bool line_blank(Doc *d, size_t line)
{
    return indent_end(d, line) == buf_line_end(&d->buf, line);
}

typedef struct {
    size_t pos, ndel;
    const char *ins;
    size_t nins;
} LineEdit;

typedef bool (*LineFn)(Doc *d, size_t line, void *ctx, LineEdit *out);

/* Applies fn to every line under the cursors, last line first, as one undo
 * step. Cursors move with the text. */
static void edit_lines(Tab *t, LineFn fn, void *ctx, size_t *lines, size_t n)
{
    Doc *d = tab_doc(t);
    Sel *before = sels_of(t);
    if (!before)
        return;
    doc_begin(d, EDIT_OTHER, before, t->ncurs, plat_ticks_ms());
    for (size_t i = n; i-- > 0;) {
        LineEdit le;
        if (!fn(d, lines[i], ctx, &le) || !doc_replace(d, le.pos, le.ndel, le.ins, le.nins))
            continue;
        /* a plain cursor right where text was inserted moves after it */
        for (int k = 0; k < t->ncurs && le.nins; k++) {
            Cur *c = &t->curs[k];
            if (cur_empty(c) && c->head == le.pos)
                c->head = c->anchor = le.pos + le.nins;
        }
    }
    for (int i = 0; i < t->ncurs; i++)
        t->curs[i].goal = col_of(d, t->curs[i].head);
    normalize(t);
    Sel *after = sels_of(t);
    doc_end(d, after, after ? t->ncurs : 0);
    free(after);
    free(before);
    t->follow = true;
}

static bool indent_line_fn(Doc *d, size_t line, void *ctx, LineEdit *out)
{
    (void)ctx;
    if (line_blank(d, line))
        return false;
    out->pos = buf_line_start(&d->buf, line);
    out->ndel = 0;
    out->ins = indent_unit(d, &out->nins);
    return true;
}

static bool outdent_line_fn(Doc *d, size_t line, void *ctx, LineEdit *out)
{
    (void)ctx;
    size_t ls = buf_line_start(&d->buf, line), end = buf_line_end(&d->buf, line);
    size_t n = 0;
    if (ls < end && buf_at(&d->buf, ls) == '\t')
        n = 1;
    else
        while (n < (size_t)TAB_WIDTH && ls + n < end && buf_at(&d->buf, ls + n) == ' ')
            n++;
    if (n == 0)
        return false;
    *out = (LineEdit){ ls, n, NULL, 0 };
    return true;
}

static void indent_lines(Tab *t, bool outdent)
{
    normalize(t);
    size_t n, *lines = cursor_lines(t, &n);
    if (!lines)
        return;
    edit_lines(t, outdent ? outdent_line_fn : indent_line_fn, NULL, lines, n);
    free(lines);
}

/* ---- moving, duplicating and deleting whole lines ---- */

typedef struct {
    size_t a, b;        /* first and last line */
    size_t start, end;  /* offsets: start of line a, end of line b (before its line break) */
} LineBlock;

/* The lines under the cursors as runs of neighbouring lines, ascending. */
static LineBlock *cursor_blocks(Tab *t, int *count)
{
    Doc *d = tab_doc(t);
    normalize(t);
    size_t n, *lines = cursor_lines(t, &n);
    if (!lines)
        return NULL;
    LineBlock *bl = malloc((n ? n : 1) * sizeof *bl);
    int nb = 0;
    for (size_t i = 0; bl && i < n; i++) {
        if (nb > 0 && bl[nb - 1].b + 1 == lines[i])
            bl[nb - 1].b = lines[i];
        else
            bl[nb++] = (LineBlock){ lines[i], lines[i], 0, 0 };
    }
    for (int i = 0; i < nb; i++) {
        bl[i].start = buf_line_start(&d->buf, bl[i].a);
        bl[i].end = buf_line_end(&d->buf, bl[i].b);
    }
    free(lines);
    *count = nb;
    return bl;
}

/* Puts the cursors at the given selections (same count and order as t->curs). */
static void set_curs_from(Tab *t, const Sel *s)
{
    Doc *d = tab_doc(t);
    size_t len = buf_len(&d->buf);
    for (int i = 0; i < t->ncurs; i++) {
        Cur *c = &t->curs[i];
        c->head = s[i].head > len ? len : s[i].head;
        c->anchor = s[i].anchor > len ? len : s[i].anchor;
        c->goal = col_of(d, c->head);
    }
    normalize(t);
    t->follow = true;
}

static void end_line_edit(Tab *t, Sel *before)
{
    Sel *after = sels_of(t);
    doc_end(tab_doc(t), after, after ? t->ncurs : 0);
    free(after);
    free(before);
    A.blink_epoch = plat_ticks_ms();
}

/* Ctrl+Alt+Shift+Up/Down: the lines under the cursors swap with the line above
 * or below; the cursors and selections go with them. */
static void move_lines(Tab *t, bool down)
{
    Doc *d = tab_doc(t);
    int nb;
    LineBlock *bl = cursor_blocks(t, &nb);
    Sel *before = bl ? sels_of(t) : NULL, *moved = before ? sels_of(t) : NULL;
    size_t nlines = buf_line_count(&d->buf);
    if (!moved || nb == 0 || (down ? bl[nb - 1].b + 1 >= nlines : bl[0].a == 0)) {
        free(bl);
        free(before);
        free(moved);
        return;
    }
    doc_begin(d, EDIT_OTHER, before, t->ncurs, plat_ticks_ms());
    for (int i = 0; i < nb; i++) {
        size_t other = down ? bl[i].b + 1 : bl[i].a - 1;
        size_t os = buf_line_start(&d->buf, other), oe = buf_line_end(&d->buf, other);
        size_t nblk = bl[i].end - bl[i].start, noth = oe - os, total = nblk + 1 + noth;
        size_t from = down ? bl[i].start : os;
        char *tmp = malloc(total);
        if (!tmp)
            continue;
        /* the swap keeps the length, so the other blocks' offsets stay valid */
        if (down) {
            buf_copy(&d->buf, os, noth, tmp);
            tmp[noth] = '\n';
            buf_copy(&d->buf, bl[i].start, nblk, tmp + noth + 1);
        } else {
            buf_copy(&d->buf, bl[i].start, nblk, tmp);
            tmp[nblk] = '\n';
            buf_copy(&d->buf, os, noth, tmp + nblk + 1);
        }
        doc_replace(d, from, total, tmp, total);
        free(tmp);
        /* the block's cursors move with it (a selection may end at the start of the next line) */
        for (int k = 0; k < t->ncurs; k++) {
            size_t *pp[2] = { &moved[k].head, &moved[k].anchor };
            size_t orig[2] = { before[k].head, before[k].anchor };
            for (int j = 0; j < 2; j++)
                if (orig[j] >= bl[i].start && orig[j] <= bl[i].end + 1)
                    *pp[j] = down ? orig[j] + noth + 1 : orig[j] - noth - 1;
        }
    }
    set_curs_from(t, moved);
    free(moved);
    free(bl);
    end_line_edit(t, before);
}

/* Ctrl+Shift+D: a copy of the lines under the cursors goes below them; the
 * cursors move to the copy. */
static void duplicate_lines(Tab *t)
{
    Doc *d = tab_doc(t);
    int nb;
    LineBlock *bl = cursor_blocks(t, &nb);
    Sel *before = bl ? sels_of(t) : NULL, *moved = before ? sels_of(t) : NULL;
    if (!moved || nb == 0) {
        free(bl);
        free(before);
        free(moved);
        return;
    }
    doc_begin(d, EDIT_OTHER, before, t->ncurs, plat_ticks_ms());
    for (int i = nb - 1; i >= 0; i--) {
        size_t nblk = bl[i].end - bl[i].start;
        char *tmp = malloc(nblk + 1);
        if (!tmp)
            continue;
        tmp[0] = '\n';
        buf_copy(&d->buf, bl[i].start, nblk, tmp + 1);
        doc_replace(d, bl[i].end, 0, tmp, nblk + 1);
        free(tmp);
        /* everything from this block on moves down by the copy */
        for (int k = 0; k < t->ncurs; k++) {
            if (before[k].head >= bl[i].start)
                moved[k].head += nblk + 1;
            if (before[k].anchor >= bl[i].start)
                moved[k].anchor += nblk + 1;
        }
    }
    set_curs_from(t, moved);
    free(moved);
    free(bl);
    end_line_edit(t, before);
}

/* Ctrl+Shift+K: deletes the lines under the cursors; each cursor keeps its column. */
static void delete_lines(Tab *t)
{
    Doc *d = tab_doc(t);
    int nb;
    LineBlock *bl = cursor_blocks(t, &nb);
    Sel *before = bl ? sels_of(t) : NULL;
    if (!before || nb == 0) {
        free(bl);
        free(before);
        return;
    }
    int *goal = malloc((size_t)t->ncurs * sizeof *goal);
    for (int k = 0; goal && k < t->ncurs; k++)
        goal[k] = t->curs[k].goal;
    doc_begin(d, EDIT_OTHER, before, t->ncurs, plat_ticks_ms());
    size_t nlines = buf_line_count(&d->buf);
    for (int i = nb - 1; i >= 0; i--) {
        size_t s = bl[i].start, e = bl[i].end;
        if (bl[i].b + 1 < nlines)
            e = buf_line_start(&d->buf, bl[i].b + 1); /* with its line break */
        else if (bl[i].a > 0)
            s = buf_line_end(&d->buf, bl[i].a - 1); /* the last line: the break before it */
        doc_replace(d, s, e - s, NULL, 0);
    }
    for (int k = 0; k < t->ncurs; k++) { /* the deletion left every cursor at a line start */
        Cur *c = &t->curs[k];
        size_t line = buf_line_of(&d->buf, c->head);
        c->head = c->anchor = pos_at_col(d, line, goal ? goal[k] : 0);
        if (goal)
            c->goal = goal[k];
    }
    free(goal);
    normalize(t);
    t->follow = true;
    free(bl);
    end_line_edit(t, before);
}

/* Line comment marker for the document's language, or NULL. */
static const char *comment_token(Doc *d)
{
    if (d->is_c)
        return "//";
    if (d->lang == LANG_MAKE || d->lang == LANG_SHELL || d->lang == LANG_INI)
        return "#";
    static const char *hash_names[] = { "Makefile", "makefile", "GNUmakefile", "CMakeLists.txt" };
    static const char *hash_exts[] = { ".mk", ".sh", ".py", ".ini", ".cfg", ".conf", ".toml",
                                       ".yml", ".yaml", ".cmake", ".rb", ".pl" };
    for (size_t i = 0; i < sizeof hash_names / sizeof *hash_names; i++)
        if (strcmp(d->name, hash_names[i]) == 0)
            return "#";
    const char *dot = strrchr(d->name, '.');
    for (size_t i = 0; dot && i < sizeof hash_exts / sizeof *hash_exts; i++)
        if (strcmp(dot, hash_exts[i]) == 0)
            return "#";
    return NULL;
}

typedef struct {
    const char *tok;
    size_t ntok;
    bool remove;
    int col;            /* add: column where the markers go (the smallest indentation) */
    char ins[8];
} CommentCtx;

static bool line_commented(Doc *d, size_t line, const CommentCtx *cc)
{
    size_t p = indent_end(d, line), end = buf_line_end(&d->buf, line);
    if (end - p < cc->ntok)
        return false;
    for (size_t k = 0; k < cc->ntok; k++)
        if (buf_at(&d->buf, p + k) != cc->tok[k])
            return false;
    return true;
}

static bool comment_line_fn(Doc *d, size_t line, void *ctx, LineEdit *out)
{
    const CommentCtx *cc = ctx;
    if (line_blank(d, line))
        return false;
    if (cc->remove) {
        size_t p = indent_end(d, line);
        size_t n = cc->ntok;
        if (p + n < buf_line_end(&d->buf, line) && buf_at(&d->buf, p + n) == ' ')
            n++; /* the space after the marker goes too */
        *out = (LineEdit){ p, n, NULL, 0 };
    } else {
        *out = (LineEdit){ pos_at_col(d, line, cc->col), 0, cc->ins, cc->ntok + 1 };
    }
    return true;
}

/* Ctrl+/: comment out the lines under the cursors, or uncomment them if they
 * all are (blank lines don't count). */
static void toggle_comment(Tab *t)
{
    Doc *d = tab_doc(t);
    CommentCtx cc = { .tok = comment_token(d) };
    if (!cc.tok)
        return;
    cc.ntok = strlen(cc.tok);
    snprintf(cc.ins, sizeof cc.ins, "%s ", cc.tok);

    normalize(t);
    size_t n, *lines = cursor_lines(t, &n);
    if (!lines)
        return;
    bool any = false, all = true;
    cc.col = INT32_MAX;
    for (size_t i = 0; i < n; i++) {
        if (line_blank(d, lines[i]))
            continue;
        any = true;
        all &= line_commented(d, lines[i], &cc);
        int col = col_of(d, indent_end(d, lines[i]));
        if (col < cc.col)
            cc.col = col;
    }
    if (any) {
        cc.remove = all;
        edit_lines(t, comment_line_fn, &cc, lines, n);
    }
    free(lines);
}

static bool selection_spans_lines(Tab *t)
{
    Doc *d = tab_doc(t);
    for (int i = 0; i < t->ncurs; i++)
        if (buf_line_of(&d->buf, cur_min(&t->curs[i])) != buf_line_of(&d->buf, cur_max(&t->curs[i])))
            return true;
    return false;
}

/* Ctrl+Shift+\: every cursor jumps to the bracket matching the one next to it. */
static void jump_to_bracket(Tab *t)
{
    Doc *d = tab_doc(t);
    for (int i = 0; i < t->ncurs; i++) {
        Cur *c = &t->curs[i];
        size_t a, b;
        if (bracket_pair(d, c->head, &a, &b)) {
            c->head = c->anchor = b;
            c->goal = col_of(d, b);
        }
    }
    normalize(t);
    t->follow = true;
}

/* Cut: delete selections, or whole lines for empty cursors */
static void cut_fn(Tab *t, Cur *c, int i, Edit *e, void *ctx)
{
    (void)i;
    bool any_sel = *(bool *)ctx;
    Doc *d = tab_doc(t);
    e->start = cur_min(c);
    e->end = cur_max(c);
    if (!any_sel) {
        size_t line = buf_line_of(&d->buf, c->head);
        e->start = buf_line_start(&d->buf, line);
        e->end = line + 1 < buf_line_count(&d->buf) ? buf_line_start(&d->buf, line + 1)
                                                     : buf_len(&d->buf);
    }
}

/* Paste: the whole clipboard at every cursor, or one line per cursor when the
 * clipboard has exactly as many lines as there are cursors */
typedef struct {
    const char *text;
    size_t n;
    const char **parts;
    size_t *plen;
    bool at_line_start; /* a whole-line copy: paste above the cursor's line */
} PasteCtx;

static void paste_fn(Tab *t, Cur *c, int i, Edit *e, void *ctx)
{
    const PasteCtx *pc = ctx;
    e->start = cur_min(c);
    e->end = cur_max(c);
    if (pc->at_line_start) {
        Doc *d = tab_doc(t);
        e->start = e->end = buf_line_start(&d->buf, buf_line_of(&d->buf, c->head));
    }
    if (pc->parts) {
        e->text = pc->parts[i];
        e->n = pc->plen[i];
    } else {
        e->text = pc->text;
        e->n = pc->n;
    }
}

static void copy_selection(Tab *t, bool cut)
{
    Doc *d = tab_doc(t);
    normalize(t);
    bool any_sel = false;
    for (int i = 0; i < t->ncurs; i++)
        any_sel |= !cur_empty(&t->curs[i]);

    /* with nothing selected, copy/cut works on whole lines */
    size_t total = 0;
    for (int i = 0; i < t->ncurs; i++) {
        Cur *c = &t->curs[i];
        if (any_sel)
            total += cur_max(c) - cur_min(c) + 1;
        else {
            size_t line = buf_line_of(&d->buf, c->head);
            total += buf_line_end(&d->buf, line) - buf_line_start(&d->buf, line) + 1;
        }
    }
    char *out = malloc(total + 1);
    if (!out)
        return;
    size_t n = 0;
    size_t last_line = SIZE_MAX;
    for (int i = 0; i < t->ncurs; i++) {
        Cur *c = &t->curs[i];
        if (any_sel) {
            if (cur_empty(c))
                continue;
            if (n > 0)
                out[n++] = '\n';
            buf_copy(&d->buf, cur_min(c), cur_max(c) - cur_min(c), out + n);
            n += cur_max(c) - cur_min(c);
        } else {
            size_t line = buf_line_of(&d->buf, c->head);
            if (line == last_line)
                continue;
            last_line = line;
            size_t s = buf_line_start(&d->buf, line), e = buf_line_end(&d->buf, line);
            buf_copy(&d->buf, s, e - s, out + n);
            n += e - s;
            out[n++] = '\n';
        }
    }
    out[n] = '\0';
    plat_set_clipboard(out);
    free(A.line_clip);
    A.line_clip = any_sel ? NULL : out;
    if (any_sel)
        free(out);

    if (cut)
        apply_edits(t, EDIT_OTHER, cut_fn, &any_sel);
}

static void paste(Tab *t)
{
    char *clip = plat_get_clipboard();
    if (!clip)
        return;
    /* Windows clipboards use CRLF; the editor works with LF */
    size_t w = 0;
    for (size_t r = 0; clip[r]; r++)
        if (!(clip[r] == '\r' && clip[r + 1] == '\n'))
            clip[w++] = clip[r];
    clip[w] = '\0';

    normalize(t);
    PasteCtx pc = { clip, w, NULL, NULL, false };
    bool all_empty = true;
    for (int i = 0; i < t->ncurs; i++)
        all_empty &= cur_empty(&t->curs[i]);
    pc.at_line_start = all_empty && A.line_clip && strcmp(A.line_clip, clip) == 0;
    int nlines = 1;
    for (size_t i = 0; i < w; i++)
        if (clip[i] == '\n' && i + 1 < w)
            nlines++;
    if (t->ncurs > 1 && nlines == t->ncurs && !pc.at_line_start) {
        pc.parts = malloc((size_t)nlines * sizeof *pc.parts);
        pc.plen = malloc((size_t)nlines * sizeof *pc.plen);
        if (pc.parts && pc.plen) {
            const char *s = clip;
            for (int i = 0; i < nlines; i++) {
                const char *nl = strchr(s, '\n');
                size_t len = nl ? (size_t)(nl - s) : strlen(s);
                pc.parts[i] = s;
                pc.plen[i] = len;
                s = nl ? nl + 1 : s + len;
            }
        } else {
            free(pc.parts);
            free(pc.plen);
            pc.parts = NULL;
            pc.plen = NULL;
        }
    }
    apply_edits(t, EDIT_OTHER, paste_fn, &pc);
    free(pc.parts);
    free(pc.plen);
    free(clip);
}

static void undo_redo(Tab *t, bool redo)
{
    Doc *d = tab_doc(t);
    const Sel *s;
    int n;
    if (redo ? doc_redo(d, &s, &n) : doc_undo(d, &s, &n)) {
        if (n > 0)
            restore_sels(t, s, n);
        else
            normalize(t);
        t->follow = true;
    }
}

/* Ctrl+D: select the word under the cursor, then add the next occurrence. */
static void select_next_occurrence(Tab *t)
{
    Doc *d = tab_doc(t);
    Cur *p = primary(t);
    if (cur_empty(p)) {
        size_t s, e;
        if (word_at(d, p->head, &s, &e)) {
            p->anchor = s;
            p->head = e;
            p->goal = col_of(d, e);
            t->follow = true;
        }
        return;
    }
    size_t n = cur_max(p) - cur_min(p);
    char *needle = doc_text(d, cur_min(p), n);
    size_t found;
    if (needle && doc_find(d, needle, n, cur_max(p), true, false, &found)) {
        bool taken = false;
        for (int i = 0; i < t->ncurs; i++)
            taken |= cur_min(&t->curs[i]) == found;
        if (!taken) {
            add_cur(t, found, found + n);
            normalize(t);
        }
    }
    free(needle);
}

/* Ctrl+Alt+Up/Down: a new cursor on the line above the first / below the last cursor. */
static void add_cursor_vertical(Tab *t, bool down)
{
    Doc *d = tab_doc(t);
    normalize(t);
    Cur *edge = down ? &t->curs[t->ncurs - 1] : &t->curs[0];
    size_t line = buf_line_of(&d->buf, edge->head);
    if (down ? line + 1 >= buf_line_count(&d->buf) : line == 0)
        return;
    int goal = primary(t)->goal;
    size_t to = folds_move(&t->folds, line, down ? 1 : -1, buf_line_count(&d->buf));
    if (to == line)
        return;
    size_t pos = pos_at_col(d, to, goal);
    add_cur(t, pos, pos);
    primary(t)->goal = goal;
    normalize(t);
}

/* ---- find --------------------------------------------------------------------------- */

/* Smart case: case-insensitive unless the search text has a capital letter. */
static bool find_icase(void)
{
    for (int i = 0; i < A.find.len; i++)
        if (isupper((unsigned char)A.find.text[i]))
            return false;
    return true;
}

static void select_match(Tab *t, size_t at)
{
    set_single(t, at, at + (size_t)A.find.len);
}

/* Incremental search while typing: first match from where the search started. */
static void find_update(void)
{
    Pane *p = &A.panes[A.find.pane];
    if (!p->ntabs || A.find.len == 0)
        return;
    Tab *t = &p->tabs[p->active];
    size_t at;
    if (doc_find(tab_doc(t), A.find.text, (size_t)A.find.len, A.find.origin, true, find_icase(), &at))
        select_match(t, at);
}

static void find_next(bool forward)
{
    Tab *t = focused_tab();
    if (!t || A.find.len == 0)
        return;
    Cur *c = primary(t);
    size_t at;
    if (doc_find(tab_doc(t), A.find.text, (size_t)A.find.len, forward ? cur_max(c) : cur_min(c),
                 forward, find_icase(), &at)) {
        select_match(t, at);
        A.find.origin = at;
    }
}

static void open_find(void)
{
    Tab *t = focused_tab();
    if (!t)
        return;
    Doc *d = tab_doc(t);
    Cur *c = primary(t);
    /* start with the selected text (one line), else keep the last search */
    size_t n = cur_max(c) - cur_min(c);
    if (n > 0 && n <= FIND_MAX) {
        char *s = doc_text(d, cur_min(c), n);
        if (s && !strchr(s, '\n')) {
            memcpy(A.find.text, s, n + 1);
            A.find.len = (int)n;
        }
        free(s);
    }
    A.find.open = true;
    A.find.focused = true;
    A.find.fresh = true;
    A.find.pane = A.focus;
    A.find.origin = cur_min(c);
    A.find.field = 0;
    A.find.status[0] = '\0';
}

/* Ctrl+H: find box with the Replace field; the cursor goes to the field that
 * needs filling in. */
static void open_replace(void)
{
    bool was_open = A.find.open && A.find.pane == A.focus;
    if (!was_open)
        open_find();
    if (!A.find.open)
        return;
    A.find.replace = true;
    A.find.focused = true;
    A.find.field = A.find.len > 0 ? 1 : 0;
    A.find.fresh = A.find.field == 0;
}

static void find_type(const char *s)
{
    A.find.status[0] = '\0';
    if (A.find.field == 1) {
        for (size_t i = 0; s[i] && A.find.rlen < FIND_MAX; i++)
            if (s[i] != '\n' && s[i] != '\r')
                A.find.rtext[A.find.rlen++] = s[i];
        A.find.rtext[A.find.rlen] = '\0';
        return;
    }
    if (A.find.fresh) {
        A.find.len = 0;
        A.find.fresh = false;
    }
    size_t n = strlen(s);
    for (size_t i = 0; i < n && A.find.len < FIND_MAX; i++)
        if (s[i] != '\n' && s[i] != '\r')
            A.find.text[A.find.len++] = s[i];
    A.find.text[A.find.len] = '\0';
    find_update();
}

static void find_backspace(void)
{
    A.find.status[0] = '\0';
    if (A.find.field == 1) {
        int n = A.find.rlen;
        if (n > 0)
            n--;
        while (n > 0 && ((unsigned char)A.find.rtext[n] & 0xC0) == 0x80)
            n--;
        A.find.rlen = n;
        A.find.rtext[n] = '\0';
        return;
    }
    A.find.fresh = false;
    if (A.find.len == 0)
        return;
    int n = A.find.len - 1;
    while (n > 0 && ((unsigned char)A.find.text[n] & 0xC0) == 0x80)
        n--;
    A.find.len = n;
    A.find.text[n] = '\0';
    find_update();
}

/* Positions of all matches (malloc'd), in order; *n = count. */
/* Every match of the find text, left to right, not overlapping (at most max). */
static size_t *scan_matches(Doc *d, size_t max, size_t *count)
{
    *count = 0;
    size_t len = buf_len(&d->buf), k = (size_t)A.find.len;
    if (k == 0 || k > len)
        return NULL;
    size_t cap = 64, n = 0, *at = malloc(cap * sizeof *at);
    const char *text = buf_contiguous(&d->buf);
    bool icase = find_icase();
    for (size_t i = 0; at && n < max && i + k <= len; i++) {
        i = text_find(text, i, len - k, A.find.text, k, icase);
        if (i == SIZE_MAX)
            break;
        if (n == cap) {
            size_t *g = realloc(at, cap * 2 * sizeof *at);
            if (!g)
                break;
            at = g;
            cap *= 2;
        }
        at[n++] = i;
        i += k - 1;
    }
    *count = n;
    return at;
}

static size_t *find_all(Doc *d, int *n)
{
    size_t count;
    size_t *at = scan_matches(d, (size_t)INT_MAX, &count);
    *n = (int)count;
    return at;
}

/* Is the main selection exactly a match? */
static bool selection_is_match(Tab *t)
{
    Doc *d = tab_doc(t);
    Cur *c = primary(t);
    size_t k = (size_t)A.find.len;
    if (k == 0 || cur_max(c) - cur_min(c) != k)
        return false;
    bool icase = find_icase();
    for (size_t j = 0; j < k; j++) {
        char a = buf_at(&d->buf, cur_min(c) + j), b = A.find.text[j];
        if (icase ? tolower((unsigned char)a) != tolower((unsigned char)b) : a != b)
            return false;
    }
    return true;
}

/* Enter in the Replace field: replace the selected match, then go to the next. */
static void replace_one(void)
{
    Tab *t = focused_tab();
    if (!t || A.find.len == 0)
        return;
    if (!selection_is_match(t)) {
        find_next(true);
        return;
    }
    Doc *d = tab_doc(t);
    Cur *c = primary(t);
    size_t at = cur_min(c);
    Sel before = { c->head, c->anchor };
    doc_begin(d, EDIT_OTHER, &before, 1, plat_ticks_ms());
    doc_replace(d, at, (size_t)A.find.len, A.find.rtext, (size_t)A.find.rlen);
    set_single(t, at + (size_t)A.find.rlen, at + (size_t)A.find.rlen);
    Sel after = { t->curs[0].head, t->curs[0].anchor };
    doc_end(d, &after, 1);
    find_next(true);
}

/* Ctrl+Enter in the find box: replace every match, as one undo step. */
static void replace_all(void)
{
    Tab *t = focused_tab();
    if (!t || A.find.len == 0)
        return;
    Doc *d = tab_doc(t);
    int n;
    size_t *at = find_all(d, &n);
    if (n > 0) {
        Sel *before = sels_of(t);
        doc_begin(d, EDIT_OTHER, before, before ? t->ncurs : 0, plat_ticks_ms());
        for (int i = n - 1; i >= 0; i--)
            doc_replace(d, at[i], (size_t)A.find.len, A.find.rtext, (size_t)A.find.rlen);
        set_single(t, at[0], at[0]);
        Sel after = { at[0], at[0] };
        doc_end(d, &after, 1);
        free(before);
    }
    free(at);
    snprintf(A.find.status, sizeof A.find.status, "Replaced %d", n);
}

/* Counts matches and which one the main cursor is on (for "3 of 17"). */
/* "3 of 120" in the find box: the matches are counted once per text and
 * search, not at every redraw (a 50 MB file takes a moment to scan). */
#define FIND_COUNT_MAX 1000000
static struct {
    const Doc *doc;
    unsigned serial;
    char text[FIND_MAX + 1];
    bool icase;
    size_t *at, n;
} FC;

static void find_count(Doc *d, size_t sel_start, int *index, int *total)
{
    *index = *total = 0;
    if (A.find.len == 0)
        return;
    bool icase = find_icase();
    if (!FC.at || FC.doc != d || FC.serial != A.edit_serial || FC.icase != icase ||
        strcmp(FC.text, A.find.text) != 0) {
        free(FC.at);
        FC.at = scan_matches(d, FIND_COUNT_MAX, &FC.n);
        FC.doc = d;
        FC.serial = A.edit_serial;
        FC.icase = icase;
        snprintf(FC.text, sizeof FC.text, "%s", A.find.text);
    }
    *total = (int)FC.n;
    size_t lo = 0, hi = FC.n; /* binary search: is the selection a match? */
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (FC.at[mid] < sel_start)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < FC.n && FC.at[lo] == sel_start)
        *index = (int)lo + 1;
}

/* ---- autocomplete ------------------------------------------------------------------ */

/* The completion list: words from the open documents (the current one first,
 * nearest to the cursor first) and, in C files, what the code index knows:
 * locals and parameters, the project's functions, types, globals and macros,
 * and the C library's, each with its type or prototype. After `.` or `->` it
 * lists the members of the struct on the left instead. It opens by itself
 * after AC_MIN_PREFIX word characters, and right after . and -> in C. */
#define AC_MAX        200
#define AC_ROWS       8
#define AC_MIN_PREFIX 2
#define AC_MAX_WORD   64
#define AC_COLLECT    20000         /* candidates looked at before ranking */
#define SENSE_MAX     (4u << 20)    /* bigger C files get word completion only */

static const char *c_words[] = {
    "auto", "break", "case", "char", "const", "continue", "default", "double", "else",
    "enum", "extern", "float", "for", "goto", "inline", "int", "long", "register",
    "restrict", "return", "short", "signed", "sizeof", "static", "struct", "switch",
    "typedef", "union", "unsigned", "void", "volatile", "while", "bool", "true", "false",
    "include", "define", "ifdef", "ifndef", "endif", "pragma", "undef", "elif",
};

static const char *py_words[] = {
    "False", "None", "True", "and", "assert", "async", "await", "break", "class",
    "continue", "def", "elif", "else", "except", "finally", "for", "from", "global",
    "import", "lambda", "nonlocal", "not", "pass", "raise", "return", "while", "with",
    "yield", "self", "print", "range", "len", "isinstance", "enumerate", "__init__",
    "__name__", "__main__", "super", "staticmethod", "classmethod", "property",
};

typedef struct {
    char *word;
    char *detail;       /* type, prototype or value; NULL for plain words */
    int score;          /* 0 = same case prefix, 1 = other case */
    size_t dist;        /* bytes from the cursor (other files: far away) */
} AcItem;

static struct {
    bool open;
    bool members;       /* a member list, after . or -> */
    int pane;
    AcItem *items;
    int n, cap, sel, top;
    bool eat_space;     /* Ctrl+Space can also type a space: drop it */
} AC;

static void ac_close(void)
{
    for (int i = 0; i < AC.n; i++) {
        free(AC.items[i].word);
        free(AC.items[i].detail);
    }
    AC.n = 0;
    AC.open = false;
    AC.members = false;
}

static bool is_word_byte(char c)
{
    return char_class(c) == 1;
}

/* Start of the word that ends at pos. */
static size_t word_start_before(Doc *d, size_t pos)
{
    while (pos > 0 && is_word_byte(buf_at(&d->buf, pos - 1)))
        pos--;
    return pos;
}

/* Is the text just before pos code (not a comment or string)? */
static bool code_at(Doc *d, size_t pos)
{
    if (!d->lang)
        return true;
    size_t line = buf_line_of(&d->buf, pos), len;
    const uint8_t *roles;
    if (!load_line(d, line, &len, &roles) || !roles)
        return true;
    size_t i = pos - buf_line_start(&d->buf, line);
    if (len == 0 || i == 0)
        return doc_syn_state(d, line) == SYN_STATE_START;
    return in_code(roles, i - 1);
}

/* The code index's view of a document (C files only). */
static bool sense_doc(Doc *d, CSense *s)
{
    size_t len = buf_len(&d->buf);
    if (!d->is_c || len > SENSE_MAX)
        return false;
    return cindex_sense(d, d->version, d->path, buf_contiguous(&d->buf), len, s);
}

static bool sense_for(Tab *t, CSense *s) { return sense_doc(tab_doc(t), s); }

static void ac_push(const char *w, size_t n, const char *prefix, size_t np, size_t dist, const char *detail)
{
    if (n < np || n > AC_MAX_WORD || (n == np && !AC.members) || isdigit((unsigned char)w[0]) ||
        AC.n >= AC_COLLECT)
        return;
    int score;
    if (memcmp(w, prefix, np) == 0)
        score = 0;
    else {
        for (size_t k = 0; k < np; k++)
            if (tolower((unsigned char)w[k]) != tolower((unsigned char)prefix[k]))
                return;
        score = 1;
    }
    if (AC.n == AC.cap) {
        int nc = AC.cap ? AC.cap * 2 : 256;
        AcItem *v = realloc(AC.items, (size_t)nc * sizeof *v);
        if (!v)
            return;
        AC.items = v;
        AC.cap = nc;
    }
    char *copy = malloc(n + 1);
    if (!copy)
        return;
    memcpy(copy, w, n);
    copy[n] = '\0';
    AC.items[AC.n++] = (AcItem){ copy, detail && *detail ? dup_str(detail) : NULL, score, dist };
}

/* Adds the words of d; `skip` is the start of the word being typed (not offered). */
static void ac_scan(Doc *d, const char *prefix, size_t np, size_t head, size_t skip, bool current)
{
    size_t len = buf_len(&d->buf);
    const char *text = buf_contiguous(&d->buf);
    for (size_t i = 0; i < len;) {
        if (!is_word_byte(text[i])) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < len && is_word_byte(text[j]))
            j++;
        /* quick check before the full one */
        if (!(current && i == skip) && j - i > np &&
            (np == 0 || tolower((unsigned char)text[i]) == tolower((unsigned char)prefix[0]))) {
            size_t dist = current ? (i > head ? i - head : head - i) : SIZE_MAX / 2;
            ac_push(text + i, j - i, prefix, np, dist, NULL);
        }
        i = j;
    }
}

typedef struct {
    const char *prefix;
    size_t np;
    size_t head;
    int index;
} AcCtx;

static void ac_member(const CDecl *d, void *ctx)
{
    AcCtx *c = ctx;
    char det[160];
    cs_detail(d, det, sizeof det);
    ac_push(d->name, strlen(d->name), c->prefix, c->np, (size_t)c->index++, det);
}

static void ac_local(const CDecl *d, void *ctx)
{
    AcCtx *c = ctx;
    char det[160];
    cs_detail(d, det, sizeof det);
    ac_push(d->name, strlen(d->name), c->prefix, c->np, c->head > d->off ? c->head - d->off : 0, det);
}

/* Functions, globals, types, macros and enum constants of the index. */
static void ac_symbols(const CSense *s, const char *prefix, size_t np, size_t head)
{
    int first = tolower((unsigned char)prefix[0]);
    for (int f = -1; f < s->nfiles; f++) {
        const CFile *cf = f < 0 ? s->cur : s->files[f];
        if (!cf)
            continue;
        for (int i = 0; i < cf->ndecls; i++) {
            const CDecl *d = &cf->decls[i];
            if (!d->name || tolower((unsigned char)d->name[0]) != first || (f >= 0 && d->is_static) ||
                d->kind == CK_LOCAL || d->kind == CK_PARAM || d->kind == CK_FIELD)
                continue;
            size_t n = strlen(d->name);
            if (n <= np)
                continue;
            char det[160];
            cs_detail(d, det, sizeof det);
            size_t dist = f < 0 ? (head > d->off ? head - d->off : d->off - head) : SIZE_MAX / 4;
            ac_push(d->name, n, prefix, np, dist, det);
        }
    }
}

static int cmp_ac_word(const void *a, const void *b)
{
    const AcItem *x = a, *y = b;
    return strcmp(x->word, y->word);
}

static int cmp_ac(const void *a, const void *b)
{
    const AcItem *x = a, *y = b;
    if (x->score != y->score)
        return x->score - y->score;
    if (x->dist != y->dist)
        return x->dist < y->dist ? -1 : 1;
    return strcmp(x->word, y->word);
}

/* Merges duplicates (best rank, any detail), ranks, and keeps the best AC_MAX. */
static void ac_finish(void)
{
    if (AC.n == 0)
        return;
    qsort(AC.items, (size_t)AC.n, sizeof *AC.items, cmp_ac_word);
    int w = 0;
    for (int i = 0; i < AC.n; i++) {
        AcItem *it = &AC.items[i];
        if (w > 0 && strcmp(AC.items[w - 1].word, it->word) == 0) {
            AcItem *k = &AC.items[w - 1];
            if (it->score < k->score)
                k->score = it->score;
            if (it->dist < k->dist)
                k->dist = it->dist;
            if (!k->detail) {
                k->detail = it->detail;
                it->detail = NULL;
            }
            free(it->word);
            free(it->detail);
            continue;
        }
        AC.items[w++] = *it;
    }
    AC.n = w;
    qsort(AC.items, (size_t)AC.n, sizeof *AC.items, cmp_ac);
    while (AC.n > AC_MAX) {
        AC.n--;
        free(AC.items[AC.n].word);
        free(AC.items[AC.n].detail);
    }
}

static void ac_show(void)
{
    AC.open = AC.n > 0;
    AC.pane = A.focus;
    AC.sel = 0;
    AC.top = 0;
}

/* (Re)builds the list for the word before the main cursor. manual: opened with
 * Ctrl+Space (one character is enough). Closes when nothing fits. */
static void ac_update(bool manual)
{
    Tab *t = focused_tab();
    bool was_open = AC.open;
    ac_close();
    if (!manual && !was_open && !A.autocomplete)
        return; /* turned off in settings: Ctrl+Space only */
    if (!t)
        return;
    Doc *d = tab_doc(t);
    Cur *c = primary(t);
    if (!cur_empty(c))
        return;
    size_t head = c->head;
    /* only at the end of a word */
    if (head < buf_len(&d->buf) && is_word_byte(buf_at(&d->buf, head)))
        return;
    size_t start = word_start_before(d, head), np = head - start;
    if (np > AC_MAX_WORD)
        return;
    char prefix[AC_MAX_WORD + 1];
    buf_copy(&d->buf, start, np, prefix);
    prefix[np] = '\0';
    if (np && isdigit((unsigned char)prefix[0]))
        return;

    CSense s;
    bool sense = d->is_c && code_at(d, head) && sense_for(t, &s);

    /* after . or -> : the members of what is on the left */
    bool dot = start >= 1 && buf_at(&d->buf, start - 1) == '.';
    bool arrow = start >= 2 && buf_at(&d->buf, start - 1) == '>' && buf_at(&d->buf, start - 2) == '-';
    if (sense && (dot || arrow)) {
        AcCtx mc = { prefix, np, head, 0 };
        AC.members = true;
        bool known = cs_members(&s, start, ac_member, &mc);
        if (known) {
            ac_finish();
            ac_show();
            if (AC.open)
                return;
        }
        ac_close();
        if (known || np == 0)
            return;
    }
    if (np == 0 || (np < AC_MIN_PREFIX && !manual && !was_open))
        return;

    ac_scan(d, prefix, np, head, start, true);
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] && A.docs[i] != d)
            ac_scan(A.docs[i], prefix, np, 0, 0, false);
    if (d->is_c)
        for (size_t i = 0; i < sizeof c_words / sizeof *c_words; i++)
            ac_push(c_words[i], strlen(c_words[i]), prefix, np, SIZE_MAX, NULL);
    if (d->lang == LANG_PYTHON)
        for (size_t i = 0; i < sizeof py_words / sizeof *py_words; i++)
            ac_push(py_words[i], strlen(py_words[i]), prefix, np, SIZE_MAX, NULL);
    if (sense) {
        CScope sc;
        cs_scope_open(&sc, &s, head);
        AcCtx lc = { prefix, np, head, 0 };
        cs_each_local(&sc, ac_local, &lc);
        ac_symbols(&s, prefix, np, head);
        ac_finish();
        for (int i = 0; i < AC.n; i++) /* words that are also declarations: say what they are */
            if (!AC.items[i].detail) {
                const CDecl *dd = cs_lookup(&sc, AC.items[i].word, strlen(AC.items[i].word));
                char det[160];
                if (dd) {
                    cs_detail(dd, det, sizeof det);
                    AC.items[i].detail = det[0] ? dup_str(det) : NULL;
                }
            }
        cs_scope_close(&sc);
    } else {
        ac_finish();
    }
    ac_show();
}

static void ac_fn(Tab *t, Cur *c, int i, Edit *e, void *ctx)
{
    (void)i;
    Doc *d = tab_doc(t);
    const char *word = ctx;
    e->end = cur_max(c);
    e->start = cur_empty(c) ? word_start_before(d, c->head) : cur_min(c);
    e->text = word;
    e->n = strlen(word);
}

static void ac_accept(void)
{
    Tab *t = focused_tab();
    if (t && AC.open && AC.sel < AC.n) {
        char *w = AC.items[AC.sel].word;
        AC.items[AC.sel].word = NULL;
        ac_close();
        apply_edits(t, EDIT_OTHER, ac_fn, w);
        free(w);
    }
    ac_close();
}

/* Keys for the open list. Returns true if the key was used. */
static bool ac_key(int key, unsigned mods)
{
    if (!AC.open || AC.pane != A.focus || (mods & (MOD_CTRL | MOD_ALT)))
        return false;
    switch (key) {
    case KEY_UP:        AC.sel = (AC.sel + AC.n - 1) % AC.n; return true;
    case KEY_DOWN:      AC.sel = (AC.sel + 1) % AC.n; return true;
    case KEY_PAGE_UP:   AC.sel = AC.sel >= AC_ROWS ? AC.sel - AC_ROWS : 0; return true;
    case KEY_PAGE_DOWN: AC.sel = AC.sel + AC_ROWS < AC.n ? AC.sel + AC_ROWS : AC.n - 1; return true;
    case KEY_TAB:
    case KEY_ENTER:
        if (mods & MOD_SHIFT)
            return false;
        ac_accept();
        return true;
    case KEY_ESCAPE:    ac_close(); return true;
    default:            return false;
    }
}

/* Draws the list under the cursor line (`skip` rows lower), or above it when
 * there is no room below. */
static void draw_autocomplete(Screen *s, Pane *p, Tab *tab, int skip)
{
    const Theme *t = A.theme;
    Doc *d = tab_doc(tab);
    Cur *c = primary(tab);
    int rows = AC.n < AC_ROWS ? AC.n : AC_ROWS;
    int name_w = 8, det_w = 0;
    for (int i = 0; i < AC.n; i++) {
        int len = text_width(AC.items[i].word);
        if (len > name_w)
            name_w = len;
        if (AC.items[i].detail) {
            int dl = text_width(AC.items[i].detail);
            if (dl > det_w)
                det_w = dl;
        }
    }
    name_w = clampi(name_w, 8, 40);
    det_w = det_w > 60 ? 60 : det_w;
    int w = name_w + 4 + (det_w ? det_w + 2 : 0);
    if (w > p->rect.w - 2) { /* narrow pane: the details get what is left */
        w = p->rect.w - 2;
        det_w = w - name_w - 6;
        if (det_w < 4) {
            det_w = 0;
            name_w = w - 4;
        }
    }
    if (w < 6)
        return;
    size_t line = buf_line_of(&d->buf, c->head);
    int cy = p->text_y + (int)folds_rows(&tab->folds, tab->top, line);
    int cx = p->text_x + col_of(d, word_start_before(d, c->head)) - tab->left - 1;
    if (line < tab->top || cy >= p->text_y + p->body_h)
        return;
    int h = rows + 2;
    int y = cy + 1 + skip;
    if (y + h > p->text_y + p->body_h && cy - h >= p->text_y)
        y = cy - h; /* no room below: open above the line */
    int x = clampi(cx, p->rect.x, p->rect.x + p->rect.w - w);

    if (AC.sel < AC.top)
        AC.top = AC.sel;
    if (AC.sel >= AC.top + rows)
        AC.top = AC.sel - rows + 1;

    Rect box = { x, y, w, h };
    screen_fill(s, box.x, box.y, box.w, box.h, ' ', t->dialog_fg, t->dialog_bg);
    ui_window(s, box, UI_POPUP, false, t);
    ui_edges(s, box, UI_POPUP, t);
    uint32_t list_bg = t->windowed ? t->list_bg : t->dialog_bg;
    for (int r = 0; r < rows; r++) {
        int i = AC.top + r;
        bool sel = i == AC.sel;
        uint32_t fg = sel ? t->sel_fg : t->dialog_fg, bg = sel ? t->sel_bg : list_bg;
        screen_fill(s, x + 1, y + 1 + r, w - 2, 1, ' ', fg, bg);
        screen_text(s, x + 2, y + 1 + r, name_w, AC.items[i].word, fg, bg, 0);
        if (det_w && AC.items[i].detail)
            screen_text(s, x + 4 + name_w, y + 1 + r, det_w, AC.items[i].detail,
                        sel ? t->sel_fg : t->dialog_hint, bg, 0);
    }
    if (AC.n > rows)
        ui_vscroll(s, x + w - 1, y + 1, rows, AC.top, rows, AC.n, t);
}

/* Would the completion list open above the cursor row cy? */
static bool ac_above(Pane *p, int cy)
{
    int h = (AC.n < AC_ROWS ? AC.n : AC_ROWS) + 2;
    return cy + 1 + h > p->text_y + p->body_h && cy - h >= p->text_y;
}

/* ---- parameter hints ------------------------------------------------------------------ */

/* Inside the parentheses of a call, a line above the cursor shows the
 * function's parameters, the one being typed highlighted. Esc hides it until
 * the cursor leaves that call; Ctrl+Shift+Space shows it again. */
static struct {
    const Doc *doc;     /* what the hint was worked out for */
    unsigned version;
    size_t pos;
    bool valid, has;
    CSig sig;
    bool hidden;        /* Esc: not for the call that starts at hide_open */
    const Doc *hide_doc;
    size_t hide_open;
    bool shown;         /* drawn in the last frame */
} SG;

static const CSig *sig_current(Tab *t)
{
    Doc *d = tab_doc(t);
    Cur *c = primary(t);
    if (!d->is_c || t->ncurs > 1 || !cur_empty(c))
        return NULL;
    if (!SG.valid || SG.doc != d || SG.version != d->version || SG.pos != c->head) {
        CSense s;
        SG.has = code_at(d, c->head) && sense_for(t, &s) && cs_signature(&s, c->head, &SG.sig);
        SG.doc = d;
        SG.version = d->version;
        SG.pos = c->head;
        SG.valid = true;
    }
    if (!SG.has || (SG.hidden && SG.hide_doc == d && SG.hide_open == SG.sig.open))
        return NULL;
    return &SG.sig;
}

static void sig_hide(void)
{
    SG.hidden = true;
    SG.hide_doc = SG.doc;
    SG.hide_open = SG.sig.open;
}

/* One row at screen row `row`, lined up so its ( sits over the call's (. */
static void draw_signature(Screen *s, Pane *p, Tab *tab, const CSig *sg, int row)
{
    const Theme *t = A.theme;
    Doc *d = tab_doc(tab);
    const char *text = sg->text;
    int len = (int)strlen(text);
    int maxw = p->rect.w - 2;
    int w = len + 2;
    int skip = 0; /* characters cut off at the left when it doesn't fit */
    if (w > maxw) {
        w = maxw;
        if (sg->hl1 > w - 2)
            skip = sg->hl1 - (w - 2);
    }
    if (w < 4)
        return;
    const char *paren = strchr(text, '(');
    int px = p->text_x + col_of(d, sg->open) - tab->left;
    int x = px - (paren ? (int)(paren - text) : 0) - 1 + skip;
    x = clampi(x, p->rect.x + 1, p->rect.x + p->rect.w - 1 - w);
    uint32_t fg = t->windowed ? t->tip_fg : t->dialog_fg, bg = t->windowed ? t->tip_bg : t->dialog_bg;
    screen_fill(s, x, row, w, 1, ' ', fg, bg);
    screen_text(s, x + 1, row, w - 2, text + skip, fg, bg, 0);
    if (sg->hl0 >= 0) {
        int a = clampi(sg->hl0 - skip, 0, w - 2), b = clampi(sg->hl1 - skip, 0, w - 2);
        char part[256];
        snprintf(part, sizeof part, "%.*s", b - a, text + skip + a);
        screen_text(s, x + 1 + a, row, b - a, part, t->sel_fg, t->sel_bg, 0);
    }
    for (int i = 0; t->windowed && i < w; i++) /* a thin outline, like a tooltip */
        screen_edge(s, x + i, row, (uint16_t)(EDGE_T(EDGE_THIN) | EDGE_B(EDGE_THIN) |
                    (i == 0 ? EDGE_L(EDGE_THIN) : 0) | (i == w - 1 ? EDGE_R(EDGE_THIN) : 0)), 0);
}

/* ---- init / settings ------------------------------------------------------------------ */

bool app_init(const char *root, int nfiles, char **files)
{
    memset(&A, 0, sizeof A);
    A.theme = &theme_classic;
    A.sidebar = true;
    A.tab_width = 4;
    A.blink = true;
    A.autocomplete = true;
    A.restore_session = true;
    A.inline_errors = true;
    A.git_marks = true;
    A.line_numbers = false;
    A.split_frac = 0.5f;
    A.win_focused = true;
    A.blink_epoch = plat_ticks_ms();
    doc_set_change_hook(on_doc_change);

    A.root = normalize_root(root);
    if (!A.root)
        return false;
    cindex_open(A.root);
    if (!explorer_init(A.root))
        return false;
    memset(&O, 0, sizeof O);
    O.sel = -1;
    O.tail = true;
    O.build_cmd = settings_project_get(A.root, "build");
    O.run_cmd = settings_project_get(A.root, "run");

    for (int i = 0; i < nfiles; i++) {
        int doc = open_doc(files[i]);
        if (doc >= 0)
            open_in_pane(0, doc);
    }
    A.panes[0].active = 0;
    A.focus = 0;

    recent_load("recent_files.txt", R.files, &R.nfiles);
    recent_load("recent_folders.txt", R.dirs, &R.ndirs);
    recent_push(R.dirs, &R.ndirs, A.root);
    set_title();
    return true;
}

void app_shutdown(void)
{
    for (int i = 0; i < MAX_DOCS; i++) /* a normal exit: the swap copies go */
        swap_forget(i);
    marks_shutdown();
    recent_free();
    free(FC.at);
    memset(&FC, 0, sizeof FC);
    for (int p = 0; p < MAX_PANES; p++)
        for (int i = 0; i < A.panes[p].ntabs; i++)
            tab_free(&A.panes[p].tabs[i]);
    for (int i = 0; i < MAX_DOCS; i++)
        doc_close(A.docs[i]);
    proc_free(O.proc);
    O.proc = NULL;
    out_clear();
    free(O.lines);
    free(O.partial);
    free(O.build_cmd);
    free(O.run_cmd);
    memset(&O, 0, sizeof O);
    explorer_free();
    cindex_close();
    free(A.root);
    free(A.line);
    free(A.roles);
    free(A.marks);
    free(A.line_clip);
    dlg_close();
    ac_close();
    free(AC.items);
    memset(&AC, 0, sizeof AC);
    memset(&SG, 0, sizeof SG);
    free(M.text);
    free(M.roles);
    memset(&M, 0, sizeof M);
    memset(&A, 0, sizeof A);
}

static bool same_nocase(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b))
        a++, b++;
    return *a == *b;
}

static void vim_enable(bool on);
static bool vim_enabled(void);

void app_apply_settings(const Settings *s)
{
    if (same_nocase(s->theme, theme_dark.name) || same_nocase(s->theme, "Phosphor")) /* Dark replaced it */
        A.theme = &theme_dark;
    for (int i = 0; i < THEME_COUNT; i++)
        if (same_nocase(s->theme, themes[i]->name))
            A.theme = themes[i];
    if (s->line_numbers >= 0)
        A.line_numbers = s->line_numbers != 0;
    A.side_w = s->sidebar_w > 0 ? s->sidebar_w : 0;
    A.tab_width = s->tab_width > 0 ? clampi(s->tab_width, 1, 8) : 4;
    A.autocomplete = s->autocomplete != 0;
    A.blink = s->cursor_blink != 0;
    A.restore_session = s->restore_session != 0;
    A.trim_whitespace = s->trim_whitespace != 0;
    A.final_newline = s->final_newline != 0;
    A.git_marks = s->git_marks != 0;
    if (A.inline_errors != (s->inline_errors != 0))
        set_inline_errors(s->inline_errors != 0);
    render_set_crt(s->crt > 0);
    vim_enable(s->vim > 0);
}

/* settings.ini was saved from the editor: apply it now. */
static void reload_settings(void)
{
    Settings s;
    settings_load(&s);
    app_apply_settings(&s);
    render_set_font(render_font_by_name(s.font));
    int step = render_step_for_height(s.font_height);
    if (step >= 0)
        render_set_step(step);
    for (int p = 0; p < MAX_PANES; p++) /* columns moved if the tab width changed */
        for (int i = 0; i < A.panes[p].ntabs; i++)
            A.panes[p].tabs[i].follow = true;
}

static bool is_settings_file(const char *path)
{
    char *f = settings_file(), *full = f ? plat_full_path(f) : NULL;
    bool same = full && strcmp(full, path) == 0;
    free(f);
    free(full);
    return same;
}

void app_store_settings(Settings *s)
{
    snprintf(s->theme, sizeof s->theme, "%s", A.theme->name);
    snprintf(s->font, sizeof s->font, "%s", render_font_name(render_font()));
    s->line_numbers = A.line_numbers ? 1 : 0;
    s->sidebar_w = A.side_w;
    s->crt = render_crt() ? 1 : 0;
    s->vim = vim_enabled() ? 1 : 0;
    s->inline_errors = A.inline_errors ? 1 : 0;
    s->git_marks = A.git_marks ? 1 : 0;
}

uint32_t app_clear_color(void)
{
    return A.theme->windowed ? A.theme->desktop : A.theme->bg;
}

/* ---- drawing ---------------------------------------------------------------------------- */

static uint32_t role_color(int role)
{
    const Theme *t = A.theme;
    switch (role) {
    case SYN_KEYWORD: return t->keyword;
    case SYN_COMMENT: return t->comment;
    case SYN_STRING:  return t->string;
    case SYN_NUMBER:  return t->number;
    case SYN_PREPROC: return t->preproc;
    case SYN_CONTROL: return t->control;
    case SYN_STDTYPE: return t->std_type;
    case SYN_TYPE:    return t->type;
    case SYN_FUNC:    return t->func;
    case SYN_MACRO:   return t->macro;
    case SYN_KEY:     return t->key;
    default:          return t->text;
    }
}

static bool ensure_line_scratch(size_t len)
{
    if (len <= A.roles_cap)
        return true;
    size_t cap = A.roles_cap ? A.roles_cap : 256;
    while (cap < len)
        cap *= 2;
    uint8_t *r = realloc(A.roles, cap);
    if (r)
        A.roles = r;
    uint8_t *m = realloc(A.marks, cap);
    if (m)
        A.marks = m;
    if (!r || !m)
        return false;
    A.roles_cap = cap;
    return true;
}

/* Draws one line of text starting at display column `left`, w columns wide.
 * marks: per byte MARK_SEL / MARK_MATCH; eol_sel: the line break is selected. */
static void draw_line(Screen *s, int x, int y, int w, int left, const char *line, size_t len,
                      const uint8_t *roles, const uint8_t *marks, bool eol_sel, uint32_t line_bg)
{
    const Theme *t = A.theme;
    const char *p = line, *end = line + len;
    int col = 0;
    while (p < end && col < left + w) {
        size_t off = (size_t)(p - line);
        int role = roles ? roles[off] : SYN_TEXT;
        int mark = marks ? marks[off] : 0;
        uint32_t cp = utf8_next(&p, end);
        uint32_t fg = role_color(role), bg = line_bg;
        uint8_t attr_extra = 0;
        if (mark & MARK_SEL) {
            fg = t->sel_fg;
            bg = t->sel_bg;
        } else if (mark & MARK_BRACKET) {
            fg = t->bracket_fg;
            bg = t->bracket_bg;
            attr_extra = ATTR_BOLD;
        } else if (mark & MARK_MATCH) {
            fg = t->match_fg;
            bg = t->match_bg;
        }
        uint8_t attr = (t->bold_keywords && (role == SYN_KEYWORD || role == SYN_CONTROL || role == SYN_STDTYPE ||
                                              role == SYN_KEY)) ? ATTR_BOLD : 0;
        attr |= attr_extra;
        int next = advance_col(col, cp);
        if (cp == '\t')
            cp = ' ';
        for (int c = col; c < next; c++)
            if (c >= left && c < left + w)
                screen_put(s, x + c - left, y, c == col ? cp : ' ', fg, bg, attr);
        col = next;
    }
    if (eol_sel && col >= left && col < left + w)
        screen_put(s, x + col - left, y, ' ', t->sel_fg, t->sel_bg, 0);
}

static void draw_sidebar(Screen *s)
{
    const Theme *t = A.theme;
    Rect r = A.side_rect;
    bool focused = A.focus < 0;

    screen_fill(s, r.x, r.y, r.w, r.h, ' ', t->side_file, t->side_bg);
    UiBar bar = ui_bar(t, focused);
    ui_window(s, r, UI_PANE, focused, t);
    if (t->flat)
        ui_tab(s, r.x, r.y, 10, " Explorer ", focused, t);
    else
        screen_text(s, r.x + (t->windowed ? 1 : 2), r.y, r.w - 4, t->windowed ? "Explorer" : " EXPLORER ",
                    focused ? bar.title_fg : bar.title_dim, bar.title_bg, t->windowed ? ATTR_BOLD : 0);
    ui_edges(s, r, UI_PANE, t);

    int ih = r.h - 2, iw = r.w - 2;
    int total = explorer_count();
    if (ih < 1 || iw < 1)
        return;

    A.side_sel = clampi(A.side_sel, 0, total - 1);
    if (A.side_follow) {
        if (A.side_sel < A.side_top)
            A.side_top = A.side_sel;
        if (A.side_sel >= A.side_top + ih)
            A.side_top = A.side_sel - ih + 1;
        A.side_follow = false;
    }
    A.side_top = clampi(A.side_top, 0, total - ih);

    for (int i = A.side_top; i < total && i < A.side_top + ih; i++) {
        ExpRow e = explorer_row(i);
        int y = r.y + 1 + (i - A.side_top);
        bool sel = focused && i == A.side_sel;
        uint32_t bg = sel ? t->side_sel_bg : t->side_bg;
        uint32_t fg = sel ? t->side_sel_fg : e.is_dir ? t->side_dir : t->side_file;
        if (sel)
            screen_fill(s, r.x + 1, y, iw, 1, ' ', fg, bg);

        int x = r.x + 2 + e.depth * 2;
        int room = r.x + r.w - 1 - (x + 2);
        if (e.is_dir)
            screen_put(s, x, y, e.expanded ? CH_DOWN : CH_RIGHT, fg, bg, 0);
        if (room > 0)
            screen_text(s, x + 2, y, room, e.name, fg, bg, 0);
    }

    if (focused && total > ih)
        ui_vscroll(s, r.x + r.w - 1, r.y + 1, ih, A.side_top, ih, total, t);
}

static void draw_tabs(Screen *s, Pane *p, bool focused)
{
    const Theme *t = A.theme;
    Rect r = p->rect;
    UiBar bar = ui_bar(t, focused);
    bool raised = t->flat || (t->windowed && p->ntabs > 1); /* else one file is just the window's title */
    int x = r.x + (t->flat ? 0 : t->windowed ? 1 : 2), xmax = r.x + r.w - (t->windowed ? 1 : 2);
    const char *on = !t->windowed ? "[ %s%s ]" : raised ? " %s%s " : "%s%s";
    const char *off = t->windowed ? " %s%s " : "  %s%s  ";
    for (int i = 0; i < p->ntabs; i++) {
        const Doc *d = A.docs[p->tabs[i].doc];
        bool act = i == p->active;
        char label[512];
        snprintf(label, sizeof label, act ? on : off, d->name, d->modified ? "*" : "");
        int len = text_width(label);
        if (i == 0 && x + len > xmax)
            len = xmax - x; /* narrow pane: cut the first label rather than hide it */
        if (len > 0 && x + len > xmax) {
            if (x < xmax)
                screen_put(s, x, r.y, CH_MORE, bar.title_dim, bar.title_bg, 0);
            break;
        }
        if (act && raised) {
            ui_tab(s, x, r.y, len, label, focused, t);
        } else
            screen_text(s, x, r.y, len, label, act ? bar.title_fg : bar.title_dim, bar.title_bg,
                        act && t->windowed ? ATTR_BOLD : 0);
        p->hits[p->nhits++] = (TabHit){ x, x + len };
        x += len + 1;
    }
}

#define FOLD_MARK "[...]" /* after the text of a folded line */

/* Marks matches of the find text inside one line. */
static void mark_matches(const char *line, size_t len, uint8_t *marks)
{
    size_t n = (size_t)A.find.len;
    if (n == 0 || n > len)
        return;
    bool icase = find_icase();
    for (size_t i = 0; i + n <= len; i++) {
        bool m = true;
        for (size_t k = 0; k < n && m; k++)
            m = icase ? tolower((unsigned char)line[i + k]) == tolower((unsigned char)A.find.text[k])
                      : line[i + k] == A.find.text[k];
        if (m) {
            for (size_t k = 0; k < n; k++)
                marks[i + k] |= MARK_MATCH;
            i += n - 1;
        }
    }
}

/* A dialog's title: in the frame like Turbo's, or at the left of the title bar. */
static void draw_title(Screen *s, Rect r, const char *text, bool center, bool focused)
{
    const Theme *t = A.theme;
    if (t->windowed) {
        UiBar bar = ui_bar(t, focused);
        screen_text(s, r.x + 1, r.y, r.w - 2, text, bar.title_fg, bar.title_bg, ATTR_BOLD);
        return;
    }
    char title[96];
    snprintf(title, sizeof title, " %s ", text);
    screen_text(s, center ? r.x + (r.w - text_width(title)) / 2 : r.x + 2, r.y, r.w - 4, title,
                t->dialog_fg, t->dialog_bg, 0);
}

static void draw_find_box(Screen *s, Pane *p, Doc *d, Tab *tab, bool focused)
{
    const Theme *t = A.theme;
    Rect r = p->rect;
    int w = r.w - 4 < 44 ? r.w - 4 : 44;
    if (w < 16 || r.h < 6)
        return;
    bool rep = A.find.replace;
    Rect box = { r.x + r.w - 2 - w, r.y + 1, w, rep ? 4 : 3 };
    screen_fill(s, box.x, box.y, box.w, box.h, ' ', t->dialog_fg, t->dialog_bg);
    ui_window(s, box, UI_DIALOG, focused, t);
    draw_title(s, box, rep ? "Replace" : "Find", false, focused);
    ui_edges(s, box, UI_DIALOG, t);
    int label = rep ? 6 : 0; /* "Find " / "With " in front of the fields */
    if (rep) {
        screen_text(s, box.x + 2, box.y + 1, 5, "Find", t->dialog_fg, t->dialog_bg, 0);
        screen_text(s, box.x + 2, box.y + 2, 5, "With", t->dialog_fg, t->dialog_bg, 0);
    }

    int index, total;
    find_count(d, cur_min(primary(tab)), &index, &total);
    char count[32];
    if (A.find.status[0])
        snprintf(count, sizeof count, "%s", A.find.status);
    else if (A.find.len == 0)
        count[0] = '\0';
    else if (total == 0)
        snprintf(count, sizeof count, "No results");
    else if (index)
        snprintf(count, sizeof count, "%d of %d", index, total);
    else
        snprintf(count, sizeof count, "%d found", total);
    int clen = text_width(count);

    /* the field shows the end of the text if it's too long */
    int fx = box.x + 2 + label, fw = w - 4 - label - clen - 1;
    const char *shown = A.find.text;
    int tw = text_width(shown);
    while (tw > fw - 1 && *shown) {
        const char *e = shown + strlen(shown);
        utf8_next(&shown, e);
        tw--;
    }
    uint32_t field_bg = t->windowed ? t->bg : t->dialog_bg;
    uint32_t fbg = A.find.fresh ? t->sel_bg : field_bg;
    uint32_t ffg = A.find.fresh ? t->sel_fg : t->dialog_fg;
    if (t->windowed)
        screen_fill(s, fx, box.y + 1, fw, 1, ' ', t->text, field_bg);
    screen_text(s, fx, box.y + 1, fw, shown, ffg, fbg, 0);
    ui_field(s, fx, box.y + 1, fw, t);
    screen_text(s, box.x + w - 2 - clen, box.y + 1, clen, count, t->dialog_fg, t->dialog_bg, 0);

    int rw = 0;
    if (rep) {
        const char *rs = A.find.rtext;
        rw = text_width(rs);
        int rfw = w - 4 - label;
        while (rw > rfw - 1 && *rs) {
            const char *e = rs + strlen(rs);
            utf8_next(&rs, e);
            rw--;
        }
        if (t->windowed)
            screen_fill(s, fx, box.y + 2, rfw, 1, ' ', t->text, field_bg);
        screen_text(s, fx, box.y + 2, rfw, rs, t->dialog_fg, field_bg, 0);
        ui_field(s, fx, box.y + 2, rfw, t);
    }

    if (focused && A.find.focused) {
        uint64_t since = plat_ticks_ms() - A.blink_epoch;
        s->cursor_visible = !A.blink || !A.win_focused || (since / BLINK_MS) % 2 == 0;
        s->cursor_block = false;
        s->cursor_x = fx + (A.find.field == 1 ? rw : tw);
        s->cursor_y = box.y + 1 + (A.find.field == 1);
    }
}

/* vim mode (see its section below) */
static bool vim_block(void);
static size_t vim_head(Tab *t, size_t head);
static void vim_label(char *buf, size_t cap);
static const char *vim_cmdline(void);
static bool vim_enabled(void);

static void draw_pane(Screen *s, int pi, bool focused)
{
    const Theme *t = A.theme;
    Pane *p = &A.panes[pi];
    Rect r = p->rect;

    UiBar bar = ui_bar(t, focused);
    ui_window(s, r, UI_PANE, focused, t);
    p->nhits = 0;

    int bx = r.x + 1, by = r.y + 1, bw = r.w - 2, bh = r.h - 2;
    p->body_h = bh;
    p->text_x = bx;
    p->text_y = by;
    p->text_w = bw;
    if (bw < 1 || bh < 1)
        return;

    if (p->ntabs == 0) {
        ui_edges(s, r, UI_PANE, t);
        static const char *msg[] = { "No file open", "", "Ctrl+E  explorer", "Enter   open file" };
        for (int i = 0; i < 4; i++) {
            int len = text_width(msg[i]);
            screen_text(s, bx + (bw - (i ? 17 : len)) / 2, by + bh / 2 - 2 + i, bw, msg[i],
                        i ? t->comment : t->text, t->bg, 0);
        }
        return;
    }

    draw_tabs(s, p, focused);

    Tab *tab = &p->tabs[p->active];
    Doc *d = tab_doc(tab);
    size_t nlines = buf_line_count(&d->buf);
    Cur *pc = primary(tab);
    for (int k = 0; k < tab->ncurs && tab->folds.n; k++) /* a cursor that went into a fold opens it */
        folds_reveal(&tab->folds, buf_line_of(&d->buf, tab->curs[k].head));
    const Folds *folds = &tab->folds;

    int gw = 0;
    if (A.line_numbers) {
        int digits = 1;
        for (size_t n = nlines; n >= 10; n /= 10)
            digits++;
        gw = (digits < 3 ? 3 : digits) + 1;
        if (gw >= bw)
            gw = 0;
    }
    int tw = bw - gw;
    p->text_x = bx + gw;
    p->gutter_w = gw;
    p->text_w = tw;

    /* scroll so the main cursor is visible, but only after it moved: the wheel
     * can scroll the view away from the cursor */
    size_t chead = vim_head(tab, pc->head);
    size_t cline = buf_line_of(&d->buf, chead);
    int ccol = col_of(d, chead);
    if (tab->follow) {
        if (cline < tab->top)
            tab->top = cline;
        if (folds_rows(folds, tab->top, cline) >= (size_t)bh)
            tab->top = folds_move(folds, cline, 1 - bh, nlines);
        if (ccol < tab->left)
            tab->left = ccol;
        if (ccol >= tab->left + tw)
            tab->left = ccol - tw + 1;
        tab->follow = false;
    }
    if (tab->top >= nlines)
        tab->top = nlines - 1;
    if (folds_hiding(folds, tab->top) != SIZE_MAX)
        tab->top = folds_hiding(folds, tab->top);
    if (tab->left < 0)
        tab->left = 0;

    bool show_matches = A.find.open && A.find.pane == pi && A.find.len > 0;
    size_t br_a = SIZE_MAX, br_b = SIZE_MAX; /* bracket at the cursor and its partner */
    if (focused && !bracket_pair(d, pc->head, &br_a, &br_b))
        br_a = br_b = SIZE_MAX;
    const LineHunk *hunks;
    int nhunks = marks_hunks(tab->doc, &hunks);
    SynState st = doc_syn_state(d, tab->top);
    size_t li = tab->top;
    for (int row = 0; row < bh; row++) {
        if (row) {
            size_t next = folds_move(folds, li, 1, nlines);
            if (next == li)
                break;
            if (next != li + 1)
                st = doc_syn_state(d, next);
            li = next;
        }
        bool folded = folds_at(folds, li) >= 0;
        uint32_t line_bg = focused && li == cline ? t->line_bg : t->bg;
        if (line_bg != t->bg)
            screen_fill(s, bx, by + row, bw, 1, ' ', t->text, line_bg);
        const Diag *dg = marks_diag(tab->doc, li);
        uint32_t dg_fg = dg && dg->kind == LOC_ERROR ? t->error : t->warning;
        uint32_t mark_fg, mark = marks_change(hunks, nhunks, li, nlines, &mark_fg);
        if (mark)
            screen_put(s, r.x, by + row, mark, mark_fg, bar.status_bg, 0);
        if (gw) {
            char num[32];
            snprintf(num, sizeof num, "%*zu ", (gw - 1) & 15, (li + 1) % 100000000);
            screen_text(s, bx, by + row, gw, num, dg ? dg_fg : line_bg != t->bg ? t->text : t->gutter, line_bg, 0);
            if (folded)
                screen_put(s, bx + gw - 1, by + row, CH_RIGHT, t->text, line_bg, 0);
        }
        const char *text;
        size_t len = get_line(d, li, &text);
        size_t ls = buf_line_start(&d->buf, li), le = ls + len;
        const uint8_t *roles = NULL, *marks = NULL;
        bool eol_sel = false;
        if (ensure_line_scratch(len + 1)) {
            if (d->lang) {
                st = syntax_line(d->lang, text, (int)len, st, A.roles);
                roles = A.roles;
            }
            memset(A.marks, 0, len + 1);
            for (int k = 0; k < tab->ncurs; k++) {
                Cur *c = &tab->curs[k];
                size_t a = cur_min(c), b = cur_max(c);
                if (a == b || b <= ls || a > le)
                    continue;
                for (size_t i = (a > ls ? a : ls); i < (b < le ? b : le); i++)
                    A.marks[i - ls] |= MARK_SEL;
                if (b > le)
                    eol_sel = true;
            }
            if (show_matches)
                mark_matches(text, len, A.marks);
            if (br_a >= ls && br_a < le)
                A.marks[br_a - ls] |= MARK_BRACKET;
            if (br_b >= ls && br_b < le)
                A.marks[br_b - ls] |= MARK_BRACKET;
            marks = A.marks;
        }
        draw_line(s, bx + gw, by + row, tw, tab->left, text, len, roles, marks, eol_sel, line_bg);
        if (folded) {
            int at = col_of(d, le) - tab->left + 1;
            if (at >= 0 && at < tw)
                screen_text(s, p->text_x + at, by + row, tw - at, FOLD_MARK, t->comment, line_bg, 0);
        }
        if (dg) { /* the message after the code, or at least a mark at the right edge */
            int at = clampi(col_of(d, le) - tab->left + 2 + (folded ? (int)sizeof FOLD_MARK : 0), 0, tw - 1);
            screen_text(s, p->text_x + at, by + row, 1, "\xE2\x97\x84", dg_fg, line_bg, 0); /* ◄ */
            screen_text(s, p->text_x + at + 2, by + row, tw - at - 2, dg->msg, dg_fg, line_bg, 0);
        }

        /* extra cursors on this line */
        if (focused && tab->ncurs > 1)
            for (int k = 0; k < tab->ncurs; k++) {
                Cur *c = &tab->curs[k];
                if (c->primary || c->head < ls || c->head > le)
                    continue;
                int sx = col_of(d, c->head) - tab->left;
                if (sx >= 0 && sx < tw) {
                    Cell *cell = &s->cells[(by + row) * s->cols + p->text_x + sx];
                    cell->attr |= ATTR_CURSOR;
                }
            }
    }

    /* bottom border: modified marker + line:col on the left, file info on the right */
    char info[300], pos[64];
    snprintf(pos, sizeof pos, t->windowed ? "Ln %zu, Col %d" : "%zu:%d", cline + 1, ccol + 1);
    const char *cmdline = focused ? vim_cmdline() : NULL;
    if (cmdline) /* vim's : / ? line takes the left of the border */
        snprintf(info, sizeof info, " %s ", cmdline);
    else if (tab->ncurs > 1)
        snprintf(info, sizeof info, " %s%s  %d cursors ", d->modified ? "* " : "", pos, tab->ncurs);
    else
        snprintf(info, sizeof info, " %s%s ", d->modified ? "* " : "", pos);
    int ilen = screen_text(s, r.x + 2, r.y + r.h - 1, r.w - 4, info, t->info, bar.status_bg, 0);
    ui_status_box(s, r.x + 2, r.y + r.h - 1, ilen, t);
    char kind[112], mode[64] = "";
    if (focused && vim_enabled()) {
        vim_label(mode, sizeof mode - 2);
        strcat(mode, "  ");
    }
    if (focused && A.note[0])
        snprintf(kind, sizeof kind, " %s ", A.note);
    else
        snprintf(kind, sizeof kind, " %s%s%s%s  %s ", mode, focused && A.overwrite ? "Ovr  " : "",
                 d->is_new ? "New  " : "", syntax_lang_name(d->lang), d->crlf ? "CRLF" : "LF");
    int klen = text_width(kind);
    int kx = r.x + r.w - 2 - klen;
    bool kind_fits = kx > r.x + 2 + ilen;
    if (kind_fits) {
        screen_text(s, kx, r.y + r.h - 1, klen, kind, t->info, bar.status_bg, 0);
        ui_status_box(s, kx, r.y + r.h - 1, klen, t);
    }
    /* the cursor line's error between them: it may not fit next to the code */
    const Diag *here = focused && !cmdline ? marks_diag(tab->doc, cline) : NULL;
    int room = (kind_fits ? kx : r.x + r.w - 2) - (r.x + 2 + ilen) - 3;
    if (here && room > 8) {
        int w = screen_text(s, r.x + 3 + ilen, r.y + r.h - 1, room, here->msg,
                            here->kind == LOC_ERROR ? t->error : t->warning, bar.status_bg, 0);
        screen_put(s, r.x + 2 + ilen, r.y + r.h - 1, ' ', t->info, bar.status_bg, 0);
        screen_put(s, r.x + 3 + ilen + w, r.y + r.h - 1, ' ', t->info, bar.status_bg, 0);
    }
    ui_edges(s, r, UI_PANE, t);
    if (focused)
        ui_vscroll(s, r.x + r.w - 1, by, bh, (int)folds_rows(folds, 0, tab->top), bh,
                   (int)folds_rows(folds, 0, nlines), t);

    if (focused && cmdline) { /* the cursor is on the : line */
        s->cursor_visible = true;
        s->cursor_block = false;
        s->cursor_x = clampi(r.x + 3 + text_width(cmdline), r.x, r.x + r.w - 2);
        s->cursor_y = r.y + r.h - 1;
    } else if (focused) {
        int sx = ccol - tab->left, sy = (int)folds_rows(folds, tab->top, cline);
        if (cline >= tab->top && sy < bh && sx >= 0 && sx < tw) {
            /* blink while the window has focus; steady when it doesn't */
            uint64_t since = plat_ticks_ms() - A.blink_epoch;
            s->cursor_visible = !A.blink || !A.win_focused || (since / BLINK_MS) % 2 == 0;
            s->cursor_block = A.overwrite || vim_block();
            s->cursor_x = p->text_x + sx;
            s->cursor_y = by + sy;
        }
    }

    if (A.find.open && A.find.pane == pi)
        draw_find_box(s, p, d, tab, focused);

    /* the parameter hint goes above the cursor line, or below it when the line
     * is at the top or the completion list opens above */
    bool ac = focused && AC.open && AC.pane == pi;
    int cy = by + (int)folds_rows(folds, tab->top, cline), skip = 0;
    const CSig *sg = focused && !(A.find.open && A.find.focused) && cline >= tab->top && cy < by + bh
                   ? sig_current(tab) : NULL;
    if (focused)
        SG.shown = sg != NULL;
    if (sg) {
        bool below = cy - 1 < by || (ac && ac_above(p, cy));
        int row = below ? cy + 1 : cy - 1;
        if (row >= by && row < by + bh) {
            draw_signature(s, p, tab, sg, row);
            skip = below ? 1 : 0;
        } else if (focused)
            SG.shown = false;
    }
    if (ac)
        draw_autocomplete(s, p, tab, skip);
}

static void draw_dialog(Screen *s);
static void draw_msgbox(Screen *s);

void app_draw(Screen *s)
{
    const Theme *t = A.theme;
    screen_fill(s, 0, 0, s->cols, s->rows, ' ', t->text, t->bg);
    s->cursor_visible = false;
    s->cursor_bar = t->windowed;
    s->edge_light = t->light;
    s->edge_shadow = t->shadow;
    s->edge_dark = t->dark;
    s->edge_gap = t->desktop;
    A.cols = s->cols;
    A.rows = s->rows;

    int x = 0;
    int sw = A.side_w ? A.side_w : clampi(s->cols / 5, SIDEBAR_MIN_W, SIDEBAR_MAX_W);
    sw = clampi(sw, SIDEBAR_MIN_W, s->cols - 2 * MIN_PANE_COLS);
    bool side = A.sidebar && s->cols >= sw + 2 * MIN_PANE_COLS;
    if (side) {
        A.side_rect = (Rect){ 0, 0, sw, s->rows };
        x = sw;
        draw_sidebar(s);
    } else {
        A.side_rect = (Rect){ 0, 0, 0, 0 };
        if (A.focus < 0)
            A.focus = A.last_pane;
    }

    Rect area = { x, 0, s->cols - x, s->rows };
    O.rect = (Rect){ 0, 0, 0, 0 };
    if (O.open && s->rows >= MIN_PANE_ROWS + 3) {
        int oh = O.h ? O.h : clampi(s->rows * 3 / 10, 6, 14);
        oh = clampi(oh, 3, s->rows - MIN_PANE_ROWS);
        O.rect = (Rect){ x, s->rows - oh, area.w, oh };
        area.h -= oh;
    } else if (O.focused) {
        O.focused = false; /* no room for the panel */
    }
    A.area = area;
    if (A.split == SPLIT_SIDE) {
        int w0 = clampi((int)((float)area.w * A.split_frac + 0.5f), MIN_PANE_COLS,
                        area.w - MIN_PANE_COLS);
        A.panes[0].rect = (Rect){ area.x, area.y, w0, area.h };
        A.panes[1].rect = (Rect){ area.x + w0, area.y, area.w - w0, area.h };
    } else if (A.split == SPLIT_STACK) {
        int h0 = clampi((int)((float)area.h * A.split_frac + 0.5f), MIN_PANE_ROWS,
                        area.h - MIN_PANE_ROWS);
        A.panes[0].rect = (Rect){ area.x, area.y, area.w, h0 };
        A.panes[1].rect = (Rect){ area.x, area.y + h0, area.w, area.h - h0 };
    } else {
        A.panes[0].rect = area;
    }

    for (int i = 0; i < pane_count(); i++)
        draw_pane(s, i, A.focus == i && !O.focused);
    if (O.rect.h > 0)
        draw_output(s);
    draw_dialog(s);
    draw_msgbox(s);
}

/* ---- workbench commands ------------------------------------------------------------------ */

static void focus_pane(int i)
{
    if (i >= 0 && i < pane_count()) {
        A.focus = i;
        A.last_pane = i;
        O.focused = false;
    }
}

static void cycle_split(void)
{
    if (A.split == SPLIT_NONE) {
        Pane *p0 = &A.panes[0], *p1 = &A.panes[1];
        memset(p1, 0, sizeof *p1);
        if (p0->ntabs > 0 && tab_clone(&p1->tabs[0], &p0->tabs[p0->active]))
            p1->ntabs = 1;
        A.split = SPLIT_SIDE;
        focus_pane(1);
    } else if (A.split == SPLIT_SIDE) {
        A.split = SPLIT_STACK;
    } else {
        /* merge pane 2's tabs into pane 1 */
        Pane *p0 = &A.panes[0], *p1 = &A.panes[1];
        int keep = p0->active;
        for (int i = 0; i < p1->ntabs; i++) {
            bool shown = false;
            for (int k = 0; k < p0->ntabs; k++)
                shown |= p0->tabs[k].doc == p1->tabs[i].doc;
            if (!shown && p0->ntabs < MAX_TABS)
                p0->tabs[p0->ntabs++] = p1->tabs[i]; /* moves the cursor array too */
            else
                tab_free(&p1->tabs[i]);
        }
        p0->active = keep;
        p1->ntabs = 0;
        A.split = SPLIT_NONE;
        if (A.find.open && A.find.pane == 1)
            A.find.open = false;
        if (A.focus > 0)
            focus_pane(0);
    }
}

static void explorer_activate(void)
{
    ExpRow e = explorer_row(A.side_sel);
    if (!e.path)
        return;
    if (e.is_dir) {
        explorer_set_expanded(A.side_sel, !e.expanded);
        return;
    }
    int doc = open_doc(e.path);
    if (doc < 0)
        return;
    if (A.last_pane >= pane_count())
        A.last_pane = 0;
    open_in_pane(A.last_pane, doc);
    focus_pane(A.last_pane);
}

static void close_focused_tab(void)
{
    Pane *p = focused_pane();
    if (p && p->ntabs > 0)
        close_tab(A.focus, p->active);
}

/* Alt+Shift+arrows: move the border next to the focused panel. */
static void resize_key(int key)
{
    int d = (key == KEY_LEFT || key == KEY_UP) ? -1 : 1;
    if (O.focused && O.rect.h > 0 && (key == KEY_UP || key == KEY_DOWN)) {
        O.h = clampi(O.rect.h - d, 3, A.rows - MIN_PANE_ROWS); /* Up grows the panel */
        return;
    }
    if (key == KEY_LEFT || key == KEY_RIGHT) {
        if (A.split == SPLIT_SIDE && A.focus >= 0 && A.area.w > 0) {
            int w0 = clampi(A.panes[0].rect.w + d, MIN_PANE_COLS, A.area.w - MIN_PANE_COLS);
            A.split_frac = (float)w0 / (float)A.area.w;
        } else if (A.side_rect.w > 0) {
            A.side_w = clampi(A.side_rect.w + d, SIDEBAR_MIN_W, A.cols - 2 * MIN_PANE_COLS);
        }
    } else if (A.split == SPLIT_STACK && A.area.h > 0) {
        int h0 = clampi(A.panes[0].rect.h + d, MIN_PANE_ROWS, A.area.h - MIN_PANE_ROWS);
        A.split_frac = (float)h0 / (float)A.area.h;
    }
}

/* Asks about unsaved documents before they go away (question: what to do).
 * Returns true if it may go ahead. */
static bool confirm_unsaved(const char *question)
{
    char names[1024] = "";
    int count = 0;
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] && A.docs[i]->modified) {
            count++;
            if (strlen(names) + strlen(A.docs[i]->name) + 8 < sizeof names) {
                strcat(names, "\n    ");
                strcat(names, A.docs[i]->name);
            }
        }
    if (count == 0)
        return true;

    char msg[1200];
    snprintf(msg, sizeof msg, "%d file%s with unsaved changes:\n%s\n\n%s",
             count, count == 1 ? " has" : "s have", names, question);
    const char *buttons[] = { "Save All", "Don't Save", "Cancel" };
    int r = ask("Unsaved changes", msg, buttons, 3);
    if (r == 1)
        return true;
    if (r != 0)
        return false;
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] && A.docs[i]->modified && !save_doc(A.docs[i]))
            return false;
    return true;
}

static bool confirm_quit(void)
{
    return confirm_unsaved("Save before closing?");
}

/* ---- keyboard --------------------------------------------------------------------------- */

static void toggle_explorer_focus(void)
{
    if (A.focus < 0) {
        focus_pane(A.last_pane);
    } else {
        A.sidebar = true;
        A.focus = -1;
        A.side_follow = true;
        O.focused = false;
    }
}

/* ---- dialogs: command palette, quick open, prompts ------------------------------------ */

enum { DLG_NONE, DLG_PALETTE, DLG_QUICKOPEN, DLG_GOTO, DLG_SAVEAS, DLG_NEWFILE, DLG_NEWFOLDER, DLG_RENAME,
       DLG_BUILDCMD, DLG_RUNCMD, DLG_RECENT, DLG_FOLDER, DLG_FINDFILES, DLG_SYMBOL,
       DLG_REPLACEFILES, DLG_REPLACEWITH, DLG_RENAMESYM };

#define DLG_ROWS      14
#define DLG_TEXT      1024
#define QUICKOPEN_MAX 50000

typedef struct {
    const char *name;
    const char *keys;
    void (*run)(void);
} Command;

typedef struct {
    char *detail;               /* the declaration */
    size_t off;                 /* where its name is in the file */
} Symbol;

static struct {
    int kind;
    const char *title;
    char text[DLG_TEXT];
    bool fresh;         /* the text is selected: typing replaces it */
    int len;
    char hint[256];
    char *target;               /* folder for New File/Folder, path for Rename */
    char **files;               /* quick open: paths relative to the root */
    int nfiles, files_cap;
    Symbol *syms;               /* go to symbol: one per entry of files, which has the names */
    int *shown, nshown;         /* filtered list: indexes into commands or files */
    int sel, top;
    int list_x, list_y, list_w, list_rows; /* for mouse clicks */
} D;

static char *path_join(const char *dir, const char *name)
{
    size_t dn = strlen(dir), nn = strlen(name);
    bool sep = dn > 0 && (dir[dn - 1] == '/' || dir[dn - 1] == '\\');
    char *p = malloc(dn + nn + 2);
    if (!p)
        return NULL;
    memcpy(p, dir, dn);
    if (!sep && dn > 0)
        p[dn++] = '/';
    memcpy(p + dn, name, nn + 1);
    return p;
}

/* Folder part of a path (malloc'd); "." when there is none. */
static char *path_dir(const char *path)
{
    const char *cut = NULL;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\')
            cut = p;
    if (!cut)
        return dup_str(".");
    size_t n = (size_t)(cut - path);
    if (n == 0 || (n == 2 && path[1] == ':'))
        n++; /* keep "/" and "C:\" */
    char *d = malloc(n + 1);
    if (d) {
        memcpy(d, path, n);
        d[n] = '\0';
    }
    return d;
}

static bool path_is_absolute(const char *p)
{
    return p[0] == '/' || p[0] == '\\' || (isalpha((unsigned char)p[0]) && p[1] == ':');
}

/* The path relative to the explorer root, for display ("src/app.c"). */
static const char *rel_to_root(const char *path)
{
    size_t n = strlen(A.root);
    if (strncmp(path, A.root, n) == 0 && (path[n] == '/' || path[n] == '\\'))
        return path + n + 1;
    return path;
}

static void dlg_free_files(void)
{
    for (int i = 0; i < D.nfiles; i++) {
        free(D.files[i]);
        if (D.syms)
            free(D.syms[i].detail);
    }
    free(D.files);
    free(D.syms);
    D.files = NULL;
    D.syms = NULL;
    D.nfiles = D.files_cap = 0;
}

static void dlg_close(void)
{
    dlg_free_files();
    free(D.shown);
    free(D.target);
    memset(&D, 0, sizeof D);
}

static void collect_files(const char *dir, const char *rel, int depth)
{
    if (depth > 16 || D.nfiles >= QUICKOPEN_MAX)
        return;
    DirEntry *e;
    int n = plat_list_dir(dir, &e);
    if (n <= 0)
        return;
    for (int i = 0; i < n && D.nfiles < QUICKOPEN_MAX; i++) {
        const char *name = e[i].name;
        if (name[0] == '.')
            continue; /* .git and other hidden things */
        if (e[i].is_dir && (strcmp(name, "build") == 0 || strcmp(name, "node_modules") == 0))
            continue;
        char *full = path_join(dir, name);
        char *r = rel ? path_join(rel, name) : dup_str(name);
        if (full && r && e[i].is_dir) {
            collect_files(full, r, depth + 1);
        } else if (full && r) {
            if (D.nfiles == D.files_cap) {
                int cap = D.files_cap ? D.files_cap * 2 : 256;
                char **f = realloc(D.files, (size_t)cap * sizeof *f);
                if (f) {
                    D.files = f;
                    D.files_cap = cap;
                }
            }
            if (D.nfiles < D.files_cap) {
                D.files[D.nfiles++] = r;
                r = NULL;
            }
        }
        free(full);
        free(r);
    }
    plat_free_dir(e, n);
}

/* Quick open's order before anything is typed: recently opened files first. */
static int recent_rank_rel(const char *rel)
{
    for (int i = 0; i < R.nfiles; i++) {
        const char *r = rel_to_root(R.files[i]);
        if (r != R.files[i] && strcmp(r, rel) == 0)
            return i;
    }
    return RECENT_MAX;
}

/* The list of Open Recent File / Open Folder: full paths that still exist. */
static void collect_recent(bool folders)
{
    char **list = folders ? R.dirs : R.files;
    int n = folders ? R.ndirs : R.nfiles;
    D.files = calloc((size_t)(n ? n : 1), sizeof *D.files);
    if (!D.files)
        return;
    D.files_cap = n;
    for (int i = 0; i < n; i++) {
        if (folders ? (strcmp(list[i], A.root) == 0 || !plat_is_dir(list[i])) : !plat_path_exists(list[i]))
            continue;
        if ((D.files[D.nfiles] = dup_str(list[i])) != NULL)
            D.nfiles++;
    }
}

/* Fuzzy match: the query's letters in order, case-insensitive; spaces ignored.
 * Lower is better, always positive; -1 = no match. Matches at word starts and close together win. */
static int fuzzy_score(const char *s, const char *q)
{
    int score = 3 * DLG_TEXT, last = -1; /* the bonuses below never take it under 0 */
    size_t i = 0;
    for (const char *p = q; *p; p++) {
        if (*p == ' ')
            continue;
        int c = tolower((unsigned char)*p);
        while (s[i] && tolower((unsigned char)s[i]) != c)
            i++;
        if (!s[i])
            return -1;
        bool word_start = i == 0 || strchr(" /\\_-.:", s[i - 1]) ||
                          (isupper((unsigned char)s[i]) && islower((unsigned char)s[i - 1]));
        score += 2 * (last < 0 ? (int)i : (int)i - last - 1);
        if (word_start)
            score -= 3;
        last = (int)i++;
    }
    return score + (int)(strlen(s) / 8);
}

static const Command *commands(int *n);
static void out_set_command(bool run, const char *cmd);

typedef struct {
    int idx, score;
} Ranked;

static int cmp_ranked(const void *a, const void *b)
{
    const Ranked *x = a, *y = b;
    return x->score != y->score ? x->score - y->score : x->idx - y->idx;
}

static void dlg_filter(void)
{
    int ncmd;
    const Command *cmd = commands(&ncmd);
    int total = D.kind == DLG_PALETTE ? ncmd : D.nfiles;
    Ranked *r = malloc((size_t)(total ? total : 1) * sizeof *r);
    int *shown = realloc(D.shown, (size_t)(total ? total : 1) * sizeof *shown);
    if (!r || !shown) {
        free(r);
        if (shown)
            D.shown = shown;
        D.nshown = 0;
        return;
    }
    D.shown = shown;
    int n = 0;
    for (int i = 0; i < total; i++) {
        int sc;
        if (D.kind == DLG_PALETTE) {
            sc = fuzzy_score(cmd[i].name, D.text);
        } else {
            const char *f = D.files[i], *base = f;
            for (const char *p = f; *p; p++)
                if (*p == '/')
                    base = p + 1;
            sc = fuzzy_score(base, D.text); /* the file name counts most */
            if (sc < 0) {
                sc = fuzzy_score(f, D.text);
                if (sc >= 0)
                    sc += 100;
            }
        }
        if (sc >= 0 && D.len == 0)
            sc = D.kind == DLG_QUICKOPEN ? recent_rank_rel(D.files[i]) : 0; /* recent files first */
        if (sc >= 0)
            r[n++] = (Ranked){ i, sc };
    }
    qsort(r, (size_t)n, sizeof *r, cmp_ranked);
    for (int i = 0; i < n; i++)
        D.shown[i] = r[i].idx;
    D.nshown = n;
    D.sel = 0;
    D.top = 0;
    free(r);
}

static bool dlg_has_list(void)
{
    return D.kind == DLG_PALETTE || D.kind == DLG_QUICKOPEN || D.kind == DLG_RECENT || D.kind == DLG_FOLDER ||
           D.kind == DLG_SYMBOL;
}

static void dlg_open(int kind, const char *title, const char *text, const char *hint)
{
    dlg_close();
    ac_close();
    D.kind = kind;
    D.title = title;
    snprintf(D.text, sizeof D.text, "%s", text ? text : "");
    D.len = (int)strlen(D.text);
    D.fresh = D.len > 0 && (kind == DLG_FINDFILES || kind == DLG_REPLACEFILES || kind == DLG_RENAMESYM);
    snprintf(D.hint, sizeof D.hint, "%s", hint ? hint : "");
    if (kind == DLG_QUICKOPEN)
        collect_files(A.root, NULL, 0);
    else if (kind == DLG_RECENT || kind == DLG_FOLDER)
        collect_recent(kind == DLG_FOLDER);
    if (dlg_has_list())
        dlg_filter();
}

static void dlg_type(const char *s)
{
    if (D.fresh)
        D.len = 0;
    D.fresh = false;
    for (size_t i = 0; s[i] && D.len < DLG_TEXT - 1; i++)
        if (s[i] != '\n' && s[i] != '\r' && s[i] != '\t')
            D.text[D.len++] = s[i];
    D.text[D.len] = '\0';
    if (dlg_has_list())
        dlg_filter();
}

/* The folder new files go to: the explorer's selection, else the folder of
 * the current file, else the root. */
static char *target_folder(void)
{
    if (A.focus < 0) {
        ExpRow e = explorer_row(A.side_sel);
        if (e.path)
            return e.is_dir ? dup_str(e.path) : path_dir(e.path);
    }
    Tab *t = focused_tab();
    if (t)
        return path_dir(tab_doc(t)->path);
    return dup_str(A.root);
}

/* Shows path in the explorer: opens its folder, selects it. */
static void explorer_reveal(const char *path)
{
    files_changed();
    char *dir = path_dir(path);
    int row = dir ? explorer_find(dir) : -1;
    if (row >= 0 && !explorer_row(row).expanded)
        explorer_set_expanded(row, true);
    free(dir);
    row = explorer_find(path);
    if (row >= 0) {
        A.side_sel = row;
        A.side_follow = true;
    }
}

static void open_path_in_pane(const char *path)
{
    int doc = open_doc(path);
    if (doc < 0)
        return;
    int pane = A.focus >= 0 ? A.focus : clampi(A.last_pane, 0, pane_count() - 1);
    open_in_pane(pane, doc);
    focus_pane(pane);
}

/* ---- jumps: where go to definition, F8 and Go to Line came from (Alt+Left / Alt+Right) ---- */

#define NAV_MAX 64

typedef struct {
    char *path;
    size_t pos;
} NavPos;

static struct {
    NavPos back[NAV_MAX], fwd[NAV_MAX];
    int nback, nfwd;
} NV;

/* The tab the cursor is in, or the one a jump would land next to. */
static Tab *current_tab(void)
{
    Tab *t = focused_tab();
    if (!t) {
        Pane *p = &A.panes[clampi(A.last_pane, 0, pane_count() - 1)];
        t = p->ntabs ? &p->tabs[p->active] : NULL;
    }
    return t;
}

/* Takes ownership of path. */
static void nav_push(NavPos *stack, int *n, char *path, size_t pos)
{
    if (!path)
        return;
    if (*n > 0 && strcmp(stack[*n - 1].path, path) == 0 && stack[*n - 1].pos == pos) {
        free(path);
        return;
    }
    if (*n == NAV_MAX) {
        free(stack[0].path);
        memmove(stack, stack + 1, (NAV_MAX - 1) * sizeof *stack);
        (*n)--;
    }
    stack[(*n)++] = (NavPos){ path, pos };
}

static void nav_clear(NavPos *stack, int *n)
{
    for (int i = 0; i < *n; i++)
        free(stack[i].path);
    *n = 0;
}

/* Before a jump: remember where the cursor is. */
static void nav_record(void)
{
    Tab *t = current_tab();
    if (!t)
        return;
    nav_push(NV.back, &NV.nback, dup_str(tab_doc(t)->path), primary(t)->head);
    nav_clear(NV.fwd, &NV.nfwd);
}

/* Opens path in the current pane and puts the cursor at pos (line li when
 * pos is SIZE_MAX, at byte column col); the line goes to the middle of the
 * view unless it is already visible. */
static Tab *show_at(const char *path, size_t pos, size_t li, size_t col)
{
    int doc = open_doc(path);
    if (doc < 0)
        return NULL;
    int pane = clampi(A.focus >= 0 ? A.focus : A.last_pane, 0, pane_count() - 1);
    open_in_pane(pane, doc);
    focus_pane(pane);
    Pane *p = &A.panes[pane];
    if (!p->ntabs)
        return NULL;
    Tab *t = &p->tabs[p->active];
    Doc *d = tab_doc(t);
    size_t len = buf_len(&d->buf);
    if (pos == SIZE_MAX) {
        size_t nl = buf_line_count(&d->buf);
        li = li >= nl ? nl - 1 : li;
        const char *text;
        size_t n = get_line(d, li, &text);
        pos = buf_line_start(&d->buf, li) + (col < n ? col : n);
    }
    pos = pos > len ? len : pos;
    while (pos > 0 && pos < len && ((unsigned char)buf_at(&d->buf, pos) & 0xC0) == 0x80)
        pos--;
    set_single(t, pos, pos);
    li = buf_line_of(&d->buf, pos);
    int h = p->body_h > 0 ? p->body_h : 20;
    folds_reveal(&t->folds, li);
    if (li < t->top || folds_rows(&t->folds, t->top, li) >= (size_t)h)
        t->top = folds_move(&t->folds, li, -(h / 2), buf_line_count(&d->buf));
    return t;
}

/* Alt+Left / Alt+Right */
static void nav_go(bool forward)
{
    NavPos *from = forward ? NV.fwd : NV.back, *to = forward ? NV.back : NV.fwd;
    int *nfrom = forward ? &NV.nfwd : &NV.nback, *nto = forward ? &NV.nback : &NV.nfwd;
    while (*nfrom > 0) {
        NavPos np = from[--*nfrom];
        if (find_doc(np.path) < 0 && !plat_path_exists(np.path)) { /* gone: skip it */
            free(np.path);
            continue;
        }
        Tab *t = current_tab();
        if (t)
            nav_push(to, nto, dup_str(tab_doc(t)->path), primary(t)->head);
        show_at(np.path, np.pos, 0, 0);
        free(np.path);
        return;
    }
    snprintf(A.note, sizeof A.note, forward ? "Nothing to go forward to" : "Nothing to go back to");
}

/* After a rename: documents inside `from` follow it to `to`. */
static void docs_renamed(const char *from, const char *to)
{
    size_t n = strlen(from);
    for (int i = 0; i < MAX_DOCS; i++) {
        Doc *d = A.docs[i];
        if (!d || strncmp(d->path, from, n) != 0 || (d->path[n] && d->path[n] != '/' && d->path[n] != '\\'))
            continue;
        char *np = malloc(strlen(to) + strlen(d->path + n) + 1);
        if (np) {
            strcpy(np, to);
            strcat(np, d->path + n);
            doc_set_path(d, np);
            free(np);
            marks_opened(i);
        }
    }
}

/* ---- crash recovery: unsaved changes are copied to swap files ------------------------ *
 *
 * A couple of seconds after you stop typing, every file with unsaved changes is
 * copied to <config dir>/swap/<pid>-<hash>.swp. Saving, closing or quitting
 * normally removes the copy. Copies left by a cedit that is no longer running
 * (a crash, a power cut) are offered back at the next start. */

#define SWAP_DELAY_MS     2000        /* after the last change */
#define SWAP_MAX_DELAY_MS 10000       /* at the latest, while typing nonstop */
#define SWAP_MAX_SIZE     (64u << 20) /* bigger files are not copied */
#define SWAP_MAGIC        "cedit swap 1\n"

static struct {
    unsigned ver[MAX_DOCS];     /* bumped by every change */
    unsigned written[MAX_DOCS]; /* the version in the swap file */
    bool has[MAX_DOCS];         /* a swap file exists */
    uint64_t due, first;        /* when to write; when the oldest unwritten change happened */
} SW;

static void swap_changed(Doc *d)
{
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] == d) {
            SW.ver[i]++;
            break;
        }
    uint64_t now = plat_ticks_ms();
    if (!SW.due)
        SW.first = now;
    SW.due = now + SWAP_DELAY_MS;
    if (SW.due > SW.first + SWAP_MAX_DELAY_MS)
        SW.due = SW.first + SWAP_MAX_DELAY_MS;
}

static char *swap_dir(void)
{
    char *dir = plat_config_dir();
    char *p = dir ? path_join(dir, "swap") : NULL;
    free(dir);
    return p;
}

static char *swap_path(int i)
{
    uint64_t h = 1469598103934665603ull; /* FNV-1a of the file's path */
    for (const char *p = A.docs[i]->path; *p; p++)
        h = (h ^ (unsigned char)*p) * 1099511628211ull;
    char name[64];
    snprintf(name, sizeof name, "%ld-%016llx.swp", proc_self_pid(), (unsigned long long)h);
    char *dir = swap_dir(), *p = dir ? path_join(dir, name) : NULL;
    free(dir);
    return p;
}

/* Removes doc i's swap file (it was saved, closed, or its changes undone). */
static void swap_forget(int i)
{
    if (i < 0 || i >= MAX_DOCS)
        return;
    if (SW.has[i] && A.docs[i]) {
        char *p = swap_path(i);
        if (p)
            plat_remove(p);
        free(p);
    }
    SW.has[i] = false;
    SW.ver[i] = SW.written[i] = 0;
}

static void swap_write(int i)
{
    Doc *d = A.docs[i];
    size_t len = buf_len(&d->buf);
    if (len > SWAP_MAX_SIZE)
        return;
    char *dir = swap_dir(), *path = swap_path(i), *text = doc_text(d, 0, len);
    size_t hl = strlen(SWAP_MAGIC) + strlen(d->path) + 1;
    char *data = text ? malloc(hl + len) : NULL, err[256];
    if (dir && path && data) {
        if (!plat_is_dir(dir))
            plat_make_dir(dir);
        sprintf(data, "%s%s\n", SWAP_MAGIC, d->path);
        memcpy(data + hl, text, len);
        if (plat_write_file_atomic(path, data, hl + len, err, sizeof err)) {
            SW.has[i] = true;
            SW.written[i] = SW.ver[i];
        }
    }
    free(data);
    free(text);
    free(path);
    free(dir);
}

/* From app_poll: writes the swap files that are due. */
static void swap_tick(void)
{
    if (!SW.due || plat_ticks_ms() < SW.due)
        return;
    SW.due = 0;
    for (int i = 0; i < MAX_DOCS; i++) {
        if (!A.docs[i])
            continue;
        if (!A.docs[i]->modified)
            swap_forget(i); /* saved, or undone back to the saved text */
        else if (SW.ver[i] != SW.written[i] || !SW.has[i])
            swap_write(i);
    }
}

/* At startup: swap files of a cedit that isn't running any more. */
static void swap_recover(void)
{
    char *dir = swap_dir();
    DirEntry *e = NULL;
    int n = dir ? plat_list_dir(dir, &e) : -1;
    if (n <= 0) {
        free(dir);
        return;
    }
    char **found = calloc((size_t)n, sizeof *found);
    int nf = 0;
    char names[1024] = "";
    for (int i = 0; i < n && found; i++) {
        long pid = atol(e[i].name);
        size_t nl = strlen(e[i].name);
        if (e[i].is_dir || nl < 4 || strcmp(e[i].name + nl - 4, ".swp") != 0 || pid == proc_self_pid() ||
            proc_pid_alive(pid))
            continue; /* not a swap file, or another cedit is still using it */
        char *p = path_join(dir, e[i].name), *text = NULL;
        size_t len;
        if (p && plat_read_file(p, &text, &len) == FILE_OK && strncmp(text, SWAP_MAGIC, strlen(SWAP_MAGIC)) == 0) {
            const char *file = text + strlen(SWAP_MAGIC), *eol = strchr(file, '\n');
            if (eol && strlen(names) + (size_t)(eol - file) + 8 < sizeof names) {
                char shown[1024];
                snprintf(shown, sizeof shown, "%.*s", (int)(eol - file), file);
                strcat(names, "\n    ");
                strcat(names, rel_to_root(shown));
            }
            found[nf++] = p;
            p = NULL;
        }
        free(text);
        free(p);
    }
    plat_free_dir(e, n);
    free(dir);
    if (nf == 0) {
        free(found);
        return;
    }

    char msg[1300];
    snprintf(msg, sizeof msg,
             "cedit was closed without saving. Your unsaved changes to %d file%s were kept:\n%s\n\n"
             "Recover them? (They open unsaved; Undo shows the file as it is on disk.)",
             nf, nf == 1 ? "" : "s", names);
    const char *b[] = { "Recover", "Discard", "Later" };
    int r = ask("Recover unsaved changes", msg, b, 3);
    for (int k = 0; k < nf; k++) {
        if (r == 0) {
            char *text = NULL;
            size_t len;
            if (plat_read_file(found[k], &text, &len) == FILE_OK) {
                char *file = text + strlen(SWAP_MAGIC), *eol = strchr(file, '\n');
                if (eol) {
                    *eol = '\0';
                    const char *body = eol + 1;
                    size_t blen = len - (size_t)(body - text);
                    int doc = open_doc(file);
                    if (doc >= 0) {
                        int pane = clampi(A.last_pane, 0, pane_count() - 1);
                        open_in_pane(pane, doc);
                        Doc *d = A.docs[doc];
                        doc_begin(d, EDIT_OTHER, NULL, 0, plat_ticks_ms());
                        doc_replace(d, 0, buf_len(&d->buf), body, blen);
                        doc_end(d, NULL, 0);
                        Pane *p = &A.panes[pane];
                        set_single(&p->tabs[p->active], 0, 0);
                    }
                }
            }
            free(text);
        }
        if (r != 2)
            plat_remove(found[k]);
        free(found[k]);
    }
    free(found);
}

/* ---- recent files and folders, sessions, opening another folder ---------------------- */

static void recent_push(char **list, int *n, const char *path)
{
    int at = -1;
    for (int i = 0; i < *n && at < 0; i++)
        if (strcmp(list[i], path) == 0)
            at = i;
    char *p;
    if (at >= 0) {
        p = list[at];
        memmove(list + 1, list, (size_t)at * sizeof *list);
    } else {
        p = dup_str(path);
        if (!p)
            return;
        if (*n == RECENT_MAX)
            free(list[--*n]);
        memmove(list + 1, list, (size_t)*n * sizeof *list);
        (*n)++;
    }
    list[0] = p;
}

static void recent_file_opened(const char *path)
{
    if (!is_settings_file(path))
        recent_push(R.files, &R.nfiles, path);
}

static char *config_path(const char *name)
{
    char *dir = plat_config_dir();
    char *p = dir ? path_join(dir, name) : NULL;
    free(dir);
    return p;
}

static void recent_load(const char *name, char **list, int *n)
{
    char *path = config_path(name), *text = NULL;
    size_t len;
    if (path && plat_read_file(path, &text, &len) == FILE_OK)
        for (char *line = strtok(text, "\r\n"); line && *n < RECENT_MAX; line = strtok(NULL, "\r\n"))
            if (*line && (list[*n] = dup_str(line)) != NULL)
                (*n)++;
    free(text);
    free(path);
}

static void recent_save(const char *name, char **list, int n)
{
    size_t len = 0;
    for (int i = 0; i < n; i++)
        len += strlen(list[i]) + 1;
    char *text = malloc(len + 1), *path = config_path(name), err[256];
    if (text && path) {
        size_t at = 0;
        for (int i = 0; i < n; i++) {
            size_t l = strlen(list[i]);
            memcpy(text + at, list[i], l);
            text[at + l] = '\n';
            at += l + 1;
        }
        plat_write_file_atomic(path, text, at, err, sizeof err);
    }
    free(text);
    free(path);
}

static void recent_free(void)
{
    for (int i = 0; i < R.nfiles; i++)
        free(R.files[i]);
    for (int i = 0; i < R.ndirs; i++)
        free(R.dirs[i]);
    memset(&R, 0, sizeof R);
}

/* The session of the explorer folder: the tabs of both panes (with the cursor
 * and scroll position), the split, the focused pane. Kept in projects.ini. */
static void session_save(void)
{
    for (int p = 0; p < MAX_PANES; p++) {
        Pane *pn = &A.panes[p];
        size_t cap = 32, len = 0;
        char *v = NULL;
        int saved = 0, active = 0;
        for (int i = 0; p < pane_count() && i < pn->ntabs; i++) {
            Tab *t = &pn->tabs[i];
            Doc *d = tab_doc(t);
            if (d->is_new && !d->modified)
                continue; /* never saved: nothing to reopen */
            cap += strlen(d->path) + 48;
            char *nv = realloc(v, cap);
            if (!nv)
                break;
            v = nv;
            if (i == pn->active)
                active = saved;
            len += (size_t)sprintf(v + len, "\t%zu\t%zu\t%s", primary(t)->head, t->top, d->path);
            saved++;
        }
        char *value = NULL;
        if (saved) {
            value = malloc(len + 16);
            if (value)
                sprintf(value, "%d%s", active, v);
        }
        settings_project_set(A.root, p ? "pane1" : "pane0", value);
        free(value);
        free(v);
    }
    char num[32];
    snprintf(num, sizeof num, "%d", A.split);
    settings_project_set(A.root, "split", A.split ? num : NULL);
    snprintf(num, sizeof num, "%.3f", (double)A.split_frac);
    settings_project_set(A.root, "split_frac", A.split ? num : NULL);
    snprintf(num, sizeof num, "%d", A.focus > 0 ? A.focus : 0);
    settings_project_set(A.root, "focus", A.focus > 0 ? num : NULL);
}

static void session_restore(void)
{
    for (int p = 0; p < MAX_PANES; p++) {
        char *v = settings_project_get(A.root, p ? "pane1" : "pane0");
        if (!v)
            continue;
        char *s = v, *end;
        long active = strtol(s, &end, 10);
        Pane *pn = &A.panes[p];
        int want = -1;
        for (int k = 0; *end == '\t'; k++) {
            size_t pos = (size_t)strtoull(end + 1, &end, 10);
            if (*end != '\t')
                break;
            size_t top = (size_t)strtoull(end + 1, &end, 10);
            if (*end != '\t')
                break;
            char *path = end + 1;
            end = strchr(path, '\t');
            char save = end ? *end : '\0';
            if (end)
                *end = '\0';
            if (plat_path_exists(path) && !plat_is_dir(path)) {
                int doc = open_doc(path);
                int before = pn->ntabs;
                if (doc >= 0)
                    open_in_pane(p, doc);
                if (pn->ntabs > before) {
                    Tab *t = &pn->tabs[pn->ntabs - 1];
                    Doc *d = tab_doc(t);
                    size_t len = buf_len(&d->buf), nl = buf_line_count(&d->buf);
                    pos = pos > len ? len : pos;
                    set_single(t, pos, pos);
                    t->top = top < nl ? top : nl - 1;
                    if (k == active)
                        want = pn->ntabs - 1;
                }
            }
            if (!end)
                break;
            *end = save;
        }
        pn->active = want >= 0 ? want : 0;
        free(v);
    }
    char *split = settings_project_get(A.root, "split");
    char *frac = settings_project_get(A.root, "split_frac");
    char *focus = settings_project_get(A.root, "focus");
    if (split && A.panes[1].ntabs > 0) {
        A.split = clampi(atoi(split), SPLIT_NONE, SPLIT_STACK);
        if (frac) {
            float f = (float)atof(frac);
            A.split_frac = f > 0.1f && f < 0.9f ? f : 0.5f;
        }
    }
    if (A.split == SPLIT_NONE) /* no second pane after all */
        for (int i = 0; i < A.panes[1].ntabs; i++)
            tab_free(&A.panes[1].tabs[i]);
    if (A.split == SPLIT_NONE)
        A.panes[1].ntabs = 0;
    focus_pane(focus ? clampi(atoi(focus), 0, pane_count() - 1) : 0);
    free(split);
    free(frac);
    free(focus);
}

void app_start(bool restore)
{
    if (restore && A.restore_session)
        session_restore();
    swap_recover();
}

void app_save_session(void)
{
    if (A.restore_session)
        session_save();
    recent_save("recent_files.txt", R.files, R.nfiles);
    recent_save("recent_folders.txt", R.dirs, R.ndirs);
}

/* The explorer folder: absolute, no trailing separator (but "/" and "C:/" stay). */
static char *normalize_root(const char *root)
{
    char *r = plat_full_path(root); /* "." shows as the folder's real name */
    if (!r)
        r = dup_str(root);
    if (!r)
        return NULL;
    size_t rl = strlen(r);
    while (rl > 1 && (r[rl - 1] == '/' || r[rl - 1] == '\\') && !(rl == 3 && r[1] == ':'))
        r[--rl] = '\0';
    return r;
}

static void set_title(void)
{
    char title[256];
    snprintf(title, sizeof title, "cedit - %s", explorer_row(0).name);
    plat_set_title(title);
}

static bool confirm_unsaved(const char *question);

/* File > Open Folder: closes everything (asking about unsaved files), shows
 * the other folder and reopens what was open there last time. */
static void open_folder(const char *path)
{
    char *root = normalize_root(path);
    if (!root)
        return;
    if (!plat_is_dir(root)) {
        char msg[1200];
        snprintf(msg, sizeof msg, "%s is not a folder.", root);
        error_box("Open Folder", msg);
        free(root);
        return;
    }
    if (strcmp(root, A.root) == 0 || !confirm_unsaved("Save them before opening another folder?")) {
        free(root);
        return;
    }
    if (A.restore_session)
        session_save();

    proc_free(O.proc);
    O.proc = NULL;
    out_clear();
    O.open = O.focused = false;
    free(O.build_cmd);
    free(O.run_cmd);
    O.build_cmd = settings_project_get(root, "build");
    O.run_cmd = settings_project_get(root, "run");

    dlg_close();
    ac_close();
    A.find.open = false;
    for (int p = 0; p < MAX_PANES; p++) {
        for (int i = 0; i < A.panes[p].ntabs; i++)
            tab_free(&A.panes[p].tabs[i]);
        A.panes[p].ntabs = A.panes[p].active = 0;
    }
    for (int i = 0; i < MAX_DOCS; i++) {
        swap_forget(i);
        marks_forget(i);
        doc_close(A.docs[i]);
        A.edit_serial++;
        A.docs[i] = NULL;
    }
    A.split = SPLIT_NONE;
    A.split_frac = 0.5f;

    explorer_free();
    free(A.root);
    A.root = root;
    cindex_open(A.root);
    if (!explorer_init(A.root)) {
        error_box("Open Folder", "Could not read the folder.");
    }
    A.side_sel = A.side_top = 0;
    recent_push(R.dirs, &R.ndirs, A.root);
    set_title();
    if (A.restore_session)
        session_restore();
    focus_pane(0);
}

static void dlg_accept(void)
{
    char msg[1400];
    int kind = D.kind;

    if (kind == DLG_PALETTE) {
        int n;
        const Command *cmd = commands(&n);
        int idx = D.nshown ? D.shown[D.sel] : -1;
        dlg_close();
        if (idx >= 0)
            cmd[idx].run();
        return;
    }
    if (kind == DLG_QUICKOPEN) {
        char *path = D.nshown ? path_join(A.root, D.files[D.shown[D.sel]]) : NULL;
        dlg_close();
        if (path)
            open_path_in_pane(path);
        free(path);
        return;
    }
    if (kind == DLG_SYMBOL) {
        Tab *t = focused_tab();
        size_t off = D.nshown ? D.syms[D.shown[D.sel]].off : SIZE_MAX;
        dlg_close();
        if (t && off != SIZE_MAX) {
            nav_record();
            show_at(tab_doc(t)->path, off, 0, 0);
        }
        return;
    }
    if (kind == DLG_RECENT) {
        char *path = D.nshown ? dup_str(D.files[D.shown[D.sel]]) : NULL;
        dlg_close();
        if (path)
            open_path_in_pane(path);
        free(path);
        return;
    }
    if (kind == DLG_FOLDER) { /* a typed folder (full, or next to the current one), else the pick */
        char *typed = NULL;
        if (D.len > 0) {
            char *parent = path_dir(A.root);
            typed = path_is_absolute(D.text) ? dup_str(D.text) : parent ? path_join(parent, D.text) : NULL;
            free(parent);
            if (typed && !plat_is_dir(typed)) {
                free(typed);
                typed = NULL;
            }
        }
        char *path = typed ? typed : D.nshown ? dup_str(D.files[D.shown[D.sel]]) : NULL;
        if (!path && D.len > 0) {
            char nomsg[DLG_TEXT + 64];
            snprintf(nomsg, sizeof nomsg, "There is no folder %s.", D.text);
            dlg_close();
            error_box("Open Folder", nomsg);
            return;
        }
        dlg_close();
        if (path)
            open_folder(path);
        free(path);
        return;
    }
    if (kind == DLG_GOTO) {
        Tab *t = focused_tab();
        long line = 0, col = 1;
        if (t && sscanf(D.text, "%ld:%ld", &line, &col) >= 1 && line >= 1) {
            Doc *d = tab_doc(t);
            size_t nl = buf_line_count(&d->buf);
            size_t li = (size_t)line > nl ? nl - 1 : (size_t)line - 1;
            size_t pos = pos_at_col(d, li, col > 1 ? (int)col - 1 : 0);
            nav_record();
            set_single(t, pos, pos);
            /* put the line in the middle of the view */
            Pane *p = focused_pane();
            folds_reveal(&t->folds, li);
            t->top = folds_move(&t->folds, li, -(p->body_h / 2), nl);
        }
        dlg_close();
        return;
    }

    if (kind == DLG_BUILDCMD || kind == DLG_RUNCMD) {
        out_set_command(kind == DLG_RUNCMD, D.text);
        dlg_close();
        return;
    }
    if (kind == DLG_FINDFILES) {
        char q[DLG_TEXT];
        snprintf(q, sizeof q, "%s", D.text);
        dlg_close();
        find_in_files(q, NULL);
        return;
    }
    if (kind == DLG_REPLACEFILES || kind == DLG_REPLACEWITH || kind == DLG_RENAMESYM) {
        char q[DLG_TEXT];
        snprintf(q, sizeof q, "%s", D.text);
        dlg_close();
        if (kind == DLG_RENAMESYM)
            rename_accept(q);
        else if (kind == DLG_REPLACEWITH)
            find_in_files(g_search_last, q);
        else if (q[0])
            replace_ask_with(q);
        return;
    }

    if (D.len == 0) {
        dlg_close();
        return;
    }
    char *path = NULL;
    if (kind == DLG_SAVEAS)
        path = path_is_absolute(D.text) ? dup_str(D.text) : path_join(A.root, D.text);
    else if (kind == DLG_RENAME) {
        char *dir = path_dir(D.target);
        path = dir ? path_join(dir, D.text) : NULL;
        free(dir);
    } else
        path = path_join(D.target, D.text);
    char *target = D.target ? dup_str(D.target) : NULL;
    dlg_close();
    if (!path) {
        free(target);
        return;
    }

    switch (kind) {
    case DLG_SAVEAS: {
        Tab *t = focused_tab();
        if (!t)
            break;
        Doc *d = tab_doc(t);
        if (strcmp(path, d->path) != 0 && plat_path_exists(path)) {
            snprintf(msg, sizeof msg, "%s already exists.\n\nReplace it?", path);
            const char *b[] = { "Replace", "Cancel" };
            if (ask("Save As", msg, b, 2) != 0)
                break;
        }
        char *old = dup_str(d->path);
        bool was_new = d->is_new;
        if (old && doc_set_path(d, path)) {
            d->is_new = true; /* a new file for the save, even if the old one existed */
            if (!save_doc(d)) { /* put things back */
                doc_set_path(d, old);
                d->is_new = was_new;
            } else {
                marks_opened(t->doc);
                explorer_reveal(path);
            }
        }
        free(old);
        break;
    }
    case DLG_NEWFILE: {
        if (!plat_path_exists(path)) {
            char err[512];
            if (!plat_write_file_atomic(path, "", 0, err, sizeof err)) {
                snprintf(msg, sizeof msg, "Could not create %s.\n\n%s", path, err);
                error_box("New File", msg);
                break;
            }
        }
        explorer_reveal(path);
        open_path_in_pane(path);
        break;
    }
    case DLG_NEWFOLDER:
        if (!plat_make_dir(path)) {
            snprintf(msg, sizeof msg, "Could not create %s.\n\n%s", path, plat_last_error());
            error_box("New Folder", msg);
            break;
        }
        explorer_reveal(path);
        break;
    case DLG_RENAME:
        if (!target || strcmp(target, path) == 0)
            break;
        if (plat_path_exists(path)) {
            snprintf(msg, sizeof msg, "%s already exists.", path);
            error_box("Rename", msg);
            break;
        }
        if (!plat_rename(target, path)) {
            snprintf(msg, sizeof msg, "Could not rename %s.\n\n%s", target, plat_last_error());
            error_box("Rename", msg);
            break;
        }
        docs_renamed(target, path);
        explorer_reveal(path);
        break;
    }
    free(path);
    free(target);
}

/* Keys while a dialog is open (it takes all of them). */
static void dlg_key(int key, unsigned mods)
{
    bool ctrl = mods & MOD_CTRL;
    int page = DLG_ROWS - 1;
    switch (key) {
    case KEY_ESCAPE:    dlg_close(); return;
    case KEY_ENTER:     dlg_accept(); return;
    case KEY_UP:        if (D.nshown) D.sel = (D.sel + D.nshown - 1) % D.nshown; return;
    case KEY_DOWN:      if (D.nshown) D.sel = (D.sel + 1) % D.nshown; return;
    case KEY_PAGE_UP:   D.sel = D.sel > page ? D.sel - page : 0; return;
    case KEY_PAGE_DOWN: D.sel = D.nshown ? (D.sel + page < D.nshown ? D.sel + page : D.nshown - 1) : 0; return;
    case KEY_BACKSPACE:
        if (ctrl || D.fresh)
            D.len = 0;
        else if (D.len > 0) {
            D.len--;
            while (D.len > 0 && ((unsigned char)D.text[D.len] & 0xC0) == 0x80)
                D.len--;
        }
        D.text[D.len] = '\0';
        D.fresh = false;
        if (dlg_has_list())
            dlg_filter();
        return;
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_END:       D.fresh = false; return; /* keep the text and add to it */
    default:
        break;
    }
    if (ctrl && key == 'v') {
        char *clip = plat_get_clipboard();
        if (clip) {
            char *nl = strpbrk(clip, "\r\n");
            if (nl)
                *nl = '\0';
            dlg_type(clip);
        }
        free(clip);
    }
}

static void dlg_click(int cx, int cy, int clicks)
{
    int row = cy - D.list_y;
    if (dlg_has_list() && row >= 0 && row < D.list_rows && cx >= D.list_x && cx < D.list_x + D.list_w &&
        D.top + row < D.nshown) {
        D.sel = D.top + row;
        dlg_accept(); /* one click picks it */
        (void)clicks;
        return;
    }
}

static void draw_shadow(Screen *s, int x, int y, int w, int h)
{
    if (A.theme->windowed)
        return;
    /* Turbo-style drop shadow: two columns right, one row below */
    for (int yy = y + 1; yy <= y + h; yy++)
        for (int xx = x + 2; xx < x + w + 2; xx++) {
            if (xx < 0 || yy < 0 || xx >= s->cols || yy >= s->rows)
                continue;
            if (yy < y + h && xx < x + w)
                continue;
            Cell *c = &s->cells[yy * s->cols + xx];
            c->bg = 0x000000;
            c->fg = 0x555555;
            c->attr &= (uint8_t)~ATTR_CURSOR;
        }
}

static void draw_dialog(Screen *s)
{
    if (!D.kind)
        return;
    const Theme *t = A.theme;
    bool list = dlg_has_list();
    int w = s->cols - 6 < 76 ? s->cols - 6 : 76;
    if (w < 20)
        w = s->cols;
    int rows = list ? (D.nshown < DLG_ROWS ? (D.nshown ? D.nshown : 1) : DLG_ROWS) : 0;
    int h = 3 + rows + (D.hint[0] ? 1 : 0);
    int x = (s->cols - w) / 2, y = s->rows > h + 4 ? (s->rows - h) / 5 : 0;

    draw_shadow(s, x, y, w, h);
    screen_fill(s, x, y, w, h, ' ', t->dialog_fg, t->dialog_bg);
    Rect box = { x, y, w, h };
    ui_window(s, box, UI_DIALOG, true, t);
    draw_title(s, box, D.title, true, true);
    ui_edges(s, box, UI_DIALOG, t);
    uint32_t list_bg = t->windowed ? t->list_bg : t->dialog_bg;

    /* the input field: theme colors, like Turbo's edit boxes */
    int fx = x + 2, fw = w - 4;
    screen_fill(s, fx, y + 1, fw, 1, ' ', t->text, t->bg);
    const char *shown = D.text;
    int tw = text_width(shown);
    while (tw > fw - 2 && *shown) {
        const char *e = shown + strlen(shown);
        utf8_next(&shown, e);
        tw--;
    }
    screen_text(s, fx + 1, y + 1, fw - 1, shown, D.fresh ? t->sel_fg : t->text, D.fresh ? t->sel_bg : t->bg, 0);
    ui_field(s, fx, y + 1, fw, t);
    uint64_t since = plat_ticks_ms() - A.blink_epoch;
    s->cursor_visible = !A.blink || !A.win_focused || (since / BLINK_MS) % 2 == 0;
    s->cursor_block = false;
    s->cursor_x = fx + 1 + tw;
    s->cursor_y = y + 1;

    D.list_x = x + 1;
    D.list_y = y + 2;
    D.list_w = w - 2;
    D.list_rows = rows;
    if (list) {
        if (D.sel < D.top)
            D.top = D.sel;
        if (D.sel >= D.top + rows)
            D.top = D.sel - rows + 1;
        int ncmd;
        const Command *cmd = commands(&ncmd);
        if (D.nshown == 0)
            screen_text(s, x + 3, y + 2, w - 6, D.nfiles == 0 ? (D.kind == DLG_FOLDER ? "Type the path of a folder" : D.kind == DLG_RECENT ? "No recent files" : "No files") : "No matches",
                        t->dialog_fg, t->dialog_bg, 0);
        for (int r = 0; r < rows && D.top + r < D.nshown; r++) {
            int i = D.shown[D.top + r];
            bool sel = D.top + r == D.sel;
            uint32_t fg = sel ? t->sel_fg : t->dialog_fg, bg = sel ? t->sel_bg : list_bg;
            int ry = y + 2 + r;
            screen_fill(s, x + 1, ry, w - 2, 1, ' ', fg, bg);
            if (D.kind == DLG_PALETTE) {
                int kl = text_width(cmd[i].keys);
                screen_text(s, x + 3, ry, w - 6 - kl - 1, cmd[i].name, fg, bg, 0);
                screen_text(s, x + w - 3 - kl, ry, kl, cmd[i].keys, fg, bg, 0);
            } else if (D.kind == DLG_SYMBOL) {
                int used = screen_text(s, x + 3, ry, w - 6, D.files[i], fg, bg, ATTR_BOLD);
                if (used + 2 < w - 6)
                    screen_text(s, x + 3 + used + 2, ry, w - 6 - used - 2, D.syms[i].detail,
                                sel ? fg : t->dialog_hint, bg, 0);
            } else {
                /* file name first, then its folder */
                const char *f = D.files[i], *base = f;
                for (const char *p = f; *p; p++)
                    if (*p == '/')
                        base = p + 1;
                int used = screen_text(s, x + 3, ry, w - 6, base, fg, bg, ATTR_BOLD);
                if (base > f && used + 2 < w - 6) {
                    char dir[DLG_TEXT];
                    snprintf(dir, sizeof dir, "%.*s", (int)(base - f - 1), f);
                    int room = w - 6 - used - 2;
                    const char *tail = dir, *dend = dir + strlen(dir);
                    int dw = text_width(dir);
                    if (dw > room && room > 4) { /* keep the end: "...scratch/proj2" */
                        while (dw > room - 3) {
                            utf8_next(&tail, dend);
                            dw--;
                        }
                        char cut[DLG_TEXT + 4];
                        snprintf(cut, sizeof cut, "...%s", tail);
                        screen_text(s, x + 3 + used + 2, ry, room, cut, fg, bg, 0);
                    } else
                        screen_text(s, x + 3 + used + 2, ry, w - 6 - used - 2, dir, fg, bg, 0);
                }
            }
        }
        if (D.nshown > rows)
            ui_vscroll(s, x + w - 1, y + 2, rows, D.top, rows, D.nshown, t);
    }
    if (D.hint[0])
        screen_text(s, x + 2, y + h - 2, w - 4, D.hint, t->dialog_fg, t->dialog_bg, 0);
}

/* The message box of ask(): centered, wrapped text, buttons in a row. */
static void draw_msgbox(Screen *s)
{
    if (!MB.open)
        return;
    const Theme *t = A.theme;
    int maxw = clampi(s->cols - 10, 10, 64);

    /* wrap the message into lines (start, length in bytes) */
    enum { MAXL = 24 };
    const char *ls[MAXL];
    int ll[MAXL], nl = 0, widest = 0;
    const char *p = MB.msg, *end = p + strlen(p);
    while (p <= end && nl < MAXL) {
        const char *q = p, *brk = NULL;
        int w = 0;
        bool text = false; /* no break inside the indentation */
        while (q < end && *q != '\n' && w < maxw) {
            if (*q == ' ' && text)
                brk = q;
            text |= *q != ' ';
            utf8_next(&q, end);
            w++;
        }
        const char *stop = q;
        if (q < end && *q != '\n' && brk && brk > p) /* break at the last space */
            stop = brk;
        ls[nl] = p;
        ll[nl] = (int)(stop - p);
        int lw = 0;
        for (const char *r = p; r < stop; lw++)
            utf8_next(&r, stop);
        if (lw > widest)
            widest = lw;
        nl++;
        if (stop >= end)
            break;
        p = (*stop == '\n' || *stop == ' ') ? stop + 1 : stop;
    }

    int bw_total = 0;
    for (int i = 0; i < MB.n; i++) {
        MB.bw[i] = text_width(MB.buttons[i]) + 4; /* "  Save  " */
        bw_total += MB.bw[i] + (i ? 2 : 0);
    }
    int w = widest + 6;
    if (w < bw_total + 6)
        w = bw_total + 6;
    if (w < text_width(MB.title) + 8)
        w = text_width(MB.title) + 8;
    w = clampi(w, 10, s->cols);
    int h = nl + 6; /* border, blank, text, blank, buttons, blank, border */
    int x = (s->cols - w) / 2, y = clampi((s->rows - h) / 3, 0, s->rows - 1);

    draw_shadow(s, x, y, w, h);
    screen_fill(s, x, y, w, h, ' ', t->dialog_fg, t->dialog_bg);
    Rect box = { x, y, w, h };
    ui_window(s, box, UI_DIALOG, true, t);
    draw_title(s, box, MB.title, true, true);
    ui_edges(s, box, UI_DIALOG, t);

    char line[256];
    for (int i = 0; i < nl; i++) {
        snprintf(line, sizeof line, "%.*s", ll[i], ls[i]);
        screen_text(s, x + 3, y + 2 + i, w - 6, line, t->dialog_fg, t->dialog_bg, 0);
    }

    int bx = x + (w - bw_total) / 2;
    MB.by = y + h - 3;
    for (int i = 0; i < MB.n; i++) {
        bool sel = i == MB.sel;
        uint32_t fg = sel ? t->sel_fg : t->text, bg = sel ? t->sel_bg : t->bg;
        if (t->windowed) {
            fg = t->dialog_fg;
            bg = t->flat && sel ? t->accent : t->flat ? t->shadow : t->face;
        }
        screen_fill(s, bx, MB.by, MB.bw[i], 1, ' ', fg, bg);
        screen_text(s, bx + 2, MB.by, MB.bw[i] - 4, MB.buttons[i], fg, bg, sel ? ATTR_BOLD : 0);
        if (sel && !t->flat) { /* Turbo-style arrows on the default button */
            screen_put(s, bx, MB.by, CH_RIGHT, fg, bg, 0);
            screen_put(s, bx + MB.bw[i] - 1, MB.by, 0x25C4u /* ◄ */, fg, bg, 0);
        }
        ui_button(s, bx, MB.by, MB.bw[i], t);
        MB.bx[i] = bx;
        bx += MB.bw[i] + 2;
    }
    s->cursor_visible = false;
}

/* ---- output panel: build (F9), build and run (Ctrl+F9), errors (F8) --------------------- */

#ifdef _WIN32
#define ON_WINDOWS true
#else
#define ON_WINDOWS false
#endif

static void out_clear(void)
{
    CH.active = false;
    for (int i = 0; i < O.n; i++) {
        free(O.lines[i].text);
        free(O.lines[i].file);
    }
    for (int i = 0; i < O.ndirs; i++)
        free(O.dirs[i]);
    O.n = O.ndirs = 0;
    O.plen = 0;
    O.sel = -1;
    O.top = O.left = 0;
    O.tail = true;
    O.errors = O.warnings = 0;
    O.sel_pending = false;
}

/* A file named in the output; relative names are relative to the folder make is in. */
static char *out_resolve(const char *name, size_t n)
{
    char *f = malloc(n + 1);
    if (!f)
        return NULL;
    memcpy(f, name, n);
    f[n] = '\0';
    if (path_is_absolute(f))
        return f;
    char *p = path_join(O.ndirs ? O.dirs[O.ndirs - 1] : A.root, f);
    free(f);
    return p;
}

static void out_add(const char *s, size_t n, int kind)
{
    char *text = build_clean_line(s, n);
    if (!text)
        return;
    if (O.n == OUT_MAX_LINES) { /* a program printing forever: drop the oldest lines */
        int drop = OUT_MAX_LINES / 10;
        for (int i = 0; i < drop; i++) {
            free(O.lines[i].text);
            free(O.lines[i].file);
        }
        memmove(O.lines, O.lines + drop, (size_t)(O.n - drop) * sizeof *O.lines);
        O.n -= drop;
        O.sel = O.sel >= drop ? O.sel - drop : -1;
        O.top = O.top >= drop ? O.top - drop : 0;
    }
    if (O.n == O.cap) {
        int cap = O.cap ? O.cap * 2 : 256;
        OutLine *nl = realloc(O.lines, (size_t)cap * sizeof *nl);
        if (!nl) {
            free(text);
            return;
        }
        O.lines = nl;
        O.cap = cap;
    }

    OutLine l = { .text = text, .kind = kind };
    if (kind == LOC_NONE) {
        const char *dir;
        size_t dn;
        int md = build_make_dir(text, &dir, &dn);
        BuildLoc loc;
        if (md > 0 && O.ndirs < OUT_MAX_DIRS) {
            char *d = malloc(dn + 1);
            if (d) {
                memcpy(d, dir, dn);
                d[dn] = '\0';
                O.dirs[O.ndirs++] = d;
            }
        } else if (md < 0 && O.ndirs > 0) {
            free(O.dirs[--O.ndirs]);
        } else if (md == 0 && build_parse(text, &loc)) {
            l.kind = loc.kind;
            l.file = out_resolve(text + loc.file, loc.file_len);
            l.line = loc.line;
            l.col = loc.col;
            O.errors += loc.kind == LOC_ERROR;
            O.warnings += loc.kind == LOC_WARNING;
        }
    }
    O.lines[O.n++] = l;
}

static void out_add_str(const char *s, int kind)
{
    out_add(s, strlen(s), kind);
}

/* Output arrives in pieces: split it into lines. */
static void out_feed(const char *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '\n' || O.plen >= 65536) { /* very long lines are cut */
            out_add(O.partial, O.plen, LOC_NONE);
            O.plen = 0;
            if (buf[i] == '\n')
                continue;
        }
        if (O.plen == O.pcap) {
            size_t cap = O.pcap ? O.pcap * 2 : 256;
            char *np = realloc(O.partial, cap);
            if (!np)
                continue;
            O.partial = np;
            O.pcap = cap;
        }
        O.partial[O.plen++] = buf[i];
    }
}

/* ---- the commands to run ---- */

static const char *makefile_name(void)
{
    static const char *names[] = { "GNUmakefile", "makefile", "Makefile" };
    for (int i = 0; i < 3; i++) {
        char *p = path_join(A.root, names[i]);
        bool found = p && plat_path_exists(p) && !plat_is_dir(p);
        free(p);
        if (found)
            return names[i];
    }
    return NULL;
}

/* Does the makefile have a "target:" rule? */
static bool makefile_has_target(const char *makefile, const char *target)
{
    char *path = path_join(A.root, makefile), *text = NULL;
    size_t len, tn = strlen(target);
    bool found = false;
    if (path && plat_read_file(path, &text, &len) == FILE_OK) {
        for (char *p = text; *p && !found;) {
            if (strncmp(p, target, tn) == 0) {
                const char *q = p + tn;
                while (*q == ' ' || *q == '\t')
                    q++;
                found = *q == ':' && q[1] != '=';
            }
            char *nl = strchr(p, '\n');
            p = nl ? nl + 1 : p + strlen(p);
        }
    }
    free(text);
    free(path);
    return found;
}

/* The file $file stands for: the current file, relative to the explorer folder. */
static const char *out_file(void)
{
    Tab *t = focused_tab();
    if (!t) {
        Pane *p = &A.panes[clampi(A.last_pane, 0, pane_count() - 1)];
        t = p->ntabs ? &p->tabs[p->active] : NULL;
    }
    return t ? rel_to_root(tab_doc(t)->path) : NULL;
}

static bool is_cpp(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot && (strcmp(dot, ".cpp") == 0 || strcmp(dot, ".cc") == 0 || strcmp(dot, ".cxx") == 0 ||
                   strcmp(dot, ".C") == 0);
}

static bool is_python(const char *path)
{
    return path && syntax_lang(path) == LANG_PYTHON;
}

/* F9 on a Python file checks its syntax; Ctrl+F9 runs it (unbuffered, so output
 * shows as it comes). */
static const char *default_build(void)
{
    const char *f = out_file();
    if (is_python(f))
        return ON_WINDOWS ? "python -m py_compile $file" : "python3 -m py_compile $file";
    if (makefile_name())
        return "make";
    if (ON_WINDOWS)
        return f && is_cpp(f) ? "g++ -Wall -g -o $dir\\$name $file" : "gcc -Wall -g -o $dir\\$name $file";
    return f && is_cpp(f) ? "g++ -Wall -g -o $dir/$name $file" : "gcc -Wall -g -o $dir/$name $file";
}

static const char *default_run(void)
{
    if (is_python(out_file()))
        return ON_WINDOWS ? "python -u $file" : "python3 -u $file";
    const char *mk = makefile_name();
    if (mk && makefile_has_target(mk, "run"))
        return "make run";
    return ON_WINDOWS ? "$dir\\$name" : "$dir/$name";
}

static const char *build_command(void) { return O.build_cmd ? O.build_cmd : default_build(); }
static const char *run_command(void) { return O.run_cmd ? O.run_cmd : default_run(); }

/* From the Build Command / Run Command dialogs; empty means the default. */
static void out_set_command(bool run, const char *cmd)
{
    while (*cmd == ' ')
        cmd++;
    size_t n = strlen(cmd);
    while (n > 0 && cmd[n - 1] == ' ')
        n--;
    char **slot = run ? &O.run_cmd : &O.build_cmd;
    free(*slot);
    *slot = NULL;
    const char *def = run ? default_run() : default_build();
    if (n > 0 && !(strlen(def) == n && strncmp(cmd, def, n) == 0)) {
        *slot = malloc(n + 1);
        if (*slot) {
            memcpy(*slot, cmd, n);
            (*slot)[n] = '\0';
        }
    }
    if (!settings_project_set(A.root, run ? "run" : "build", *slot))
        error_box("cedit", "Could not save the command in projects.ini.");
}

/* ---- running ---- */

static bool out_start(const char *tmpl, int phase)
{
    bool needs_file;
    char *cmd = build_expand(tmpl, out_file(), ON_WINDOWS, &needs_file);
    O.shown = phase;
    if (!cmd) {
        out_add_str(needs_file ? "No file is open: the command uses $file, $name or $dir." : "Out of memory.",
                    OUTK_FAIL);
        snprintf(O.status, sizeof O.status, "Nothing to run");
        return false;
    }
    char *head = malloc(strlen(cmd) + 3);
    if (head) {
        strcpy(head, "> ");
        strcat(head, cmd);
        out_add_str(head, OUTK_CMD);
        free(head);
    }
    char err[512];
    O.proc = proc_start(cmd, A.root, err, sizeof err);
    free(cmd);
    if (!O.proc) {
        out_add_str(err, OUTK_FAIL);
        snprintf(O.status, sizeof O.status, "Could not start");
        return false;
    }
    O.phase = phase;
    O.stopped = false;
    O.started = plat_ticks_ms();
    snprintf(O.status, sizeof O.status, "Running...  F9 stops");
    return true;
}

static void out_stop(void)
{
    if (O.proc) {
        proc_kill(O.proc);
        O.stopped = true;
    }
}

/* F9 / Ctrl+F9: saves every changed file, then builds (and runs). While
 * something runs, either key stops it instead. */
static void out_begin(bool build, bool run)
{
    if (O.proc) {
        out_stop();
        return;
    }
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] && A.docs[i]->modified && !save_doc(A.docs[i]))
            return;
    out_clear();
    O.open = true;
    O.run_after = build && run;
    if (build)
        out_start(build_command(), OUT_BUILD);
    else
        out_start(run_command(), OUT_RUN);
}

static void out_finish(int code)
{
    if (O.plen) {
        out_add(O.partial, O.plen, LOC_NONE);
        O.plen = 0;
    }
    proc_free(O.proc);
    O.proc = NULL;
    double secs = (double)(plat_ticks_ms() - O.started) / 1000.0;
    bool ok = code == 0 && !O.stopped;

    char counts[64] = "";
    if (O.errors || O.warnings)
        snprintf(counts, sizeof counts, "%d error%s, %d warning%s", O.errors, O.errors == 1 ? "" : "s",
                 O.warnings, O.warnings == 1 ? "" : "s");
    char msg[160];
    if (O.stopped) {
        snprintf(msg, sizeof msg, "Stopped (%.1f s)", secs);
        snprintf(O.status, sizeof O.status, "Stopped");
    } else if (O.phase == OUT_BUILD) {
        if (ok)
            snprintf(msg, sizeof msg, "Build succeeded%s%s (%.1f s)", counts[0] ? ": " : "", counts, secs);
        else
            snprintf(msg, sizeof msg, "Build failed%s%s, exit code %d (%.1f s)", counts[0] ? ": " : "", counts,
                     code, secs);
        if (counts[0])
            snprintf(O.status, sizeof O.status, "%s  F8 next", counts);
        else
            snprintf(O.status, sizeof O.status, ok ? "Success" : "Failed");
    } else {
        snprintf(msg, sizeof msg, "Exited with code %d (%.1f s)", code, secs);
        snprintf(O.status, sizeof O.status, "Exit code %d", code);
    }
    out_add_str(msg, ok ? OUTK_DONE : OUTK_FAIL);
    for (int i = 0; i < MAX_DOCS && O.phase == OUT_BUILD; i++)
        if (A.docs[i])
            marks_from_build(i);

    bool run = O.phase == OUT_BUILD && ok && O.run_after;
    O.phase = OUT_IDLE;
    O.stopped = false;
    if (run)
        out_start(run_command(), OUT_RUN);
}

bool app_poll(void)
{
    swap_tick();
    bool changed = marks_tick();
    if (!O.proc)
        return changed;
    char buf[8192];
    long r;
    for (int i = 0; i < 64 && (r = proc_read(O.proc, buf, sizeof buf)) > 0; i++) {
        out_feed(buf, (size_t)r);
        changed = true;
    }
    int code;
    if (proc_exited(O.proc, &code)) {
        /* what it wrote just before exiting */
        for (int i = 0; i < 64 && (r = proc_read(O.proc, buf, sizeof buf)) > 0; i++)
            out_feed(buf, (size_t)r);
        out_finish(code);
        changed = true;
    }
    return changed;
}

bool app_running(void)
{
    return O.proc != NULL;
}

/* ---- errors ---- */

/* Opens the file a line of output names, at its line and column. */
static void out_jump(int i)
{
    OutLine *l = &O.lines[i];
    O.sel = i;
    O.sel_pending = false;
    O.tail = false;
    O.follow = true;
    if (!l->file)
        return;
    if (!plat_path_exists(l->file)) {
        snprintf(O.status, sizeof O.status, "Can't find that file");
        return;
    }
    nav_record();
    A.focus = clampi(A.last_pane, 0, pane_count() - 1);
    show_at(l->file, SIZE_MAX, l->line > 0 ? (size_t)l->line - 1 : 0, l->col > 1 ? (size_t)l->col - 1 : 0);
}

/* F8 / Shift+F8: the next or previous error or warning, around the end. */
static void out_next_error(bool forward)
{
    if (forward && O.sel_pending && O.sel >= 0 && O.sel < O.n && O.lines[O.sel].file) {
        out_jump(O.sel); /* the first search result, selected but not visited yet */
        return;
    }
    int i = O.sel;
    for (int k = 0; k < O.n; k++) {
        i = forward ? (i + 1) % O.n : (i <= 0 ? O.n - 1 : i - 1);
        if (O.lines[i].file && O.lines[i].kind != LOC_NOTE) {
            O.open = true;
            out_jump(i);
            return;
        }
    }
    Tab *t = current_tab(); /* nothing there: the inline errors */
    if (t)
        goto_diag(t, forward);
}

static void out_focus(void)
{
    O.open = true;
    O.focused = true;
    if (A.focus < 0)
        A.focus = clampi(A.last_pane, 0, pane_count() - 1);
    ac_close();
}

/* Ctrl+J: show the panel and go to it; pressed in the panel, hide it. */
static void out_toggle(void)
{
    if (O.open && O.focused) {
        O.open = false;
        focus_pane(A.last_pane);
    } else {
        out_focus();
    }
}

static void handle_output_key(int key, unsigned mods)
{
    int ih = O.rect.h - 2, page = ih > 1 ? ih - 1 : 1;
    int cur = O.sel >= 0 ? O.sel : (key == KEY_UP || key == KEY_PAGE_UP) ? O.top + ih : O.top - 1;
    switch (key) {
    case KEY_UP:        cur--; break;
    case KEY_DOWN:      cur++; break;
    case KEY_PAGE_UP:   cur -= page; break;
    case KEY_PAGE_DOWN: cur += page; break;
    case KEY_HOME:      cur = 0; break;
    case KEY_END:       cur = O.n - 1; break;
    case KEY_LEFT:      O.left = O.left > 8 ? O.left - 8 : 0; return;
    case KEY_RIGHT:     O.left += 8; return;
    case KEY_ENTER:
        if (CH.active && (mods & MOD_CTRL))
            change_apply();
        else if (O.sel >= 0)
            out_jump(O.sel);
        return;
    case KEY_ESCAPE:
        focus_pane(A.last_pane);
        return;
    default:
        return;
    }
    (void)mods;
    if (O.n == 0)
        return;
    O.sel = clampi(cur, 0, O.n - 1);
    O.tail = O.sel == O.n - 1;
    O.follow = true;
}

static uint32_t out_color(int kind, uint8_t *attr)
{
    const Theme *t = A.theme;
    *attr = 0;
    switch (kind) {
    case LOC_ERROR:   *attr = ATTR_BOLD; return t->error;
    case OUTK_FAIL:   *attr = ATTR_BOLD; return t->error;
    case LOC_WARNING: return t->warning;
    case LOC_NOTE:    return t->comment;
    case OUTK_CMD:    return t->comment;
    case OUTK_DONE:   *attr = ATTR_BOLD; return t->keyword;
    default:          return t->text;
    }
}

static void draw_output(Screen *s)
{
    const Theme *t = A.theme;
    Rect r = O.rect;
    bool focused = O.focused;
    screen_fill(s, r.x, r.y, r.w, r.h, ' ', t->text, t->bg);
    UiBar bar = ui_bar(t, focused);
    ui_window(s, r, UI_PANE, focused, t);
    const char *title = O.shown == OUT_RUN ? " RUN " : CH.active ? (CH.rename ? " RENAME " : " REPLACE ") : O.shown == OUT_SEARCH ? " SEARCH " : " BUILD ";
    if (t->windowed)
        title = O.shown == OUT_RUN ? "Run" : CH.active ? (CH.rename ? "Rename" : "Replace") : O.shown == OUT_SEARCH ? "Search" : "Build";
    char tab[16];
    snprintf(tab, sizeof tab, " %s ", title);
    if (t->flat)
        ui_tab(s, r.x, r.y, text_width(tab), tab, focused, t);
    int tl = t->flat ? text_width(tab)
             : screen_text(s, r.x + (t->windowed ? 1 : 2), r.y, r.w - 4, title,
                         focused ? bar.title_fg : bar.title_dim, bar.title_bg, t->windowed ? ATTR_BOLD : 0);
    if (O.status[0]) {
        char st[112];
        snprintf(st, sizeof st, " %s ", O.status);
        int sl = text_width(st);
        int sx = r.x + r.w - 2 - sl;
        if (sx > r.x + 2 + tl)
            screen_text(s, sx, r.y, sl, st, t->windowed ? bar.title_fg : t->info, bar.title_bg, 0);
    }
    ui_edges(s, r, UI_PANE, t);

    int ih = r.h - 2, iw = r.w - 2;
    if (ih < 1 || iw < 1)
        return;
    if (O.n == 0) {
        screen_text(s, r.x + 2, r.y + 1, iw - 2, "F9 build   Ctrl+F9 build and run   F8 next error   Ctrl+J hide",
                    t->comment, t->bg, 0);
        return;
    }
    if (O.follow && O.sel >= 0) {
        if (O.sel < O.top)
            O.top = O.sel;
        if (O.sel >= O.top + ih)
            O.top = O.sel - ih + 1;
        O.follow = false;
    } else if (O.tail) {
        O.top = O.n - ih;
    }
    O.top = clampi(O.top, 0, O.n - ih);

    for (int row = 0; row < ih && O.top + row < O.n; row++) {
        int i = O.top + row;
        const OutLine *l = &O.lines[i];
        uint8_t attr;
        uint32_t fg = out_color(l->kind, &attr), bg = t->bg;
        if (i == O.sel) {
            fg = focused ? t->sel_fg : t->match_fg;
            bg = focused ? t->sel_bg : t->match_bg;
            screen_fill(s, r.x + 1, r.y + 1 + row, iw, 1, ' ', fg, bg);
        }
        const char *p = l->text, *e = p + strlen(p);
        for (int c = 0; c < O.left && p < e; c++) /* horizontal scroll */
            utf8_next(&p, e);
        int in = l->hit ? 4 : 0; /* the check mark */
        if (l->hit) {
            screen_text(s, r.x + 1, r.y + 1 + row, iw, l->skip ? "[ ]" : "[x]", fg, bg, 0);
            if (l->skip && i != O.sel)
                fg = t->gutter;
        }
        screen_text(s, r.x + 1 + in, r.y + 1 + row, iw - in, p, fg, bg, attr);
    }
    if (O.n > ih)
        ui_vscroll(s, r.x + r.w - 1, r.y + 1, ih, O.top, ih, O.n, t);
}

/* ---- find in files (Ctrl+Shift+F): every line that has the text, in the output panel ---- */

#define SEARCH_MAX_LINES 10000
#define SEARCH_MAX_FILES 50000
#define SEARCH_MAX_SIZE  (32u << 20)

typedef struct {
    const char *q;
    size_t n;
    bool icase;
    int files, hits, seen;
    bool full;          /* stopped at SEARCH_MAX_LINES */
    bool every;         /* Replace in Files: every match, not one result per line */
    const RefTarget *target; /* Rename Symbol: uses of this name instead of matches */
    const CSense *base; /* for that: the project */
    const char *cur;    /* and the file the rename started in */
    bool saw_cur;
} Search;

/* Folders not searched: hidden ones, build output and vendored code. */
static bool search_skip_dir(const char *name)
{
    static const char *const names[] = {
        "vendor", "third_party", "thirdparty", "3rdparty", "external", "node_modules",
        "build", "out", "bin", "obj", "dist", "target", "CMakeFiles",
    };
    if (name[0] == '.')
        return true;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (same_nocase(name, names[i]))
            return true;
    return false;
}

/* Files that are never text: not even read. */
static bool binary_name(const char *name)
{
    static const char *const exts[] = {
        ".exe", ".dll", ".so", ".dylib", ".o", ".obj", ".a", ".lib", ".pdb", ".ilk", ".exp",
        ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".ico", ".pdf", ".ttf", ".otf", ".woff", ".woff2",
        ".zip", ".gz", ".xz", ".bz2", ".7z", ".tar", ".dmg", ".iso", ".bin", ".class", ".jar", ".wasm",
        ".mp3", ".wav", ".ogg", ".mp4", ".mov",
    };
    const char *dot = strrchr(name, '.');
    if (!dot)
        return false;
    for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++)
        if (same_nocase(dot, exts[i]))
            return true;
    return false;
}

/* Adds the result at m, in the line that starts at ls: "src/app.c:12:5: the line" with
 * the indentation dropped. Returns it, or NULL. */
static OutLine *search_add(Search *S, const char *path, const char *text, size_t len, size_t line, size_t ls,
                           size_t m)
{
    const char *rel = rel_to_root(path);
    size_t le = m;
    while (le < len && text[le] != '\n')
        le++;
    size_t ts = ls;
    while (ts < m && (text[ts] == ' ' || text[ts] == '\t'))
        ts++;
    size_t tn = le - ts;
    if (tn > 400)
        tn = 400;
    if (tn > 0 && text[ts + tn - 1] == '\r')
        tn--;
    S->full = ++S->hits >= SEARCH_MAX_LINES;
    char head[64];
    int hn = snprintf(head, sizeof head, ":%zu:%zu: ", line + 1, m - ls + 1);
    size_t rn = strlen(rel), total = rn + (size_t)hn + tn;
    char *s = malloc(total + 1);
    if (!s)
        return NULL;
    memcpy(s, rel, rn);
    memcpy(s + rn, head, (size_t)hn);
    memcpy(s + rn + (size_t)hn, text + ts, tn);
    s[total] = '\0';
    int before = O.n;
    out_add(s, total, LOC_INFO);
    free(s);
    if (O.n == before)
        return NULL;
    OutLine *l = &O.lines[O.n - 1];
    l->file = dup_str(path);
    l->line = (long)line + 1;
    l->col = (long)(m - ls) + 1;
    return l;
}

typedef struct {
    Search *S;
    const char *path, *text;
    size_t len, line, ls, counted;
    uint64_t hash;
    const CSense *base;
} RenameFile;

static const char *rename_path_of(const CFile *f, void *ctx)
{
    (void)ctx;
    return cindex_path(f);
}

static void rename_use(size_t off, bool sure, void *ctx)
{
    RenameFile *rf = ctx;
    if (rf->S->full)
        return;
    for (; rf->counted < off; rf->counted++)
        if (rf->text[rf->counted] == '\n') {
            rf->line++;
            rf->ls = rf->counted + 1;
        }
    OutLine *l = search_add(rf->S, rf->path, rf->text, rf->len, rf->line, rf->ls, off);
    if (l) {
        l->hit = true;
        l->skip = !sure;
        l->off = off;
        l->hash = rf->hash;
    }
}

/* The uses of S->target in one file. */
static void rename_text(Search *S, const char *path, const char *text, size_t len)
{
    const RefTarget *t = S->target;
    S->saw_cur |= refs_same_path(path, S->cur);
    if (syntax_lang(path) != LANG_C || len < t->n || text_find(text, 0, len - t->n, t->name, t->n, false) == SIZE_MAX)
        return;
    /* the project as this file sees it: everything but the index's own copy of it */
    CFile cur;
    const CFile **files = malloc((size_t)(S->base->nfiles + 1) * sizeof *files);
    if (files && cparse_file(text, len, &cur)) {
        int n = 0;
        for (int i = -1; i < S->base->nfiles; i++) {
            const CFile *f = i < 0 ? S->base->cur : S->base->files[i];
            const char *p = f ? cindex_path(f) : NULL;
            if (f && !(p && refs_same_path(p, path)))
                files[n++] = f;
        }
        CSense sn = { files, n, &cur, text, len };
        RenameFile rf = { .S = S, .path = path, .text = text, .len = len, .hash = refs_hash(text, len) };
        int hits = S->hits;
        refs_find(&sn, path, t, rename_path_of, rename_use, &rf);
        S->files += S->hits > hits;
        cfile_free(&cur);
    }
    free(files);
}

static void search_text(Search *S, const char *path, const char *text, size_t len)
{
    if (S->target) {
        rename_text(S, path, text, len);
        return;
    }
    if (len < S->n || memchr(text, '\0', len < 8000 ? len : 8000))
        return; /* too short, or binary */
    size_t at = 0, line = 0, ls = 0, counted = 0;
    uint64_t hash = 0;
    bool any = false;
    while (at + S->n <= len && !S->full) {
        size_t m = text_find(text, at, len - S->n, S->q, S->n, S->icase);
        if (m == SIZE_MAX)
            break;
        for (; counted < m; counted++)
            if (text[counted] == '\n') {
                line++;
                ls = counted + 1;
            }
        OutLine *l = search_add(S, path, text, len, line, ls, m);
        if (l && S->every) {
            if (!any)
                hash = refs_hash(text, len);
            l->hit = true;
            l->off = m;
            l->hash = hash;
        }
        any = true;
        at = m + S->n;
        while (!S->every && at < len && text[at - 1] != '\n') /* one result per line */
            at++;
    }
    S->files += any;
}

static void search_dir(Search *S, const char *dir, int depth)
{
    if (depth > 16 || S->full || S->seen > SEARCH_MAX_FILES)
        return;
    DirEntry *e;
    int n = plat_list_dir(dir, &e);
    if (n <= 0)
        return;
    for (int i = 0; i < n && !S->full; i++) {
        if (e[i].is_dir ? search_skip_dir(e[i].name) : e[i].name[0] == '.')
            continue;
        char *path = path_join(dir, e[i].name);
        if (!path)
            continue;
        if (e[i].is_dir) {
            search_dir(S, path, depth + 1);
        } else if (S->seen++ <= SEARCH_MAX_FILES) {
            int di = find_doc(path);
            if (di >= 0) { /* an open file: what is in the editor, saved or not */
                Doc *d = A.docs[di];
                search_text(S, path, buf_contiguous(&d->buf), buf_len(&d->buf));
            } else if (!binary_name(e[i].name)) {
                char *text;
                size_t len;
                if (plat_read_file(path, &text, &len) == FILE_OK) {
                    if (len <= SEARCH_MAX_SIZE)
                        search_text(S, path, text, refs_to_lf(text, len));
                    free(text);
                }
            }
        }
        free(path);
    }
    plat_free_dir(e, n);
}


/* ---- the list of places that Replace in Files and Rename Symbol change ---- */

static void change_status(void)
{
    int on = 0, all = 0;
    for (int i = 0; i < O.n; i++) {
        all += O.lines[i].hit;
        on += O.lines[i].hit && !O.lines[i].skip;
    }
    snprintf(O.status, sizeof O.status, "%d of %d  Space skip  Ctrl+Enter %s", on, all, CH.rename ? "rename" : "replace");
}

/* Leaves the place in line i out, or takes it back in; whole_file: all places in its file. */
static void change_toggle(int i, bool whole_file)
{
    if (!CH.active || i < 0 || i >= O.n || !O.lines[i].hit)
        return;
    bool skip = !O.lines[i].skip;
    const char *file = O.lines[i].file;
    for (int k = 0; k < O.n; k++)
        if (k == i || (whole_file && O.lines[k].hit && file && O.lines[k].file && strcmp(O.lines[k].file, file) == 0))
            O.lines[k].skip = skip;
    if (!whole_file && i + 1 < O.n && O.lines[i + 1].hit) { /* Space, Space, Space... goes down the list */
        O.sel = i + 1;
        O.follow = true;
    }
    O.tail = false;
    O.sel_pending = false;
    change_status();
}

/* What the last replace did, for Undo Replace in Files. */
typedef struct {
    char *path;
    char *before;       /* the file as it was on disk; NULL: only changed in the editor */
    size_t nbefore;
    uint64_t after;     /* hash of what was written: only undone while it is still that */
    unsigned undo_id;   /* the undo step in the open document, 0 = it wasn't open */
} Changed;

static Changed *g_changed;
static int g_nchanged;

static void changed_clear(void)
{
    for (int i = 0; i < g_nchanged; i++) {
        free(g_changed[i].path);
        free(g_changed[i].before);
    }
    free(g_changed);
    g_changed = NULL;
    g_nchanged = 0;
}

/* Replaces ndel bytes at each of offs (ascending) by with, as one undo step. */
static void change_doc(Doc *d, const size_t *offs, int n, size_t ndel, const char *with)
{
    Tab *t = view_of(d);
    Sel *before = t ? sels_of(t) : NULL;
    doc_begin(d, EDIT_OTHER, before, before ? t->ncurs : 0, plat_ticks_ms());
    for (int i = n; i-- > 0;)
        doc_replace(d, offs[i], ndel, with, strlen(with));
    for (int i = 0; t && i < t->ncurs; i++)
        t->curs[i].goal = col_of(d, t->curs[i].head);
    Sel *after = t ? sels_of(t) : NULL;
    doc_end(d, after, after ? t->ncurs : 0);
    free(after);
    free(before);
}

/* Changes one file at offs. Returns what went wrong, or NULL. */
static const char *change_file(const char *path, uint64_t hash, const size_t *offs, int n, bool *unsaved)
{
    static char err[512];
    static const char changed[] = "changed since the search, left alone";
    size_t ndel = strlen(CH.old);
    Changed c = { .path = dup_str(path) };
    char *raw = NULL;
    size_t len = 0;
    int di = find_doc(path);
    Doc *d = di >= 0 ? A.docs[di] : NULL;
    const char *bad = NULL;
    *unsaved = d && (d->modified || d->is_new);
    if (!*unsaved && plat_read_file(path, &raw, &len) != FILE_OK) {
        free(c.path);
        return "can't be read";
    }

    if (d) {
        if (refs_hash(buf_contiguous(&d->buf), buf_len(&d->buf)) != hash || (!*unsaved && doc_changed_on_disk(d)))
            bad = changed;
        else {
            change_doc(d, offs, n, ndel, CH.with);
            c.undo_id = d->nundo ? d->undo[d->nundo - 1].id : 0;
            if (!*unsaved) {
                if (!save_doc_as_is(d))
                    *unsaved = true; /* a message box said why */
                char *now;
                size_t nn;
                if (!*unsaved && plat_read_file(path, &now, &nn) == FILE_OK) {
                    c.after = refs_hash(now, nn);
                    c.before = raw;
                    c.nbefore = len;
                    raw = NULL;
                    free(now);
                }
            }
        }
    } else {
        char *lf = malloc(len + 1);
        if (lf)
            memcpy(lf, raw, len);
        size_t nl = lf ? refs_to_lf(lf, len) : 0, nout = 0;
        char *out = NULL;
        if (!lf)
            bad = "out of memory";
        else if (refs_hash(lf, nl) != hash)
            bad = changed;
        else if (!(out = refs_apply(raw, len, offs, (size_t)n, ndel, CH.with, strlen(CH.with), &nout)))
            bad = "out of memory";
        else if (!plat_write_file_atomic(path, out, nout, err, sizeof err))
            bad = err;
        else {
            c.after = refs_hash(out, nout);
            c.before = raw;
            c.nbefore = len;
            raw = NULL;
            cindex_saved(path);
        }
        free(out);
        free(lf);
    }
    free(raw);

    Changed *v = bad || !c.path ? NULL : realloc(g_changed, (size_t)(g_nchanged + 1) * sizeof *v);
    if (v) {
        g_changed = v;
        g_changed[g_nchanged++] = c;
    } else {
        free(c.path);
        free(c.before);
    }
    return bad;
}

/* Ctrl+Enter in the list: changes every place that isn't left out. */
static void change_apply(void)
{
    OutLine *lines = O.lines; /* the panel starts over with the results */
    int n = O.n, on = 0;
    size_t *offs = malloc((size_t)(n + 1) * sizeof *offs);
    for (int i = 0; i < n; i++)
        on += lines[i].hit && !lines[i].skip;
    if (!on || !offs) {
        free(offs);
        snprintf(A.note, sizeof A.note, "Nothing is ticked");
        return;
    }
    O.lines = NULL;
    O.n = O.cap = 0;
    bool rename = CH.rename;
    out_clear();
    changed_clear();

    char msg[2200];
    snprintf(msg, sizeof msg, "> %s \"%s\" %s \"%s\"", rename ? "rename" : "replace", CH.old, rename ? "to" : "with", CH.with);
    out_add_str(msg, OUTK_CMD);
    int files = 0, places = 0, failed = 0, open = 0;
    for (int i = 0; i < n;) {
        if (!lines[i].hit || !lines[i].file) {
            i++;
            continue;
        }
        int k = i, m = 0, first = -1;
        for (; k < n && lines[k].hit && lines[k].file && strcmp(lines[k].file, lines[i].file) == 0; k++)
            if (!lines[k].skip) {
                first = first < 0 ? k : first;
                offs[m++] = lines[k].off;
            }
        if (m) {
            bool unsaved = false;
            const char *bad = change_file(lines[i].file, lines[i].hash, offs, m, &unsaved);
            if (bad)
                snprintf(msg, sizeof msg, "%.900s: %s", rel_to_root(lines[i].file), bad);
            else
                snprintf(msg, sizeof msg, "%.900s: %d changed%s", rel_to_root(lines[i].file), m,
                         unsaved ? ", not saved yet" : "");
            int before = O.n;
            out_add(msg, strlen(msg), bad ? LOC_ERROR : LOC_INFO);
            if (O.n > before) {
                O.lines[O.n - 1].file = dup_str(lines[i].file);
                O.lines[O.n - 1].line = lines[first].line;
            }
            files += !bad;
            places += bad ? 0 : m;
            failed += bad != NULL;
            open += !bad && unsaved;
        }
        i = k;
    }
    for (int i = 0; i < n; i++) {
        free(lines[i].text);
        free(lines[i].file);
    }
    free(lines);
    free(offs);

    snprintf(msg, sizeof msg, "%s %d place%s in %d file%s%s", rename ? "Renamed" : "Replaced", places,
             places == 1 ? "" : "s", files, files == 1 ? "" : "s",
             open ? ". Files that had unsaved changes are still unsaved" : "");
    out_add_str(msg, failed ? OUTK_FAIL : OUTK_DONE);
    if (files)
        out_add_str("To take it back: Ctrl+Shift+P, Undo Replace in Files", OUTK_CMD);
    if (failed)
        snprintf(O.status, sizeof O.status, "%d done, %d file%s left alone", places, failed, failed == 1 ? "" : "s");
    else
        snprintf(O.status, sizeof O.status, "%d done", places);
    O.shown = OUT_SEARCH;
    O.tail = false;
    O.top = 0;
}

/* Puts back what the last Replace in Files or Rename Symbol changed. */
static void cmd_undo_replace(void)
{
    if (!g_nchanged) {
        snprintf(A.note, sizeof A.note, "There is no replace to undo");
        return;
    }
    int done = 0, left = 0;
    char names[600] = "";
    for (int i = 0; i < g_nchanged; i++) {
        Changed *c = &g_changed[i];
        int di = find_doc(c->path);
        Doc *d = di >= 0 ? A.docs[di] : NULL;
        bool ok = false;
        if (d && c->undo_id && d->nundo && d->undo[d->nundo - 1].id == c->undo_id && view_of(d)) {
            bool was_saved = !d->modified;
            undo_redo(view_of(d), false);
            ok = !was_saved || !c->before || save_doc_as_is(d);
        } else if (c->before && !(d && d->modified)) { /* not open, or opened since */
            char *now = NULL, err[256];
            size_t n = 0;
            if (plat_read_file(c->path, &now, &n) == FILE_OK && refs_hash(now, n) == c->after &&
                plat_write_file_atomic(c->path, c->before, c->nbefore, err, sizeof err)) {
                ok = true;
                cindex_saved(c->path);
                if (d)
                    reload_doc(di);
            }
            free(now);
        }
        done += ok;
        left += !ok;
        if (!ok && strlen(names) + strlen(rel_to_root(c->path)) + 8 < sizeof names) {
            strcat(names, "\n    ");
            strcat(names, rel_to_root(c->path));
        }
    }
    changed_clear();
    if (left) {
        char msg[900];
        snprintf(msg, sizeof msg, "%d file%s put back. Changed since then, so left alone:\n%s", done,
                 done == 1 ? "" : "s", names);
        error_box("Undo Replace in Files", msg);
    } else {
        snprintf(A.note, sizeof A.note, "%d file%s put back", done, done == 1 ? "" : "s");
    }
}

static const char g_change_help[] =
    "Space: leave out or take back   F: a whole file   Enter: look at it   Ctrl+Enter: go";

/* with: Replace in Files, lists every match and waits for Ctrl+Enter. NULL: just finds. */
static void find_in_files(const char *query, const char *with)
{
    size_t n = strlen(query);
    if (n == 0)
        return;
    if (O.proc) {
        error_box("Find in Files", "A build or program is running in the output panel.\n\nStop it first (F9).");
        return;
    }
    snprintf(g_search_last, sizeof g_search_last, "%s", query);
    Search S = { .q = query, .n = n, .icase = true, .every = with != NULL };
    for (size_t i = 0; i < n; i++) /* smart case, as in Find */
        if (isupper((unsigned char)query[i]))
            S.icase = false;
    out_clear();
    O.shown = OUT_SEARCH;
    size_t hn = n + (with ? strlen(with) : 0) + 64;
    char *head = malloc(hn);
    if (head) {
        if (with)
            snprintf(head, hn, "> replace \"%s\" with \"%s\"%s", query, with, S.icase ? "" : " (match case)");
        else
            snprintf(head, hn, "> find \"%s\"%s", query, S.icase ? "" : " (match case)");
        out_add_str(head, OUTK_CMD);
        free(head);
    }
    uint64_t t0 = plat_ticks_ms();
    search_dir(&S, A.root, 0);
    char msg[160];
    double secs = (double)(plat_ticks_ms() - t0) / 1000.0;
    if (S.hits == 0)
        snprintf(msg, sizeof msg, "No matches (%.1f s)", secs);
    else
        snprintf(msg, sizeof msg, "%d %s%s in %d file%s%s (%.1f s)", S.hits, with ? "place" : "line",
                 S.hits == 1 ? "" : "s", S.files,
                 S.files == 1 ? "" : "s", S.full ? ", stopped there" : "", secs);
    out_add_str(msg, S.hits ? OUTK_DONE : OUTK_FAIL);
    snprintf(O.status, sizeof O.status, S.hits ? "%d in %d files  F8 next" : "No matches", S.hits, S.files);
    if (with && S.hits) {
        out_add_str(g_change_help, OUTK_CMD);
        CH.active = true;
        CH.rename = false;
        snprintf(CH.old, sizeof CH.old, "%s", query);
        snprintf(CH.with, sizeof CH.with, "%s", with);
        change_status();
    }
    O.tail = false;
    O.top = 0;
    O.sel = S.hits ? 1 : -1;
    O.sel_pending = S.hits > 0;
    out_focus();
}

/* The text to search for: the selection (one line), else the word at the cursor. */
static void search_seed(char *buf, size_t cap)
{
    buf[0] = '\0';
    Tab *t = focused_tab();
    if (t && !O.focused) {
        Doc *d = tab_doc(t);
        Cur *c = primary(t);
        size_t s = cur_min(c), e = cur_max(c);
        if (s == e)
            word_at(d, c->head, &s, &e);
        if (e > s && e - s < cap && buf_line_of(&d->buf, s) == buf_line_of(&d->buf, e)) {
            buf_copy(&d->buf, s, e - s, buf);
            buf[e - s] = '\0';
            return;
        }
    }
    snprintf(buf, cap, "%s", g_search_last);
}

static void cmd_find_in_files(void)
{
    char seed[DLG_TEXT];
    search_seed(seed, sizeof seed);
    dlg_open(DLG_FINDFILES, "Find in Files", seed,
             "All files but vendor/, build/, hidden ones. Smart case. F8: next result");
}

static void cmd_replace_in_files(void)
{
    char seed[DLG_TEXT];
    search_seed(seed, sizeof seed);
    dlg_open(DLG_REPLACEFILES, "Replace in Files", seed,
             "The text to replace. Then its replacement; nothing changes before you have seen the list");
}

static void replace_ask_with(const char *query)
{
    char hint[128];
    snprintf(g_search_last, sizeof g_search_last, "%s", query);
    snprintf(hint, sizeof hint, "Instead of \"%.60s\". Empty: just remove it", query);
    dlg_open(DLG_REPLACEWITH, "Replace With", "", hint);
}

/* ---- rename symbol (F2) ---- */

/* Is path in a folder that searches skip (vendor/, build/...), or outside the folder? */
static bool is_foreign(const char *path)
{
    size_t n = strlen(A.root);
    char *p = dup_str(path);
    bool in = p && strlen(p) > n && (p[n] == '/' || p[n] == '\\');
    if (in) {
        p[n] = '\0';
        in = refs_same_path(p, A.root);
        for (char *s = p + n + 1, *e; in && (e = strpbrk(s, "/\\")) != NULL; s = e + 1) {
            *e = '\0';
            in = !search_skip_dir(s);
        }
    }
    free(p);
    return !in;
}

/* What the name at the cursor is. Says why in the note when it can't be renamed. */
static bool rename_target(Tab *t, RefTarget *rt, CSense *sn)
{
    Doc *d = tab_doc(t);
    size_t s, e;
    memset(rt, 0, sizeof *rt);
    if (!word_at(d, primary(t)->head, &s, &e) || e - s >= sizeof rt->name) {
        snprintf(A.note, sizeof A.note, "No name at the cursor");
        return false;
    }
    if (!d->is_c || !sense_for(t, sn) || !sn->cur) {
        snprintf(A.note, sizeof A.note, "Rename works in C files");
        return false;
    }
    rt->n = e - s;
    buf_copy(&d->buf, s, rt->n, rt->name);
    if (!refs_valid_name(rt->name) || (s > 0 && !code_at(d, s + 1))) {
        snprintf(A.note, sizeof A.note, "No name of a variable, function or type at the cursor");
        return false;
    }
    CRef r = cs_resolve(sn, s, e);
    rt->kind = r.kind;
    rt->off = r.off;
    const CFile *file = r.file;
    if (r.kind == CR_TAG) {
        static const char *const words[] = { "struct", "union", "enum" };
        char tag[160];
        for (int i = -1; i < sn->nfiles && !file; i++)
            for (int k = 0; k < 3 && !file; k++) {
                const CFile *f = i < 0 ? sn->cur : sn->files[i];
                snprintf(tag, sizeof tag, "%s %s", words[k], rt->name);
                file = cfile_find_tag(f, tag) ? f : NULL;
            }
    }
    if (r.kind == CR_MEMBER) {
        snprintf(A.note, sizeof A.note, "Can't tell which struct this %.50s is in", rt->name);
        return false;
    }
    const char *path = file == sn->cur ? d->path : file ? cindex_path(file) : NULL;
    const char *dot = path ? strrchr(path, '.') : NULL;
    bool is_header = dot && (dot[1] == 'h' || dot[1] == 'H');
    rt->is_static = r.kind == CR_GLOBAL && r.decl && r.decl->is_static && !is_header;
    rt->is_type = r.kind == CR_GLOBAL && r.decl && r.decl->kind == CK_TYPEDEF;
    if (!file || (rt->is_static && file != sn->cur)) {
        snprintf(A.note, sizeof A.note, "No declaration of %.60s found", rt->name);
        return false;
    }
    if (!path) {
        snprintf(A.note, sizeof A.note, "%.60s is part of the C library", rt->name);
        return false;
    }
    if (file != sn->cur && is_foreign(path)) {
        snprintf(A.note, sizeof A.note, "%.30s comes from %.30s, outside this project", rt->name, rel_to_root(path));
        return false;
    }
    rt->path = dup_str(path);
    return rt->path != NULL;
}

/* Only the function or file the cursor is in can use it. */
static bool rename_is_local(const RefTarget *rt)
{
    return rt->kind == CR_LOCAL;
}

static void rename_symbol(Tab *t)
{
    RefTarget rt;
    CSense sn;
    if (!rename_target(t, &rt, &sn))
        return;
    static char title[160];
    snprintf(title, sizeof title, "Rename %.60s", rt.name);
    dlg_open(DLG_RENAMESYM, title, rt.name,
             rename_is_local(&rt) ? "A local name: changes it in this function"
             : rt.kind == CR_FIELD ? "A struct member. You see the list of places before anything changes"
                                   : "You see the list of places before anything changes");
    free(rt.path);
}

typedef struct {
    size_t *offs;
    int n, cap;
} UseList;

static void use_add(size_t off, bool sure, void *ctx)
{
    UseList *u = ctx;
    if (!sure)
        return;
    if (u->n == u->cap) {
        int cap = u->cap ? u->cap * 2 : 64;
        size_t *v = realloc(u->offs, (size_t)cap * sizeof *v);
        if (!v)
            return;
        u->offs = v;
        u->cap = cap;
    }
    u->offs[u->n++] = off;
}

/* Is there already something called name where the target is? */
static bool rename_clash(Tab *t, const CSense *sn, const RefTarget *rt, const char *name)
{
    size_t n = strlen(name);
    if (rt->kind == CR_FIELD) {
        for (int i = -1; i < sn->nfiles; i++) {
            const CFile *f = i < 0 ? sn->cur : sn->files[i];
            const char *p = i < 0 ? tab_doc(t)->path : cindex_path(f);
            if (!p || !refs_same_path(p, rt->path))
                continue;
            for (int k = 0; k < f->naggs; k++) {
                bool ours = false, taken = false;
                for (int m = 0; m < f->aggs[k]->nfields; m++) {
                    const CDecl *fd = &f->aggs[k]->fields[m];
                    ours |= fd->name && fd->off == rt->off;
                    taken |= fd->name && strcmp(fd->name, name) == 0;
                }
                if (ours)
                    return taken;
            }
        }
        return false;
    }
    if (rt->kind == CR_TAG)
        return false;
    CScope sc;
    cs_scope_open(&sc, sn, primary(t)->head);
    bool clash = cs_lookup(&sc, name, n) != NULL;
    cs_scope_close(&sc);
    return clash;
}

static void rename_accept(const char *name)
{
    Tab *t = focused_tab();
    if (!t)
        return;
    if (!refs_valid_name(name)) {
        snprintf(A.note, sizeof A.note, "\"%.40s\" can't be a name in C", name);
        return;
    }
    RefTarget rt;
    CSense sn;
    if (!rename_target(t, &rt, &sn))
        return;
    if (strcmp(rt.name, name) == 0)
        goto done;

    bool local = rename_is_local(&rt);
    if (!local) {
        if (O.proc) {
            error_box("Rename", "A build or program is running in the output panel.\n\nStop it first (F9).");
            goto done;
        }
        /* the other files are looked up as they are on disk: they have to agree */
        bool dirty = false;
        for (int i = 0; i < MAX_DOCS; i++)
            dirty |= A.docs[i] && A.docs[i]->is_c && A.docs[i]->modified;
        if (dirty) {
            const char *b[] = { "Save and Go On", "Cancel" };
            if (ask("Rename", "This name can be used in other files too.\n\n"
                              "The C files with unsaved changes have to be saved first.", b, 2) != 0)
                goto done;
            for (int i = 0; i < MAX_DOCS; i++)
                if (A.docs[i] && A.docs[i]->is_c && A.docs[i]->modified && !save_doc(A.docs[i]))
                    goto done;
        }
        cindex_check();
        free(rt.path);
        if (!rename_target(t, &rt, &sn))
            return;
    }
    if (rename_clash(t, &sn, &rt, name)) {
        char msg[400];
        snprintf(msg, sizeof msg, "There is already something called %s here.\n\nRename %s to %s anyway?", name, rt.name, name);
        const char *b[] = { "Cancel", "Rename" };
        if (ask("Rename", msg, b, 2) != 1)
            goto done;
    }

    Doc *d = tab_doc(t);
    if (local) {
        UseList u = { 0 };
        refs_find(&sn, d->path, &rt, rename_path_of, use_add, &u);
        if (u.n)
            change_doc(d, u.offs, u.n, rt.n, name);
        free(u.offs);
        t->follow = true;
        snprintf(A.note, sizeof A.note, "Renamed %d use%s", u.n, u.n == 1 ? "" : "s");
        goto done;
    }

    Search S = { .q = rt.name, .n = rt.n, .target = &rt, .base = &sn, .cur = d->path };
    out_clear();
    O.shown = OUT_SEARCH;
    char msg[400];
    snprintf(msg, sizeof msg, "> rename %s to %s", rt.name, name);
    out_add_str(msg, OUTK_CMD);
    if (rt.is_static)
        rename_text(&S, d->path, buf_contiguous(&d->buf), buf_len(&d->buf));
    else
        search_dir(&S, A.root, 0);
    if (!S.saw_cur) /* a file outside the folder, or in one that isn't searched */
        rename_text(&S, d->path, buf_contiguous(&d->buf), buf_len(&d->buf));
    int unsure = 0;
    for (int i = 0; i < O.n; i++)
        unsure += O.lines[i].hit && O.lines[i].skip;
    int at = snprintf(msg, sizeof msg, "%d place%s in %d file%s%s", S.hits, S.hits == 1 ? "" : "s", S.files,
                      S.files == 1 ? "" : "s", S.full ? ", stopped there" : "");
    if (unsure)
        snprintf(msg + at, sizeof msg - (size_t)at, ". %d not ticked: comments, or places where it may be another %s",
                 unsure, rt.name);
    out_add_str(msg, S.hits ? OUTK_DONE : OUTK_FAIL);
    if (S.hits) {
        out_add_str(g_change_help, OUTK_CMD);
        CH.active = CH.rename = true;
        snprintf(CH.old, sizeof CH.old, "%s", rt.name);
        snprintf(CH.with, sizeof CH.with, "%s", name);
        change_status();
    }
    O.tail = false;
    O.top = 0;
    O.sel = S.hits ? 1 : -1;
    O.sel_pending = S.hits > 0;
    out_focus();
done:
    free(rt.path);
}

/* ---- inline errors and git change marks ------------------------------------------------- *
 * A second after the last edit (and when a file is opened or saved), a copy of the
 * document goes through the compiler's syntax check in the background; the messages show
 * at the ends of their lines. F9's messages show there too. The change marks in the left
 * border compare the document with the version in the last git commit. Both only look at
 * the documents on screen. */

#define CHECK_DELAY_MS 1000
#define CHECK_MAX_SIZE (4u << 20)
#define JOB_MAX_OUTPUT (32u << 20)

typedef struct {
    Proc *proc;
    int doc;            /* index into A.docs */
    unsigned version;   /* of the document when the job started */
    char *out;
    size_t n, cap;
} Job;

typedef struct {
    DiagList live;      /* from the background check */
    DiagList built;     /* from the last F9 */
    bool live_ok;       /* the check works for this file */
    bool told;          /* said that it doesn't */
    uint64_t check_due; /* 0 = nothing to check */
    size_t nlines;      /* line count before the next edit */

    bool want_base;     /* ask git for the committed version */
    int go;             /* F7 (1) or Shift+F7 (-1) was pressed before git answered */
    char *base;         /* that version, LF line ends; NULL = none */
    size_t base_len;
    LineHunk *hunks;    /* base -> document, for hunks_version */
    int nhunks;
    bool hunks_ok;
    unsigned hunks_version;
} FileMarks;

static FileMarks FM[MAX_DOCS];
static Job g_check, g_git;
static bool g_no_compiler[LANG_PYTHON + 1]; /* by Lang: it could not be started, don't try again */

static void job_end(Job *j)
{
    proc_free(j->proc);
    free(j->out);
    memset(j, 0, sizeof *j);
}

/* Collects output; true once the process has ended. */
static bool job_done(Job *j, int *code)
{
    char buf[16384];
    bool ended = proc_exited(j->proc, code);
    long r;
    for (int i = 0; (ended || i < 64) && (r = proc_read(j->proc, buf, sizeof buf)) > 0; i++) {
        if (j->n + (size_t)r > JOB_MAX_OUTPUT)
            break;
        if (j->n + (size_t)r > j->cap) {
            size_t cap = (j->n + (size_t)r) * 2;
            char *p = realloc(j->out, cap);
            if (!p)
                break;
            j->out = p;
            j->cap = cap;
        }
        memcpy(j->out + j->n, buf, (size_t)r);
        j->n += (size_t)r;
    }
    return ended;
}

/* Runs cmd in cedit's settings folder: a program with the compiler's or git's name in
 * the folder being edited must never run by itself. */
static bool job_start(Job *j, const char *cmd, int doc)
{
    char err[256];
    char *dir = plat_config_dir();
    memset(j, 0, sizeof *j);
    if (dir)
        j->proc = proc_start(cmd, dir, err, sizeof err);
    free(dir);
    j->doc = doc;
    j->version = A.docs[doc]->version;
    return j->proc != NULL;
}

/* A command line, built with quoted arguments. */
typedef struct {
    char s[7000];       /* cmd.exe takes 8191 characters */
    size_t n;
    bool ok;
} CmdLine;

static void cmd_put(CmdLine *c, const char *s)
{
    size_t n = strlen(s);
    if (c->n + n >= sizeof c->s) {
        c->ok = false;
        return;
    }
    memcpy(c->s + c->n, s, n + 1);
    c->n += n;
}

/* Adds pre + path as one argument the shell leaves alone. */
static void cmd_arg(CmdLine *c, const char *pre, const char *path)
{
    const char *parts[] = { pre, path };
    cmd_put(c, ON_WINDOWS ? " \"" : " '");
    for (int k = 0; k < 2; k++)
        for (const char *p = parts[k]; *p; p++) {
            char one[2] = { *p, 0 };
            if (ON_WINDOWS && (*p == '%' || *p == '"'))
                c->ok = false; /* cmd.exe would expand it, even in quotes */
            else if (ON_WINDOWS && *p == '\\')
                cmd_put(c, "/"); /* "C:\" would escape the quote */
            else if (!ON_WINDOWS && *p == '\'')
                cmd_put(c, "'\\''");
            else
                cmd_put(c, one);
        }
    cmd_put(c, ON_WINDOWS ? "\"" : "'");
}

static void marks_forget(int i)
{
    FileMarks *f = &FM[i];
    if (g_check.proc && g_check.doc == i)
        job_end(&g_check);
    if (g_git.proc && g_git.doc == i)
        job_end(&g_git);
    diag_clear(&f->live);
    diag_clear(&f->built);
    free(f->base);
    free(f->hunks);
    memset(f, 0, sizeof *f);
}

/* Can this file be checked? Headers can't: many only compile after others. */
static bool checkable(const Doc *d)
{
    const char *dot = strrchr(d->path, '.');
    if (d->lang == LANG_PYTHON)
        return !g_no_compiler[LANG_PYTHON];
    return d->is_c && dot && (strcmp(dot, ".c") == 0 || is_cpp(d->path)) && !g_no_compiler[LANG_C];
}

static void marks_check_soon(int i, int delay)
{
    if (A.inline_errors && checkable(A.docs[i]))
        FM[i].check_due = plat_ticks_ms() + (uint64_t)delay;
}

/* The compiler messages of the last build for doc i. */
static void marks_from_build(int i)
{
    FileMarks *f = &FM[i];
    diag_clear(&f->built);
    if (O.shown != OUT_BUILD)
        return;
    for (int k = 0; k < O.n; k++) {
        const OutLine *l = &O.lines[k];
        if (!l->file || (l->kind != LOC_ERROR && l->kind != LOC_WARNING) || l->line < 1)
            continue;
        char *full = plat_full_path(l->file);
        if (full && strcmp(full, A.docs[i]->path) == 0) {
            char msg[400];
            diag_message(l->text, msg, sizeof msg);
            diag_add(&f->built, (size_t)l->line - 1, l->col, l->kind, msg);
        }
        free(full);
    }
}

static void marks_opened(int i)
{
    marks_forget(i);
    FM[i].want_base = true;
    FM[i].nlines = buf_line_count(&A.docs[i]->buf);
    marks_from_build(i);
    marks_check_soon(i, 0);
}

/* Files may have been committed or changed outside cedit. */
static void marks_refresh_git(void)
{
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i])
            FM[i].want_base = true;
}

/* From on_doc_change: messages move with their lines until the next check. */
static void marks_edited(Doc *d, size_t pos)
{
    for (int i = 0; i < MAX_DOCS; i++) {
        if (A.docs[i] != d)
            continue;
        FileMarks *f = &FM[i];
        size_t now = buf_line_count(&d->buf), before = f->nlines, line = buf_line_of(&d->buf, pos);
        f->nlines = now;
        diag_edit(&f->live, line, before > now ? before - now : 0, now > before ? now - before : 0);
        if (f->live_ok)
            diag_clear(&f->built); /* the check has newer news */
        else
            diag_edit(&f->built, line, before > now ? before - now : 0, now > before ? now - before : 0);
        marks_check_soon(i, CHECK_DELAY_MS);
    }
}

/* The message to show for a line, or NULL. */
static const Diag *marks_diag(int i, size_t line)
{
    if (!A.inline_errors)
        return NULL;
    const Diag *a = diag_at(&FM[i].live, line), *b = diag_at(&FM[i].built, line);
    return !a ? b : b && b->kind > a->kind ? b : a;
}

/* ---- the compiler check ---- */

/* The copy that is checked: check-<process id>.c in the settings folder. */
static char *check_file(const Doc *d, char *base, size_t cap)
{
    snprintf(base, cap, "check-%ld%s", proc_self_pid(),
             d->lang == LANG_PYTHON ? ".py" : is_cpp(d->path) ? ".cpp" : ".c");
    char *dir = plat_config_dir(), *p = dir ? path_join(dir, base) : NULL;
    free(dir);
    return p;
}

static void check_add_dir(const char *dir, void *ctx)
{
    CmdLine *c = ctx, before = *c;
    cmd_put(c, " -idirafter"); /* after the system's folders: a project's own <string.h> stays out */
    cmd_arg(c, "", dir);
    if (!c->ok || c->n > sizeof c->s - 1200) /* no room, or a name cmd.exe can't take: skip it */
        *c = before;
}

static void check_start(int i)
{
    Doc *d = A.docs[i];
    FM[i].check_due = 0;
    size_t len = buf_len(&d->buf);
    if (len > CHECK_MAX_SIZE)
        return;
    char base[64], err[256];
    char *copy = check_file(d, base, sizeof base), *dir = path_dir(d->path);
    CmdLine c = { "", 0, true };
    if (d->lang == LANG_PYTHON) { /* -I: nothing is imported from the current folder */
        cmd_put(&c, ON_WINDOWS ? "python" : "python3");
        cmd_put(&c, " -I -c \"import ast,sys;ast.parse(open(sys.argv[1],'rb').read(),sys.argv[1])\"");
    } else {
        cmd_put(&c, is_cpp(d->path) ? "g++" : "gcc");
        cmd_put(&c, " -fsyntax-only -Wall -iquote");
        cmd_arg(&c, "", dir ? dir : ".");
        CSense sn;
        if (sense_doc(d, &sn))
            cindex_include_dirs(check_add_dir, &c);
    }
    if (copy)
        cmd_arg(&c, "", copy);
    if (copy && dir && c.ok && plat_write_file_atomic(copy, buf_contiguous(&d->buf), len, err, sizeof err) &&
        !job_start(&g_check, c.s, i))
        plat_remove(copy);
    free(copy);
    free(dir);
}

static void check_finish(int code)
{
    int i = g_check.doc;
    Doc *d = A.docs[i];
    FileMarks *f = &FM[i];
    char base[64], missing[128];
    char *copy = check_file(d, base, sizeof base);
    if (copy)
        plat_remove(copy);
    free(copy);
    if (d->version == g_check.version && A.inline_errors) { /* else: edited meanwhile, it runs again */
        DiagList l = { 0 };
        diag_parse(&l, g_check.out ? g_check.out : "", g_check.n, base, missing, sizeof missing);
        char note[sizeof A.note] = "";
        f->live_ok = !missing[0] && (code == 0 || l.n > 0);
        if (missing[0])
            snprintf(note, sizeof note, "No errors as you type: %.30s not found (F9 builds)", missing);
        else if (!f->live_ok && !strstr(g_check.out ? g_check.out : "", "error")) {
            /* nothing about the code at all: the compiler isn't there */
            g_no_compiler[d->lang] = true;
            snprintf(note, sizeof note, "No errors as you type: %s not found",
                     d->lang == LANG_PYTHON ? "python" : is_cpp(d->path) ? "g++" : "gcc");
        }
        if (!f->live_ok)
            diag_clear(&l);
        else
            diag_clear(&f->built);
        if (note[0] && !f->told) {
            snprintf(A.note, sizeof A.note, "%s", note);
            f->told = true;
        }
        diag_clear(&f->live);
        f->live = l;
    }
    job_end(&g_check);
}

/* ---- git ---- */

static void base_start(int i)
{
    Doc *d = A.docs[i];
    FM[i].want_base = false;
    char *dir = path_dir(d->path);
    CmdLine c = { "", 0, true };
    cmd_put(&c, "git -C");
    cmd_arg(&c, "", dir ? dir : ".");
    cmd_put(&c, " cat-file blob");
    cmd_arg(&c, "HEAD:./", d->name);
    if (dir && c.ok)
        job_start(&g_git, c.s, i);
    free(dir);
}

static void base_finish(int code)
{
    FileMarks *f = &FM[g_git.doc];
    free(f->base);
    f->base = NULL;
    f->hunks_ok = false;
    if (code == 0 && (g_git.out || (g_git.out = malloc(1)))) { /* as the document holds it: no BOM, LF */
        char *s = g_git.out;
        size_t r = g_git.n >= 3 && memcmp(s, "\xEF\xBB\xBF", 3) == 0 ? 3 : 0, w = 0;
        for (; r < g_git.n; r++)
            if (s[r] != '\r' || r + 1 >= g_git.n || s[r + 1] != '\n')
                s[w++] = s[r];
        f->base = s;
        f->base_len = w;
        g_git.out = NULL;
    }
    job_end(&g_git);
}

/* What changed in doc i since the last commit; 0 when it isn't in one. */
static int marks_hunks(int i, const LineHunk **out)
{
    FileMarks *f = &FM[i];
    Doc *d = A.docs[i];
    *out = NULL;
    if (!A.git_marks || !f->base)
        return 0;
    if (!f->hunks_ok || f->hunks_version != d->version) {
        free(f->hunks);
        f->hunks = NULL;
        f->nhunks = 0;
        linediff(f->base, f->base_len, buf_contiguous(&d->buf), buf_len(&d->buf), &f->hunks, &f->nhunks);
        f->hunks_ok = true;
        f->hunks_version = d->version;
    }
    *out = f->hunks;
    return f->nhunks;
}

/* The mark in the left border next to a line: 0 = none. */
static uint32_t marks_change(const LineHunk *h, int n, size_t line, size_t nlines, uint32_t *color)
{
    for (int k = 0; k < n && h[k].b0 <= line + 1; k++) {
        if (h[k].b0 == h[k].b1) { /* deleted lines: at the top of the line after them */
            if (h[k].b0 == line || (h[k].b0 >= nlines && line + 1 == nlines)) {
                *color = A.theme->deleted;
                return h[k].b0 == line ? 0x2580u : 0x2584u; /* ▀ ▄ */
            }
        } else if (line >= h[k].b0 && line < h[k].b1) {
            *color = h[k].a0 == h[k].a1 ? A.theme->added : A.theme->changed;
            return 0x258Cu; /* ▌ */
        }
    }
    return 0;
}

/* ---- moving between them ---- */

static void marks_go(Tab *t, size_t line, long col)
{
    Doc *d = tab_doc(t);
    size_t nl = buf_line_count(&d->buf);
    line = line < nl ? line : nl - 1;
    size_t pos = indent_end(d, line);
    if (col > 0) {
        pos = buf_line_start(&d->buf, line) + (size_t)col - 1;
        pos = pos < buf_line_end(&d->buf, line) ? pos : buf_line_end(&d->buf, line);
    }
    nav_record();
    show_at(d->path, pos, 0, 0);
}

/* F7 / Shift+F7: the next or previous change since the last commit. */
static void goto_change(Tab *t, bool forward)
{
    const LineHunk *h;
    int n = marks_hunks(t->doc, &h);
    if (A.git_marks && !FM[t->doc].base && (FM[t->doc].want_base || (g_git.proc && g_git.doc == t->doc))) {
        FM[t->doc].go = forward ? 1 : -1; /* marks_tick goes there once git has answered */
        return;
    }
    if (n == 0) {
        snprintf(A.note, sizeof A.note, !A.git_marks ? "Git change marks are off"
                 : FM[t->doc].base ? "No changes since the last commit" : "This file isn't in a git commit");
        return;
    }
    size_t line = buf_line_of(&tab_doc(t)->buf, primary(t)->head), last = buf_line_count(&tab_doc(t)->buf) - 1;
    int best = forward ? 0 : n - 1; /* around the end */
    for (int k = 0; k < n; k++) {
        size_t at = h[k].b0 < last ? h[k].b0 : last;
        if (forward && at > line) {
            best = k;
            break;
        }
        if (!forward && at < line)
            best = k;
    }
    marks_go(t, h[best].b0, 0);
}

/* F8 without a build: the next or previous message in this file. */
static void goto_diag(Tab *t, bool forward)
{
    size_t line = buf_line_of(&tab_doc(t)->buf, primary(t)->head);
    const Diag *first = NULL, *last = NULL, *before = NULL, *after = NULL;
    const DiagList *lists[] = { &FM[t->doc].live, &FM[t->doc].built };
    for (int k = 0; k < 2 && A.inline_errors; k++)
        for (int i = 0; i < lists[k]->n; i++) {
            const Diag *g = &lists[k]->v[i];
            if (!first || g->line < first->line)
                first = g;
            if (!last || g->line > last->line)
                last = g;
            if (g->line < line && (!before || g->line > before->line))
                before = g;
            if (g->line > line && (!after || g->line < after->line))
                after = g;
        }
    const Diag *to = forward ? (after ? after : first) : (before ? before : last);
    if (to)
        marks_go(t, to->line, to->col);
    else
        snprintf(A.note, sizeof A.note, "No errors");
}

/* ---- running ---- */

/* The document each pane shows, or -1. */
static int shown_doc(int pane)
{
    Pane *p = &A.panes[pane];
    return pane < pane_count() && p->ntabs ? p->tabs[p->active].doc : -1;
}

/* From app_poll: collects finished jobs and starts due ones. True if the screen changed. */
static bool marks_tick(void)
{
    bool changed = false;
    int code = 0;
    if (g_check.proc && job_done(&g_check, &code)) {
        check_finish(code);
        changed = true;
    }
    if (g_git.proc && job_done(&g_git, &code)) {
        base_finish(code);
        changed = true;
    }
    for (int p = 0; p < MAX_PANES; p++) {
        int i = shown_doc(p);
        if (i < 0)
            continue;
        if (!g_check.proc && FM[i].check_due && plat_ticks_ms() >= FM[i].check_due)
            check_start(i);
        if (!g_git.proc && A.git_marks && FM[i].want_base)
            base_start(i);
        if (FM[i].go && !FM[i].want_base && !(g_git.proc && g_git.doc == i)) {
            bool forward = FM[i].go > 0;
            FM[i].go = 0;
            Tab *t = focused_tab();
            if (t && t->doc == i)
                goto_change(t, forward);
            changed = true;
        }
    }
    return changed;
}

/* Milliseconds until marks_tick has something to do, or -1. */
static int marks_timeout(uint64_t now)
{
    if (g_check.proc || g_git.proc)
        return 30;
    int t = -1;
    for (int p = 0; p < MAX_PANES; p++) {
        int i = shown_doc(p);
        if (i < 0)
            continue;
        if (A.git_marks && FM[i].want_base)
            return 0;
        if (FM[i].check_due) {
            int left = FM[i].check_due > now ? (int)(FM[i].check_due - now) : 0;
            t = t < 0 || left < t ? left : t;
        }
    }
    return t;
}

static void marks_shutdown(void)
{
    if (g_check.proc) {
        char base[64];
        char *copy = check_file(A.docs[g_check.doc], base, sizeof base);
        job_end(&g_check);
        if (copy)
            plat_remove(copy);
        free(copy);
    }
    for (int i = 0; i < MAX_DOCS; i++)
        marks_forget(i);
}

static void set_inline_errors(bool on)
{
    A.inline_errors = on;
    for (int i = 0; i < MAX_DOCS; i++) {
        FM[i].check_due = 0;
        diag_clear(&FM[i].live);
        if (A.docs[i])
            marks_check_soon(i, 0);
    }
}

static void cmd_inline_errors(void) { set_inline_errors(!A.inline_errors); }
static void cmd_git_marks(void) { A.git_marks = !A.git_marks; }
static void next_change_tab(Tab *t) { goto_change(t, true); }
static void prev_change_tab(Tab *t) { goto_change(t, false); }

/* ---- go to symbol (Ctrl+Shift+G): the functions, types and globals of this file ---- */

static void sym_add(const char *name, size_t n, const char *detail, size_t off)
{
    if (D.nfiles == D.files_cap) {
        int cap = D.files_cap ? D.files_cap * 2 : 256;
        char **f = realloc(D.files, (size_t)cap * sizeof *f);
        if (f)
            D.files = f;
        Symbol *s = realloc(D.syms, (size_t)cap * sizeof *s);
        if (s)
            D.syms = s;
        if (!f || !s)
            return;
        D.files_cap = cap;
    }
    char *copy = malloc(n + 1), *det = dup_str(detail);
    if (!copy || !det) {
        free(copy);
        free(det);
        return;
    }
    memcpy(copy, name, n);
    copy[n] = '\0';
    D.files[D.nfiles] = copy;
    D.syms[D.nfiles++] = (Symbol){ det, off };
}

/* Declarations the C parser doesn't list by position, and all of Python's: lines that
 * start with one of the words and a name. */
static void sym_scan(const char *text, size_t len, bool python)
{
    static const char *const c_kw[] = { "struct", "union", "enum", NULL };
    static const char *const py_kw[] = { "def", "class", NULL };
    for (size_t i = 0; i < len;) {
        const char *s = text + i, *nl = memchr(s, '\n', len - i), *e = nl ? nl : text + len, *p = s;
        i = (size_t)(e - text) + 1;
        while (python && p < e && (*p == ' ' || *p == '\t'))
            p++;
        const char *line = p;
        const char *lead = python ? "async " : "static ";
        if ((size_t)(e - p) > strlen(lead) && strncmp(p, lead, strlen(lead)) == 0)
            p += strlen(lead);
        for (const char *const *kw = python ? py_kw : c_kw; *kw; kw++) {
            size_t n = strlen(*kw);
            if ((size_t)(e - p) <= n || strncmp(p, *kw, n) != 0 || p[n] != ' ')
                continue;
            const char *a = p + n;
            while (a < e && *a == ' ')
                a++;
            const char *b = a;
            while (b < e && is_word_byte(*b))
                b++;
            const char *r = b;
            while (r < e && (*r == ' ' || *r == '\t' || *r == '\r'))
                r++;
            if (b == a || (!python && r < e && *r != '{')) /* a variable or function of that type */
                break;
            char det[200];
            snprintf(det, sizeof det, "%.*s", (int)((python ? e : b) - line < 199 ? (python ? e : b) - line : 199), line);
            sym_add(a, (size_t)(b - a), det, (size_t)(a - text));
            break;
        }
    }
}

static void collect_symbols(Tab *t)
{
    Doc *d = tab_doc(t);
    size_t len = buf_len(&d->buf);
    if (d->lang == LANG_PYTHON) {
        sym_scan(buf_contiguous(&d->buf), len, true);
        return;
    }
    CSense sn;
    if (!d->is_c || !sense_doc(d, &sn) || !sn.cur)
        return;
    const CFile *f = sn.cur;
    bool *body = calloc((size_t)f->ndecls + 1, sizeof *body);
    if (!body)
        return;
    for (int i = 0; i < f->nbodies; i++)
        if (f->bodies[i].fn >= 0 && f->bodies[i].fn < f->ndecls)
            body[f->bodies[i].fn] = true;
    for (int i = 0; i < f->ndecls; i++) {
        const CDecl *c = &f->decls[i];
        if (!c->name || (c->kind != CK_FUNC && c->kind != CK_VAR && c->kind != CK_TYPEDEF && c->kind != CK_MACRO))
            continue;
        bool skip = false; /* a prototype of a function that is further down */
        if (c->kind == CK_FUNC && !body[i])
            for (const CDecl *o = cfile_find(f, c->name, strlen(c->name)); o && !skip; o = cfile_next(f, o))
                skip = o->kind == CK_FUNC && body[o - f->decls];
        if (skip)
            continue;
        char det[256];
        cs_detail(c, det, sizeof det);
        sym_add(c->name, strlen(c->name), c->kind == CK_MACRO && !c->is_func ? "#define" : det, c->off);
    }
    free(body);
    sym_scan(sn.text, sn.len, false);
}

static int cmp_symbol(const void *a, const void *b)
{
    size_t x = D.syms[*(const int *)a].off, y = D.syms[*(const int *)b].off;
    return x < y ? -1 : x > y;
}

static void cmd_goto_symbol(void)
{
    Tab *t = focused_tab();
    if (!t)
        return;
    dlg_open(DLG_SYMBOL, "Go to Symbol", "", "");
    collect_symbols(t);
    if (D.nfiles == 0) {
        dlg_close();
        snprintf(A.note, sizeof A.note, tab_doc(t)->is_c || tab_doc(t)->lang == LANG_PYTHON ? "No functions or types in this file"
                                                         : "Go to Symbol works in C and Python files");
        return;
    }
    /* in file order, whatever order they were found in */
    int *order = malloc((size_t)D.nfiles * sizeof *order);
    char **files = malloc((size_t)D.nfiles * sizeof *files);
    Symbol *syms = malloc((size_t)D.nfiles * sizeof *syms);
    if (order && files && syms) {
        for (int i = 0; i < D.nfiles; i++)
            order[i] = i;
        qsort(order, (size_t)D.nfiles, sizeof *order, cmp_symbol);
        for (int i = 0; i < D.nfiles; i++) {
            files[i] = D.files[order[i]];
            syms[i] = D.syms[order[i]];
        }
        memcpy(D.files, files, (size_t)D.nfiles * sizeof *files);
        memcpy(D.syms, syms, (size_t)D.nfiles * sizeof *syms);
    }
    free(order);
    free(files);
    free(syms);
    dlg_filter();
    for (int i = 0; i < D.nshown && D.syms[i].off <= primary(t)->head; i++)
        D.sel = i; /* start at the one the cursor is in */
}

/* F12 on an #include line opens that header. False if the line isn't one. */
static bool goto_include(Tab *t)
{
    Doc *d = tab_doc(t);
    if (!d->is_c)
        return false;
    const char *p;
    get_line(d, buf_line_of(&d->buf, primary(t)->head), &p);
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p++ != '#')
        return false;
    while (*p == ' ' || *p == '\t')
        p++;
    if (strncmp(p, "include", 7) != 0)
        return false;
    p += 7;
    while (*p == ' ' || *p == '\t')
        p++;
    const char *e = *p == '<' ? strchr(p, '>') : *p == '"' ? strchr(p + 1, '"') : NULL;
    if (!e)
        return false;
    bool angle = *p == '<';
    char name[256];
    snprintf(name, sizeof name, "%.*s", (int)(e - p - 1 < 255 ? e - p - 1 : 255), p + 1);
    CSense sn;
    sense_doc(d, &sn); /* brings the list of headers up to date */
    char *path = cindex_include(d->path, name, angle);
    if (path) {
        nav_record();
        show_at(path, 0, 0, 0);
    } else {
        snprintf(A.note, sizeof A.note, "%.50s isn't in this folder", name);
    }
    free(path);
    return true;
}

/* ---- folding (Ctrl+Shift+[ and ]) ---- */

static void doc_ranges(Doc *d, Folds *out)
{
    fold_ranges(d->lang, buf_contiguous(&d->buf), buf_len(&d->buf), TAB_WIDTH, out);
}

/* Cursors on lines that are hidden now go to the line that is left of them. */
static void fold_cursors(Tab *t)
{
    Doc *d = tab_doc(t);
    for (int i = 0; i < t->ncurs; i++) {
        size_t head = folds_hiding(&t->folds, buf_line_of(&d->buf, t->curs[i].head));
        if (head != SIZE_MAX) {
            size_t pos = indent_end(d, head);
            t->curs[i].head = t->curs[i].anchor = pos;
            t->curs[i].goal = col_of(d, pos);
        }
    }
    normalize(t);
    t->fold_lines = buf_line_count(&d->buf);
    t->follow = true;
}

/* Folds the innermost block around the cursor that isn't folded yet. */
static void fold_tab(Tab *t)
{
    Doc *d = tab_doc(t);
    size_t line = buf_line_of(&d->buf, primary(t)->head);
    Folds r;
    doc_ranges(d, &r);
    int best = -1;
    for (int i = 0; i < r.n && r.v[i].head <= line; i++)
        if (line <= r.v[i].end && folds_at(&t->folds, r.v[i].head) < 0)
            best = i;
    if (best >= 0 && folds_add(&t->folds, r.v[best].head, r.v[best].end))
        fold_cursors(t);
    else
        snprintf(A.note, sizeof A.note, "Nothing to fold here");
    folds_free(&r);
}

static void unfold_tab(Tab *t)
{
    int i = folds_at(&t->folds, buf_line_of(&tab_doc(t)->buf, primary(t)->head));
    if (i >= 0)
        folds_remove(&t->folds, i);
    else
        snprintf(A.note, sizeof A.note, "Nothing is folded on this line");
}

static void fold_all_tab(Tab *t)
{
    folds_free(&t->folds);
    doc_ranges(tab_doc(t), &t->folds);
    fold_cursors(t);
}

static void unfold_all_tab(Tab *t)
{
    folds_free(&t->folds);
    t->follow = true;
}

/* A click next to the line number, or on the [...] of a folded line. */
static bool fold_click(Pane *p, Tab *t, size_t line, int cx)
{
    Doc *d = tab_doc(t);
    int i = folds_at(&t->folds, line);
    int mark = p->text_x + col_of(d, buf_line_end(&d->buf, line)) - t->left + 1;
    bool gutter = p->gutter_w && cx == p->text_x - 1;
    if (i >= 0 && (gutter || (cx >= mark && cx < mark + (int)sizeof FOLD_MARK - 1))) {
        folds_remove(&t->folds, i);
        return true;
    }
    if (i < 0 && gutter) {
        Folds r;
        doc_ranges(d, &r);
        int k = folds_at(&r, line);
        if (k >= 0 && folds_add(&t->folds, line, r.v[k].end))
            fold_cursors(t);
        folds_free(&r);
        t->follow = false;
        return k >= 0;
    }
    return false;
}

/* ---- go to definition (F12) ---- */

static void goto_definition(Tab *t)
{
    Doc *d = tab_doc(t);
    size_t head = primary(t)->head, s, e;
    if (goto_include(t))
        return;
    if (!word_at(d, head, &s, &e)) {
        snprintf(A.note, sizeof A.note, "No name at the cursor");
        return;
    }
    char name[64];
    size_t nn = e - s < sizeof name - 1 ? e - s : sizeof name - 1;
    buf_copy(&d->buf, s, nn, name);
    name[nn] = '\0';
    CSense sn;
    if (!d->is_c || !sense_for(t, &sn)) {
        snprintf(A.note, sizeof A.note, "Go to definition works in C files");
        return;
    }
    CDef def;
    if (!cs_definition(&sn, s, e, &def)) {
        snprintf(A.note, sizeof A.note, "No declaration of %s found", name);
        return;
    }
    const char *path = def.file == sn.cur ? d->path : cindex_path(def.file);
    if (!path) {
        snprintf(A.note, sizeof A.note, "%s is part of the C library", name);
        return;
    }
    char *p = dup_str(path); /* the index may change while the file opens */
    if (!p)
        return;
    if (def.file == sn.cur && def.off == s) {
        free(p);
        snprintf(A.note, sizeof A.note, "This is the only declaration of %s", name);
        return;
    }
    nav_record();
    show_at(p, def.off, 0, 0);
    free(p);
}

static void cmd_build(void) { out_begin(true, false); }
static void cmd_build_run(void) { out_begin(true, true); }
static void cmd_run(void) { out_begin(false, true); }
static void cmd_stop(void) { out_stop(); }
static void cmd_next_error(void) { out_next_error(true); }
static void cmd_prev_error(void) { out_next_error(false); }
static void cmd_toggle_output(void) { out_toggle(); }

static void cmd_set_build_command(void)
{
    char hint[256];
    snprintf(hint, sizeof hint, "$file $name $dir = the current file.  Empty = %s", default_build());
    dlg_open(DLG_BUILDCMD, "Build Command (F9)", build_command(), hint);
}

static void cmd_set_run_command(void)
{
    char hint[256];
    snprintf(hint, sizeof hint, "$file $name $dir = the current file.  Empty = %s", default_run());
    dlg_open(DLG_RUNCMD, "Run Command (Ctrl+F9)", run_command(), hint);
}

/* ---- commands (also listed in the palette) ---- */

static void cmd_quick_open(void)
{
    dlg_open(DLG_QUICKOPEN, "Open File", NULL, NULL);
}

static void cmd_open_recent(void)
{
    dlg_open(DLG_RECENT, "Recent Files", NULL, NULL);
}

static void cmd_open_folder(void)
{
    dlg_open(DLG_FOLDER, "Open Folder", NULL, "Pick a recent folder, or type a path (full, or next to this folder)");
}

static void cmd_palette(void)
{
    dlg_open(DLG_PALETTE, "Commands", NULL, NULL);
}

static void cmd_goto_line(void)
{
    Tab *t = focused_tab();
    if (!t)
        return;
    char hint[96];
    snprintf(hint, sizeof hint, "Line number (1-%zu), or line:column",
             buf_line_count(&tab_doc(t)->buf));
    dlg_open(DLG_GOTO, "Go to Line", NULL, hint);
}

static void cmd_save_as(void)
{
    Tab *t = focused_tab();
    if (t)
        dlg_open(DLG_SAVEAS, "Save As", tab_doc(t)->path, "Full path, or relative to the explorer folder");
}

static void open_new_dialog(int kind, const char *title)
{
    char *dir = target_folder();
    if (!dir)
        return;
    char hint[300];
    snprintf(hint, sizeof hint, "In %s", strcmp(dir, A.root) == 0 ? explorer_row(0).name : rel_to_root(dir));
    dlg_open(kind, title, NULL, hint);
    D.target = dir;
}

static void cmd_new_file(void)
{
    open_new_dialog(DLG_NEWFILE, "New File");
}

static void cmd_new_folder(void)
{
    open_new_dialog(DLG_NEWFOLDER, "New Folder");
}

static void cmd_rename(void)
{
    ExpRow e = explorer_row(A.side_sel);
    if (!e.path || A.side_sel == 0)
        return; /* not the root folder */
    dlg_open(DLG_RENAME, "Rename", e.name, rel_to_root(e.path));
    D.target = dup_str(e.path);
}

static void cmd_delete(void)
{
    ExpRow e = explorer_row(A.side_sel);
    if (!e.path || A.side_sel == 0)
        return;
    char msg[800];
    snprintf(msg, sizeof msg, "Delete %s%s?\n\nThis can't be undone.", rel_to_root(e.path),
             e.is_dir ? " and everything in it" : "");
    const char *b[] = { "Delete", "Cancel" };
    if (ask("Delete", msg, b, 2) != 0)
        return;
    char *path = dup_str(e.path);
    if (!path)
        return;
    if (!plat_remove(path)) {
        snprintf(msg, sizeof msg, "Could not delete %s.\n\n%s", path, plat_last_error());
        error_box("Delete", msg);
    }
    /* open documents of deleted files stay open; saving creates them again */
    size_t n = strlen(path);
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] && strncmp(A.docs[i]->path, path, n) == 0 &&
            (!A.docs[i]->path[n] || A.docs[i]->path[n] == '/' || A.docs[i]->path[n] == '\\'))
            A.docs[i]->is_new = true;
    free(path);
    files_changed();
    A.side_sel = clampi(A.side_sel, 0, explorer_count() - 1);
    A.side_follow = true;
}

/* Reloads a document from disk, keeping every view's cursors where they were. */
static void reload_doc(int di)
{
    Doc *d = A.docs[di];
    Cur *saved[MAX_PANES][MAX_TABS] = { { 0 } };
    for (int p = 0; p < MAX_PANES; p++)
        for (int i = 0; i < A.panes[p].ntabs; i++) {
            Tab *t = &A.panes[p].tabs[i];
            if (t->doc == di && (saved[p][i] = malloc((size_t)t->ncurs * sizeof *t->curs)))
                memcpy(saved[p][i], t->curs, (size_t)t->ncurs * sizeof *t->curs);
        }
    char err[512];
    if (!doc_reload(d, err, sizeof err))
        error_box("Reload failed", err);
    size_t len = buf_len(&d->buf);
    for (int p = 0; p < MAX_PANES; p++)
        for (int i = 0; i < A.panes[p].ntabs; i++) {
            Tab *t = &A.panes[p].tabs[i];
            if (!saved[p][i])
                continue;
            memcpy(t->curs, saved[p][i], (size_t)t->ncurs * sizeof *t->curs);
            for (int k = 0; k < t->ncurs; k++) {
                Cur *c = &t->curs[k];
                c->head = c->head > len ? len : c->head;
                c->anchor = c->anchor > len ? len : c->anchor;
                /* don't leave a cursor inside a UTF-8 character */
                while (c->head > 0 && c->head < len && ((unsigned char)buf_at(&d->buf, c->head) & 0xC0) == 0x80)
                    c->head--;
                while (c->anchor > 0 && c->anchor < len && ((unsigned char)buf_at(&d->buf, c->anchor) & 0xC0) == 0x80)
                    c->anchor--;
                c->goal = col_of(d, c->head);
            }
            normalize(t);
            free(saved[p][i]);
        }
}

/* When cedit gets focus back: pick up files changed by other programs. */
static void check_disk_changes(void)
{
    for (int i = 0; i < MAX_DOCS; i++) {
        Doc *d = A.docs[i];
        if (!d || !doc_changed_on_disk(d))
            continue;
        if (d->modified) {
            char msg[700];
            snprintf(msg, sizeof msg,
                     "%s was changed by another program.\n\nReload it? Your unsaved changes here "
                     "would be lost (Undo brings them back).", d->name);
            const char *b[] = { "Reload", "Keep Mine" };
            if (ask("File changed on disk", msg, b, 2) != 0) {
                d->disk_stamp = plat_file_mtime(d->path); /* don't ask again for this change */
                continue;
            }
        }
        reload_doc(i);
    }
}

static void cmd_reload(void)
{
    Tab *t = focused_tab();
    if (!t || tab_doc(t)->is_new)
        return;
    if (tab_doc(t)->modified) {
        const char *b[] = { "Reload", "Cancel" };
        if (ask("Reload", "Discard your unsaved changes and reload the file?\n\n(Undo brings them back.)", b, 2) != 0)
            return;
    }
    reload_doc(t->doc);
}

static void cmd_save(void)
{
    Tab *t = focused_tab();
    if (t)
        save_doc(tab_doc(t));
}

static void cmd_save_all(void)
{
    for (int i = 0; i < MAX_DOCS; i++)
        if (A.docs[i] && A.docs[i]->modified && !save_doc(A.docs[i]))
            return;
}

static void with_tab(void (*fn)(Tab *))
{
    Tab *t = focused_tab();
    if (t)
        fn(t);
}

static void undo_tab(Tab *t) { undo_redo(t, false); }
static void redo_tab(Tab *t) { undo_redo(t, true); }
static void select_all_tab(Tab *t) { set_single(t, 0, buf_len(&tab_doc(t)->buf)); }
static void indent_tab(Tab *t) { indent_lines(t, false); }
static void outdent_tab(Tab *t) { indent_lines(t, true); }
static void cursor_above_tab(Tab *t) { add_cursor_vertical(t, false); }
static void cursor_below_tab(Tab *t) { add_cursor_vertical(t, true); }

static void cmd_undo(void) { with_tab(undo_tab); }
static void cmd_redo(void) { with_tab(redo_tab); }
static void cmd_select_all(void) { with_tab(select_all_tab); }
static void cmd_comment(void) { with_tab(toggle_comment); }
static void cmd_indent(void) { with_tab(indent_tab); }
static void cmd_outdent(void) { with_tab(outdent_tab); }
static void cmd_cursor_above(void) { with_tab(cursor_above_tab); }
static void cmd_cursor_below(void) { with_tab(cursor_below_tab); }
static void cmd_next_occurrence(void) { with_tab(select_next_occurrence); }
static void cmd_bracket(void) { with_tab(jump_to_bracket); }
static void cmd_find(void) { A.find.replace = false; open_find(); }
static void cmd_replace(void) { open_replace(); }
static void cmd_close_tab(void) { close_focused_tab(); }
static void cmd_theme_classic(void) { A.theme = &theme_classic; }
static void cmd_theme_dark(void) { A.theme = &theme_dark; }
static void cmd_theme_visual(void) { A.theme = &theme_visual; }
static void cmd_theme_studio(void) { A.theme = &theme_studio; }
static void cmd_line_numbers(void) { A.line_numbers = !A.line_numbers; }
static void cmd_focus_explorer(void) { toggle_explorer_focus(); }
static void cmd_refresh(void) { files_changed(); marks_refresh_git(); }
static void cmd_font_ibm(void) { render_set_font(render_font_by_name("IBM")); }
static void cmd_font_terminus(void) { render_set_font(render_font_by_name("Terminus")); }
static void cmd_font_bigger(void) { render_set_step(render_step() + 1); }
static void cmd_font_smaller(void) { render_set_step(render_step() - 1); }
static void cmd_font_default(void) { render_set_step(render_default_step(plat_display_scale())); }
static void cmd_fullscreen(void) { plat_toggle_fullscreen(); }
static void cmd_crt(void) { render_set_crt(!render_crt()); }
static void cmd_complete(void) { ac_update(true); }
static void cmd_param_hint(void) { SG.hidden = false; }
static void cmd_quit(void) { A.quit = true; }
static void move_up_tab(Tab *t) { move_lines(t, false); }
static void move_down_tab(Tab *t) { move_lines(t, true); }
static void cmd_move_up(void) { with_tab(move_up_tab); }
static void cmd_move_down(void) { with_tab(move_down_tab); }
static void cmd_duplicate(void) { with_tab(duplicate_lines); }
static void cmd_delete_lines(void) { with_tab(delete_lines); }
static void cmd_next_change(void) { with_tab(next_change_tab); }
static void cmd_prev_change(void) { with_tab(prev_change_tab); }
static void cmd_fold(void) { with_tab(fold_tab); }
static void cmd_unfold(void) { with_tab(unfold_tab); }
static void cmd_fold_all(void) { with_tab(fold_all_tab); }
static void cmd_unfold_all(void) { with_tab(unfold_all_tab); }
static void cmd_rename_symbol(void) { with_tab(rename_symbol); }
static void cmd_goto_definition(void) { with_tab(goto_definition); }
static void cmd_back(void) { nav_go(false); }
static void cmd_forward(void) { nav_go(true); }

static void trim_tab(Tab *t)
{
    int n = tidy_doc(tab_doc(t), true, false);
    snprintf(A.note, sizeof A.note, n ? "Trimmed %d line%s" : "No trailing spaces", n, n == 1 ? "" : "s");
}
static void cmd_trim(void) { with_tab(trim_tab); }

/* settings.ini in a tab; saving it applies it. */
static void cmd_open_settings(void)
{
    char *path = settings_file(), *full = path ? plat_full_path(path) : NULL;
    if (full && find_doc(full) < 0) { /* refresh it first: current values, every option explained */
        Settings s;
        settings_load(&s);
        plat_get_window_rect(&s.window);
        s.has_window = true;
        s.font_height = render_step_height(render_step());
        app_store_settings(&s);
        settings_save(&s);
    }
    if (full)
        open_path_in_pane(full);
    free(full);
    free(path);
}

static void cmd_toggle_explorer(void)
{
    A.sidebar = !A.sidebar;
    if (!A.sidebar && A.focus < 0)
        focus_pane(A.last_pane);
}

static void set_split(int mode)
{
    for (int i = 0; i < 3 && A.split != mode; i++)
        cycle_split();
}

static void cmd_split_side(void) { set_split(SPLIT_SIDE); }
static void cmd_split_stack(void) { set_split(SPLIT_STACK); }
static void cmd_split_none(void) { set_split(SPLIT_NONE); }

/* ---- vim mode ---------------------------------------------------------------------------
 * Optional (vim_mode in settings.ini, or the palette). Normal, insert, visual and visual
 * line modes; counts, operators (d c y > < g~ gu gU) with motions and text objects, the
 * unnamed register (shared with the system clipboard), . repeat, / ? n N * #, and a few
 * : commands. Insert mode is cedit's own editing; Esc goes back to normal mode.
 * Keys arrive as EV_KEY (special keys, Ctrl combos) and EV_TEXT (characters, so "$" and
 * "G" work on any keyboard layout); both become tokens in V.keys, and the command typed
 * so far is parsed again with each token until it is complete. */

enum { VM_NORMAL, VM_INSERT, VM_VISUAL, VM_VLINE };
enum { VP_DONE, VP_MORE, VP_BAD };

#define VK_CTRL(c) (0x40000 | (c))
#define VIM_KEYS   32
#define VIM_BIG    (INT_MAX / 2) /* goal column for $: the end of every line */

typedef struct {
    size_t pos;
    bool linewise, inclusive;
    bool keep_goal, end_goal; /* j/k keep the column; $ sticks to line ends */
} Motion;

static struct {
    bool on;
    int mode;
    size_t vstart, vpos;        /* visual mode: where it began, the cursor */
    Tab *vtab;
    int keys[VIM_KEYS];         /* the command typed so far */
    int nkeys;
    char *reg;                  /* the unnamed register */
    bool reg_lines;
    int fkind;                  /* last f/t/F/T and its character, for ; and , */
    int fch;
    bool search_back;           /* last search went up (? or #) */
    bool cmd;                   /* the : / ? line is open */
    char cmdtype;
    char cmdbuf[256];
    int cmdlen;
    size_t vis_la, vis_lb;      /* lines of the visual selection : was opened from */
    bool from_visual;
    int dot[VIM_KEYS];          /* the last change, for . */
    int ndot;
    char *dot_text;             /* and what was typed in insert mode after it */
    bool dot_pending;
    bool no_record;             /* the command isn't one . repeats (u, ., visual mode) */
    bool replaying;             /* . is running the last change again */
    size_t ins_start, ins_len0; /* insert mode began here, with the document this long */
    Doc *ins_doc, *group_doc;
} V;

static Doc *live_doc(Doc *d)
{
    for (int i = 0; d && i < MAX_DOCS; i++)
        if (A.docs[i] == d)
            return d;
    return NULL;
}

static void vim_group_end(void)
{
    if (live_doc(V.group_doc))
        doc_group(V.group_doc, false);
    V.group_doc = NULL;
}

/* Does vim get this key? Not in dialogs, the explorer, the output panel or the find box. */
static bool vim_active(void)
{
    return V.on && !D.kind && A.focus >= 0 && !O.focused && focused_tab() &&
           !(A.find.open && A.find.focused && A.find.pane == A.focus);
}

static bool vim_block(void)
{
    return V.on && V.mode != VM_INSERT;
}

/* The cursor to draw: in visual mode the selection's end isn't the cursor. */
static size_t vim_head(Tab *t, size_t head)
{
    return V.on && (V.mode == VM_VISUAL || V.mode == VM_VLINE) && t == V.vtab ? V.vpos : head;
}

/* ---- positions ---- */

static char vat(Doc *d, size_t p)
{
    return p < buf_len(&d->buf) ? buf_at(&d->buf, p) : '\n';
}

static size_t vline_of(Doc *d, size_t p) { return buf_line_of(&d->buf, p); }
static size_t vls(Doc *d, size_t line) { return buf_line_start(&d->buf, line); }
static size_t vle(Doc *d, size_t line) { return buf_line_end(&d->buf, line); }

/* Normal mode never rests on a line break, except on an empty line. */
static size_t vim_clamp(Doc *d, size_t p)
{
    size_t line = vline_of(d, p), s = vls(d, line), e = vle(d, line);
    return p >= e && e > s ? prev_char(d, e) : p;
}

static void vim_set(Tab *t, size_t pos, bool keep_goal)
{
    Doc *d = tab_doc(t);
    t->ncurs = 1;
    Cur *c = &t->curs[0];
    int goal = c->goal;
    c->primary = true;
    c->head = c->anchor = pos;
    c->goal = keep_goal ? goal : col_of(d, pos);
    t->follow = true;
}

/* 0 = blank (and line breaks), 1 = word, 2 = other; WORDs (big) have no 2. */
static int vcls(char c, bool big)
{
    if (c == ' ' || c == '\t' || c == '\n')
        return 0;
    return big || char_class(c) == 1 ? 1 : 2;
}

static size_t char_start(Doc *d, size_t p)
{
    while (p > 0 && ((unsigned char)vat(d, p) & 0xC0) == 0x80)
        p--;
    return p;
}

static size_t vim_w(Doc *d, size_t p, bool big)
{
    size_t len = buf_len(&d->buf);
    if (p >= len)
        return len;
    int c = vcls(vat(d, p), big);
    if (c)
        while (p < len && vcls(vat(d, p), big) == c)
            p++;
    while (p < len && vcls(vat(d, p), big) == 0) {
        if (vat(d, p) == '\n' && p + 1 < len && vat(d, p + 1) == '\n')
            return p + 1; /* an empty line is a word */
        p++;
    }
    return p;
}

static size_t vim_e(Doc *d, size_t p, bool big)
{
    size_t len = buf_len(&d->buf);
    if (p + 1 >= len)
        return p;
    p++;
    while (p < len && vcls(vat(d, p), big) == 0)
        p++;
    if (p >= len)
        return char_start(d, len - 1);
    int c = vcls(vat(d, p), big);
    while (p + 1 < len && vcls(vat(d, p + 1), big) == c)
        p++;
    return char_start(d, p);
}

static size_t vim_b(Doc *d, size_t p, bool big)
{
    if (p == 0)
        return 0;
    p--;
    while (p > 0 && vcls(vat(d, p), big) == 0) {
        if (vat(d, p) == '\n' && vat(d, p - 1) == '\n')
            return p;
        p--;
    }
    int c = vcls(vat(d, p), big);
    if (c)
        while (p > 0 && vcls(vat(d, p - 1), big) == c)
            p--;
    return p;
}

static size_t vim_ge(Doc *d, size_t p, bool big)
{
    int c = vcls(vat(d, p), big);
    if (c)
        while (p > 0 && vcls(vat(d, p - 1), big) == c)
            p--;
    if (p == 0)
        return 0;
    p--;
    while (p > 0 && vcls(vat(d, p), big) == 0) {
        if (vat(d, p) == '\n' && vat(d, p - 1) == '\n')
            return p;
        p--;
    }
    return char_start(d, p);
}

static int utf8_put(uint32_t cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static bool vmatch(Doc *d, size_t p, const char *s, int n)
{
    for (int i = 0; i < n; i++)
        if (vat(d, p + (size_t)i) != s[i])
            return false;
    return true;
}

/* f t F T: the count'th ch on the line. */
static bool vim_find_char(Doc *d, size_t p, int kind, int ch, int count, size_t *out)
{
    char enc[4];
    int n = utf8_put((uint32_t)ch, enc);
    size_t line = vline_of(d, p), s = vls(d, line), e = vle(d, line);
    bool fwd = kind == 'f' || kind == 't';
    size_t q = p;
    for (int k = 0; k < count; k++) {
        bool found = false;
        if (fwd) {
            for (size_t i = next_char(d, kind == 't' && k == 0 ? p : q); i + (size_t)n <= e; i = next_char(d, i))
                if (vmatch(d, i, enc, n)) {
                    q = i;
                    found = true;
                    break;
                }
        } else {
            for (size_t i = q; i > s;) {
                i = prev_char(d, i);
                if (vmatch(d, i, enc, n)) {
                    q = i;
                    found = true;
                    break;
                }
            }
        }
        if (!found)
            return false;
    }
    if (kind == 't')
        q = prev_char(d, q);
    else if (kind == 'T')
        q = next_char(d, q);
    *out = q;
    return true;
}

static bool vim_search_from(Tab *t, size_t pos, bool back, int count, size_t *out)
{
    Doc *d = tab_doc(t);
    if (A.find.len == 0) {
        snprintf(A.note, sizeof A.note, "No previous search");
        return false;
    }
    bool wrapped = false;
    for (int k = 0; k < count; k++) {
        size_t at;
        if (!doc_find(d, A.find.text, (size_t)A.find.len, back ? pos : pos + 1, !back, find_icase(), &at)) {
            snprintf(A.note, sizeof A.note, "Pattern not found: %.60s", A.find.text);
            return false;
        }
        wrapped |= back ? at >= pos : at <= pos;
        pos = at;
    }
    if (wrapped)
        snprintf(A.note, sizeof A.note, back ? "Search hit TOP, continuing at BOTTOM"
                                              : "Search hit BOTTOM, continuing at TOP");
    *out = pos;
    return true;
}

/* * and #: search for the word under (or after) the cursor. */
static bool vim_star(Tab *t, size_t pos)
{
    Doc *d = tab_doc(t);
    size_t e = vle(d, vline_of(d, pos)), a, b;
    while (pos < e && char_class(vat(d, pos)) != 1)
        pos++;
    if (!word_at(d, pos, &a, &b) || b - a > FIND_MAX) {
        snprintf(A.note, sizeof A.note, "No word under the cursor");
        return false;
    }
    buf_copy(&d->buf, a, b - a, A.find.text);
    A.find.text[b - a] = '\0';
    A.find.len = (int)(b - a);
    return true;
}

static int vim_digits(const int *k, int n, int *i, int *count)
{
    int c = 0;
    bool any = false;
    while (*i < n && k[*i] >= '0' && k[*i] <= '9' && (any || k[*i] != '0')) {
        c = c * 10 + (k[*i] - '0');
        if (c > 99999)
            c = 99999;
        any = true;
        (*i)++;
    }
    *count = any ? c : 1;
    return any;
}

/* A motion at k[*i] from `from`. */
static int vim_motion(Tab *t, const int *k, int n, int *i, size_t from, int count, bool counted, Motion *m)
{
    Doc *d = tab_doc(t);
    Pane *pane = focused_pane();
    size_t len = buf_len(&d->buf), nlines = buf_line_count(&d->buf);
    size_t line = vline_of(d, from), p = from;
    Cur *c = primary(t);
    *m = (Motion){ from, false, false, false, false };
    if (*i >= n)
        return VP_MORE;
    int key = k[(*i)++];
    switch (key) {
    case 'h':
    case KEY_LEFT:
    case KEY_BACKSPACE:
        for (int j = 0; j < count && p > vls(d, line); j++)
            p = prev_char(d, p);
        break;
    case 'l':
    case ' ':
    case KEY_RIGHT:
        for (int j = 0; j < count && p < vle(d, line); j++)
            p = next_char(d, p);
        break;
    case 'j':
    case 'k':
    case KEY_DOWN:
    case KEY_UP:
    case VK_CTRL('d'):
    case VK_CTRL('u'):
    case KEY_PAGE_DOWN:
    case KEY_PAGE_UP: {
        bool down = key == 'j' || key == KEY_DOWN || key == VK_CTRL('d') || key == KEY_PAGE_DOWN;
        size_t step = (size_t)count;
        int rows = pane ? pane->body_h : 20;
        if (key == VK_CTRL('d') || key == VK_CTRL('u'))
            step = (size_t)(rows / 2 > 0 ? rows / 2 : 1);
        else if (key == KEY_PAGE_DOWN || key == KEY_PAGE_UP)
            step = (size_t)(rows > 2 ? rows - 2 : 1);
        if (key == VK_CTRL('d') || key == VK_CTRL('u') || key == KEY_PAGE_DOWN || key == KEY_PAGE_UP) {
            if (down) /* the view moves with the cursor */
                t->top = folds_rows(&t->folds, t->top, nlines) > step
                             ? folds_move(&t->folds, t->top, (long long)step, nlines) : t->top;
            else
                t->top = folds_move(&t->folds, t->top, -(long long)step, nlines);
        }
        size_t to = folds_move(&t->folds, line, down ? (long long)step : -(long long)step, nlines);
        if (to == line && (key == 'j' || key == 'k' || key == KEY_DOWN || key == KEY_UP))
            return VP_BAD;
        p = pos_at_col(d, to, c->goal);
        m->linewise = m->keep_goal = true;
        break;
    }
    case '+':
    case KEY_ENTER:
    case '-':
    case '_': {
        size_t to = key == '-' ? (line > (size_t)count ? line - (size_t)count : 0)
                  : key == '_' ? (line + (size_t)count - 1 < nlines ? line + (size_t)count - 1 : nlines - 1)
                               : (line + (size_t)count < nlines ? line + (size_t)count : nlines - 1);
        p = indent_end(d, to);
        m->linewise = true;
        break;
    }
    case 'w':
    case 'W':
        for (int j = 0; j < count; j++)
            p = vim_w(d, p, key == 'W');
        break;
    case 'b':
    case 'B':
        for (int j = 0; j < count; j++)
            p = vim_b(d, p, key == 'B');
        break;
    case 'e':
    case 'E':
        for (int j = 0; j < count; j++)
            p = vim_e(d, p, key == 'E');
        m->inclusive = true;
        break;
    case '0':
    case KEY_HOME:
        p = vls(d, line);
        break;
    case '^':
        p = indent_end(d, line);
        break;
    case '$':
    case KEY_END: {
        size_t to = line + (size_t)count - 1 < nlines ? line + (size_t)count - 1 : nlines - 1;
        p = vim_clamp(d, vle(d, to));
        m->inclusive = m->end_goal = true;
        break;
    }
    case 'G':
        p = indent_end(d, counted ? ((size_t)count <= nlines ? (size_t)count - 1 : nlines - 1) : nlines - 1);
        m->linewise = true;
        break;
    case 'g': {
        if (*i >= n)
            return VP_MORE;
        int g = k[(*i)++];
        if (g == 'g') {
            p = indent_end(d, counted ? ((size_t)count <= nlines ? (size_t)count - 1 : nlines - 1) : 0);
            m->linewise = true;
        } else if (g == 'e' || g == 'E') {
            for (int j = 0; j < count; j++)
                p = vim_ge(d, p, g == 'E');
            m->inclusive = true;
        } else if (g == '_') {
            size_t to = line + (size_t)count - 1 < nlines ? line + (size_t)count - 1 : nlines - 1;
            size_t e = vle(d, to), s = vls(d, to);
            while (e > s && (vat(d, e - 1) == ' ' || vat(d, e - 1) == '\t'))
                e--;
            p = e > s ? prev_char(d, e) : s;
            m->inclusive = true;
        } else {
            return VP_BAD;
        }
        break;
    }
    case '}':
    case '{':
        for (int j = 0; j < count; j++) {
            size_t ln = vline_of(d, p), kk;
            if (key == '}') {
                kk = ln + 1;
                while (kk < nlines && !(line_blank(d, kk) && !line_blank(d, kk - 1)))
                    kk++;
                p = kk < nlines ? vls(d, kk) : len;
            } else {
                kk = ln;
                while (kk > 0 && !(line_blank(d, kk - 1) && !line_blank(d, kk)))
                    kk--;
                p = vls(d, kk > 0 ? kk - 1 : 0);
            }
        }
        break;
    case '%': {
        size_t e = vle(d, line), q = p, out;
        while (q < e && !strchr("()[]{}", vat(d, q)))
            q++;
        if (q >= e || !match_bracket(d, q, &out))
            return VP_BAD;
        p = out;
        m->inclusive = true;
        break;
    }
    case 'f':
    case 't':
    case 'F':
    case 'T':
        if (*i >= n)
            return VP_MORE;
        if (k[*i] >= KEY_SPECIAL)
            return VP_BAD;
        V.fkind = key;
        V.fch = k[(*i)++];
        if (!vim_find_char(d, p, key, V.fch, count, &p))
            return VP_BAD;
        m->inclusive = key == 'f' || key == 't';
        break;
    case ';':
    case ',': {
        if (!V.fkind)
            return VP_BAD;
        int kind = V.fkind;
        if (key == ',')
            kind = kind == 'f' ? 'F' : kind == 'F' ? 'f' : kind == 't' ? 'T' : 't';
        size_t q = p;
        if ((kind == 't' || kind == 'T') && count == 1) { /* don't stick next to the last match */
            size_t nq;
            if (vim_find_char(d, p, kind, V.fch, 1, &nq) && nq == p &&
                !vim_find_char(d, p, kind, V.fch, 2, &q))
                return VP_BAD;
            if (nq != p)
                q = nq;
        } else if (!vim_find_char(d, p, kind, V.fch, count, &q)) {
            return VP_BAD;
        }
        p = q;
        m->inclusive = kind == 'f' || kind == 't';
        break;
    }
    case 'H':
    case 'M':
    case 'L': {
        int rows = pane ? pane->body_h : 20;
        size_t top = t->top, bot = folds_move(&t->folds, top, rows - 1, nlines);
        size_t to = key == 'H'   ? folds_move(&t->folds, top, count - 1, nlines)
                    : key == 'L' ? folds_move(&t->folds, bot, 1 - count, nlines)
                                 : folds_move(&t->folds, top, (long long)(folds_rows(&t->folds, top, bot) / 2), nlines);
        if (to > bot)
            to = bot;
        if (to < top)
            to = top;
        p = indent_end(d, to);
        m->linewise = true;
        break;
    }
    case 'n':
    case 'N':
        if (!vim_search_from(t, p, (key == 'N') != V.search_back, count, &p))
            return VP_BAD;
        break;
    case '*':
    case '#':
        if (!vim_star(t, p))
            return VP_BAD;
        V.search_back = key == '#';
        if (!vim_search_from(t, p, V.search_back, count, &p))
            return VP_BAD;
        break;
    default:
        return VP_BAD;
    }
    m->pos = p;
    return VP_DONE;
}

/* Text objects: iw aw iW aW, i" a" i' a' i` a`, i( a( ib i[ i{ iB i< (and the closing
 * brackets), ip ap. */
static bool vim_object(Doc *d, size_t p, bool around, int obj, size_t *a, size_t *b, bool *lines)
{
    size_t line = vline_of(d, p), ls = vls(d, line), le = vle(d, line);
    *lines = false;
    if (obj == 'w' || obj == 'W') {
        bool big = obj == 'W';
        if (le == ls)
            return false;
        if (p >= le)
            p = prev_char(d, le);
        int c = vcls(vat(d, p), big);
        size_t s = p, e = p;
        while (s > ls && vcls(vat(d, s - 1), big) == c)
            s--;
        while (e < le && vcls(vat(d, e), big) == c)
            e++;
        if (around) {
            if (c != 0) {
                size_t e2 = e;
                while (e2 < le && vcls(vat(d, e2), big) == 0)
                    e2++;
                if (e2 > e)
                    e = e2;
                else
                    while (s > ls && vcls(vat(d, s - 1), big) == 0)
                        s--;
            } else if (e < le) {
                int c2 = vcls(vat(d, e), big);
                while (e < le && vcls(vat(d, e), big) == c2)
                    e++;
            }
        }
        *a = s;
        *b = e;
        return true;
    }
    if (obj == '"' || obj == '\'' || obj == '`') {
        /* pair the quotes on the line from its start; take the pair around the
         * cursor, else the first one after it */
        size_t q1 = SIZE_MAX;
        for (size_t i = ls; i < le; i++) {
            char ch = vat(d, i);
            if (ch == '\\') {
                i++;
                continue;
            }
            if (ch != (char)obj)
                continue;
            if (q1 == SIZE_MAX) {
                q1 = i;
                continue;
            }
            if (p <= i) {
                *a = around ? q1 : q1 + 1;
                *b = around ? i + 1 : i;
                return true;
            }
            q1 = SIZE_MAX;
        }
        return false;
    }
    if (obj == 'p') {
        size_t nlines = buf_line_count(&d->buf);
        bool blank = line_blank(d, line);
        size_t la = line, lb = line;
        while (la > 0 && line_blank(d, la - 1) == blank)
            la--;
        while (lb + 1 < nlines && line_blank(d, lb + 1) == blank)
            lb++;
        if (around)
            while (lb + 1 < nlines && line_blank(d, lb + 1) != blank)
                lb++;
        *a = vls(d, la);
        *b = vls(d, lb);
        *lines = true;
        return true;
    }
    char open, close;
    switch (obj) {
    case '(': case ')': case 'b': open = '('; close = ')'; break;
    case '[': case ']': open = '['; close = ']'; break;
    case '{': case '}': case 'B': open = '{'; close = '}'; break;
    case '<': case '>': open = '<'; close = '>'; break;
    default: return false;
    }
    size_t o, cl;
    if (vat(d, p) == open)
        o = p;
    else if (vat(d, p) == close) {
        if (!match_bracket(d, p, &o))
            return false;
    } else if (p == 0 || !scan_bracket(d, p - 1, false, close, open, &o)) {
        return false;
    }
    if (!scan_bracket(d, o + 1, true, open, close, &cl))
        return false;
    if (around) {
        *a = o;
        *b = cl + 1;
        return true;
    }
    size_t s = o + 1, e = cl;
    /* a block on lines of its own: just the lines inside */
    if (vat(d, s) == '\n' && s < e) {
        size_t cline = vline_of(d, cl);
        bool closer_alone = indent_end(d, cline) == cl;
        s++;
        if (closer_alone)
            e = vls(d, cline);
    }
    *a = s;
    *b = e < s ? s : e;
    return true;
}

/* ---- edits ---- */

static void vim_edit(Tab *t, size_t a, size_t b, const char *s, size_t n, size_t cursor)
{
    Doc *d = tab_doc(t);
    Sel *before = sels_of(t);
    doc_begin(d, EDIT_OTHER, before, before ? t->ncurs : 0, plat_ticks_ms());
    if (!doc_replace(d, a, b - a, s, n))
        error_box("cedit", "Out of memory: the edit could not be completed.");
    vim_set(t, cursor, false);
    Sel *after = sels_of(t);
    doc_end(d, after, after ? t->ncurs : 0);
    free(after);
    free(before);
}

static void vim_yank(Doc *d, size_t a, size_t b, bool lines)
{
    char *s = doc_text(d, a, b - a);
    if (!s)
        return;
    size_t n = strlen(s);
    if (lines && (n == 0 || s[n - 1] != '\n')) {
        char *s2 = realloc(s, n + 2);
        if (!s2) {
            free(s);
            return;
        }
        s = s2;
        s[n++] = '\n';
        s[n] = '\0';
    }
    free(V.reg);
    V.reg = s;
    V.reg_lines = lines;
    plat_set_clipboard(s);
    free(A.line_clip); /* so Ctrl+V in insert mode pastes yanked lines as lines too */
    A.line_clip = lines ? dup_str(s) : NULL;
}

/* The register, or the system clipboard when something else was copied since. */
static char *vim_reg_get(bool *lines)
{
    char *clip = plat_get_clipboard();
    if (clip) {
        size_t w = 0;
        for (size_t r = 0; clip[r]; r++)
            if (!(clip[r] == '\r' && clip[r + 1] == '\n'))
                clip[w++] = clip[r];
        clip[w] = '\0';
        if (*clip && (!V.reg || strcmp(clip, V.reg) != 0)) {
            *lines = clip[w - 1] == '\n';
            return clip;
        }
        free(clip);
    }
    if (!V.reg)
        return NULL;
    *lines = V.reg_lines;
    return dup_str(V.reg);
}

static void vim_insert_at(Tab *t, size_t pos)
{
    Doc *d = tab_doc(t);
    vim_set(t, pos, false);
    V.mode = VM_INSERT;
    V.ins_doc = d;
    V.ins_start = pos;
    V.ins_len0 = buf_len(&d->buf);
}

static void case_change(char *s, char op)
{
    for (; *s; s++) {
        unsigned char u = (unsigned char)*s;
        if (op == 'u' || (op == '~' && isupper(u)))
            *s = (char)tolower(u);
        else if (op == 'U' || (op == '~' && islower(u)))
            *s = (char)toupper(u);
    }
}

/* Indents or outdents lines la..lb `levels` times. */
static void vim_shift(Tab *t, size_t la, size_t lb, bool out, int levels)
{
    Doc *d = tab_doc(t);
    for (int k = 0; k < levels; k++) {
        t->ncurs = 1;
        t->curs[0] = (Cur){ vls(d, la), vle(d, lb), 0, true };
        indent_lines(t, out);
    }
    vim_set(t, indent_end(d, la), false);
}

/* Runs operator op over [a, b), or over the lines of a..b when lines. */
static void vim_apply(Tab *t, char op, size_t a, size_t b, bool lines, int levels)
{
    Doc *d = tab_doc(t);
    size_t len = buf_len(&d->buf), nlines = buf_line_count(&d->buf);
    size_t la = vline_of(d, a), lb = vline_of(d, b);
    if (lines || op == '>' || op == '<') {
        if (op == '>' || op == '<') {
            vim_shift(t, la, lb, op == '<', levels);
            return;
        }
        size_t s = vls(d, la), e = lb + 1 < nlines ? vls(d, lb + 1) : len;
        if (op == 'y') {
            vim_yank(d, s, e, true);
            vim_set(t, a, true);
            return;
        }
        if (op == 'd') {
            vim_yank(d, s, e, true);
            size_t ds = s;
            if (e == len && la > 0)
                ds = s - 1; /* the last lines: take the line break before them */
            vim_edit(t, ds, e, "", 0, ds);
            size_t nl = e == len && la > 0 ? la - 1 : la; /* the line now in their place */
            if (nl >= buf_line_count(&d->buf))
                nl = buf_line_count(&d->buf) - 1;
            vim_set(t, vim_clamp(d, indent_end(d, nl)), false);
            return;
        }
        if (op == 'c') {
            vim_yank(d, s, e, true);
            size_t ind = indent_end(d, la) - s;
            size_t ce = lb + 1 < nlines ? e - 1 : e;
            char *keep = doc_text(d, s, ind);
            vim_edit(t, s, ce, keep ? keep : "", keep ? ind : 0, s + (keep ? ind : 0));
            free(keep);
            vim_insert_at(t, primary(t)->head);
            return;
        }
        a = s; /* case changes on whole lines */
        b = e;
    }
    if (op == 'y') {
        vim_yank(d, a, b, false);
        vim_set(t, a, false);
    } else if (op == 'd') {
        vim_yank(d, a, b, false);
        vim_edit(t, a, b, "", 0, a);
        vim_set(t, vim_clamp(d, a), false);
    } else if (op == 'c') {
        vim_yank(d, a, b, false);
        vim_edit(t, a, b, "", 0, a);
        vim_insert_at(t, a);
    } else if (op == '~' || op == 'u' || op == 'U') {
        char *s = doc_text(d, a, b - a);
        if (!s)
            return;
        case_change(s, op);
        vim_edit(t, a, b, s, b - a, vim_clamp(d, lines ? indent_end(d, la) : a));
        free(s);
    }
}

/* p / P: put the register after / before the cursor, count times. */
static void vim_put(Tab *t, bool before, int count, size_t a, size_t b)
{
    Doc *d = tab_doc(t);
    bool lines;
    char *s = vim_reg_get(&lines);
    if (!s)
        return;
    size_t n = strlen(s), total = n * (size_t)count;
    char *rep = malloc(total + 2);
    if (!rep) {
        free(s);
        return;
    }
    for (int k = 0; k < count; k++)
        memcpy(rep + n * (size_t)k, s, n);
    rep[total] = '\0';
    free(s);
    if (a != b) { /* visual mode: replace the selection */
        bool sel_lines = V.mode == VM_VLINE;
        if (sel_lines && !lines) { /* text into whole lines: keep a line break */
            rep[total++] = '\n';
            rep[total] = '\0';
        } else if (!sel_lines && lines && total > 0) {
            total--; /* lines into part of a line: drop the last break */
        }
        vim_edit(t, a, b, rep, total, a);
        vim_set(t, vim_clamp(d, a), false);
        free(rep);
        return;
    }
    size_t pos = primary(t)->head, line = vline_of(d, pos);
    if (lines) {
        size_t at;
        if (before) {
            at = vls(d, line);
            vim_edit(t, at, at, rep, total, at);
        } else if (line + 1 < buf_line_count(&d->buf)) {
            at = vls(d, line + 1);
            vim_edit(t, at, at, rep, total, at);
        } else { /* after the last line: it has no line break to put the text after */
            size_t end = buf_len(&d->buf);
            memmove(rep + 1, rep, total);
            rep[0] = '\n';
            vim_edit(t, end, end, rep, total, end); /* the text's own last break is dropped */
            at = end + 1;
        }
        vim_set(t, indent_end(d, vline_of(d, at)), false);
    } else {
        size_t at = pos;
        if (!before && pos < vle(d, line))
            at = next_char(d, pos);
        vim_edit(t, at, at, rep, total, at);
        vim_set(t, total ? char_start(d, at + total - 1) : at, false);
    }
    free(rep);
}

/* J: joins count lines (at least two) with one space between them. */
static void vim_join(Tab *t, size_t line, int count)
{
    Doc *d = tab_doc(t);
    size_t cur = SIZE_MAX;
    int joins = count > 2 ? count - 1 : 1;
    for (int k = 0; k < joins && line + 1 < buf_line_count(&d->buf); k++) {
        size_t e = vle(d, line), ns = indent_end(d, line + 1);
        size_t te = e;
        while (te > vls(d, line) && (vat(d, te - 1) == ' ' || vat(d, te - 1) == '\t'))
            te--;
        bool space = te > vls(d, line) && ns < vle(d, line + 1) && vat(d, ns) != ')';
        vim_edit(t, te, ns, " ", space ? 1 : 0, te);
        cur = te;
    }
    if (cur != SIZE_MAX)
        vim_set(t, vim_clamp(d, cur), false);
}

/* r: replaces count characters with ch. */
static bool vim_replace_chars(Tab *t, size_t pos, int count, int ch)
{
    Doc *d = tab_doc(t);
    size_t e = vle(d, vline_of(d, pos)), q = pos;
    for (int k = 0; k < count; k++) {
        if (q >= e)
            return false;
        q = next_char(d, q);
    }
    if (ch == KEY_ENTER) {
        vim_edit(t, pos, q, "\n", 1, pos + 1);
        return true;
    }
    char enc[4];
    int n = utf8_put((uint32_t)ch, enc);
    char *rep = malloc((size_t)n * (size_t)count);
    if (!rep)
        return false;
    for (int k = 0; k < count; k++)
        memcpy(rep + (size_t)k * (size_t)n, enc, (size_t)n);
    vim_edit(t, pos, q, rep, (size_t)n * (size_t)count, pos + (size_t)n * (size_t)(count - 1));
    free(rep);
    return true;
}

/* ---- modes ---- */

static void vim_show_visual(Tab *t)
{
    Doc *d = tab_doc(t);
    size_t a = V.vstart < V.vpos ? V.vstart : V.vpos, b = V.vstart < V.vpos ? V.vpos : V.vstart;
    Cur *c = &t->curs[0];
    t->ncurs = 1;
    c->primary = true;
    if (V.mode == VM_VLINE) {
        size_t la = vline_of(d, a), lb = vline_of(d, b);
        bool up = V.vpos < V.vstart;
        size_t s = vls(d, la), e = vle(d, lb);
        if (lb + 1 < buf_line_count(&d->buf))
            e++;
        c->anchor = up ? e : s;
        c->head = up ? s : e;
    } else {
        bool up = V.vpos < V.vstart;
        c->anchor = up ? next_char(d, b) : a;
        c->head = up ? a : next_char(d, b);
    }
    c->goal = col_of(d, V.vpos);
    t->follow = true;
}

static void vim_enter_visual(Tab *t, int mode, size_t start, size_t pos)
{
    V.mode = mode;
    V.vtab = t;
    V.vstart = start;
    V.vpos = pos;
    vim_show_visual(t);
}

static void vim_to_normal(Tab *t, size_t pos)
{
    V.mode = VM_NORMAL;
    V.vtab = NULL;
    if (t)
        vim_set(t, vim_clamp(tab_doc(t), pos), false);
}

/* Esc in insert mode. */
static void vim_escape(Tab *t)
{
    Doc *d = tab_doc(t);
    Cur *c = primary(t);
    ac_close();
    if (V.dot_pending) { /* what was typed becomes part of the change . repeats */
        free(V.dot_text);
        V.dot_text = NULL;
        if (V.ins_doc == d && c->head >= V.ins_start &&
            buf_len(&d->buf) - V.ins_len0 == c->head - V.ins_start)
            V.dot_text = doc_text(d, V.ins_start, c->head - V.ins_start);
        V.dot_pending = false;
    }
    size_t p = c->head;
    if (p > vls(d, vline_of(d, p)))
        p = prev_char(d, p);
    vim_to_normal(t, p);
    if (!V.replaying) /* . keeps its whole repeat in one undo step */
        vim_group_end();
}

/* ---- : commands ---- */

static void vim_cmd_open(char type, const char *init)
{
    V.cmd = true;
    V.cmdtype = type;
    snprintf(V.cmdbuf, sizeof V.cmdbuf, "%s", init);
    V.cmdlen = (int)strlen(V.cmdbuf);
}

/* :s/pat/rep/flags over lines la..lb (literal text; & in rep is the match). */
static void vim_substitute(Tab *t, size_t la, size_t lb, const char *spec)
{
    Doc *d = tab_doc(t);
    char delim = *spec;
    if (!delim || isalnum((unsigned char)delim) || delim == ' ') {
        snprintf(A.note, sizeof A.note, "Use :s/old/new/ (g: every match, i: any case)");
        return;
    }
    char parts[2][256] = { "", "" };
    const char *p = spec + 1;
    for (int k = 0; k < 2; k++) {
        size_t n = 0;
        while (*p && *p != delim) {
            if (*p == '\\' && p[1] == delim)
                p++;
            if (n + 1 < sizeof parts[k])
                parts[k][n++] = *p;
            p++;
        }
        parts[k][n] = '\0';
        if (*p == delim)
            p++;
    }
    bool global = strchr(p, 'g') != NULL, icase = strchr(p, 'i') != NULL;
    const char *pat = parts[0][0] ? parts[0] : A.find.text;
    size_t np = strlen(pat);
    if (np == 0) {
        snprintf(A.note, sizeof A.note, "No pattern");
        return;
    }
    if (pat != A.find.text && np <= FIND_MAX) {
        memcpy(A.find.text, pat, np + 1);
        A.find.len = (int)np;
    }
    size_t s = vls(d, la), e = vle(d, lb);
    char *text = doc_text(d, s, e - s);
    if (!text)
        return;
    size_t tn = e - s, cap = tn + 64, on = 0;
    char *out = malloc(cap);
    int subs = 0, lines_changed = 0;
    for (size_t i = 0; out && i <= tn;) {
        size_t le = i;
        while (le < tn && text[le] != '\n')
            le++;
        bool done = false, changed = false;
        size_t j = i;
        while (j < le) {
            size_t at = !done && le - j >= np ? text_find(text, j, le - np, pat, np, icase) : SIZE_MAX;
            size_t upto = at == SIZE_MAX ? le : at;
            size_t need = on + (upto - j) + 2 * strlen(parts[1]) + np + 2;
            if (need > cap) {
                cap = need * 2;
                char *o2 = realloc(out, cap);
                if (!o2) {
                    free(out);
                    out = NULL;
                    break;
                }
                out = o2;
            }
            memcpy(out + on, text + j, upto - j);
            on += upto - j;
            if (at == SIZE_MAX)
                break;
            for (const char *r = parts[1]; *r; r++) {
                if (*r == '\\' && (r[1] == '&' || r[1] == '\\')) {
                    out[on++] = *++r;
                } else if (*r == '&') {
                    memcpy(out + on, text + at, np);
                    on += np;
                } else {
                    out[on++] = *r;
                }
            }
            subs++;
            changed = true;
            j = at + np;
            if (!global)
                done = true;
            if (np == 0)
                break;
        }
        if (!out)
            break;
        if (changed) {
            lines_changed++;
        }
        if (le < tn) {
            if (on + 1 > cap) {
                char *o2 = realloc(out, cap = cap * 2 + 1);
                if (!o2) {
                    free(out);
                    out = NULL;
                    break;
                }
                out = o2;
            }
            out[on++] = '\n';
        }
        i = le + 1;
    }
    free(text);
    if (!out)
        return;
    if (subs == 0) {
        snprintf(A.note, sizeof A.note, "Pattern not found: %.60s", pat);
    } else {
        vim_edit(t, s, e, out, on, s);
        vim_set(t, vim_clamp(d, indent_end(d, la)), false);
        snprintf(A.note, sizeof A.note, "%d substitution%s on %d line%s", subs, subs == 1 ? "" : "s",
                 lines_changed, lines_changed == 1 ? "" : "s");
    }
    free(out);
}

/* One line number of a range: 12, ., $, '<, '> (empty: the current line). */
static bool vim_range_part(Tab *t, const char **p, size_t *line)
{
    Doc *d = tab_doc(t);
    size_t nlines = buf_line_count(&d->buf), cur = vline_of(d, primary(t)->head);
    const char *s = *p;
    if (isdigit((unsigned char)*s)) {
        long v = strtol(s, (char **)&s, 10);
        *line = v < 1 ? 0 : (size_t)v - 1 < nlines ? (size_t)v - 1 : nlines - 1;
    } else if (*s == '.') {
        *line = cur;
        s++;
    } else if (*s == '$') {
        *line = nlines - 1;
        s++;
    } else if (s[0] == '\'' && (s[1] == '<' || s[1] == '>')) {
        *line = s[1] == '<' ? V.vis_la : V.vis_lb;
        s += 2;
    } else {
        *line = cur;
        return false;
    }
    *p = s;
    return true;
}

static void vim_close_tab(bool force)
{
    Pane *p = focused_pane();
    if (!p || !p->ntabs)
        return;
    Doc *d = tab_doc(&p->tabs[p->active]);
    if (force)
        d->modified = false;
    close_tab(A.focus, p->active);
    int left = 0;
    for (int i = 0; i < MAX_PANES; i++)
        left += A.panes[i].ntabs;
    if (left == 0) /* like vim: closing the last file quits */
        A.quit = true;
}

static void vim_ex(Tab *t, const char *line)
{
    Doc *d = tab_doc(t);
    while (*line == ' ' || *line == ':')
        line++;
    const char *p = line;
    size_t la, lb;
    bool ranged = false;
    if (*p == '%') {
        la = 0;
        lb = buf_line_count(&d->buf) - 1;
        p++;
        ranged = true;
    } else {
        ranged = vim_range_part(t, &p, &la);
        lb = la;
        if (*p == ',') {
            p++;
            vim_range_part(t, &p, &lb);
            ranged = true;
        }
        if (lb < la) {
            size_t x = la;
            la = lb;
            lb = x;
        }
    }
    while (*p == ' ')
        p++;
    char cmd[32];
    size_t n = 0;
    while (isalpha((unsigned char)p[n]) && n + 1 < sizeof cmd) {
        cmd[n] = p[n];
        n++;
    }
    cmd[n] = '\0';
    const char *arg = p + n;
    bool bang = *arg == '!';
    if (bang)
        arg++;
    while (*arg == ' ')
        arg++;

    if (n == 0 && *arg == '\0' && ranged) { /* :12 goes to line 12 */
        nav_record();
        vim_set(t, indent_end(d, lb), false);
    } else if (strcmp(cmd, "w") == 0 || strcmp(cmd, "write") == 0) {
        if (*arg)
            snprintf(A.note, sizeof A.note, "Use Save As (Ctrl+Shift+S) to save under another name");
        else
            save_doc(d);
    } else if (strcmp(cmd, "wq") == 0 || strcmp(cmd, "x") == 0 || strcmp(cmd, "xit") == 0) {
        if (!d->modified || save_doc(d))
            vim_close_tab(false);
    } else if (strcmp(cmd, "q") == 0 || strcmp(cmd, "quit") == 0) {
        vim_close_tab(bang);
    } else if (strcmp(cmd, "wa") == 0 || strcmp(cmd, "wall") == 0) {
        cmd_save_all();
    } else if (strcmp(cmd, "qa") == 0 || strcmp(cmd, "qall") == 0 || strcmp(cmd, "wqa") == 0 ||
               strcmp(cmd, "xa") == 0) {
        if (cmd[0] != 'q')
            cmd_save_all();
        if (bang) {
            for (int i = 0; i < MAX_DOCS; i++)
                if (A.docs[i])
                    A.docs[i]->modified = false;
        }
        A.quit = true;
    } else if (strcmp(cmd, "e") == 0 || strcmp(cmd, "edit") == 0) {
        if (*arg) {
            char *path = path_is_absolute(arg) ? dup_str(arg) : path_join(A.root, arg);
            if (path)
                open_path_in_pane(path);
            free(path);
        } else if (bang) {
            cmd_reload();
        }
    } else if (strcmp(cmd, "s") == 0 || strcmp(cmd, "substitute") == 0) {
        vim_substitute(t, la, lb, arg);
    } else if (strcmp(cmd, "noh") == 0 || strcmp(cmd, "nohlsearch") == 0) {
        A.find.open = false;
    } else if (strcmp(cmd, "sp") == 0 || strcmp(cmd, "split") == 0) {
        set_split(SPLIT_STACK);
    } else if (strcmp(cmd, "vs") == 0 || strcmp(cmd, "vsplit") == 0) {
        set_split(SPLIT_SIDE);
    } else if (strcmp(cmd, "only") == 0) {
        set_split(SPLIT_NONE);
    } else if (strcmp(cmd, "bn") == 0 || strcmp(cmd, "bnext") == 0 || strcmp(cmd, "bp") == 0 ||
               strcmp(cmd, "bprevious") == 0) {
        Pane *pn = focused_pane();
        if (pn && pn->ntabs)
            pn->active = (pn->active + (cmd[1] == 'n' ? 1 : pn->ntabs - 1)) % pn->ntabs;
    } else if (strcmp(cmd, "set") == 0) {
        if (strcmp(arg, "nu") == 0 || strcmp(arg, "number") == 0)
            A.line_numbers = true;
        else if (strcmp(arg, "nonu") == 0 || strcmp(arg, "nonumber") == 0)
            A.line_numbers = false;
        else
            snprintf(A.note, sizeof A.note, "Only :set nu and :set nonu are known");
    } else if (strcmp(cmd, "make") == 0) {
        cmd_build();
    } else if (n == 0 && *arg == '\0') {
        /* : and Enter: nothing */
    } else {
        snprintf(A.note, sizeof A.note, "Not a command: %.60s", line);
    }
}

static void vim_cmd_run(Tab *t)
{
    V.cmd = false;
    if (V.cmdtype == ':') {
        vim_ex(t, V.cmdbuf);
        return;
    }
    /* / and ?: plain text (smart case), like the find box */
    if (V.cmdlen > 0) {
        int n = V.cmdlen < FIND_MAX ? V.cmdlen : FIND_MAX;
        memcpy(A.find.text, V.cmdbuf, (size_t)n);
        A.find.text[n] = '\0';
        A.find.len = n;
    }
    V.search_back = V.cmdtype == '?';
    bool visual = V.mode == VM_VISUAL || V.mode == VM_VLINE;
    size_t pos = visual ? V.vpos : primary(t)->head, at;
    if (vim_search_from(t, pos, V.search_back, 1, &at)) {
        nav_record();
        if (visual) {
            V.vpos = at;
            vim_show_visual(t);
        } else {
            vim_set(t, at, false);
        }
    }
}

/* ---- normal and visual mode commands ---- */

static int vim_normal(Tab *t)
{
    const int *k = V.keys;
    int n = V.nkeys, i = 0, cnt;
    Doc *d = tab_doc(t);
    size_t pos = primary(t)->head, line = vline_of(d, pos), nlines = buf_line_count(&d->buf);
    bool counted = vim_digits(k, n, &i, &cnt);
    if (i >= n)
        return VP_MORE;
    int key = k[i++];

    if (key == ']' || key == '[') { /* ]c [c: changes since the last commit; ]d [d: errors */
        if (i >= n)
            return VP_MORE;
        if (k[i] == 'c')
            goto_change(t, key == ']');
        else if (k[i] == 'd')
            goto_diag(t, key == ']');
        else
            return VP_BAD;
        return VP_DONE;
    }

    /* operators: d c y > < g~ gu gU */
    char op = 0;
    if (key == 'd' || key == 'c' || key == 'y' || key == '>' || key == '<')
        op = (char)key;
    else if (key == 'g') {
        if (i >= n)
            return VP_MORE;
        if (k[i] == '~' || k[i] == 'u' || k[i] == 'U')
            op = (char)k[i++];
    }
    if (op) {
        int cnt2;
        bool counted2 = vim_digits(k, n, &i, &cnt2);
        if (i >= n)
            return VP_MORE;
        int total = cnt * cnt2;
        bool any_count = counted || counted2;
        int mk = k[i];
        bool twice = mk == key && key != 'g';
        if (key == 'g') { /* g~~ guu gUU, or g~g~ gugu gUgU */
            if (mk == op) {
                twice = true;
            } else if (mk == 'g') {
                if (i + 1 >= n)
                    return VP_MORE;
                if (k[i + 1] == op) {
                    twice = true;
                    i++;
                }
            }
        }
        if (twice) {
            size_t last = line + (size_t)total - 1 < nlines ? line + (size_t)total - 1 : nlines - 1;
            vim_apply(t, op, pos, vls(d, last), true, 1);
            if (op == 'y' || op == '~' || op == 'u' || op == 'U')
                vim_set(t, pos, true);
            return VP_DONE;
        }
        if (mk == 'i' || mk == 'a') {
            if (i + 1 >= n)
                return VP_MORE;
            size_t a, b;
            bool lines;
            if (!vim_object(d, pos, mk == 'a', k[i + 1], &a, &b, &lines))
                return VP_BAD;
            vim_apply(t, op, a, b, lines, 1);
            return VP_DONE;
        }
        int mstart = i;
        Motion m;
        int r = vim_motion(t, k, n, &i, pos, total, any_count, &m);
        if (r != VP_DONE)
            return r;
        int mkey = k[mstart];
        if (op == 'c' && (mkey == 'w' || mkey == 'W') && vcls(vat(d, pos), mkey == 'W') != 0) {
            /* cw changes to the end of the word, like ce */
            bool big = mkey == 'W';
            size_t q = pos;
            for (int j = 0; j < total; j++) {
                int c0 = vcls(vat(d, q), big);
                bool at_end = vcls(vat(d, next_char(d, q)), big) != c0 || c0 == 0;
                if (!(j == 0 && at_end))
                    q = vim_e(d, q, big);
            }
            m.pos = q;
            m.inclusive = true;
        }
        size_t a = pos < m.pos ? pos : m.pos, b = pos < m.pos ? m.pos : pos;
        if (m.linewise) {
            vim_apply(t, op, a, b, true, cnt);
            return VP_DONE;
        }
        if (m.inclusive && b < buf_len(&d->buf))
            b = next_char(d, b);
        else if (!m.inclusive && b > a && b == vls(d, vline_of(d, b)) && vline_of(d, b) > vline_of(d, a))
            b--; /* dw on a line's last word stops at its end */
        vim_apply(t, op, a, b, false, cnt);
        return VP_DONE;
    }

    size_t le = vle(d, line), ls = vls(d, line);
    switch (key) {
    case KEY_ESCAPE:
    case VK_CTRL('['):
        return VP_DONE;
    case 'x':
    case KEY_DELETE:
    case 's': {
        size_t q = pos;
        for (int j = 0; j < cnt && q < le; j++)
            q = next_char(d, q);
        if (key == 's') {
            vim_apply(t, 'c', pos, q, false, 1);
        } else if (q > pos) {
            vim_apply(t, 'd', pos, q, false, 1);
        }
        return VP_DONE;
    }
    case 'X': {
        size_t q = pos;
        for (int j = 0; j < cnt && q > ls; j++)
            q = prev_char(d, q);
        if (q < pos)
            vim_apply(t, 'd', q, pos, false, 1);
        return VP_DONE;
    }
    case 'D':
    case 'C': {
        size_t to = line + (size_t)cnt - 1 < nlines ? line + (size_t)cnt - 1 : nlines - 1;
        vim_apply(t, key == 'D' ? 'd' : 'c', pos, vle(d, to), false, 1);
        if (key == 'D')
            vim_set(t, vim_clamp(d, pos), false);
        return VP_DONE;
    }
    case 'S': {
        size_t last = line + (size_t)cnt - 1 < nlines ? line + (size_t)cnt - 1 : nlines - 1;
        vim_apply(t, 'c', pos, vls(d, last), true, 1);
        return VP_DONE;
    }
    case 'Y': {
        size_t last = line + (size_t)cnt - 1 < nlines ? line + (size_t)cnt - 1 : nlines - 1;
        vim_apply(t, 'y', pos, vls(d, last), true, 1);
        vim_set(t, pos, true);
        return VP_DONE;
    }
    case 'p':
    case 'P':
        vim_put(t, key == 'P', cnt, 0, 0);
        return VP_DONE;
    case 'J':
        vim_join(t, line, cnt);
        return VP_DONE;
    case '~': {
        size_t q = pos;
        for (int j = 0; j < cnt && q < le; j++)
            q = next_char(d, q);
        if (q > pos) {
            vim_apply(t, '~', pos, q, false, 1);
            vim_set(t, vim_clamp(d, q < le ? q : prev_char(d, le)), false);
        }
        return VP_DONE;
    }
    case 'r':
        if (i >= n)
            return VP_MORE;
        if (k[i] == KEY_ESCAPE || (k[i] >= KEY_SPECIAL && k[i] != KEY_ENTER))
            return VP_DONE;
        vim_replace_chars(t, pos, cnt, k[i]);
        return VP_DONE;
    case 'i':
        vim_insert_at(t, pos);
        return VP_DONE;
    case 'a':
        vim_insert_at(t, pos < le ? next_char(d, pos) : pos);
        return VP_DONE;
    case 'I':
        vim_insert_at(t, indent_end(d, line));
        return VP_DONE;
    case 'A':
        vim_insert_at(t, le);
        return VP_DONE;
    case 'o':
        vim_set(t, le, false);
        apply_edits(t, EDIT_OTHER, enter_fn, NULL); /* the new line gets the indent */
        vim_insert_at(t, primary(t)->head);
        return VP_DONE;
    case 'O': {
        size_t ind = indent_end(d, line) - ls;
        char *s = malloc(ind + 1);
        if (!s)
            return VP_DONE;
        buf_copy(&d->buf, ls, ind, s);
        s[ind] = '\n';
        vim_edit(t, ls, ls, s, ind + 1, ls + ind);
        free(s);
        vim_insert_at(t, ls + ind);
        return VP_DONE;
    }
    case 'v':
        vim_enter_visual(t, VM_VISUAL, pos, pos);
        return VP_DONE;
    case 'V':
        vim_enter_visual(t, VM_VLINE, pos, pos);
        return VP_DONE;
    case 'u':
    case VK_CTRL('r'):
        V.no_record = true;
        for (int j = 0; j < cnt; j++)
            undo_redo(t, key != 'u');
        {
            Cur *c = primary(t);
            size_t at = cur_min(c);
            vim_set(t, vim_clamp(d, at < buf_len(&d->buf) ? at : buf_len(&d->buf)), false);
        }
        return VP_DONE;
    case '.':
        V.no_record = true;
        if (V.ndot > 0) {
            int saved[VIM_KEYS];
            int ns = V.ndot;
            memcpy(saved, V.dot, sizeof saved);
            V.replaying = true;
            for (int j = 0; j < cnt; j++) {
                memcpy(V.keys, saved, sizeof saved);
                V.nkeys = ns;
                vim_normal(t);
                if (V.mode == VM_INSERT) {
                    Cur *c = primary(t);
                    if (V.dot_text && *V.dot_text) {
                        size_t tl = strlen(V.dot_text);
                        vim_edit(t, c->head, c->head, V.dot_text, tl, c->head + tl);
                    }
                    bool pending = V.dot_pending;
                    V.dot_pending = false;
                    vim_escape(t);
                    V.dot_pending = pending;
                }
            }
            V.replaying = false;
            V.nkeys = 0;
        }
        return VP_DONE;
    case ':':
        V.from_visual = false;
        vim_cmd_open(':', "");
        if (counted) {
            size_t last = line + (size_t)cnt - 1 < nlines ? line + (size_t)cnt - 1 : nlines - 1;
            snprintf(V.cmdbuf, sizeof V.cmdbuf, ".,%zu", last + 1);
            V.cmdlen = (int)strlen(V.cmdbuf);
        }
        return VP_DONE;
    case '/':
    case '?':
        vim_cmd_open((char)key, "");
        return VP_DONE;
    case 'z': {
        if (i >= n)
            return VP_MORE;
        Pane *p = focused_pane();
        int rows = p ? p->body_h : 20;
        int z = k[i];
        if (z == 'z' || z == '.')
            t->top = folds_move(&t->folds, line, -(rows / 2), nlines);
        else if (z == 't' || z == KEY_ENTER)
            t->top = line;
        else if (z == 'b' || z == '-')
            t->top = folds_move(&t->folds, line, 1 - rows, nlines);
        else if (z == 'c')
            fold_tab(t);
        else if (z == 'o')
            unfold_tab(t);
        else if (z == 'a')
            folds_at(&t->folds, line) >= 0 ? unfold_tab(t) : fold_tab(t);
        else if (z == 'M')
            fold_all_tab(t);
        else if (z == 'R')
            unfold_all_tab(t);
        return VP_DONE;
    }
    case 'Z':
        if (i >= n)
            return VP_MORE;
        if (k[i] == 'Z') {
            if (!d->modified || save_doc(d))
                vim_close_tab(false);
        } else if (k[i] == 'Q') {
            vim_close_tab(true);
        }
        return VP_DONE;
    case VK_CTRL('e'):
    case VK_CTRL('y'): {
        for (int j = 0; j < cnt; j++) {
            t->top = folds_move(&t->folds, t->top, key == VK_CTRL('e') ? 1 : -1, nlines);
        }
        Pane *p = focused_pane(); /* keep the cursor on the screen */
        size_t rows = p ? (size_t)p->body_h : 20;
        if (line < t->top)
            vim_set(t, pos_at_col(d, t->top, primary(t)->goal), true);
        else if (folds_rows(&t->folds, t->top, line) >= rows)
            vim_set(t, pos_at_col(d, folds_move(&t->folds, t->top, (long long)rows - 1, nlines), primary(t)->goal), true);
        return VP_DONE;
    }
    case 'g':
        if (i >= n)
            return VP_MORE;
        if (k[i] == 't' || k[i] == 'T') { /* next / previous tab */
            Pane *p = focused_pane();
            if (p && p->ntabs)
                p->active = (p->active + (k[i] == 't' ? 1 : p->ntabs - 1)) % p->ntabs;
            return VP_DONE;
        }
        break;
    default:
        break;
    }

    /* a motion */
    i = 0;
    vim_digits(k, n, &i, &cnt);
    Motion m;
    int r = vim_motion(t, k, n, &i, pos, cnt, counted, &m);
    if (r != VP_DONE)
        return r;
    if (key == 'G' || key == 'g' || key == 'n' || key == 'N' || key == '*' || key == '#' || key == '%' ||
        key == 'H' || key == 'L' || key == 'M' || key == '{' || key == '}')
        if (vline_of(d, m.pos) != line)
            nav_record();
    vim_set(t, vim_clamp(d, m.pos), m.keep_goal);
    if (m.end_goal)
        primary(t)->goal = VIM_BIG;
    return VP_DONE;
}

static int vim_visual(Tab *t)
{
    const int *k = V.keys;
    int n = V.nkeys, i = 0, cnt;
    Doc *d = tab_doc(t);
    bool counted = vim_digits(k, n, &i, &cnt);
    if (i >= n)
        return VP_MORE;
    int key = k[i++];
    size_t a = V.vstart < V.vpos ? V.vstart : V.vpos, b = V.vstart < V.vpos ? V.vpos : V.vstart;
    bool lines = V.mode == VM_VLINE;
    size_t ea = lines ? vls(d, vline_of(d, a)) : a; /* the selected text: [ea, eb) */
    size_t eb = lines ? vle(d, vline_of(d, b)) : next_char(d, b);
    if (eb > buf_len(&d->buf))
        eb = buf_len(&d->buf);
    V.no_record = true;

    switch (key) {
    case KEY_ESCAPE:
    case VK_CTRL('['):
        vim_to_normal(t, V.vpos);
        return VP_DONE;
    case 'v':
    case 'V':
        if ((key == 'v') == (V.mode == VM_VISUAL)) {
            vim_to_normal(t, V.vpos);
        } else {
            V.mode = key == 'v' ? VM_VISUAL : VM_VLINE;
            vim_show_visual(t);
        }
        return VP_DONE;
    case 'o':
    case 'O': {
        size_t x = V.vstart;
        V.vstart = V.vpos;
        V.vpos = x;
        vim_show_visual(t);
        return VP_DONE;
    }
    case 'd':
    case 'x':
    case KEY_DELETE:
    case 'c':
    case 's':
    case 'y':
    case '~':
    case 'u':
    case 'U': {
        char op = key == 'x' || key == KEY_DELETE ? 'd' : key == 's' ? 'c' : (char)key;
        V.mode = VM_NORMAL;
        V.vtab = NULL;
        vim_apply(t, op, lines ? a : ea, lines ? b : eb, lines, 1);
        if (op == 'y' || op == '~' || op == 'u' || op == 'U')
            vim_set(t, vim_clamp(d, lines && op == 'y' ? vls(d, vline_of(d, a)) : a), false);
        return VP_DONE;
    }
    case 'D':
    case 'X':
    case 'C':
    case 'S':
    case 'R':
    case 'Y':
        V.mode = VM_NORMAL;
        V.vtab = NULL;
        vim_apply(t, key == 'Y' ? 'y' : key == 'D' || key == 'X' ? 'd' : 'c', a, b, true, 1);
        return VP_DONE;
    case '>':
    case '<':
        V.mode = VM_NORMAL;
        V.vtab = NULL;
        vim_shift(t, vline_of(d, a), vline_of(d, b), key == '<', cnt);
        return VP_DONE;
    case 'J': {
        size_t la = vline_of(d, a), lb = vline_of(d, b);
        V.mode = VM_NORMAL;
        V.vtab = NULL;
        vim_join(t, la, (int)(lb - la + 1));
        return VP_DONE;
    }
    case 'p':
    case 'P':
        vim_put(t, false, 1, ea, eb > ea ? eb + (lines && eb < buf_len(&d->buf) ? 1 : 0) : ea);
        V.mode = VM_NORMAL;
        V.vtab = NULL;
        return VP_DONE;
    case 'r': {
        if (i >= n)
            return VP_MORE;
        if (k[i] >= KEY_SPECIAL)
            return VP_DONE;
        char enc[4];
        int en = utf8_put((uint32_t)k[i], enc);
        size_t cap = (eb - ea) * (size_t)en + 1, on = 0;
        char *out = malloc(cap);
        for (size_t q = ea; out && q < eb; q = next_char(d, q)) {
            if (vat(d, q) == '\n') {
                out[on++] = '\n';
                continue;
            }
            memcpy(out + on, enc, (size_t)en);
            on += (size_t)en;
        }
        if (out)
            vim_edit(t, ea, eb, out, on, ea);
        free(out);
        vim_to_normal(t, ea);
        return VP_DONE;
    }
    case ':':
        V.vis_la = vline_of(d, a);
        V.vis_lb = vline_of(d, b);
        V.from_visual = true;
        vim_to_normal(t, V.vpos);
        vim_cmd_open(':', "'<,'>");
        return VP_DONE;
    case '/':
    case '?':
        vim_cmd_open((char)key, "");
        return VP_DONE;
    case 'i':
    case 'a': {
        if (i >= n)
            return VP_MORE;
        size_t oa, ob;
        bool ol;
        if (!vim_object(d, V.vpos, key == 'a', k[i], &oa, &ob, &ol))
            return VP_DONE;
        if (ol)
            V.mode = VM_VLINE;
        V.vstart = oa;
        V.vpos = ob > oa ? prev_char(d, ob) : oa;
        vim_show_visual(t);
        return VP_DONE;
    }
    default:
        break;
    }
    i = 0;
    vim_digits(k, n, &i, &cnt);
    Motion m;
    int r = vim_motion(t, k, n, &i, V.vpos, cnt, counted, &m);
    if (r == VP_BAD)
        return VP_DONE; /* stay in visual mode */
    if (r != VP_DONE)
        return r;
    V.vpos = m.pos;
    if (V.vpos >= buf_len(&d->buf) && V.vpos > 0)
        V.vpos = vim_clamp(d, V.vpos);
    vim_show_visual(t);
    primary(t)->goal = m.end_goal ? VIM_BIG : m.keep_goal ? primary(t)->goal : col_of(d, V.vpos);
    return VP_DONE;
}

/* One token of a normal or visual mode command. */
static void vim_feed(Tab *t, int key)
{
    Doc *d = tab_doc(t);
    if ((V.mode == VM_VISUAL || V.mode == VM_VLINE) && V.vtab != t)
        V.mode = VM_NORMAL;
    if (V.mode == VM_NORMAL) {
        Cur *c = primary(t);
        if (!cur_empty(c)) { /* selected with the mouse, Ctrl+A...: that's visual mode */
            size_t head = c->head > c->anchor ? prev_char(d, c->head) : c->head;
            vim_enter_visual(t, VM_VISUAL, c->anchor > c->head ? prev_char(d, c->anchor) : c->anchor, head);
        } else if (t->ncurs > 1 || c->head != vim_clamp(d, c->head)) {
            vim_set(t, vim_clamp(d, c->head), true);
        }
    }
    if (V.nkeys >= VIM_KEYS) {
        V.nkeys = 0;
        return;
    }
    V.keys[V.nkeys++] = key;

    bool visual = V.mode == VM_VISUAL || V.mode == VM_VLINE;
    unsigned version = d->version;
    V.no_record = false;
    doc_group(d, true);
    V.group_doc = d;
    int r = visual ? vim_visual(t) : vim_normal(t);
    if (r == VP_MORE)
        return;
    t = focused_tab(); /* :q may have closed it */
    if (r == VP_DONE && !visual && !V.no_record && t && tab_doc(t) == d &&
        (d->version != version || V.mode == VM_INSERT)) {
        memcpy(V.dot, V.keys, sizeof V.dot);
        V.ndot = V.nkeys;
        free(V.dot_text);
        V.dot_text = NULL;
        V.dot_pending = V.mode == VM_INSERT;
    }
    V.nkeys = 0;
    if (V.mode != VM_INSERT)
        vim_group_end();
}

/* The pending command and the mode, for the pane's bottom border. */
static void vim_label(char *buf, size_t cap)
{
    static const char *names[] = { "NORMAL", "INSERT", "VISUAL", "V-LINE" };
    size_t n = (size_t)snprintf(buf, cap, "%s", names[V.mode]);
    if (V.nkeys > 0 && n + 2 < cap) {
        buf[n++] = ' ';
        for (int i = 0; i < V.nkeys && n + 2 < cap; i++)
            buf[n++] = V.keys[i] < 0x80 && V.keys[i] >= 0x20 ? (char)V.keys[i] : '?';
        buf[n] = '\0';
    }
}

/* The : / ? line being typed (for drawing), or NULL. */
static const char *vim_cmdline(void)
{
    static char buf[260];
    if (!V.on || !V.cmd)
        return NULL;
    snprintf(buf, sizeof buf, "%c%s", V.cmdtype, V.cmdbuf);
    return buf;
}

/* EV_KEY: true if vim used the key. */
static bool vim_key(int key, unsigned mods)
{
    Tab *t = focused_tab();
    bool ctrl = mods & MOD_CTRL, alt = mods & MOD_ALT;
    bool esc = key == KEY_ESCAPE || (mods == MOD_CTRL && key == '['); /* Ctrl+Shift+[ folds */

    if (V.cmd) {
        if (esc) {
            V.cmd = false;
        } else if (key == KEY_ENTER) {
            vim_cmd_run(t);
        } else if (key == KEY_BACKSPACE) {
            if (V.cmdlen == 0)
                V.cmd = false;
            else {
                do
                    V.cmdlen--;
                while (V.cmdlen > 0 && ((unsigned char)V.cmdbuf[V.cmdlen] & 0xC0) == 0x80);
                V.cmdbuf[V.cmdlen] = '\0';
            }
        } else if (ctrl && key == 'v') {
            char *clip = plat_get_clipboard();
            for (char *c = clip; c && *c && *c != '\n' && *c != '\r' && V.cmdlen + 1 < (int)sizeof V.cmdbuf; c++)
                V.cmdbuf[V.cmdlen++] = *c;
            V.cmdbuf[V.cmdlen] = '\0';
            free(clip);
        }
        return true; /* the line takes every key */
    }
    if (V.mode == VM_INSERT) {
        if (!esc)
            return false;
        if (AC.open) /* first Esc: the completion list... */
            ac_close();
        if (SG.shown) { /* ...and the parameter hint go with it */
            sig_hide();
            SG.shown = false;
        }
        vim_escape(t);
        return true;
    }

    /* normal and visual mode */
    if (esc) {
        if (V.nkeys > 0) {
            V.nkeys = 0;
            return true;
        }
        if (A.find.open && A.find.pane == A.focus) {
            A.find.open = false;
            return true;
        }
        vim_feed(t, KEY_ESCAPE);
        return true;
    }
    if (ctrl && !alt) {
        switch (key) {
        case 'r': case 'd': case 'u': case 'e': case 'y':
            vim_feed(t, VK_CTRL(key));
            return true;
        default:
            V.nkeys = 0;
            return false; /* Ctrl+S, Ctrl+P...: cedit's */
        }
    }
    if (alt)
        return false;
    switch (key) {
    case KEY_LEFT: case KEY_RIGHT: case KEY_UP: case KEY_DOWN: case KEY_HOME: case KEY_END:
    case KEY_PAGE_UP: case KEY_PAGE_DOWN: case KEY_ENTER: case KEY_BACKSPACE: case KEY_DELETE:
        vim_feed(t, key);
        return true;
    case KEY_TAB:
    case KEY_INSERT:
        return true;
    default:
        break;
    }
    if (key >= KEY_SPECIAL) /* F keys */
        return false;
    return true; /* a character: it comes again as text */
}

/* EV_TEXT: true if vim used the text (everything but typing in insert mode). */
static bool vim_text(const char *s)
{
    Tab *t = focused_tab();
    if (V.cmd) {
        size_t n = strlen(s);
        if ((size_t)V.cmdlen + n < sizeof V.cmdbuf) {
            memcpy(V.cmdbuf + V.cmdlen, s, n + 1);
            V.cmdlen += (int)n;
        }
        return true;
    }
    if (V.mode == VM_INSERT)
        return false;
    const char *end = s + strlen(s);
    while (s < end) {
        uint32_t cp = utf8_next(&s, end);
        if (!t || t != focused_tab() || V.cmd)
            break; /* the command closed the tab or opened the : line */
        vim_feed(t, (int)cp);
    }
    return true;
}

/* After a mouse click: a click ends visual mode; a drag selection becomes it at the next key. */
static void vim_after_click(void)
{
    if (!V.on)
        return;
    V.nkeys = 0;
    V.cmd = false;
    Tab *t = focused_tab();
    if (V.mode == VM_VISUAL || V.mode == VM_VLINE)
        V.mode = VM_NORMAL;
    if (t && V.mode == VM_NORMAL && cur_empty(primary(t)))
        vim_set(t, vim_clamp(tab_doc(t), primary(t)->head), true);
}

static void vim_enable(bool on)
{
    if (V.on == on)
        return;
    V.on = on;
    V.mode = VM_NORMAL;
    V.nkeys = 0;
    V.cmd = false;
    vim_group_end();
    Tab *t = focused_tab();
    if (on && t)
        vim_set(t, vim_clamp(tab_doc(t), primary(t)->head), true);
}

static bool vim_enabled(void)
{
    return V.on;
}

static void cmd_vim(void)
{
    vim_enable(!V.on);
    snprintf(A.note, sizeof A.note, V.on ? "Vim keys on: Esc normal, i insert, :w :q" : "Vim keys off");
}

static const Command *commands(int *n)
{
    static const Command list[] = {
        { "File: Open File...",              "Ctrl+P",         cmd_quick_open },
        { "File: Open Recent File...",       "Ctrl+R",         cmd_open_recent },
        { "File: Open Folder...",            "Ctrl+Shift+O",   cmd_open_folder },
        { "File: New File...",               "Ctrl+N",         cmd_new_file },
        { "File: New Folder...",             "Ctrl+Shift+N",   cmd_new_folder },
        { "File: Save",                      "Ctrl+S",         cmd_save },
        { "File: Save As...",                "Ctrl+Shift+S",   cmd_save_as },
        { "File: Save All",                  "",               cmd_save_all },
        { "File: Reload from Disk",          "",               cmd_reload },
        { "File: Close Tab",                 "Ctrl+W",         cmd_close_tab },
        { "File: Rename (explorer)...",      "F2",             cmd_rename },
        { "File: Delete (explorer)...",      "Delete",         cmd_delete },
        { "File: Refresh Explorer",          "F5",             cmd_refresh },
        { "File: Open Settings",             "",               cmd_open_settings },
        { "File: Quit",                      "Alt+F4",         cmd_quit },
        { "Edit: Undo",                      "Ctrl+Z",         cmd_undo },
        { "Edit: Redo",                      "Ctrl+Y",         cmd_redo },
        { "Edit: Select All",                "Ctrl+A",         cmd_select_all },
        { "Edit: Toggle Comment",            "Ctrl+/",         cmd_comment },
        { "Edit: Indent Lines",              "Tab",            cmd_indent },
        { "Edit: Outdent Lines",             "Shift+Tab",      cmd_outdent },
        { "Edit: Add Cursor Above",          "Ctrl+Alt+Up",    cmd_cursor_above },
        { "Edit: Add Cursor Below",          "Ctrl+Alt+Down",  cmd_cursor_below },
        { "Edit: Select Next Occurrence",    "Ctrl+D",         cmd_next_occurrence },
        { "Edit: Move Lines Up",             "Ctrl+Alt+Shift+Up",   cmd_move_up },
        { "Edit: Move Lines Down",           "Ctrl+Alt+Shift+Down", cmd_move_down },
        { "Edit: Duplicate Lines",           "Ctrl+Shift+D",   cmd_duplicate },
        { "Edit: Delete Lines",              "Ctrl+Shift+K",   cmd_delete_lines },
        { "Edit: Trim Trailing Whitespace",  "",               cmd_trim },
        { "Edit: Complete Word",             "Ctrl+Space",     cmd_complete },
        { "Edit: Show Parameter Hints",      "Ctrl+Shift+Space", cmd_param_hint },
        { "Search: Find",                    "Ctrl+F",         cmd_find },
        { "Search: Replace",                 "Ctrl+H",         cmd_replace },
        { "Search: Find in Files...",        "Ctrl+Shift+F",   cmd_find_in_files },
        { "Search: Replace in Files...",     "Ctrl+Shift+H",   cmd_replace_in_files },
        { "Search: Undo Replace in Files",   "",               cmd_undo_replace },
        { "Edit: Rename Symbol...",          "F2",             cmd_rename_symbol },
        { "Go: Go to Line...",               "Ctrl+G",         cmd_goto_line },
        { "Go: Go to Symbol...",             "Ctrl+Shift+G",   cmd_goto_symbol },
        { "Go: Go to Definition",            "F12",            cmd_goto_definition },
        { "Go: Back",                        "Alt+Left",       cmd_back },
        { "Go: Forward",                     "Alt+Right",      cmd_forward },
        { "Go: Matching Bracket",            "Ctrl+Shift+\\",  cmd_bracket },
        { "Go: Next Change",                 "F7",             cmd_next_change },
        { "Go: Previous Change",             "Shift+F7",       cmd_prev_change },
        { "Build: Build",                    "F9",             cmd_build },
        { "Build: Build and Run",            "Ctrl+F9",        cmd_build_run },
        { "Build: Run Without Building",     "",               cmd_run },
        { "Build: Stop",                     "F9",             cmd_stop },
        { "Build: Next Error",               "F8",             cmd_next_error },
        { "Build: Previous Error",           "Shift+F8",       cmd_prev_error },
        { "Build: Set Build Command...",     "",               cmd_set_build_command },
        { "Build: Set Run Command...",       "",               cmd_set_run_command },
        { "View: Theme Classic (blue)",      "Ctrl+T",         cmd_theme_classic },
        { "View: Theme Dark (black)",        "Ctrl+T",         cmd_theme_dark },
        { "View: Theme Visual C++ (white, gray)", "Ctrl+T",     cmd_theme_visual },
        { "View: Theme Visual Studio (modern, dark)", "Ctrl+T", cmd_theme_studio },
        { "View: Fold",                      "Ctrl+Shift+[",   cmd_fold },
        { "View: Unfold",                    "Ctrl+Shift+]",   cmd_unfold },
        { "View: Fold All",                  "",               cmd_fold_all },
        { "View: Unfold All",                "",               cmd_unfold_all },
        { "View: Toggle Line Numbers",       "Ctrl+Shift+L",   cmd_line_numbers },
        { "View: Toggle Explorer",           "Ctrl+B",         cmd_toggle_explorer },
        { "View: Toggle Output Panel",       "Ctrl+J, Ctrl+`", cmd_toggle_output },
        { "View: Toggle Inline Errors",      "",               cmd_inline_errors },
        { "View: Toggle Git Change Marks",   "",               cmd_git_marks },
        { "View: Focus Explorer / Editor",   "Ctrl+E",         cmd_focus_explorer },
        { "View: Split Side by Side",        "Ctrl+\\",        cmd_split_side },
        { "View: Split Stacked",             "Ctrl+\\",        cmd_split_stack },
        { "View: Single Pane",               "Ctrl+\\",        cmd_split_none },
        { "View: Font IBM (classic)",        "",               cmd_font_ibm },
        { "View: Font Terminus (modern)",    "",               cmd_font_terminus },
        { "View: Bigger Font",               "Ctrl+=",         cmd_font_bigger },
        { "View: Smaller Font",              "Ctrl+-",         cmd_font_smaller },
        { "View: Default Font Size",         "Ctrl+0",         cmd_font_default },
        { "View: Fullscreen",                "Alt+Enter",      cmd_fullscreen },
        { "View: Toggle CRT Effect",         "",               cmd_crt },
        { "Edit: Toggle Vim Mode",           "",               cmd_vim },
    };
    *n = (int)(sizeof list / sizeof list[0]);
    return list;
}

static bool handle_global_key(int key, unsigned mods)
{
    bool ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT, alt = mods & MOD_ALT;
    Tab *t = focused_tab();

    if (alt && !ctrl && !shift && key == KEY_ENTER) {
        plat_toggle_fullscreen();
        return true;
    }
    if (alt && shift && !ctrl &&
        (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP || key == KEY_DOWN)) {
        resize_key(key);
        return true;
    }
    if (key == KEY_F3 && !ctrl && !alt) {
        find_next(!shift);
        return true;
    }
    if (key == KEY_F1 && !ctrl && !alt) { /* F1, as in Turbo: everything cedit can do */
        cmd_palette();
        return true;
    }
    if (key == KEY_F9 && !alt && !shift) { /* F9 build, Ctrl+F9 build and run; either stops */
        out_begin(true, ctrl);
        return true;
    }
    if (key == KEY_F8 && !ctrl && !alt) {
        out_next_error(!shift);
        return true;
    }
    if (key == KEY_F7 && !ctrl && !alt) {
        if (t)
            goto_change(t, !shift);
        return true;
    }
    if (key == KEY_F2 && !ctrl && !alt && !shift && A.focus >= 0 && !O.focused) {
        cmd_rename_symbol(); /* in the explorer F2 renames the file */
        return true;
    }
    if (key == KEY_F12 && !ctrl && !alt && !shift) {
        if (t && !O.focused)
            goto_definition(t);
        return true;
    }
    if (alt && !ctrl && !shift && (key == KEY_LEFT || key == KEY_RIGHT)) { /* back / forward */
        nav_go(key == KEY_RIGHT);
        return true;
    }
    if (!ctrl || alt) /* Ctrl+Alt is AltGr on many keyboards: that's typing, not a shortcut */
        return false;
    if (key == 'f' && shift) {
        cmd_find_in_files();
        return true;
    }

    switch (key) {
    case '=':
    case '+':
        render_set_step(render_step() + 1);
        return true;
    case '-':
        render_set_step(render_step() - 1);
        return true;
    case '0':
        render_set_step(render_default_step(plat_display_scale()));
        return true;
    case 't': /* next theme (the palette has them all too) */
        for (int i = 0; i < THEME_COUNT; i++)
            if (A.theme == themes[i]) {
                A.theme = themes[(i + 1) % THEME_COUNT];
                break;
            }
        return true;
    case 'l': /* Ctrl+Shift+L: line numbers */
        if (!shift)
            return false;
        A.line_numbers = !A.line_numbers;
        return true;
    case 'b':
        A.sidebar = !A.sidebar;
        if (!A.sidebar && A.focus < 0)
            focus_pane(A.last_pane);
        return true;
    case 'e':
        toggle_explorer_focus();
        return true;
    case '1':
        focus_pane(0);
        return true;
    case '2':
        focus_pane(1);
        return true;
    case '\\':
        if (shift) { /* Ctrl+Shift+\: jump to the matching bracket */
            if (t)
                jump_to_bracket(t);
        } else {
            cycle_split();
        }
        return true;
    case 's':
        if (shift)
            cmd_save_as();
        else if (t)
            save_doc(tab_doc(t));
        return true;
    case 'p':
        if (shift)
            cmd_palette();
        else
            cmd_quick_open();
        return true;
    case 'o':
        if (shift)
            cmd_open_folder();
        else
            cmd_quick_open();
        return true;
    case 'r':
        cmd_open_recent();
        return true;
    case 'n':
        if (shift)
            cmd_new_folder();
        else
            cmd_new_file();
        return true;
    case 'g':
        if (shift)
            cmd_goto_symbol();
        else
            cmd_goto_line();
        return true;
    case '`': /* Ctrl+` (or Ctrl+~), as in VS Code */
    case 'j':
        out_toggle();
        return true;
    case 'c':
        if (O.focused) { /* copy the selected line of output */
            if (O.sel >= 0)
                plat_set_clipboard(O.lines[O.sel].text);
            return true;
        }
        break;
    case 'w':
        close_focused_tab();
        return true;
    case KEY_TAB: {
        Pane *p = focused_pane();
        if (p && p->ntabs > 0)
            p->active = (p->active + (shift ? p->ntabs - 1 : 1)) % p->ntabs;
        return true;
    }
    }

    if (!t)
        return false;
    switch (key) {
    case 'z':
        undo_redo(t, shift);
        return true;
    case 'y':
        undo_redo(t, true);
        return true;
    case 'c':
        copy_selection(t, false);
        return true;
    case 'x':
        copy_selection(t, true);
        return true;
    case 'v':
        if (A.find.open && A.find.focused && A.find.pane == A.focus) {
            char *clip = plat_get_clipboard();
            if (clip)
                find_type(clip);
            free(clip);
        } else {
            paste(t);
        }
        return true;
    case 'a':
        set_single(t, 0, buf_len(&tab_doc(t)->buf));
        return true;
    case 'd':
        if (shift)
            duplicate_lines(t);
        else
            select_next_occurrence(t);
        return true;
    case 'k':
        if (!shift)
            return false;
        delete_lines(t);
        return true;
    case ' ': /* Ctrl+Space: completion; Ctrl+Shift+Space: the parameter hint again */
        if (shift)
            SG.hidden = false;
        else
            ac_update(true);
        return true;
    case 'f':
        A.find.replace = false;
        open_find();
        return true;
    case 'h':
        if (shift)
            cmd_replace_in_files();
        else
            open_replace();
        return true;
    case '/':
        toggle_comment(t);
        return true;
    case '[':
    case ']':
        if (!shift)
            return false;
        key == '[' ? fold_tab(t) : unfold_tab(t);
        return true;
    }
    return false;
}

static void handle_explorer_key(int key)
{
    int page = A.side_rect.h > 3 ? A.side_rect.h - 3 : 1;
    ExpRow e = explorer_row(A.side_sel);
    switch (key) {
    case KEY_UP:        A.side_sel--; break;
    case KEY_DOWN:      A.side_sel++; break;
    case KEY_PAGE_UP:   A.side_sel -= page; break;
    case KEY_PAGE_DOWN: A.side_sel += page; break;
    case KEY_HOME:      A.side_sel = 0; break;
    case KEY_END:       A.side_sel = explorer_count() - 1; break;
    case KEY_ENTER:     explorer_activate(); break;
    case KEY_RIGHT:     /* open a folder, or step into it */
        if (e.is_dir && !e.expanded)
            explorer_set_expanded(A.side_sel, true);
        else if (e.is_dir)
            A.side_sel++;
        break;
    case KEY_LEFT:      /* close a folder, or go to the parent */
        if (e.is_dir && e.expanded)
            explorer_set_expanded(A.side_sel, false);
        else if (explorer_parent(A.side_sel) >= 0)
            A.side_sel = explorer_parent(A.side_sel);
        break;
    case KEY_F5:        cmd_refresh(); break;
    case KEY_F2:        cmd_rename(); break;
    case KEY_DELETE:    cmd_delete(); break;
    case KEY_ESCAPE:    focus_pane(A.last_pane); break;
    default: return;
    }
    A.side_follow = true;
}

/* Moves every cursor; with Shift the selections grow instead. */
static void move_cursors(Tab *t, int key, bool shift, bool ctrl, int page)
{
    Doc *d = tab_doc(t);
    size_t len = buf_len(&d->buf), nlines = buf_line_count(&d->buf);
    for (int i = 0; i < t->ncurs; i++) {
        Cur *c = &t->curs[i];
        size_t h = c->head, line = buf_line_of(&d->buf, h);
        bool keep_goal = false;
        bool collapse = !shift && !cur_empty(c);
        switch (key) {
        case KEY_LEFT:
            h = collapse ? cur_min(c) : ctrl ? word_left(d, h) : prev_char(d, h);
            if (!collapse && folds_hiding(&t->folds, buf_line_of(&d->buf, h)) != SIZE_MAX) /* over a fold */
                h = buf_line_end(&d->buf, folds_hiding(&t->folds, buf_line_of(&d->buf, h)));
            break;
        case KEY_RIGHT:
            h = collapse ? cur_max(c) : ctrl ? word_right(d, h) : next_char(d, h);
            if (!collapse && folds_hiding(&t->folds, buf_line_of(&d->buf, h)) != SIZE_MAX) {
                size_t next = folds_move(&t->folds, line, 1, nlines);
                h = next != line ? buf_line_start(&d->buf, next) : c->head;
            }
            break;
        case KEY_UP:
            if (ctrl) { /* block: to the blank line before this paragraph (Emacs M-{) */
                size_t k = line;
                while (k > 0 && !(line_blank(d, k - 1) && !line_blank(d, k)))
                    k--;
                h = buf_line_start(&d->buf, k > 0 ? k - 1 : 0);
                break;
            }
            h = line > 0 ? pos_at_col(d, folds_move(&t->folds, line, -1, nlines), c->goal) : 0;
            keep_goal = line > 0;
            break;
        case KEY_DOWN: {
            if (ctrl) { /* block: to the blank line after this paragraph (Emacs M-}) */
                size_t k = line + 1;
                while (k < nlines && !(line_blank(d, k) && !line_blank(d, k - 1)))
                    k++;
                h = k < nlines ? buf_line_start(&d->buf, k) : len;
                break;
            }
            size_t next = folds_move(&t->folds, line, 1, nlines);
            h = next != line ? pos_at_col(d, next, c->goal) : buf_line_end(&d->buf, line);
            keep_goal = next != line;
            break;
        }
        case KEY_PAGE_UP: {
            h = pos_at_col(d, folds_move(&t->folds, line, -page, nlines), c->goal);
            keep_goal = true;
            break;
        }
        case KEY_PAGE_DOWN: {
            h = pos_at_col(d, folds_move(&t->folds, line, page, nlines), c->goal);
            keep_goal = true;
            break;
        }
        case KEY_HOME:
            if (ctrl) {
                h = 0;
            } else {
                /* smart Home: first non-blank character, then the real line start */
                size_t ind = indent_end(d, line);
                h = h == ind ? buf_line_start(&d->buf, line) : ind;
            }
            break;
        case KEY_END:
            h = ctrl ? len : buf_line_end(&d->buf, line);
            break;
        }
        c->head = h;
        if (!shift)
            c->anchor = h;
        if (!keep_goal)
            c->goal = col_of(d, h);
    }
    normalize(t);
    t->follow = true;
}

static void handle_editor_key(int key, unsigned mods)
{
    Tab *t = focused_tab();
    if (!t)
        return;
    Doc *d = tab_doc(t);
    Pane *p = focused_pane();
    bool ctrl = mods & MOD_CTRL, shift = mods & MOD_SHIFT, alt = mods & MOD_ALT;
    int page = p->body_h > 1 ? p->body_h - 1 : 1;

    /* keys for the find field */
    if (A.find.open && A.find.focused && A.find.pane == A.focus) {
        if (ctrl && !alt && key == KEY_ENTER) { /* Ctrl+Enter: replace all */
            if (A.find.replace)
                replace_all();
            return;
        }
        if (!ctrl) {
            A.find.status[0] = '\0';
            switch (key) {
            case KEY_ENTER:
                if (A.find.field == 1 && !shift)
                    replace_one();
                else
                    find_next(!shift);
                return;
            case KEY_TAB: /* switch between Find and With */
                if (A.find.replace) {
                    A.find.field ^= 1;
                    A.find.fresh = false;
                }
                return;
            case KEY_BACKSPACE: find_backspace(); return;
            case KEY_ESCAPE:    A.find.open = false; return;
            default: break;
            }
        }
    }

    if (ctrl && alt && shift && (key == KEY_UP || key == KEY_DOWN)) {
        move_lines(t, key == KEY_DOWN);
        return;
    }
    if (ctrl && alt && (key == KEY_UP || key == KEY_DOWN)) {
        add_cursor_vertical(t, key == KEY_DOWN);
        return;
    }

    switch (key) {
    case KEY_LEFT:
    case KEY_RIGHT:
    case KEY_HOME:
    case KEY_END:
        move_cursors(t, key, shift, ctrl, page);
        break;
    case KEY_UP:
    case KEY_DOWN:
        if (alt && !ctrl) { /* Alt+Up/Down: scroll the view, leave the cursor */
            t->top = folds_move(&t->folds, t->top, key == KEY_UP ? -1 : 1, buf_line_count(&d->buf));
            break;
        }
        move_cursors(t, key, shift, ctrl, page); /* Ctrl: by block */
        break;
    case KEY_PAGE_UP:
    case KEY_PAGE_DOWN: {
        size_t line = buf_line_of(&d->buf, primary(t)->head);
        size_t nlines = buf_line_count(&d->buf);
        size_t to = folds_move(&t->folds, line, key == KEY_PAGE_UP ? -page : page, nlines);
        long long n = to < line ? -(long long)folds_rows(&t->folds, to, line) : (long long)folds_rows(&t->folds, line, to);
        t->top = folds_move(&t->folds, t->top, n, nlines);
        move_cursors(t, key, shift, false, page);
        break;
    }
    case KEY_BACKSPACE:
        delete_chars(t, false, ctrl);
        break;
    case KEY_DELETE:
        delete_chars(t, true, ctrl);
        break;
    case KEY_ENTER:
        if (!ctrl)
            apply_edits(t, EDIT_OTHER, enter_fn, NULL);
        break;
    case KEY_TAB:
        if (ctrl)
            break;
        if (shift)
            indent_lines(t, true);
        else if (selection_spans_lines(t))
            indent_lines(t, false);
        else
            apply_edits(t, EDIT_OTHER, tab_fn, NULL);
        break;
    case KEY_INSERT:
        A.overwrite = !A.overwrite;
        break;
    case KEY_ESCAPE:
        /* hide the parameter hint, close find, then drop extra cursors, then the selection */
        if (SG.shown) {
            sig_hide();
            SG.shown = false;
        } else if (A.find.open && A.find.pane == A.focus) {
            A.find.open = false;
        } else if (t->ncurs > 1) {
            Cur keep = *primary(t);
            t->curs[0] = keep;
            t->ncurs = 1;
        } else {
            t->curs[0].anchor = t->curs[0].head;
        }
        break;
    default:
        break;
    }
}

/* ---- mouse ------------------------------------------------------------------------------ */

static void pixel_to_cell(int px, int py, int *cx, int *cy)
{
    int cw, ch;
    render_cell_size(&cw, &ch);
    *cx = px < 0 ? -1 : px / cw;
    *cy = py < 0 ? -1 : py / ch;
}

static bool on_tab_label(const Pane *p, int cx)
{
    for (int k = 0; k < p->nhits; k++)
        if (cx >= p->hits[k].x0 && cx < p->hits[k].x1)
            return true;
    return false;
}

/* Which draggable border is at cell (cx, cy)? Sets *off to the grab offset. */
static int border_at(int cx, int cy, int *off)
{
    Rect orr = O.rect; /* the output panel's top border, or the pane border above it */
    if (orr.h > 0 && (cy == orr.y || cy == orr.y - 1) && cx >= orr.x && cx < orr.x + orr.w) {
        *off = cy - orr.y;
        return DRAG_OUTPUT;
    }
    Rect sr = A.side_rect;
    if (sr.w > 0) {
        int edge = sr.x + sr.w - 1; /* explorer's right border; the pane's left border is next to it */
        if (cx == edge || cx == edge + 1) {
            *off = cx - edge;
            return DRAG_SIDEBAR;
        }
    }
    if (A.split == SPLIT_SIDE) {
        Rect p0 = A.panes[0].rect;
        int edge = p0.x + p0.w - 1;
        if ((cx == edge || cx == edge + 1) && cy >= p0.y && cy < p0.y + p0.h) {
            *off = cx - edge;
            return DRAG_SPLIT;
        }
    } else if (A.split == SPLIT_STACK) {
        Rect p0 = A.panes[0].rect;
        int edge = p0.y + p0.h - 1;
        bool tabs = cy == edge + 1 && on_tab_label(&A.panes[1], cx);
        if ((cy == edge || cy == edge + 1) && !tabs && cx >= p0.x && cx < p0.x + p0.w) {
            *off = cy - edge;
            return DRAG_SPLIT;
        }
    }
    return DRAG_NONE;
}

static MouseCursor drag_cursor(int kind)
{
    if (kind == DRAG_SIDEBAR || (kind == DRAG_SPLIT && A.split == SPLIT_SIDE))
        return CURSOR_RESIZE_EW;
    if (kind == DRAG_SPLIT || kind == DRAG_OUTPUT)
        return CURSOR_RESIZE_NS;
    return CURSOR_ARROW;
}

static void drag_border(int cx, int cy)
{
    if (A.drag == DRAG_OUTPUT) {
        O.h = clampi(A.rows - (cy - A.drag_off), 3, A.rows - MIN_PANE_ROWS);
        return;
    }
    if (A.drag == DRAG_SIDEBAR) {
        A.side_w = clampi(cx - A.drag_off + 1, SIDEBAR_MIN_W, A.cols - 2 * MIN_PANE_COLS);
    } else if (A.drag == DRAG_SPLIT && A.split == SPLIT_SIDE && A.area.w > 0) {
        int w0 = clampi(cx - A.drag_off - A.area.x + 1, MIN_PANE_COLS, A.area.w - MIN_PANE_COLS);
        A.split_frac = (float)w0 / (float)A.area.w;
    } else if (A.drag == DRAG_SPLIT && A.split == SPLIT_STACK && A.area.h > 0) {
        int h0 = clampi(cy - A.drag_off - A.area.y + 1, MIN_PANE_ROWS, A.area.h - MIN_PANE_ROWS);
        A.split_frac = (float)h0 / (float)A.area.h;
    }
}

/* Text position under screen cell (cx, cy) of a pane; scrolls when outside the text. */
static size_t pos_from_cell(Pane *p, Tab *t, int cx, int cy)
{
    Doc *d = tab_doc(t);
    size_t nlines = buf_line_count(&d->buf);
    long long row = cy - p->text_y;
    if (row < 0 && t->top > 0) { /* dragging above or below the text scrolls it */
        t->top = folds_move(&t->folds, t->top, -1, nlines);
        row = 0;
    } else if (row >= p->body_h && folds_rows(&t->folds, t->top, nlines) > (size_t)p->body_h) {
        t->top = folds_move(&t->folds, t->top, 1, nlines);
        row = p->body_h - 1;
    }
    if (row < 0)
        row = 0;
    if ((size_t)row >= folds_rows(&t->folds, t->top, nlines)) { /* below the last line */
        size_t head = folds_hiding(&t->folds, nlines - 1);
        return head != SIZE_MAX ? buf_line_end(&d->buf, head) : buf_len(&d->buf);
    }
    size_t line = folds_move(&t->folds, t->top, row, nlines);
    int col = cx < p->text_x ? 0 : t->left + (cx - p->text_x);
    return pos_at_col(d, line, col);
}

/* Click in a pane's text: place the cursor, Shift extends, Alt adds a cursor,
 * double-click selects a word, triple-click a line. */
static void click_text(Pane *p, int cx, int cy, int clicks, unsigned mods)
{
    if (p->ntabs == 0 || cy < p->text_y || cy >= p->text_y + p->body_h)
        return;
    if (cx < p->rect.x + 1 || cx >= p->rect.x + p->rect.w - 1)
        return;
    Tab *t = &p->tabs[p->active];
    Doc *d = tab_doc(t);
    size_t pos = pos_from_cell(p, t, cx, cy);
    if (clicks == 1 && !mods && fold_click(p, t, buf_line_of(&d->buf, pos), cx))
        return;

    if (A.find.open && A.find.pane == A.focus)
        A.find.focused = false;

    if (mods & MOD_ALT) {
        add_cur(t, pos, pos);
        normalize(t);
        return;
    }
    if (mods & MOD_SHIFT) {
        Cur *c = primary(t);
        Cur keep = *c;
        keep.head = pos;
        keep.goal = col_of(d, pos);
        t->curs[0] = keep;
        t->ncurs = 1;
    } else if (clicks == 2) {
        size_t s, e;
        if (word_at(d, pos, &s, &e))
            set_single(t, s, e);
        else
            set_single(t, pos, pos);
    } else if (clicks >= 3) {
        size_t line = buf_line_of(&d->buf, pos);
        size_t e = line + 1 < buf_line_count(&d->buf) ? buf_line_start(&d->buf, line + 1) : buf_len(&d->buf);
        set_single(t, buf_line_start(&d->buf, line), e);
    } else {
        set_single(t, pos, pos);
    }
    t->follow = false;
    A.drag = DRAG_SELECT;
    A.drag_pane = (int)(p - A.panes);
}

static void handle_click(const Event *ev)
{
    if (ev->button != MOUSE_LEFT)
        return;
    int cx, cy;
    pixel_to_cell(ev->x, ev->y, &cx, &cy);

    int off;
    int kind = border_at(cx, cy, &off);
    if (kind != DRAG_NONE) {
        if (ev->clicks >= 2) { /* double-click a border: back to the default size */
            if (kind == DRAG_SIDEBAR)
                A.side_w = 0;
            else if (kind == DRAG_OUTPUT)
                O.h = 0;
            else
                A.split_frac = 0.5f;
            return;
        }
        A.drag = kind;
        A.drag_off = off;
        return;
    }

    if (rect_contains(O.rect, cx, cy)) {
        out_focus();
        int row = cy - (O.rect.y + 1);
        if (row >= 0 && row < O.rect.h - 2 && O.top + row < O.n) {
            O.sel = O.top + row;
            O.tail = false;
            if (O.lines[O.sel].hit && cx < O.rect.x + 5)
                change_toggle(O.sel, false);
            else if (ev->clicks >= 2)
                out_jump(O.sel);
        }
        return;
    }

    if (rect_contains(A.side_rect, cx, cy)) {
        A.focus = -1;
        O.focused = false;
        int row = cy - (A.side_rect.y + 1);
        if (row >= 0 && row < A.side_rect.h - 2 && A.side_top + row < explorer_count()) {
            A.side_sel = A.side_top + row;
            ExpRow e = explorer_row(A.side_sel);
            /* folders open with one click, files with a double-click */
            if (e.is_dir ? ev->clicks == 1 : ev->clicks >= 2)
                explorer_activate();
        }
        return;
    }

    for (int i = 0; i < pane_count(); i++) {
        Pane *p = &A.panes[i];
        if (!rect_contains(p->rect, cx, cy))
            continue;
        focus_pane(i);
        if (cy == p->rect.y) {
            for (int k = 0; k < p->nhits; k++)
                if (cx >= p->hits[k].x0 && cx < p->hits[k].x1)
                    p->active = k;
        } else {
            click_text(p, cx, cy, ev->clicks, ev->mods);
        }
        return;
    }
}

/* The widest of the lines a tab shows, in columns: how far it can scroll right. */
static int widest_visible(const Pane *p, const Tab *t)
{
    Doc *d = tab_doc(t);
    size_t n = buf_line_count(&d->buf);
    int w = 0;
    size_t l = t->top;
    for (int row = 0; row < p->body_h && l < n; row++) {
        int c = col_of(d, buf_line_end(&d->buf, l));
        if (c > w)
            w = c;
        size_t next = folds_move(&t->folds, l, 1, n);
        if (next == l)
            break;
        l = next;
    }
    return w;
}

/* Shift+wheel, a tilting wheel or a sideways touchpad swipe: positive = right. */
static void wheel_sideways(int cx, int cy, int notches)
{
    for (int i = 0; i < pane_count(); i++) {
        Pane *p = &A.panes[i];
        if (!rect_contains(p->rect, cx, cy) || !p->ntabs)
            continue;
        Tab *t = &p->tabs[p->active];
        int left = t->left + notches * 6;
        if (notches > 0) { /* stop once the end of the widest line shows, with room after it */
            int max = widest_visible(p, t) - p->text_w + 4;
            t->left = clampi(left, 0, max > t->left ? max : t->left);
        } else {
            t->left = clampi(left, 0, t->left);
        }
    }
}

static void handle_wheel(const Event *ev)
{
    int cx, cy;
    pixel_to_cell(ev->x, ev->y, &cx, &cy);
    bool shift = (ev->mods & MOD_SHIFT) && !(ev->mods & MOD_CTRL);

    A.wheel_acc_x += shift ? -ev->wheel_y : ev->wheel_x;
    int side = (int)A.wheel_acc_x;
    A.wheel_acc_x -= (float)side;
    if (side)
        wheel_sideways(cx, cy, side);
    if (shift)
        return;

    A.wheel_acc += ev->wheel_y;
    int notches = (int)A.wheel_acc;
    if (notches == 0)
        return;
    A.wheel_acc -= (float)notches;

    if (ev->mods & MOD_CTRL) { /* Ctrl+wheel = font size */
        render_set_step(render_step() + (notches > 0 ? 1 : -1));
        return;
    }

    if (rect_contains(A.side_rect, cx, cy)) {
        A.side_top -= notches * 3;
        return;
    }
    if (rect_contains(O.rect, cx, cy)) {
        O.top -= notches * 3;
        O.tail = false;
        return;
    }
    for (int i = 0; i < pane_count(); i++) {
        Pane *p = &A.panes[i];
        if (!rect_contains(p->rect, cx, cy) || !p->ntabs)
            continue;
        Tab *t = &p->tabs[p->active];
        t->top = folds_move(&t->folds, t->top, -(long long)notches * 3, buf_line_count(&tab_doc(t)->buf));
    }
}

/* ---- events ----------------------------------------------------------------------------- */

int app_timeout_ms(void)
{
    int t = -1; /* -1: sleep until the next event */
    uint64_t now = plat_ticks_ms();
    if (A.blink && A.win_focused && focused_tab()) /* the next cursor blink */
        t = (int)(BLINK_MS - (now - A.blink_epoch) % BLINK_MS);
    if (O.proc && (t < 0 || t > 30)) /* a build is running: collect its output often */
        t = 30;
    if (SW.due) { /* swap files to write */
        int left = SW.due > now ? (int)(SW.due - now) : 0;
        if (t < 0 || left < t)
            t = left;
    }
    int m = marks_timeout(now);
    return m >= 0 && (t < 0 || m < t) ? m : t;
}

bool app_handle(const Event *ev)
{
    /* typing or clicking shows the cursor right away */
    if (ev->type == EV_KEY || ev->type == EV_TEXT || ev->type == EV_MOUSE_DOWN)
        A.blink_epoch = plat_ticks_ms();
    if (ev->type == EV_KEY || ev->type == EV_MOUSE_DOWN)
        A.note[0] = '\0';

    switch (ev->type) {
    case EV_QUIT:
        return !confirm_quit();
    case EV_KEY:
        MB.eat_text = false;
        if (ev->key == 'f' && (ev->mods & MOD_CTRL) && A.find.open) {
            A.find.focused = true; /* Ctrl+F again: back into the find field */
            A.find.fresh = true;
        }
        {
            bool ctrl_space = ev->key == ' ' && (ev->mods & MOD_CTRL);
            bool ac_was_open = AC.open;
            AC.eat_space = false;
            if (D.kind) { /* a dialog is open: it gets the keys */
                if (ev->key == KEY_ENTER && (ev->mods & MOD_ALT))
                    plat_toggle_fullscreen();
                else
                    dlg_key(ev->key, ev->mods);
                break;
            }
            if (vim_active() && vim_key(ev->key, ev->mods))
                break;
            if (A.focus >= 0 && !O.focused && ac_key(ev->key, ev->mods))
                break;
            if (!handle_global_key(ev->key, ev->mods)) {
                if (O.focused)
                    handle_output_key(ev->key, ev->mods);
                else if (A.focus < 0)
                    handle_explorer_key(ev->key);
                else
                    handle_editor_key(ev->key, ev->mods);
            }
            /* the completion list follows Backspace/Delete; other keys close it */
            if (ctrl_space)
                AC.eat_space = true;
            else if (ac_was_open && !(ev->mods & MOD_CTRL) &&
                     (ev->key == KEY_BACKSPACE || ev->key == KEY_DELETE))
                ac_update(false);
            else
                ac_close();
        }
        break;
    case EV_TEXT:
        if (MB.eat_text) { /* the letter that answered a message box */
            MB.eat_text = false;
            break;
        }
        if (AC.eat_space && strcmp(ev->text, " ") == 0) {
            AC.eat_space = false;
            break;
        }
        AC.eat_space = false;
        if (D.kind) {
            dlg_type(ev->text);
            break;
        }
        if (vim_active() && vim_text(ev->text))
            break;
        if (O.focused) { /* the output panel takes no typing, but for the list of changes */
            if (strcmp(ev->text, " ") == 0)
                change_toggle(O.sel, false);
            else if (strcmp(ev->text, "f") == 0 || strcmp(ev->text, "F") == 0)
                change_toggle(O.sel, true);
            break;
        }
        if (A.focus >= 0 && A.find.open && A.find.focused && A.find.pane == A.focus) {
            find_type(ev->text);
        } else if (A.focus >= 0 && focused_tab()) {
            type_text(focused_tab(), ev->text, strlen(ev->text));
            bool word = *ev->text != '\0';
            for (const char *c = ev->text; *c; c++)
                word &= is_word_byte(*c);
            /* . and > (of ->) open the member list in C */
            bool member = strcmp(ev->text, ".") == 0 || strcmp(ev->text, ">") == 0;
            if (word || member)
                ac_update(false);
            else
                ac_close();
        }
        break;
    case EV_FOCUS:
        A.win_focused = ev->focused;
        if (!ev->focused)
            ac_close();
        else {
            cindex_check(); /* headers may have changed outside cedit */
            marks_refresh_git(); /* and there may be a new commit */
            if (!D.kind)
                check_disk_changes();
        }
        A.blink_epoch = plat_ticks_ms();
        break;
    case EV_MOUSE_DOWN:
        ac_close();
        if (D.kind) {
            int cx, cy;
            pixel_to_cell(ev->x, ev->y, &cx, &cy);
            if (ev->button == MOUSE_LEFT && cy >= D.list_y && cy < D.list_y + D.list_rows)
                dlg_click(cx, cy, ev->clicks);
            else
                dlg_close(); /* clicking outside closes it */
            break;
        }
        handle_click(ev);
        vim_after_click();
        break;
    case EV_MOUSE_UP:
        if (ev->button == MOUSE_LEFT)
            A.drag = DRAG_NONE;
        break;
    case EV_MOUSE_MOVE: {
        int cx, cy;
        pixel_to_cell(ev->x, ev->y, &cx, &cy);
        bool held = ev->buttons & MOUSE_MASK(MOUSE_LEFT);
        if (A.drag == DRAG_SELECT && held) {
            Pane *p = &A.panes[A.drag_pane];
            if (p->ntabs) {
                Tab *t = &p->tabs[p->active];
                Cur *c = primary(t);
                c->head = pos_from_cell(p, t, cx, cy);
                c->goal = col_of(tab_doc(t), c->head);
                normalize(t);
            }
        } else if (A.drag != DRAG_NONE && held) {
            drag_border(cx, cy);
            plat_set_mouse_cursor(drag_cursor(A.drag));
        } else {
            int off;
            A.drag = DRAG_NONE;
            plat_set_mouse_cursor(drag_cursor(border_at(cx, cy, &off)));
        }
        break;
    }
    case EV_WHEEL:
        handle_wheel(ev);
        break;
    case EV_DROP_FILE: {
        int doc = open_doc(ev->text);
        if (doc >= 0) {
            int pane = A.focus >= 0 ? A.focus : clampi(A.last_pane, 0, pane_count() - 1);
            open_in_pane(pane, doc);
            focus_pane(pane);
        }
        break;
    }
    default:
        break;
    }
    if (A.quit) {
        A.quit = false;
        if (confirm_quit())
            return false;
    }
    return true;
}
