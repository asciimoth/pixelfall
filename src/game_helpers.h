#ifndef PIXELFALL_GAME_HELPERS_H
#define PIXELFALL_GAME_HELPERS_H

#include "game.h"
#include <lua.h>
#include <stdbool.h>
#include <stdint.h>

// Register stateless helpers in the table on top of the stack and open shared Lua libraries.
void game_helpers_pure(lua_State *L);

// Add helpers bound to game to the function table on top of the Lua stack.
void game_helpers_register(lua_State *L, Game *game);

// Read an exact Lua seed or unsigned decimal string without changing the stack.
// Return false and leave seed unchanged for invalid input.
bool game_helpers_read_seed(lua_State *L, int index, uint64_t *seed);

// Require a numeric integer from minimum through Lua's largest safe integer.
uint64_t game_helpers_count(lua_State *L, int index, uint64_t minimum);

// Push a lossless unsigned decimal string and return one Lua result.
int game_helpers_push_seed(lua_State *L, uint64_t seed);

#endif
