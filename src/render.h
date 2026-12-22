/* render.h - draws a Screen into the window with the bitmap fonts.
 *
 * There are two fonts, IBM (classic) and Terminus (modern). Each has its own list of
 * sizes, the "steps"; the step functions below are about the current font. */
#ifndef CEDIT_RENDER_H
#define CEDIT_RENDER_H

#include "screen.h"

#include <stdint.h>

bool render_init(void);
void render_shutdown(void);

int render_font_count(void);
int render_font(void);
/* Switches the font, keeping the size as close as the new font's steps allow. */
void render_set_font(int font);
const char *render_font_name(int font);
int render_font_by_name(const char *name); /* any case; 0 (IBM) if unknown */

int render_step(void);
void render_set_step(int step);
/* The pixel-sharp step closest to the classic look at the given display scale. */
int render_default_step(float display_scale);
/* Cell height in pixels of a step, and the step nearest to a height (-1 if height <= 0).
 * Settings store the height, so they survive changes to the step table. */
int render_step_height(int step);
int render_step_for_height(int height);

/* Size of one character cell in pixels at the current step. */
void render_cell_size(int *w, int *h);

/* Draws the screen and presents it. clear_rgb fills the leftover pixels at the
 * right and bottom edges, which aren't a whole cell. */
void render_screen(const Screen *s, uint32_t clear_rgb);

/* CRT look: scanlines, a soft glow and darker corners, like an old monitor. */
void render_set_crt(bool on);
bool render_crt(void);

/* Saves the next rendered frame as a PNG (for testing). */
void render_capture_next_frame(const char *png_path);

#endif
