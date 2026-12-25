#ifndef PIXELFALL_VIEW_DEBUG_H
#define PIXELFALL_VIEW_DEBUG_H

#include "view.h"
#include <SDL3/SDL.h>

// Share the readout bounds with the HUD so it can place other panels around it.
static inline SDL_FRect view_debug_panel(float left, float top) {
    return (SDL_FRect){left + 6, top + 6, 304, 41};
}

// Draw inside the current world clip. Borrow either the host snapshot or the
// client stream and the displayed player poses. False on SDL failure.
bool view_debug_draw(const Materials *m, SDL_Renderer *renderer, SDL_FRect room, Camera camera,
                     const Stats *stats, const Snapshot *snapshot, const StreamView *stream,
                     const Player *players);

#endif
