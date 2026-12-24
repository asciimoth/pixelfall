#ifndef PIXELFALL_GAME_FONT_H
#define PIXELFALL_GAME_FONT_H

#include "game.h"
#include <lua.h>
#include <pango/pango.h>

// Install local font constructors on the text table.
void game_font_register(lua_State *L, Game *game);
// Create a layout from text.layout's validated argument 1, size (0 for default) and fourth
// argument. Raises on invalid input. The caller owns the returned reference.
PangoLayout *game_font_layout(lua_State *L, const char *text, int size);

#endif
