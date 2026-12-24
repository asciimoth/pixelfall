#ifndef PIXELFALL_GAME_CANVAS_FX_H
#define PIXELFALL_GAME_CANVAS_FX_H

#include <lua.h>

// Add bulk filters to the canvas method table on top of the stack.
void game_canvas_fx_register(lua_State *L);

#endif
