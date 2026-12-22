#ifndef PIXELFALL_GAME_DAMAGE_H
#define PIXELFALL_GAME_DAMAGE_H

#include "game.h"
#include "sim.h"
#include <lua.h>

typedef struct GameDamage GameDamage;

// Register on the table at the top of L. The VM owns the returned rules through lua_close.
GameDamage *game_damage_register(lua_State *L, Game *game);
// Include games with damage handlers alone when attaching the host script.
bool game_damage_active(const GameDamage *rules);
// Set the next step's source masks, skipping categories without any handlers.
void game_damage_sources(const GameDamage *rules, DamageSink *sink);
// Borrow the event and grid for one host dispatch. Manual events bypass source selection.
// On success set carve if a native carve handler ran. False on a logged callback error.
bool game_damage_emit(GameDamage *rules, lua_State *L, World *w, const DamageEvent *event,
                      bool *carve);

#endif
