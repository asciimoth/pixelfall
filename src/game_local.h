#ifndef PIXELFALL_GAME_LOCAL_H
#define PIXELFALL_GAME_LOCAL_H

#include "game.h"
#include "stream.h"
#include <lua.h>

// Borrowed only during local callbacks. A NULL press
// disables edits. A NULL manifest selects the host catalog.
typedef struct GameLocal {
    Game *game;
    const StreamManifest *manifest;
    bool (*press)(void *queue, Input in);
    void *queue;
    int slot;
    unsigned pending;
    bool flying;
} GameLocal;

typedef struct {
    // Strings and candidate pointers are borrowed through game_local_event.
    const char *kind, *key, *symbol, *text;
    const char *const *candidates;
    int candidate_count, selected, start, length;
    bool horizontal, focused, caps_lock, num_lock;
    uint64_t time_ms;
    int code, button, clicks;
    bool repeated, shift, ctrl, alt, gui;
    float dx, dy;
    float x, y;
    Viewport size;
    Camera camera;
    Origin origin;
} GameEvent;

void game_local_register(lua_State *L, Game *game);
// Protected main-thread calls. False on script or queue failure. Lua can
// request shutdown by returning true from an event. No sample means absent.
bool game_local_event(GameLocal *local, const GameEvent *event, bool *quit);
bool game_local_sample(GameLocal *local, uint64_t step, int64_t left, bool demo, bool window,
                       Input *held);
// Notify the window on the first view and when the viewer slot or set of
// spawned characters across all grids changes. False on a script error.
bool game_local_characters(Game *game, int slot, unsigned spawned);
// Run a Lua adapter with borrowed context, logging and popping any error.
bool game_local_call(Game *game, lua_CFunction call, void *context);
// Set pointer and viewport fields on an event or frame. Pass NULL for camera
// on a connecting frame to omit the world coordinates and grid geometry.
void game_local_geometry(lua_State *L, const Game *game, Viewport size, double x, double y,
                         Origin origin, const Camera *camera);
// Set named fields on the table on top of the stack.
void game_local_number(lua_State *L, const char *key, double value);
void game_local_flag(lua_State *L, const char *key, bool value);
void game_local_string(lua_State *L, const char *key, const char *value);

#endif
