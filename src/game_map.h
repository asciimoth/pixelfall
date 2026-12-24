#ifndef PIXELFALL_GAME_MAP_H
#define PIXELFALL_GAME_MAP_H

#include "game.h"
#include <lua.h>

// Register map_generator and the chunk methods in the settings table on top.
void game_map_register(lua_State *L, Game *game);
// Publish the stable source and group layout after on_world. False on repeated publication.
bool game_map_freeze(Game *game);
// Release images and the source after Lua finalization and world shutdown.
void game_map_close(Game *game);
// True if the plan includes a Lua callback that may write gameplay state.
bool game_map_scripted(const Game *game);
// Canonical layer, palette, image and group digest, zero without a plan.
uint64_t game_map_hash(const Game *game);

#endif
