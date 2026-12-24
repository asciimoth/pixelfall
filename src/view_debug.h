#ifndef PIXELFALL_VIEW_DEBUG_H
#define PIXELFALL_VIEW_DEBUG_H

#include "view.h"
#include <SDL3/SDL.h>

// Draw inside the current world clip. Borrow either the host snapshot or the
// client stream and the displayed player poses. False on SDL failure.
bool view_debug_draw(SDL_Renderer *renderer, SDL_FRect room, Camera camera, const Stats *stats,
                     const Snapshot *snapshot, const StreamView *stream, const Player *players);

#endif
