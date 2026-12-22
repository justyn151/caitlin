/* linediff.c - line differences between two texts (see linediff.h). */
#include "linediff.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MAX_D 1000 /* inserted + deleted lines looked for; memory grows with its square */

typedef struct {
    const char *s;
    size_t len;
    uint64_t hash;
} Line;

static Line *split(const char *s, size_t len, size_t *count)
{
    size_t n = 1;
    for (const char *p = s, *e = s + len; p < e && (p = memchr(p, '\n', (size_t)(e - p))); p++)
        n++;
    Line *v = malloc(n * sizeof *v);
    if (!v)
        return NULL;
    size_t k = 0, start = 0;
    uint64_t h = 1469598103934665603ull; /* FNV-1a */
    for (size_t i = 0; i <= len; i++) {
        if (i == len || s[i] == '\n') {
            v[k++] = (Line){ s + start, i - start, h };
            start = i + 1;
            h = 1469598103934665603ull;
        } else {
            h = (h ^ (unsigned char)s[i]) * 1099511628211ull;
        }
    }
    *count = n;
    return v;
}

static bool same(const Line *a, const Line *b)
{
    return a->hash == b->hash && a->len == b->len && memcmp(a->s, b->s, a->len) == 0;
}

typedef struct {
    LineHunk *v;
    int n, cap;
} Hunks;

/* Adds one changed line range in front (they are found from the end), joined to
 * the previous one when they touch. */
static bool push(Hunks *h, size_t a0, size_t a1, size_t b0, size_t b1)
{
    if (h->n > 0 && h->v[h->n - 1].a0 == a1 && h->v[h->n - 1].b0 == b1) {
        h->v[h->n - 1].a0 = a0;
        h->v[h->n - 1].b0 = b0;
        return true;
    }
    if (h->n == h->cap) {
        int cap = h->cap ? h->cap * 2 : 16;
        LineHunk *v = realloc(h->v, (size_t)cap * sizeof *v);
        if (!v)
            return false;
        h->v = v;
        h->cap = cap;
    }
    h->v[h->n++] = (LineHunk){ a0, a1, b0, b1 };
    return true;
}

/* The shortest edit script from a[0..n) to b[0..m), as hunks from last to first,
 * with off added to every line number. */
static bool myers(const Line *a, int n, const Line *b, int m, size_t off, Hunks *h)
{
    int max = n + m < MAX_D ? n + m : MAX_D;
    int *v = calloc((size_t)(2 * max + 3), sizeof *v);
    int **trace = calloc((size_t)max + 1, sizeof *trace); /* trace[d][i] = x on diagonal 2i - d */
    bool ok = v && trace;
    int mid = max + 1, end = -1;
    for (int d = 0; ok && d <= max && end < 0; d++) {
        trace[d] = malloc((size_t)(d + 1) * sizeof **trace);
        if (!trace[d]) {
            ok = false;
            break;
        }
        for (int k = -d; k <= d; k += 2) {
            int x = k == -d || (k != d && v[mid + k - 1] < v[mid + k + 1]) ? v[mid + k + 1] : v[mid + k - 1] + 1;
            int y = x - k;
            while (x < n && y < m && x >= 0 && y >= 0 && same(&a[x], &b[y]))
                x++, y++;
            v[mid + k] = x;
            trace[d][(k + d) / 2] = x;
            if (x >= n && y >= m) {
                end = d;
                break;
            }
        }
    }
    if (ok && end < 0) { /* too different */
        ok = push(h, off, off + (size_t)n, off, off + (size_t)m);
    } else if (ok) {
        int x = n, y = m;
        for (int d = end; d > 0 && ok; d--) {
            int k = x - y;
            const int *pv = trace[d - 1];
#define PREV(kk) pv[((kk) + d - 1) / 2]
            bool down = k == -d || (k != d && PREV(k - 1) < PREV(k + 1)); /* a line of b was inserted */
            int pk = down ? k + 1 : k - 1, px = PREV(pk), py = px - pk;
#undef PREV
            int x1 = down ? px : px + 1, y1 = down ? py + 1 : py; /* after the edit, before the matches */
            ok = push(h, off + (size_t)px, off + (size_t)x1, off + (size_t)py, off + (size_t)y1);
            x = px;
            y = py;
        }
    }
    for (int d = 0; trace && d <= max; d++)
        free(trace[d]);
    free(trace);
    free(v);
    return ok;
}

bool linediff(const char *a, size_t alen, const char *b, size_t blen, LineHunk **out, int *count)
{
    *out = NULL;
    *count = 0;
    size_t n = 0, m = 0;
    Line *la = split(a, alen, &n), *lb = split(b, blen, &m);
    Hunks h = { NULL, 0, 0 };
    bool ok = la && lb;
    if (ok) {
        size_t pre = 0;
        while (pre < n && pre < m && same(&la[pre], &lb[pre]))
            pre++;
        while (n > pre && m > pre && same(&la[n - 1], &lb[m - 1]))
            n--, m--;
        if (n > pre || m > pre) {
            if (n == pre || m == pre || n - pre > 1000000 || m - pre > 1000000)
                ok = push(&h, pre, n, pre, m);
            else
                ok = myers(la + pre, (int)(n - pre), lb + pre, (int)(m - pre), pre, &h);
        }
    }
    free(la);
    free(lb);
    if (!ok) {
        free(h.v);
        return false;
    }
    for (int i = 0; i < h.n / 2; i++) { /* first to last */
        LineHunk t = h.v[i];
        h.v[i] = h.v[h.n - 1 - i];
        h.v[h.n - 1 - i] = t;
    }
    *out = h.v;
    *count = h.n;
    return true;
}
