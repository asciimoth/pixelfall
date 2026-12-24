#ifndef PIXELFALL_GAME_CHUNK_H
#define PIXELFALL_GAME_CHUNK_H

#include "game.h"
#include "map.h"

// Register the host chunk methods on the game Lua state.
void game_chunk_register(Game *game);

// Call the registered Lua function with a temporary row-major chunk rectangle.
// Width and height are multiples of TILE in cells. False logs the callback failure.
bool game_chunk_generate(Game *game, int callback, uint64_t seed, bool station, MapChunk **chunks,
                         int width, int height, int group);

#endif
