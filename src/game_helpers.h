#ifndef PIXELFALL_GAME_HELPERS_H
#define PIXELFALL_GAME_HELPERS_H

#include "game.h"
#include <lauxlib.h>
#include <lua.h>
#include <stdbool.h>
#include <stdint.h>

// Grow a full heap array (initially NULL) and return its new address. Capacity
// counts elements. Allocation failure raises a Lua error and leaves the array intact.
void *game_helpers_grow(lua_State *L, void *items, size_t *capacity, size_t width);

// Borrow a string while its stack slot is live. Return NULL for embedded NUL or other types.
const char *game_helpers_string(lua_State *L, int index);

// Copy a NUL-terminated string for the caller to free. Raise on allocation failure.
char *game_helpers_copy(lua_State *L, const char *text);

// Install the global helper namespaces and bundled Lua libraries. Leave the stack unchanged.
void game_helpers_register(lua_State *L, Game *game);

// Add an indexed field to the table on top of the stack. Each metamethod
// borrows game as its first upvalue for the lifetime of the Lua state.
void game_helpers_indexed(lua_State *L, Game *game, const char *name, const luaL_Reg methods[]);

// As above, consuming an extra value above the table as the second upvalue.
void game_helpers_indexed_value(lua_State *L, Game *game, const char *name,
                                const luaL_Reg methods[]);

// Read an exact Lua seed or unsigned decimal string without changing the stack.
// Return false and leave seed unchanged for invalid input.
bool game_helpers_read_seed(lua_State *L, int index, uint64_t *seed);

// Require a numeric integer from minimum through Lua's largest safe integer.
uint64_t game_helpers_count(lua_State *L, int index, uint64_t minimum);

typedef struct {
    int x, y, width, height;
} GameGridBounds;

// Read x, y, width, height from consecutive arguments. Raise unless dimensions
// are positive and the area and all coordinates fit signed 32-bit integers.
GameGridBounds game_helpers_grid_bounds(lua_State *L, int index);

// Return a finite Lua number or raise for any other value, including strings.
double game_helpers_number(lua_State *L, int index);

// Push a lossless unsigned decimal string and return one Lua result.
int game_helpers_push_seed(lua_State *L, uint64_t seed);

#endif
