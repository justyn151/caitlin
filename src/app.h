/* app.h - the workbench: explorer sidebar, editor panes, tabs and splits. */
#ifndef CEDIT_APP_H
#define CEDIT_APP_H

#include "platform.h"
#include "screen.h"
#include "settings.h"

#include <stdbool.h>
#include <stdint.h>

/* root: folder shown in the explorer. files: files to open (may be none). */
bool app_init(const char *root, int nfiles, char **files);
void app_shutdown(void);

/* Settings the workbench owns (theme, line numbers, explorer width). */
void app_apply_settings(const Settings *s);
void app_store_settings(Settings *s);

/* Handles one event. Returns false when cedit should quit. */
bool app_handle(const Event *ev);

void app_draw(Screen *s);
uint32_t app_clear_color(void);

/* How long the event loop may sleep before the next redraw is due
 * (cursor blink), or -1 to sleep until the next event. */
int app_timeout_ms(void);

/* The function that lays out and draws a frame (main.c's redraw), for
 * message boxes that wait for an answer. */
void app_set_redraw(void (*fn)(void));

/* Once the window is up: reopens the folder's last session (restore: no
 * files were named on the command line) and offers to recover unsaved
 * changes left by a crash. */
void app_start(bool restore);

/* At a normal exit: remembers the open files and the recent lists. */
void app_save_session(void);

/* Collects output of a running build or program. Returns true if the screen
 * changed. Call it whenever the event loop wakes up. */
bool app_poll(void);
/* Is a build or program running? */
bool app_running(void);

#endif
