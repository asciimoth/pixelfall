#ifndef PIXELFALL_GAME_INPUT_H
#define PIXELFALL_GAME_INPUT_H

#include "game.h"
#include "stream.h"
#include <lua.h>

// Read a plain sample at a positive index. A NULL manifest uses the host catalog.
// Raise on malformed input, an unknown placement or an unavailable layer.
Input game_input_read(lua_State *L, int index, const Game *game, const StreamManifest *manifest,
                      bool press);
// Offset grid targets by origin. Pass a zero origin for world targets.
// Only host gameplay and the sender's pending samples include hidden targets.
void game_input_push(lua_State *L, Input in, Origin origin, bool include_hidden);

#endif
