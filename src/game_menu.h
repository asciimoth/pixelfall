#ifndef PIXELFALL_GAME_MENU_H
#define PIXELFALL_GAME_MENU_H

#include "game.h"
#include "lobby.h"

// Install menu bindings in both VMs. Load the optional menu script under
// game_load's protected call in the game directory. Raise on setup errors.
void game_menu_register(struct lua_State *L, Game *game);
void game_menu_load(struct lua_State *L, Game *game);
// Deliver a pending change or a validated request on the main thread.
// Borrow the request only through the callback. False on Lua failure.
bool game_menu_notify(Game *game);
bool game_menu_request(Game *game, int slot, MessageSpan value);
#endif
