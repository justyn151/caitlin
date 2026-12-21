/* render.h - draws a Screen into the window with the bitmap fonts.
 *
 * Font sizes are "steps": combinations of font and whole-number scale, so
 * every size is pixel-sharp (EGA 8x14 x1, VGA 8x16 x1, EGA x2, VGA x2, ...). */
#ifndef CEDIT_RENDER_H
#define CEDIT_RENDER_H

#include "screen.h"

#include <stdint.h>

bool render_init(void);
void render_shutdown(void);

int render_step_count(void);
int render_step(void);
void render_set_step(int step);
/* The step closest to the classic look at the given display scale. */
int render_default_step(float display_scale);
const char *render_step_name(int step);
/* Cell height in pixels of a step, and the step with exactly that height (-1 if none).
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
