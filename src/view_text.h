#ifndef PIXELFALL_VIEW_TEXT_H
#define PIXELFALL_VIEW_TEXT_H

#include "game_text.h"
#include <SDL3/SDL.h>

// A zeroed cache belongs to one renderer. Release before destroying the renderer.
typedef struct {
    struct _GHashTable *labels;
} ViewText;

// Draw a shaped layout at its logical origin. On failure see SDL_GetError.
bool view_text_draw(ViewText *cache, SDL_Renderer *renderer, PangoLayout *layout, int x, int y,
                    uint32_t color);
// After presenting, discard textures that went unused for the entire frame.
void view_text_end_frame(ViewText *cache);
void view_text_close(ViewText *cache);

#endif
