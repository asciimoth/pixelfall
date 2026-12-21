#ifndef PIXELFALL_GAME_ASSETS_H
#define PIXELFALL_GAME_ASSETS_H

#include "game.h"
#include "session.h"
#include <lua.h>

// Require a plain table with keys from a NULL-terminated list of field names.
void game_validate_fields(lua_State *L, int table, const char *const fields[]);

// Parse and validate a plain table at a positive stack index. The image
// resolver borrows immutable images for this call. Invalid fields raise a Lua error.
PropDef game_parse_prop(lua_State *L, int table,
                        const Texture *(*resolve_image)(lua_State *, int, void *), void *context);
uint64_t game_prop_hash(uint64_t hash, const PropDef *def);

// Register host asset functions in the table on top of the stack.
void game_assets_register(lua_State *L, Game *game);
// Under a protected Lua call after on_world, retain the callbacks, freeze
// the tool list and compute replay rules. False on invalid bindings.
bool game_assets_freeze(Game *game);
// Borrow game until session shutdown. Bind after opening a session or replay.
void game_assets_attach(Game *game, Session *session);
// Release the remaining named assets and pending commands after closing Lua.
void game_assets_close(Game *game);

#endif
