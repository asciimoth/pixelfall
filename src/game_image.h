#ifndef PIXELFALL_GAME_IMAGE_H
#define PIXELFALL_GAME_IMAGE_H

#include "game.h"
#include <lua.h>

// Nearest ordinary paint in squared RGB distance. Ties use the lowest index.
uint8_t game_image_index(uint32_t rgb);

// Decode a game-relative PNG path at index. The first width * height bytes of
// the pushed userdata hold row-major palette indices. Require 16-bit dimensions
// and texel offsets for texture storage. Raise a Lua error on failure.
const uint8_t *game_image_read(lua_State *L, const Game *game, int index, bool texture, int *width,
                               int *height);

#endif
