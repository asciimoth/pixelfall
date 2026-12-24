#ifndef PIXELFALL_GAME_CANVAS_H
#define PIXELFALL_GAME_CANVAS_H

#include "game.h"
#include <lua.h>

// Lua owns this contiguous allocation. Dimensions fit in 16 bits. Cap the
// product as well so pixel offsets and all scratch allocations fit in int.
enum { CANVAS_PIXELS = 1 << 24 };
typedef struct {
    int left, top, right, bottom; // Half-open and inside the canvas.
} CanvasClip;

typedef struct {
    int width, height;
    CanvasClip clip;
    uint64_t revision; // Changes on edits, independent of clipping state.
    uint32_t pixels[]; // Row-major straight 0xAARRGGBB.
} GameCanvas;

// Install CPU constructors on the table at the top of the stack.
void game_canvas_register(lua_State *L);
// Lua constructor with a Game upvalue. Decode a game-relative PNG or raise.
int game_canvas_load(lua_State *L);
// Borrow while rooted at index, or return NULL for a different type.
const GameCanvas *game_canvas_test(lua_State *L, int index);
// Require a canvas receiver in slot 1. Raise for other values.
GameCanvas *game_canvas_check(lua_State *L);

#endif
