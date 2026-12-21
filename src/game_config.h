#ifndef PIXELFALL_GAME_CONFIG_H
#define PIXELFALL_GAME_CONFIG_H

#include <lua.h>
#include <stdint.h>

typedef struct {
    struct ConfigTable *first, *last;
    int count;
} GameConfig;

// Copy the top table into a zeroed config. Call under lua_pcall and free the
// config even on a Lua error. Keep the data through the last worker shutdown.
void game_config_read(lua_State *L, GameConfig *config);
void game_config_free(GameConfig *config);
// Push a private copy onto the worker stack. Raises a Lua error on failure.
void game_config_push(lua_State *L, const GameConfig *config);
// Hash sorted fields, including key and value types and shared table references.
uint64_t game_config_hash(const GameConfig *config);

#endif
