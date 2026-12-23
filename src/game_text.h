#ifndef PIXELFALL_GAME_TEXT_H
#define PIXELFALL_GAME_TEXT_H

#include "game.h"
#include <lua.h>

typedef struct _PangoLayout PangoLayout;

// Register text validation and local layout functions on the game table.
void game_text_register(lua_State *L, Game *game);
// Raise a Lua error outside local window callbacks.
void game_text_local(lua_State *L, const Game *game);
// Borrow a NUL-free UTF-8 argument up to max bytes, or raise a Lua error.
const char *game_text_string(lua_State *L, int index, size_t max);
// Check a logical pixel coordinate that fits in signed Pango units.
int game_text_coordinate(lua_State *L, int arg);
// Borrow the immutable layout while its Lua handle is on the stack.
// Raises a Lua error for a bad handle or outside a local window callback.
PangoLayout *game_text_layout(lua_State *L, int index);

typedef struct {
    int x, y, width, height;
} GameTextRect;

// Arguments at index through index + 2 are layout, first and last byte offsets.
// Borrow rectangles until the next selection query or Lua call. The primary
// highlight and composition underline each reuse their last range.
const GameTextRect *game_text_ranges(lua_State *L, int index, bool underline, size_t *count);

#endif
