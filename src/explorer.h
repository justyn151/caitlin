/* explorer.h - the folder tree shown in the sidebar.
 * Folders are read when first expanded; the visible rows are a flat list. */
#ifndef CEDIT_EXPLORER_H
#define CEDIT_EXPLORER_H

#include <stdbool.h>

typedef struct {
    const char *name;
    const char *path;
    bool is_dir;
    bool expanded;
    int depth;          /* 0 = the root folder */
} ExpRow;

bool explorer_init(const char *root);
void explorer_free(void);

int explorer_count(void);           /* visible rows */
ExpRow explorer_row(int i);
void explorer_set_expanded(int i, bool expanded);
int explorer_parent(int i);         /* row of the parent folder, or -1 */
/* Re-reads every expanded folder (keeps what was expanded). */
void explorer_refresh(void);
/* Row showing path, or -1 (only visible rows). */
int explorer_find(const char *path);

#endif
