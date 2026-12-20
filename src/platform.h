/* platform.h - window, input and OS services.
 *
 * Everything above this layer sees cedit's own Event structs, never SDL.
 * All coordinates and sizes are in physical pixels (HiDPI-aware).
 */
#ifndef CEDIT_PLATFORM_H
#define CEDIT_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Modifier bits. On macOS, Cmd is reported as MOD_CTRL so Cmd+S == Ctrl+S. */
enum {
    MOD_SHIFT = 1u << 0,
    MOD_CTRL  = 1u << 1,
    MOD_ALT   = 1u << 2,
};

/* Key codes.
 * Printable keys use their unshifted ASCII value: 'a', '1', '/', ' ', ...
 * (letters are always lowercase; check MOD_SHIFT for shift).
 * Non-printable keys use the values below. */
enum {
    KEY_NONE = 0,
    KEY_SPECIAL = 0x10000,
    KEY_ENTER,
    KEY_ESCAPE,
    KEY_BACKSPACE,
    KEY_TAB,
    KEY_DELETE,
    KEY_INSERT,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PAGE_UP,
    KEY_PAGE_DOWN,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
    KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
};

enum {
    MOUSE_LEFT   = 1,
    MOUSE_MIDDLE = 2,
    MOUSE_RIGHT  = 3,
};

/* Bits for Event.buttons (buttons held during EV_MOUSE_MOVE). */
#define MOUSE_MASK(b) (1u << ((b) - 1))

typedef enum {
    EV_NONE,
    EV_QUIT,        /* close requested: the app decides (unsaved changes...) */
    EV_KEY,         /* key, mods, repeat */
    EV_TEXT,        /* text: UTF-8 typed text; insert this, not EV_KEY chars */
    EV_RESIZE,      /* width, height: new drawable size in pixels */
    EV_FOCUS,       /* focused */
    EV_MOUSE_DOWN,  /* x, y, button, clicks, mods */
    EV_MOUSE_UP,    /* x, y, button, mods */
    EV_MOUSE_MOVE,  /* x, y, buttons */
    EV_WHEEL,       /* x, y, wheel_x, wheel_y, mods (positive y = away from user) */
    EV_DROP_FILE,   /* text: path of a file dropped on the window */
} EventType;

typedef struct {
    EventType type;
    int key;
    unsigned mods;
    bool repeat;
    const char *text;   /* valid until the next plat_wait_event() call */
    int width, height;
    int x, y;
    int button;
    int clicks;
    unsigned buttons;
    float wheel_x, wheel_y;
    bool focused;
} Event;

/* Creates the (still hidden) window and its renderer. */
bool plat_init(const char *title);
/* Sizes the window to about width x height pixels (clamped to the screen),
 * centers it and shows it. */
void plat_show_window(int width, int height);
void plat_shutdown(void);

/* Called whenever the OS needs the window repainted, including while the user
 * is dragging the window edge (when the main loop is blocked on Windows). */
void plat_set_redraw_callback(void (*fn)(void));

/* Waits for the next event. timeout_ms < 0 waits forever, 0 just polls.
 * Returns false if the timeout passed with no event. */
bool plat_wait_event(Event *ev, int timeout_ms);

typedef enum {
    CURSOR_ARROW,
    CURSOR_RESIZE_EW,   /* ↔ */
    CURSOR_RESIZE_NS,   /* ↕ */
} MouseCursor;

void plat_set_mouse_cursor(MouseCursor c);

void plat_get_pixel_size(int *width, int *height);
float plat_display_scale(void);
void plat_toggle_fullscreen(void);
void plat_set_title(const char *title);
uint64_t plat_ticks_ms(void);

/* Clipboard (UTF-8). plat_get_clipboard returns a malloc'd string (free it)
 * or NULL when the clipboard is empty. */
bool plat_set_clipboard(const char *text);
char *plat_get_clipboard(void);

/* The current working directory (malloc'd, free it), or NULL. */
char *plat_current_dir(void);

bool plat_is_dir(const char *path);

/* Folder for cedit's own settings (malloc'd, ends with a separator), or NULL. */
char *plat_config_dir(void);

/* ---- files (fileio.c) ---- */

typedef enum { FILE_OK, FILE_NOT_FOUND, FILE_ERROR } FileStatus;

/* Absolute form of path (malloc'd, UTF-8), or NULL. */
char *plat_full_path(const char *path);

/* Reads a whole file; *data is malloc'd and NUL-terminated. */
FileStatus plat_read_file(const char *path, char **data, size_t *len);

/* Crash-safe save: temp file + flush to disk + atomic replace.
 * On failure returns false and describes the problem in err. */
bool plat_write_file_atomic(const char *path, const void *data, size_t len, char *err, size_t errlen);

/* ---- dialogs ---- */

/* Native message box; returns the index of the chosen button, or -1.
 * The first button is the Enter default, the last one the Esc default. */
int plat_message_box(const char *title, const char *message, const char *const *buttons, int nbuttons);

/* ---- window geometry (window manager coordinates, not pixels) ---- */

typedef struct {
    int x, y, w, h;     /* last normal (not maximized/fullscreen) geometry */
    bool maximized;
} WindowRect;

void plat_get_window_rect(WindowRect *r);
/* Shows the window at a saved geometry, if it is still on a connected screen;
 * otherwise falls back to plat_show_window(fallback_w, fallback_h). */
void plat_show_window_at(const WindowRect *r, int fallback_w, int fallback_h);

/* Directory listing, sorted: folders first, then case-insensitive by name. */
typedef struct {
    char *name;
    bool is_dir;
} DirEntry;

/* Returns the number of entries (and *out, free with plat_free_dir), or -1. */
int plat_list_dir(const char *path, DirEntry **out);
void plat_free_dir(DirEntry *entries, int count);

/* Last modification time (any unit, only compared), or 0 if the file is missing. */
int64_t plat_file_mtime(const char *path);
bool plat_path_exists(const char *path);
bool plat_make_dir(const char *path);
bool plat_rename(const char *from, const char *to);
/* Deletes a file, or a folder and everything in it. */
bool plat_remove(const char *path);
/* Why the last of the calls above failed. */
const char *plat_last_error(void);

#endif
