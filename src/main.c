/* main.c - startup, the event loop, and remembering settings.
 *
 *   cedit                  explorer shows the current folder
 *   cedit <folder>         explorer shows <folder>
 *   cedit <files...>       open files (a missing file is created on first save)
 */
#include "app.h"
#include "platform.h"
#include "render.h"
#include "screen.h"
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define START_COLS 120
#define START_ROWS 36

static Screen g_screen;

/* Lays the grid out for the current window and font size, then draws.
 * Also called by the platform during live window resizing. */
static void redraw(void)
{
    int pw, ph, cw, ch;
    plat_get_pixel_size(&pw, &ph);
    render_cell_size(&cw, &ch);
    if (!screen_resize(&g_screen, pw / cw, ph / ch))
        return;
    app_draw(&g_screen);
    render_screen(&g_screen, app_clear_color());
}

static void save_settings(void)
{
    Settings s;
    settings_load(&s); /* keep anything this run didn't touch */
    plat_get_window_rect(&s.window);
    s.has_window = true;
    s.font_height = render_step_height(render_step());
    app_store_settings(&s);
    settings_save(&s);
}

static void shutdown_all(void)
{
    app_shutdown();
    screen_free(&g_screen);
    render_shutdown();
    plat_shutdown();
}

int main(int argc, char **argv)
{
    if (!plat_init("cedit"))
        return 1;
    if (!render_init()) {
        plat_shutdown();
        return 1;
    }

    Settings settings;
    settings_load(&settings);
    render_set_font(render_font_by_name(settings.font));
    int step = settings.font_height ? render_step_for_height(settings.font_height) : -1;
    render_set_step(step >= 0 ? step : render_default_step(plat_display_scale()));

    /* a folder argument becomes the explorer root; everything else is a file to open */
    char *root = NULL;
    char **files = malloc((size_t)(argc > 1 ? argc : 1) * sizeof *files);
    int nfiles = 0;
    for (int i = 1; i < argc && files; i++) {
        if (!root && plat_is_dir(argv[i])) {
            root = malloc(strlen(argv[i]) + 1);
            if (root)
                strcpy(root, argv[i]);
        } else
            files[nfiles++] = argv[i];
    }
    if (!root)
        root = plat_current_dir();

    bool ok = root && files && app_init(root, nfiles, files);
    free(root);
    free(files);
    if (!ok) {
        render_shutdown();
        plat_shutdown();
        return 1;
    }
    app_apply_settings(&settings);

    int cw, ch;
    render_cell_size(&cw, &ch);
    plat_set_redraw_callback(redraw);
    app_set_redraw(redraw);
    app_start(nfiles == 0);
    if (settings.has_window)
        plat_show_window_at(&settings.window, START_COLS * cw, START_ROWS * ch);
    else
        plat_show_window(START_COLS * cw, START_ROWS * ch);

#ifdef CEDIT_DEBUG
    /* Test hooks (debug builds only), applied in this order:
     *   CEDIT_TYPE="text"  type into the focused pane; \n = Enter, and key names
     *                      in braces: {left} {right} {up} {down} {home} {end}
     *                      {pgup} {pgdn} {bs} {del} {tab} {ins} {esc} {f1}..{f9} {f12} or one
     *                      character; prefixes c- s- a- = Ctrl, Shift, Alt: {c-s-z}, {lb} {rb} type { }
     *                      {wait} waits for a build or program to finish
     *                      {wheelup} {wheeldn} turn the mouse wheel at the window center
     *   CEDIT_KEYS="tl\"   press Ctrl+<key> for each char (l = Ctrl+Shift+L)
     *   CEDIT_SCREENSHOT=out.png   save the first frame and quit (settings untouched)
     *   CEDIT_DUMP=1       with CEDIT_SCREENSHOT: also print the grid as text
     *   CEDIT_SAVE_SESSION=1  with CEDIT_SCREENSHOT: save the session like a normal exit
     *   CEDIT_CRASH=1      with CEDIT_SCREENSHOT: exit without any cleanup; {sleep} in CEDIT_TYPE waits 2.5 s
     *   CEDIT_ANSWERS="0,1"  answer message boxes; CEDIT_ASK_SHOT=out.png pictures the first
     *   CEDIT_CONFIG_DIR=dir  settings folder (any build) */
    static const struct { const char *name; int key; } names[] = {
        {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"up", KEY_UP}, {"down", KEY_DOWN},
        {"home", KEY_HOME}, {"end", KEY_END}, {"pgup", KEY_PAGE_UP}, {"pgdn", KEY_PAGE_DOWN},
        {"bs", KEY_BACKSPACE}, {"del", KEY_DELETE}, {"tab", KEY_TAB}, {"ins", KEY_INSERT},
        {"enter", KEY_ENTER}, {"esc", KEY_ESCAPE}, {"f1", KEY_F1}, {"f2", KEY_F2}, {"f3", KEY_F3}, {"f5", KEY_F5},
        {"f7", KEY_F7}, {"f8", KEY_F8}, {"f9", KEY_F9}, {"f12", KEY_F12},
    };
    const char *typed = getenv("CEDIT_TYPE");
    if (typed)
        redraw(); /* lay out the panes first, as a real session would */
    for (const char *k = typed; k && *k; k++) {
        Event tev = { .type = EV_TEXT };
        char one[2] = { *k, 0 };
        const char *close = *k == '{' ? strchr(k, '}') : NULL;
        if (*k == '\n') {
            tev = (Event){ .type = EV_KEY, .key = KEY_ENTER };
        } else if (close) {
            const char *n = k + 1;
            unsigned mods = 0;
            for (;; n += 2) { /* modifier prefixes: c- s- a- */
                if (strncmp(n, "c-", 2) == 0) mods |= MOD_CTRL;
                else if (strncmp(n, "s-", 2) == 0) mods |= MOD_SHIFT;
                else if (strncmp(n, "a-", 2) == 0) mods |= MOD_ALT;
                else break;
            }
            if (close - n == 2 && (strncmp(n, "lb", 2) == 0 || strncmp(n, "rb", 2) == 0)) {
                one[0] = n[0] == 'l' ? '{' : '}'; /* {lb} {rb}: type a brace */
                tev.text = one;
                k = close;
                app_handle(&tev);
                continue;
            }
            if (close - n == 5 && strncmp(n, "sleep", 5) == 0) { /* {sleep}: 2.5 s, timers run */
                uint64_t until = plat_ticks_ms() + 2500;
                while (plat_ticks_ms() < until)
                    app_poll();
                k = close;
                continue;
            }
            if (close - n == 4 && strncmp(n, "wait", 4) == 0) { /* {wait}: until the build ends */
                uint64_t until = plat_ticks_ms() + 60000;
                while (app_running() && plat_ticks_ms() < until)
                    app_poll();
                app_poll();
                k = close;
                continue;
            }
            if (close - n == 7 && (strncmp(n, "wheelup", 7) == 0 || strncmp(n, "wheeldn", 7) == 0)) {
                int w, h; /* {wheelup} {wheeldn}: one wheel notch at the window's center */
                plat_get_pixel_size(&w, &h);
                Event wev = { .type = EV_WHEEL, .x = w / 2, .y = h / 2, .mods = mods,
                              .wheel_y = n[5] == 'u' ? 1.0f : -1.0f };
                app_handle(&wev);
                redraw();
                k = close;
                continue;
            }
            if (close - n == 1) /* a single character: {c-z} */
                tev = (Event){ .type = EV_KEY, .key = (unsigned char)*n, .mods = mods };
            for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
                if (strlen(names[i].name) == (size_t)(close - n) &&
                    strncmp(n, names[i].name, (size_t)(close - n)) == 0)
                    tev = (Event){ .type = EV_KEY, .key = names[i].key, .mods = mods };
            k = close;
            if (tev.type != EV_KEY)
                continue;
        } else {
            tev.text = one;
        }
        app_handle(&tev);
        redraw(); /* as the real loop does: layout follows each key */
    }
    const char *keys = getenv("CEDIT_KEYS");
    for (const char *k = keys; k && *k; k++) {
        Event kev = { .type = EV_KEY, .key = *k, .mods = MOD_CTRL };
        if (*k == 'l')
            kev.mods |= MOD_SHIFT;
        app_handle(&kev);
    }
    const char *shot = getenv("CEDIT_SCREENSHOT");
    if (shot) {
        render_capture_next_frame(shot);
        redraw();
        if (getenv("CEDIT_DUMP")) { /* also print the grid as text (ASCII only) */
            for (int y = 0; y < g_screen.rows; y++) {
                for (int x = 0; x < g_screen.cols; x++) {
                    uint32_t c = g_screen.cells[y * g_screen.cols + x].ch;
                    putchar(c >= 0x20 && c < 0x7F ? (int)c : c ? '+' : ' ');
                }
                putchar('\n');
            }
        }
        if (getenv("CEDIT_SAVE_SESSION"))
            app_save_session();
        if (getenv("CEDIT_CRASH")) /* leave like a crash would: no cleanup */
            _Exit(3);
        shutdown_all();
        return 0;
    }
#endif
    redraw();

    bool running = true;
    while (running) {
        Event ev;
        if (!plat_wait_event(&ev, app_timeout_ms())) {
            app_poll();
            redraw(); /* timer: cursor blink, build output */
            continue;
        }

        /* handle everything that's queued, then draw once */
        bool dirty = false;
        do {
            if (!app_handle(&ev)) {
                running = false;
                break;
            }
            if (ev.type != EV_MOUSE_MOVE || ev.buttons)
                dirty = true;
        } while (plat_wait_event(&ev, 0));
        if (app_poll())
            dirty = true;

        if (running && dirty)
            redraw();
    }

    app_save_session();
    save_settings();
    shutdown_all();
    return 0;
}
