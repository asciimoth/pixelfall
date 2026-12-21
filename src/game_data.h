#ifndef PIXELFALL_GAME_DATA_H
#define PIXELFALL_GAME_DATA_H

#include <lua.h>

// Install the serialization helpers in the table on top of the Lua stack.
void game_data_register(lua_State *L);

#endif
