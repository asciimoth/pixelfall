#ifndef PIXELFALL_GAME_ASSETS_H
#define PIXELFALL_GAME_ASSETS_H

#include "game.h"
#include "session.h"
#include <lua.h>

// Validate a dense nonempty array and return its length.
int game_assets_array_length(lua_State *L, int index, int limit);
// Require a plain table with keys from a NULL-terminated list of field names.
void game_validate_fields(lua_State *L, int table, const char *const fields[]);

// Read the optional shard count and fallback material shared by terrain cuts and explosives.
void game_assets_cut_options(lua_State *L, int table, uint8_t *shards, uint8_t *fallback);

// Add the binding field to the texture table on top of the stack.
void game_assets_bindings(lua_State *L, Game *game);
// Register host asset functions in the table on top of the stack.
void game_assets_register(lua_State *L, Game *game);
// Push a copy of the configured host layout, or return zero results if unset.
int game_assets_read_layout(lua_State *L, Game *game);
// Validate and set the host layout once from a plain table at a positive index.
void game_assets_set_layout(lua_State *L, Game *game, int value);
// Validate and apply the host presentation options from the given stack index.
void game_assets_set_presentation(lua_State *L, Game *game, int value);
// Validate and hash the host's revision string before startup finishes.
void game_assets_rules_version(lua_State *L, Game *game, int value);
// Mix the simulation fields and mask coverage of a validated definition into a rules hash.
uint64_t game_assets_prop_hash(uint64_t hash, const PropDef *prop);
// Under a protected Lua call after on_world, retain the callbacks, freeze
// placements and compute replay rules. False on invalid bindings.
bool game_assets_freeze(Game *game);
// Borrow a host image from a live handle or shared name. Raise on failure.
const Texture *game_assets_source(lua_State *L, int index);
// Release the remaining named assets after closing Lua.
void game_assets_close(Game *game);

#endif
