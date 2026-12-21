/* platform_sdl.c - SDL3 implementation of platform.h. */
#include "platform.h"
#include "sdl_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_Window *g_window;
static SDL_Renderer *g_renderer;
static char *g_event_str; /* owns Event.text until the next wait */
static void (*g_redraw)(void);
static WindowRect g_normal; /* last geometry while not maximized/fullscreen */

static void track_normal_geometry(void)
{
    SDL_WindowFlags f = SDL_GetWindowFlags(g_window);
    if (f & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN))
        return;
    SDL_GetWindowPosition(g_window, &g_normal.x, &g_normal.y);
    SDL_GetWindowSize(g_window, &g_normal.w, &g_normal.h);
}

static char *dup_str(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p)
        memcpy(p, s, n);
    return p;
}

SDL_Renderer *sdl_renderer(void)
{
    return g_renderer;
}

/* EXPOSED is always sent on the main thread, and SDL expects the app to repaint
 * right here: during a live resize on Windows the main loop is blocked. */
static bool SDLCALL expose_watch(void *userdata, SDL_Event *e)
{
    (void)userdata;
    if (e->type == SDL_EVENT_WINDOW_EXPOSED && g_redraw)
        g_redraw();
    return true;
}

bool plat_init(const char *title)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return false;
    }

    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    if (!SDL_CreateWindowAndRenderer(title, 800, 600, flags, &g_window, &g_renderer)) {
        SDL_Log("Creating window failed: %s", SDL_GetError());
        SDL_Quit();
        return false;
    }

    SDL_SetRenderVSync(g_renderer, 1);
    SDL_AddEventWatch(expose_watch, NULL);
    return true;
}

void plat_show_window(int width, int height)
{
    float density = SDL_GetWindowPixelDensity(g_window);
    if (density <= 0.0f)
        density = 1.0f;
    int w = (int)(width / density), h = (int)(height / density);

    SDL_Rect usable;
    if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(g_window), &usable)) {
        if (w > usable.w * 9 / 10)
            w = usable.w * 9 / 10;
        if (h > usable.h * 9 / 10)
            h = usable.h * 9 / 10;
    }
    SDL_SetWindowMinimumSize(g_window, 320, 200);
    SDL_SetWindowSize(g_window, w, h);
    SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_ShowWindow(g_window);
    SDL_StartTextInput(g_window);
    track_normal_geometry();
}

/* Is the window's title bar area on some connected screen? */
static bool rect_on_screen(const WindowRect *r)
{
    int n = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&n);
    bool ok = false;
    int px = r->x + r->w / 2, py = r->y + 8;
    for (int i = 0; ids && i < n && !ok; i++) {
        SDL_Rect b;
        if (SDL_GetDisplayUsableBounds(ids[i], &b))
            ok = px >= b.x && px < b.x + b.w && py >= b.y && py < b.y + b.h;
    }
    SDL_free(ids);
    return ok;
}

void plat_show_window_at(const WindowRect *r, int fallback_w, int fallback_h)
{
    if (!r || r->w < 200 || r->h < 150 || !rect_on_screen(r)) {
        plat_show_window(fallback_w, fallback_h);
        return;
    }
    SDL_SetWindowMinimumSize(g_window, 320, 200);
    SDL_SetWindowSize(g_window, r->w, r->h);
    SDL_SetWindowPosition(g_window, r->x, r->y);
    SDL_ShowWindow(g_window);
    g_normal = *r;
    g_normal.maximized = false;
    if (r->maximized)
        SDL_MaximizeWindow(g_window);
    SDL_StartTextInput(g_window);
}

void plat_get_window_rect(WindowRect *r)
{
    *r = g_normal;
    r->maximized = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_MAXIMIZED) != 0;
}

int plat_message_box(const char *title, const char *message, const char *const *buttons, int nbuttons)
{
    SDL_MessageBoxButtonData data[8];
    if (nbuttons < 1 || nbuttons > 8)
        return -1;
    /* SDL lays buttons out in array order; list them so the first is leftmost */
    for (int i = 0; i < nbuttons; i++) {
        data[i].flags = 0;
        if (i == 0)
            data[i].flags |= SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
        if (i == nbuttons - 1)
            data[i].flags |= SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
        data[i].buttonID = i;
        data[i].text = buttons[i];
    }
    SDL_MessageBoxData box = {
        .flags = SDL_MESSAGEBOX_WARNING | SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT,
        .window = g_window,
        .title = title,
        .message = message,
        .numbuttons = nbuttons,
        .buttons = data,
    };
    int chosen = -1;
    if (!SDL_ShowMessageBox(&box, &chosen))
        return -1;
    return chosen;
}

bool plat_is_dir(const char *path)
{
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

char *plat_config_dir(void)
{
    const char *env = SDL_getenv("CEDIT_CONFIG_DIR"); /* another settings folder (tests, portable use) */
    if (env && *env) {
        size_t n = strlen(env);
        char *p = malloc(n + 2);
        if (p) {
            memcpy(p, env, n + 1);
            if (env[n - 1] != '/' && env[n - 1] != '\\')
                strcpy(p + n, "/");
            SDL_CreateDirectory(p);
        }
        return p;
    }
    char *s = SDL_GetPrefPath(NULL, "cedit");
    if (!s)
        return NULL;
    char *copy = dup_str(s);
    SDL_free(s);
    return copy;
}

void plat_set_redraw_callback(void (*fn)(void))
{
    g_redraw = fn;
}

void plat_shutdown(void)
{
    free(g_event_str);
    g_event_str = NULL;
    if (g_renderer)
        SDL_DestroyRenderer(g_renderer);
    if (g_window)
        SDL_DestroyWindow(g_window);
    g_renderer = NULL;
    g_window = NULL;
    SDL_Quit();
}

static unsigned map_mods(SDL_Keymod mod)
{
    unsigned m = 0;
    if (mod & SDL_KMOD_SHIFT)
        m |= MOD_SHIFT;
    if (mod & SDL_KMOD_CTRL)
        m |= MOD_CTRL;
    if (mod & SDL_KMOD_ALT)
        m |= MOD_ALT;
#ifdef __APPLE__
    if (mod & SDL_KMOD_GUI)
        m |= MOD_CTRL;
#endif
    return m;
}

static int map_key(SDL_Keycode k)
{
    switch (k) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:  return KEY_ENTER;
    case SDLK_ESCAPE:    return KEY_ESCAPE;
    case SDLK_BACKSPACE: return KEY_BACKSPACE;
    case SDLK_TAB:       return KEY_TAB;
    case SDLK_DELETE:    return KEY_DELETE;
    case SDLK_INSERT:    return KEY_INSERT;
    case SDLK_UP:        return KEY_UP;
    case SDLK_DOWN:      return KEY_DOWN;
    case SDLK_LEFT:      return KEY_LEFT;
    case SDLK_RIGHT:     return KEY_RIGHT;
    case SDLK_HOME:      return KEY_HOME;
    case SDLK_END:       return KEY_END;
    case SDLK_PAGEUP:    return KEY_PAGE_UP;
    case SDLK_PAGEDOWN:  return KEY_PAGE_DOWN;
    case SDLK_KP_PLUS:   return '+';
    case SDLK_KP_MINUS:  return '-';
    case SDLK_KP_MULTIPLY: return '*';
    case SDLK_KP_DIVIDE: return '/';
    default: break;
    }
    if (k >= SDLK_F1 && k <= SDLK_F12)
        return KEY_F1 + (int)(k - SDLK_F1);
    if (k >= 0x20 && k < 0x7f)
        return (int)k;
    return KEY_NONE;
}

static int to_px(float v)
{
    return (int)(v * SDL_GetWindowPixelDensity(g_window));
}

/* Converts an SDL event; returns false for events cedit doesn't care about. */
static bool translate(const SDL_Event *e, Event *ev)
{
    switch (e->type) {
    case SDL_EVENT_QUIT:
        ev->type = EV_QUIT;
        return true;

    case SDL_EVENT_KEY_DOWN:
        ev->key = map_key(e->key.key);
        if (ev->key == KEY_NONE)
            return false;
        ev->type = EV_KEY;
        ev->mods = map_mods(e->key.mod);
        ev->repeat = e->key.repeat;
        return true;

    case SDL_EVENT_TEXT_INPUT:
        g_event_str = dup_str(e->text.text);
        if (!g_event_str)
            return false;
        ev->type = EV_TEXT;
        ev->text = g_event_str;
        return true;

    case SDL_EVENT_DROP_FILE:
        if (!e->drop.data || !(g_event_str = dup_str(e->drop.data)))
            return false;
        ev->type = EV_DROP_FILE;
        ev->text = g_event_str;
        return true;

    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_RESIZED:
        track_normal_geometry();
        return false;

    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        ev->type = EV_RESIZE;
        ev->width = e->window.data1;
        ev->height = e->window.data2;
        return true;

    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        ev->type = EV_FOCUS;
        ev->focused = e->type == SDL_EVENT_WINDOW_FOCUS_GAINED;
        return true;

    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e->button.button < 1 || e->button.button > 3)
            return false;
        ev->type = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN ? EV_MOUSE_DOWN : EV_MOUSE_UP;
        ev->button = e->button.button; /* SDL uses the same 1/2/3 numbering */
        ev->clicks = e->button.clicks;
        ev->x = to_px(e->button.x);
        ev->y = to_px(e->button.y);
        ev->mods = map_mods(SDL_GetModState());
        return true;

    case SDL_EVENT_MOUSE_MOTION:
        ev->type = EV_MOUSE_MOVE;
        ev->x = to_px(e->motion.x);
        ev->y = to_px(e->motion.y);
        ev->buttons = e->motion.state & 7u; /* left, middle, right */
        return true;

    case SDL_EVENT_MOUSE_WHEEL: {
        float flip = e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;
        ev->type = EV_WHEEL;
        ev->wheel_x = e->wheel.x * flip;
        ev->wheel_y = e->wheel.y * flip;
        ev->x = to_px(e->wheel.mouse_x);
        ev->y = to_px(e->wheel.mouse_y);
        ev->mods = map_mods(SDL_GetModState());
        return true;
    }

    default:
        return false;
    }
}

bool plat_wait_event(Event *ev, int timeout_ms)
{
    free(g_event_str);
    g_event_str = NULL;

    uint64_t deadline = timeout_ms < 0 ? 0 : SDL_GetTicks() + (uint64_t)timeout_ms;
    for (;;) {
        SDL_Event e;
        bool got;
        if (timeout_ms < 0) {
            got = SDL_WaitEvent(&e);
        } else {
            uint64_t now = SDL_GetTicks();
            int left = now >= deadline ? 0 : (int)(deadline - now);
            got = SDL_WaitEventTimeout(&e, left);
        }
        if (!got)
            return false;

        memset(ev, 0, sizeof *ev);
        if (translate(&e, ev))
            return true;
    }
}

void plat_set_mouse_cursor(MouseCursor c)
{
    static SDL_Cursor *cursors[3];
    static const SDL_SystemCursor ids[3] = {
        SDL_SYSTEM_CURSOR_DEFAULT, SDL_SYSTEM_CURSOR_EW_RESIZE, SDL_SYSTEM_CURSOR_NS_RESIZE,
    };
    static int current = -1;
    if ((int)c < 0 || (int)c > 2 || (int)c == current)
        return;
    if (!cursors[c])
        cursors[c] = SDL_CreateSystemCursor(ids[c]);
    if (cursors[c]) {
        SDL_SetCursor(cursors[c]);
        current = (int)c;
    }
}

void plat_get_pixel_size(int *width, int *height)
{
    SDL_GetWindowSizeInPixels(g_window, width, height);
}

float plat_display_scale(void)
{
    float s = SDL_GetWindowDisplayScale(g_window);
    return s > 0.0f ? s : 1.0f;
}

void plat_toggle_fullscreen(void)
{
    bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
    SDL_SetWindowFullscreen(g_window, !full);
}

void plat_set_title(const char *title)
{
    SDL_SetWindowTitle(g_window, title);
}

uint64_t plat_ticks_ms(void)
{
    return SDL_GetTicks();
}

bool plat_set_clipboard(const char *text)
{
    return SDL_SetClipboardText(text);
}

char *plat_get_clipboard(void)
{
    if (!SDL_HasClipboardText())
        return NULL;
    char *s = SDL_GetClipboardText();
    if (!s)
        return NULL;
    char *copy = dup_str(s);
    SDL_free(s);
    return copy;
}

char *plat_current_dir(void)
{
    char *s = SDL_GetCurrentDirectory();
    if (!s)
        return NULL;
    char *copy = dup_str(s);
    SDL_free(s);
    return copy;
}

/* ---- directory listing ---------------------------------------------------- */

typedef struct {
    DirEntry *items;
    int count, cap;
} DirList;

static SDL_EnumerationResult SDLCALL list_cb(void *userdata, const char *dirname, const char *fname)
{
    DirList *l = userdata;
    if (strcmp(fname, ".") == 0 || strcmp(fname, "..") == 0)
        return SDL_ENUM_CONTINUE;

    if (l->count == l->cap) {
        int cap = l->cap ? l->cap * 2 : 32;
        DirEntry *items = realloc(l->items, (size_t)cap * sizeof *items);
        if (!items)
            return SDL_ENUM_FAILURE;
        l->items = items;
        l->cap = cap;
    }

    size_t dn = strlen(dirname), fn = strlen(fname);
    char *full = malloc(dn + fn + 1);
    char *name = dup_str(fname);
    if (!full || !name) {
        free(full);
        free(name);
        return SDL_ENUM_FAILURE;
    }
    memcpy(full, dirname, dn);
    memcpy(full + dn, fname, fn + 1);

    SDL_PathInfo info;
    bool is_dir = SDL_GetPathInfo(full, &info) && info.type == SDL_PATHTYPE_DIRECTORY;
    free(full);

    l->items[l->count].name = name;
    l->items[l->count].is_dir = is_dir;
    l->count++;
    return SDL_ENUM_CONTINUE;
}

static int cmp_entries(const void *a, const void *b)
{
    const DirEntry *x = a, *y = b;
    if (x->is_dir != y->is_dir)
        return x->is_dir ? -1 : 1;
    return SDL_strcasecmp(x->name, y->name);
}

int plat_list_dir(const char *path, DirEntry **out)
{
    DirList l = {0};
    if (!SDL_EnumerateDirectory(path, list_cb, &l)) {
        plat_free_dir(l.items, l.count);
        *out = NULL;
        return -1;
    }
    if (l.count > 1)
        qsort(l.items, (size_t)l.count, sizeof *l.items, cmp_entries);
    *out = l.items;
    return l.count;
}

void plat_free_dir(DirEntry *entries, int count)
{
    for (int i = 0; i < count; i++)
        free(entries[i].name);
    free(entries);
}

/* ---- file system operations ----------------------------------------------- */

bool plat_path_exists(const char *path)
{
    SDL_PathInfo info;
    return SDL_GetPathInfo(path, &info) && info.type != SDL_PATHTYPE_NONE;
}

bool plat_make_dir(const char *path)
{
    return SDL_CreateDirectory(path);
}

bool plat_rename(const char *from, const char *to)
{
    return SDL_RenamePath(from, to);
}

/* Deletes a file, or a folder with everything in it. */
bool plat_remove(const char *path)
{
    if (plat_is_dir(path)) {
        DirEntry *e;
        int n = plat_list_dir(path, &e);
        bool ok = n >= 0;
        for (int i = 0; i < n && ok; i++) {
            size_t len = strlen(path) + strlen(e[i].name) + 2;
            char *child = malloc(len);
            if (!child) {
                ok = false;
                break;
            }
            snprintf(child, len, "%s/%s", path, e[i].name);
            ok = plat_remove(child);
            free(child);
        }
        if (n > 0)
            plat_free_dir(e, n);
        if (!ok)
            return false;
    }
    return SDL_RemovePath(path);
}

const char *plat_last_error(void)
{
    return SDL_GetError();
}
