#ifndef PIXELFALL_GAME_HELPERS_H
#define PIXELFALL_GAME_HELPERS_H

#include <lua.h>
#include <stdbool.h>
#include <stdint.h>

// Add the startup helpers to the function table on top of the Lua stack.
void game_helpers_register(lua_State *L);

// Read an exact Lua seed or unsigned decimal string without changing the stack.
// Return false and leave seed unchanged for invalid input.
bool game_helpers_read_seed(lua_State *L, int index, uint64_t *seed);

#endif
