/* test_buffer.c - checks the gap buffer and its line index against a plain
 * string model through thousands of random inserts and deletes. */
#include "../src/buffer.h"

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

static char model[1 << 16];
static size_t model_len;

static void verify(const Buffer *b, int step)
{
    CHECK(buf_len(b) == model_len, "step %d: len %zu != %zu", step, buf_len(b), model_len);

    static char got[1 << 16];
    buf_copy(b, 0, model_len, got);
    CHECK(memcmp(got, model, model_len) == 0, "step %d: content differs", step);

    size_t line = 0, start = 0;
    for (size_t i = 0; i <= model_len; i++) {
        if (i == model_len || model[i] == '\n') {
            CHECK(line < buf_line_count(b), "step %d: too few lines", step);
            CHECK(buf_line_start(b, line) == start, "step %d: line %zu start %zu != %zu",
                  step, line, buf_line_start(b, line), start);
            CHECK(buf_line_end(b, line) == i, "step %d: line %zu end %zu != %zu",
                  step, line, buf_line_end(b, line), i);
            CHECK(buf_line_of(b, start) == line, "step %d: line_of(%zu) wrong", step, start);
            CHECK(buf_line_of(b, i) == line, "step %d: line_of(%zu) wrong", step, i);
            size_t mid = start + (i - start) / 2;
            CHECK(buf_line_of(b, mid) == line, "step %d: line_of(%zu) wrong", step, mid);
            line++;
            start = i + 1;
        }
    }
    CHECK(line == buf_line_count(b), "step %d: %zu lines, expected %zu", step,
          buf_line_count(b), line);
}

static void random_text(char *out, size_t n)
{
    static const char alphabet[] = "abc \n\n\txyz{}";
    for (size_t i = 0; i < n; i++)
        out[i] = alphabet[rand() % (sizeof alphabet - 1)];
}

static void test_random_edits(void)
{
    Buffer b;
    CHECK(buf_init(&b), "init");
    model_len = 0;
    verify(&b, -1);

    srand(12345);
    for (int step = 0; step < 5000 && !failures; step++) {
        int op = rand() % 10;
        if (op < 6 && model_len < 16000) {
            size_t pos = model_len ? (size_t)rand() % (model_len + 1) : 0;
            size_t n = (size_t)(rand() % 8 == 0 ? rand() % 5000 : rand() % 12);
            char text[5000];
            random_text(text, n);
            CHECK(buf_insert(&b, pos, text, n), "insert failed");
            memmove(model + pos + n, model + pos, model_len - pos);
            memcpy(model + pos, text, n);
            model_len += n;
        } else if (model_len > 0) {
            size_t pos = (size_t)rand() % model_len;
            size_t n = (size_t)(rand() % 8 == 0 ? rand() % 3000 : rand() % 12);
            if (n > model_len - pos)
                n = model_len - pos;
            buf_delete(&b, pos, n);
            memmove(model + pos, model + pos + n, model_len - pos - n);
            model_len -= n;
        }
        verify(&b, step);
    }
    buf_free(&b);
}

static void test_set(void)
{
    Buffer b;
    CHECK(buf_init(&b), "init");
    const char *t = "one\ntwo\n\nfour";
    CHECK(buf_set(&b, t, strlen(t)), "set");
    memcpy(model, t, strlen(t));
    model_len = strlen(t);
    verify(&b, 0);
    CHECK(buf_line_count(&b) == 4, "4 lines");
    CHECK(buf_at(&b, 4) == 't', "at");

    buf_insert(&b, buf_len(&b), "\n", 1);
    CHECK(buf_line_count(&b) == 5, "trailing newline makes an empty last line");
    buf_free(&b);
}

int main(void)
{
    test_set();
    test_random_edits();
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("buffer tests passed\n");
    return 0;
}
