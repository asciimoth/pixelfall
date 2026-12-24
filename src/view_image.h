#ifndef PIXELFALL_VIEW_IMAGE_H
#define PIXELFALL_VIEW_IMAGE_H

#include "game_canvas.h"
#include <SDL3/SDL.h>

// Zero-initialize per renderer. Close before the renderer and game Lua state.
typedef struct {
    struct _GHashTable *images;
} ViewImages;

// Draw the canvas, live image or resident texture at argument 3. Raise on invalid arguments.
// Visible is the current logical clip. Skip uploads outside it. Return false
// on SDL failure. The cache retains sources through presentation.
bool view_image_draw(ViewImages *cache, SDL_Renderer *renderer, SDL_Rect visible, Game *game,
                     lua_State *L);
// Discard images unused for the entire frame.
void view_image_end_frame(ViewImages *cache);
void view_image_close(ViewImages *cache);

#endif
