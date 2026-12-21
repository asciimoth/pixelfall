#ifndef PIXELFALL_GAME_MAP_H
#define PIXELFALL_GAME_MAP_H

#include "game.h"
#include <lua.h>

// Add the host generator registration function to the table atop the stack.
void game_map_register(lua_State *L, Game *game);
// Publish immutable bindings after on_world. False on failure or repeated publication.
// Game owns these through the last worker shutdown, including checkpoint readers.
bool game_map_freeze(Game *game);
void game_map_close(Game *game);
// Canonical module, configuration, group and asset export digest, or zero without a generator.
uint64_t game_map_hash(const Game *game);

#endif
