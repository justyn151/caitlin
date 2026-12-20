/* sdl_internal.h - shared between the SDL backend files only
 * (platform_sdl.c, render_sdl.c). The rest of cedit never includes SDL. */
#ifndef CEDIT_SDL_INTERNAL_H
#define CEDIT_SDL_INTERNAL_H

#include <SDL3/SDL.h>

SDL_Renderer *sdl_renderer(void);

#endif
