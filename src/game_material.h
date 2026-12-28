#ifndef PIXELFALL_GAME_MATERIAL_H
#define PIXELFALL_GAME_MATERIAL_H

#include "game.h"
#include <lua.h>

// Register the shared setup function in the world table on top of the stack.
void game_material_register(lua_State *L, Game *game);
// Borrow this VM's catalog through game_close.
const Materials *game_materials(lua_State *L);
// Read an optional tags field. Raise for undeclared tags.
uint64_t game_material_tags(lua_State *L, int table);
// Read a material name or #tag field. Raise for unknown or empty selections.
MaterialSet game_material_selector(lua_State *L, const Materials *m, int table, const char *key);
// Resolve a registered name or raise.
uint8_t game_material_find(lua_State *L, const Materials *m, const char *name);
// Resolve a Lua string in this VM's catalog. Raise for unknown names.
uint8_t game_material_id(lua_State *L, int index);
// Borrow the name through game_close. Raise for unknown IDs.
const char *game_material_name(lua_State *L, uint8_t cell);
#endif
