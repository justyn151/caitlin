/* explorer.c - the folder tree. */
#include "explorer.h"
#include "platform.h"

#include <stdlib.h>
#include <string.h>

typedef struct Node Node;
struct Node {
    char *name;
    char *path;
    bool is_dir, expanded, loaded;
    int depth;
    Node *children;     /* array, allocated when the folder is first expanded */
    int nchildren;
};

static Node g_root;
static Node **g_rows;   /* visible nodes, in display order */
static int g_nrows, g_rows_cap;

static char *join_path(const char *dir, const char *name)
{
    size_t dn = strlen(dir), nn = strlen(name);
    bool sep = dn > 0 && (dir[dn - 1] == '/' || dir[dn - 1] == '\\');
    char *p = malloc(dn + nn + 2);
    if (!p)
        return NULL;
    memcpy(p, dir, dn);
    if (!sep)
        p[dn++] = '/';
    memcpy(p + dn, name, nn + 1);
    return p;
}

static void free_children(Node *n)
{
    for (int i = 0; i < n->nchildren; i++) {
        free_children(&n->children[i]);
        free(n->children[i].name);
        free(n->children[i].path);
    }
    free(n->children);
    n->children = NULL;
    n->nchildren = 0;
    n->loaded = false;
}

/* Reads a folder's entries; children that were expanded before stay expanded. */
static void load(Node *n)
{
    DirEntry *entries;
    int count = plat_list_dir(n->path, &entries);
    Node *kids = count > 0 ? calloc((size_t)count, sizeof *kids) : NULL;
    int nk = 0;

    for (int i = 0; kids && i < count; i++) {
        Node *k = &kids[nk];
        k->name = entries[i].name;
        entries[i].name = NULL; /* taken over */
        k->path = join_path(n->path, k->name);
        if (!k->path) {
            free(k->name);
            continue;
        }
        k->is_dir = entries[i].is_dir;
        k->depth = n->depth + 1;
        for (int j = 0; j < n->nchildren; j++) {
            Node *old = &n->children[j];
            if (old->expanded && k->is_dir && strcmp(old->name, k->name) == 0) {
                /* hand the old subtree over so deeper expanded folders survive too */
                k->expanded = true;
                k->children = old->children;
                k->nchildren = old->nchildren;
                old->children = NULL;
                old->nchildren = 0;
                load(k);
                break;
            }
        }
        nk++;
    }
    if (count > 0)
        plat_free_dir(entries, count);

    free_children(n);
    n->children = kids;
    n->nchildren = nk;
    n->loaded = true;
}

static void add_row(Node *n)
{
    if (g_nrows == g_rows_cap) {
        int cap = g_rows_cap ? g_rows_cap * 2 : 256;
        Node **r = realloc(g_rows, (size_t)cap * sizeof *r);
        if (!r)
            return;
        g_rows = r;
        g_rows_cap = cap;
    }
    g_rows[g_nrows++] = n;
}

static void flatten(Node *n)
{
    add_row(n);
    if (n->expanded)
        for (int i = 0; i < n->nchildren; i++)
            flatten(&n->children[i]);
}

static void rebuild_rows(void)
{
    g_nrows = 0;
    flatten(&g_root);
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++)
        if ((*p == '/' || *p == '\\') && p[1])
            b = p + 1;
    return b;
}

bool explorer_init(const char *root)
{
    memset(&g_root, 0, sizeof g_root);
    g_root.path = malloc(strlen(root) + 1);
    if (!g_root.path)
        return false;
    strcpy(g_root.path, root);
    const char *b = base_name(root);
    g_root.name = malloc(strlen(b) + 1);
    if (!g_root.name)
        return false;
    strcpy(g_root.name, b);
    g_root.is_dir = true;
    g_root.expanded = true;
    load(&g_root);
    rebuild_rows();
    return true;
}

void explorer_free(void)
{
    free_children(&g_root);
    free(g_root.name);
    free(g_root.path);
    free(g_rows);
    memset(&g_root, 0, sizeof g_root);
    g_rows = NULL;
    g_nrows = g_rows_cap = 0;
}

int explorer_count(void)
{
    return g_nrows;
}

ExpRow explorer_row(int i)
{
    ExpRow r = {0};
    if (i < 0 || i >= g_nrows)
        return r;
    Node *n = g_rows[i];
    r.name = n->name;
    r.path = n->path;
    r.is_dir = n->is_dir;
    r.expanded = n->expanded;
    r.depth = n->depth;
    return r;
}

void explorer_set_expanded(int i, bool expanded)
{
    if (i < 0 || i >= g_nrows || !g_rows[i]->is_dir)
        return;
    Node *n = g_rows[i];
    if (expanded && !n->loaded)
        load(n);
    n->expanded = expanded;
    rebuild_rows();
}

int explorer_parent(int i)
{
    if (i <= 0 || i >= g_nrows)
        return -1;
    int depth = g_rows[i]->depth;
    for (int k = i - 1; k >= 0; k--)
        if (g_rows[k]->depth < depth)
            return k;
    return -1;
}

void explorer_refresh(void)
{
    load(&g_root);
    rebuild_rows();
}

int explorer_find(const char *path)
{
    for (int i = 0; i < g_nrows; i++)
        if (strcmp(g_rows[i]->path, path) == 0)
            return i;
    return -1;
}
