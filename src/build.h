/* build.h - the text side of building: command placeholders and reading
 * compiler messages. No I/O here (see process.h for running commands). */
#ifndef CEDIT_BUILD_H
#define CEDIT_BUILD_H

#include <stdbool.h>
#include <stddef.h>

enum { LOC_NONE, LOC_INFO, LOC_NOTE, LOC_WARNING, LOC_ERROR };

typedef struct {
    int kind;               /* LOC_*: how the message after the location reads */
    size_t file, file_len;  /* the file name: offset and length inside the line */
    long line, col;         /* 1-based; col is 0 when the message has none */
} BuildLoc;

/* Finds a "file:line:col: error: ..." location in one line of compiler, make
 * or linker output. Understands gcc/clang, "In file included from", make and
 * Python tracebacks. */
bool build_parse(const char *line, BuildLoc *loc);

/* "make[1]: Entering directory '/x/y'": returns 1 (entering) or -1 (leaving)
 * and the folder in *dir / *len; 0 for any other line. */
int build_make_dir(const char *line, const char **dir, size_t *len);

/* Replaces $file, $name and $dir in a command with the current file (a path
 * relative to the folder the command runs in), its name without extension and
 * its folder. Values with spaces are quoted; with windows set, slashes become
 * backslashes. "$$" is a single "$"; other $words are left for the shell.
 * Returns a malloc'd string, or NULL with *needs_file set when the command
 * uses the file but file is NULL. */
char *build_expand(const char *cmd, const char *file, bool windows, bool *needs_file);

/* One line of output made printable: terminal color codes and carriage
 * returns removed, tabs expanded. Returns a malloc'd string. */
char *build_clean_line(const char *s, size_t n);

#endif
