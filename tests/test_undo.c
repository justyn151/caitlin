/* test_undo.c - undo/redo restores text exactly, merges typing, tracks "modified". */
#include "../src/doc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond, ...)                                    \
    do {                                                    \
        if (!(cond)) {                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);     \
            printf(__VA_ARGS__);                            \
            printf("\n");                                   \
            failures++;                                     \
            return;                                         \
        }                                                   \
    } while (0)

static Doc *new_doc(void)
{
    char err[256];
    return doc_open("this-file-does-not-exist.c", err, sizeof err);
}

static int text_is(Doc *d, const char *want)
{
    char *t = doc_text(d, 0, buf_len(&d->buf));
    int ok = t && strcmp(t, want) == 0;
    if (!ok)
        printf("   text is \"%s\", want \"%s\"\n", t ? t : "(null)", want);
    free(t);
    return ok;
}

static void edit(Doc *d, int kind, uint64_t now, size_t pos, size_t ndel, const char *ins)
{
    Sel before = { pos, pos }, after = { pos + strlen(ins), pos + strlen(ins) };
    doc_begin(d, kind, &before, 1, now);
    doc_replace(d, pos, ndel, ins, strlen(ins));
    doc_end(d, &after, 1);
}

static void test_basic(void)
{
    Doc *d = new_doc();
    CHECK(d, "open");
    const Sel *s;
    int n;

    edit(d, EDIT_OTHER, 1000, 0, 0, "hello world");
    edit(d, EDIT_OTHER, 2000, 6, 5, "there");
    CHECK(text_is(d, "hello there"), "after edits");
    CHECK(d->modified, "modified");

    CHECK(doc_undo(d, &s, &n), "undo 1");
    CHECK(text_is(d, "hello world"), "after undo 1");
    CHECK(n == 1 && s[0].head == 6, "cursor restored to 6");
    CHECK(doc_undo(d, &s, &n), "undo 2");
    CHECK(text_is(d, ""), "after undo 2");
    CHECK(!d->modified, "back to unmodified");
    CHECK(!doc_undo(d, &s, &n), "nothing more to undo");

    CHECK(doc_redo(d, &s, &n), "redo 1");
    CHECK(doc_redo(d, &s, &n), "redo 2");
    CHECK(text_is(d, "hello there"), "after redo");
    CHECK(n == 1 && s[0].head == 11, "cursor after redo");

    /* a new edit clears redo */
    CHECK(doc_undo(d, &s, &n), "undo");
    edit(d, EDIT_OTHER, 3000, 0, 0, ">");
    CHECK(!doc_redo(d, &s, &n), "redo cleared");
    CHECK(text_is(d, ">hello world"), "after new edit");
    doc_close(d);
}

static void test_merge_typing(void)
{
    Doc *d = new_doc();
    CHECK(d, "open");
    const Sel *s;
    int n;

    /* typing "abc" quickly = one undo step */
    edit(d, EDIT_TYPE, 1000, 0, 0, "a");
    edit(d, EDIT_TYPE, 1100, 1, 0, "b");
    edit(d, EDIT_TYPE, 1200, 2, 0, "c");
    /* a pause starts a new step */
    edit(d, EDIT_TYPE, 9000, 3, 0, "d");
    CHECK(text_is(d, "abcd"), "typed");
    CHECK(doc_undo(d, &s, &n), "undo d");
    CHECK(text_is(d, "abc"), "after undo d");
    CHECK(doc_undo(d, &s, &n), "undo abc");
    CHECK(text_is(d, ""), "after undo abc");
    doc_close(d);
}

static void test_modified_after_save_point(void)
{
    Doc *d = new_doc();
    CHECK(d, "open");
    const Sel *s;
    int n;

    edit(d, EDIT_TYPE, 1000, 0, 0, "a");
    /* pretend a save happened here */
    d->saved_id = d->undo[d->nundo - 1].id;
    d->modified = false;
    edit(d, EDIT_TYPE, 1100, 1, 0, "b"); /* must not merge into the saved step */
    CHECK(d->modified, "modified after typing");
    CHECK(doc_undo(d, &s, &n), "undo");
    CHECK(text_is(d, "a"), "back to saved text");
    CHECK(!d->modified, "unmodified at the save point");
    doc_close(d);
}

static void test_multi_op_and_find(void)
{
    Doc *d = new_doc();
    CHECK(d, "open");
    const Sel *s;
    int n;

    edit(d, EDIT_OTHER, 0, 0, 0, "one two one two");
    /* two-cursor edit in one step, applied back to front */
    Sel cur[2] = { { 0, 3 }, { 8, 11 } };
    doc_begin(d, EDIT_OTHER, cur, 2, 5000);
    doc_replace(d, 8, 3, "1", 1);
    doc_replace(d, 0, 3, "1", 1);
    doc_end(d, cur, 2);
    CHECK(text_is(d, "1 two 1 two"), "multi edit");
    CHECK(doc_undo(d, &s, &n), "undo multi");
    CHECK(text_is(d, "one two one two"), "undo restores both");
    CHECK(n == 2, "both cursors restored");

    size_t at;
    CHECK(doc_find(d, "two", 3, 5, true, false, &at) && at == 12, "find forward from 5");
    CHECK(doc_find(d, "two", 3, 13, true, false, &at) && at == 4, "find wraps");
    CHECK(doc_find(d, "TWO", 3, 0, true, true, &at) && at == 4, "case-insensitive");
    CHECK(!doc_find(d, "TWO", 3, 0, true, false, &at), "case-sensitive miss");
    CHECK(doc_find(d, "one", 3, 8, false, false, &at) && at == 0, "find backward");
    CHECK(doc_find(d, "one", 3, 0, false, false, &at) && at == 8, "backward wraps");
    doc_close(d);
}

static void test_groups(void)
{
    Doc *d = new_doc();
    CHECK(d, "open");
    const Sel *s;
    int n;

    edit(d, EDIT_OTHER, 1000, 0, 0, "one two");
    doc_group(d, true); /* a vim `cw` on "two": delete, then type */
    edit(d, EDIT_OTHER, 2000, 4, 3, "");
    edit(d, EDIT_TYPE, 2100, 4, 0, "t");
    edit(d, EDIT_TYPE, 2200, 5, 0, "en");
    doc_group(d, false);
    edit(d, EDIT_TYPE, 2300, 7, 0, "!"); /* typing after the group doesn't join it */
    CHECK(text_is(d, "one ten!"), "after edits");

    CHECK(doc_undo(d, &s, &n), "undo !");
    CHECK(text_is(d, "one ten"), "after undo 1");
    CHECK(doc_undo(d, &s, &n), "undo group");
    CHECK(text_is(d, "one two"), "group undone whole");
    CHECK(n == 1 && s[0].head == 4, "cursor where the group started");
    CHECK(doc_redo(d, &s, &n), "redo group");
    CHECK(text_is(d, "one ten"), "group redone whole");
    CHECK(doc_undo(d, &s, &n) && doc_undo(d, &s, &n), "undo to the start");
    CHECK(text_is(d, ""), "empty");
    doc_close(d);
}

int main(void)
{
    test_basic();
    test_merge_typing();
    test_modified_after_save_point();
    test_multi_op_and_find();
    test_groups();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("undo tests passed\n");
    return 0;
}
