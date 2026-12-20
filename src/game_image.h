#ifndef PIXELFALL_GAME_IMAGE_H
#define PIXELFALL_GAME_IMAGE_H

#include "game.h"

// Nearest ordinary paint in squared RGB distance. Ties use the lowest index.
uint8_t game_image_index(uint32_t rgb);

// Decode a game-relative PNG into game->image_buffer. The first width * height
// bytes hold row-major palette indices until the next read or game_close.
// Return NULL on success or an error string to report immediately.
const char *game_image_read(Game *game, const char *path, int *width, int *height);

#endif
