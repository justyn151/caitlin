/* buffer.c - gap buffer with an incrementally maintained line index. */
#include "buffer.h"

#include <stdlib.h>
#include <string.h>

#define MIN_GAP 4096

static size_t gap_size(const Buffer *b)
{
    return b->gap_end - b->gap_start;
}

bool buf_init(Buffer *b)
{
    memset(b, 0, sizeof *b);
    b->data = malloc(MIN_GAP);
    b->lines = malloc(16 * sizeof *b->lines);
    if (!b->data || !b->lines) {
        buf_free(b);
        return false;
    }
    b->cap = MIN_GAP;
    b->gap_end = MIN_GAP;
    b->lines[0] = 0;
    b->nlines = 1;
    b->lines_cap = 16;
    return true;
}

void buf_free(Buffer *b)
{
    free(b->data);
    free(b->lines);
    memset(b, 0, sizeof *b);
}

size_t buf_len(const Buffer *b)
{
    return b->cap - gap_size(b);
}

char buf_at(const Buffer *b, size_t pos)
{
    return pos < b->gap_start ? b->data[pos] : b->data[pos + gap_size(b)];
}

void buf_copy(const Buffer *b, size_t pos, size_t n, char *out)
{
    if (pos < b->gap_start) {
        size_t first = b->gap_start - pos;
        if (first > n)
            first = n;
        memcpy(out, b->data + pos, first);
        out += first;
        pos += first;
        n -= first;
    }
    if (n > 0)
        memcpy(out, b->data + pos + gap_size(b), n);
}

static void move_gap(Buffer *b, size_t pos)
{
    if (pos < b->gap_start) {
        size_t d = b->gap_start - pos;
        memmove(b->data + b->gap_end - d, b->data + pos, d);
        b->gap_start -= d;
        b->gap_end -= d;
    } else if (pos > b->gap_start) {
        size_t d = pos - b->gap_start;
        memmove(b->data + b->gap_start, b->data + b->gap_end, d);
        b->gap_start += d;
        b->gap_end += d;
    }
}

const char *buf_contiguous(Buffer *b)
{
    move_gap(b, buf_len(b));
    return b->data;
}

static bool ensure_gap(Buffer *b, size_t n)
{
    if (gap_size(b) >= n)
        return true;
    size_t len = buf_len(b);
    size_t cap = b->cap * 2;
    if (cap < len + n + MIN_GAP)
        cap = len + n + MIN_GAP;
    char *data = malloc(cap);
    if (!data)
        return false;
    size_t after = b->cap - b->gap_end;
    memcpy(data, b->data, b->gap_start);
    memcpy(data + cap - after, b->data + b->gap_end, after);
    free(b->data);
    b->data = data;
    b->gap_end = cap - after;
    b->cap = cap;
    return true;
}

static bool ensure_lines(Buffer *b, size_t n)
{
    if (n <= b->lines_cap)
        return true;
    size_t cap = b->lines_cap ? b->lines_cap : 16;
    while (cap < n)
        cap *= 2;
    size_t *l = realloc(b->lines, cap * sizeof *l);
    if (!l)
        return false;
    b->lines = l;
    b->lines_cap = cap;
    return true;
}

bool buf_set(Buffer *b, const char *text, size_t len)
{
    size_t nl = 1;
    for (size_t i = 0; i < len; i++)
        if (text[i] == '\n')
            nl++;

    size_t cap = len + MIN_GAP;
    char *data = malloc(cap);
    if (!data || !ensure_lines(b, nl)) {
        free(data);
        return false;
    }
    memcpy(data, text, len);
    free(b->data);
    b->data = data;
    b->cap = cap;
    b->gap_start = len;
    b->gap_end = cap;

    b->lines[0] = 0;
    b->nlines = 1;
    for (size_t i = 0; i < len; i++)
        if (text[i] == '\n')
            b->lines[b->nlines++] = i + 1;
    return true;
}

size_t buf_line_count(const Buffer *b)
{
    return b->nlines;
}

size_t buf_line_start(const Buffer *b, size_t line)
{
    return line < b->nlines ? b->lines[line] : buf_len(b);
}

size_t buf_line_end(const Buffer *b, size_t line)
{
    return line + 1 < b->nlines ? b->lines[line + 1] - 1 : buf_len(b);
}

size_t buf_line_of(const Buffer *b, size_t pos)
{
    /* last line whose start <= pos */
    size_t lo = 0, hi = b->nlines;
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (b->lines[mid] <= pos)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

bool buf_insert(Buffer *b, size_t pos, const char *s, size_t n)
{
    if (n == 0)
        return true;
    if (pos > buf_len(b))
        pos = buf_len(b);

    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (s[i] == '\n')
            k++;
    if (!ensure_gap(b, n) || !ensure_lines(b, b->nlines + k))
        return false;

    move_gap(b, pos);
    memcpy(b->data + b->gap_start, s, n);
    b->gap_start += n;

    /* lines after the insertion point move by n; new lines go in after line L */
    size_t L = buf_line_of(b, pos);
    for (size_t i = L + 1; i < b->nlines; i++)
        b->lines[i] += n;
    if (k > 0) {
        memmove(b->lines + L + 1 + k, b->lines + L + 1, (b->nlines - L - 1) * sizeof *b->lines);
        size_t j = L + 1;
        for (size_t i = 0; i < n; i++)
            if (s[i] == '\n')
                b->lines[j++] = pos + i + 1;
        b->nlines += k;
    }
    return true;
}

void buf_delete(Buffer *b, size_t pos, size_t n)
{
    size_t len = buf_len(b);
    if (pos >= len || n == 0)
        return;
    if (n > len - pos)
        n = len - pos;

    /* lines starting inside (pos, pos + n] lose their '\n' and disappear */
    size_t L = buf_line_of(b, pos);
    size_t M = buf_line_of(b, pos + n);
    size_t removed = M - L;
    if (removed > 0)
        memmove(b->lines + L + 1, b->lines + M + 1, (b->nlines - M - 1) * sizeof *b->lines);
    b->nlines -= removed;
    for (size_t i = L + 1; i < b->nlines; i++)
        b->lines[i] -= n;

    move_gap(b, pos);
    b->gap_end += n;
}
