#ifndef PIXELFALL_GAME_IMAGE_H
#define PIXELFALL_GAME_IMAGE_H

#include "game.h"
#include <lua.h>

// Nearest ordinary paint in squared RGB distance. Ties use the lowest index.
uint8_t game_image_index(uint32_t rgb);

typedef enum { IMAGE_GRID, IMAGE_PRIVATE, IMAGE_SHARED, IMAGE_MAP, IMAGE_RGBA } ImageTarget;

// Decode a game-relative PNG path at index. The first width * height bytes of
// the pushed userdata hold row-major palette indices (IMAGE_RGBA keeps four RGBA bytes per pixel).
// Check the target's index and dimension ranges before decoding. Raise a Lua error on failure.
const uint8_t *game_image_read(lua_State *L, const Game *game, int index, ImageTarget target,
                               int *width, int *height);

#endif
