#ifndef PIXELFALL_GAME_H
#define PIXELFALL_GAME_H

#include "prop.h"
#include "session.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

enum { GAME_NAME_MAX = 255 };

typedef enum { GAME_HOST, GAME_CLIENT } GameRole;

// Borrow title for the call. Return NULL on success or an error string on failure.
typedef const char *(*GameSetTitle)(void *window, const char *title);

typedef struct {
    char name[GAME_NAME_MAX + 1];
    char *title;             // Owned until replacement or game_close.
    struct Lobby *lobby;     // Optional, borrowed through game_close.
    bool in_menu;            // Run menu.lua or the built-in menu instead of init.lua.
    bool debug;              // Local launch option, read by game_load.
    bool interactive;        // Capture Lua print from startup in windowed sessions.
    bool console_open;       // Input capture is independent of queued commands.
    struct Console *console; // Owned from first F8 or print through Lua finalization.
    bool seeded, text_input, draw_composition, draw_candidates;
    uint64_t seed;

    struct lua_State *lua;
    struct GameMap *map;
    struct GameAssets *assets;
    struct GamePlay *play;
    struct GameLocal *local; // Borrowed for local input, console and character notifications.
    struct ViewDraw *draw;   // Borrowed during presentation callbacks.
    int top, bottom;         // Logical window margins in pixels.
    CameraRequest camera;    // Persistent local setting, independent of simulation and input.
    bool render_world, frame_details, refresh_on_draw;
    bool debug_render, frame_metrics; // Independently toggled local diagnostics.
    bool watch_characters, watch_motion;
    int viewer_slot;  // PLAYERS until the first character notification.
    unsigned spawned; // Last set delivered to on_characters.
    // Optional client controller, borrowed during the interactive loop.
    bool (*submit)(void *controller, Input input, uint32_t accepted);
    void *controller;
    bool frozen;
    const char *directory;
    GameRole role;
    int root;                 // Open through Lua finalization.
    TextureCatalog *textures; // Owned until game_close. Clients receive images from the host.
    TextureSet wanted;        // Client pulls. Requests can precede transport startup.
    // Optional network host binding. Queue an image for a slot or all current viewers (zero).
    bool (*push_texture)(void *transport, int slot, TextureId id);
    void *transport;
    // Runtime text focus changes borrow the bound window. NULL means success.
    const char *(*set_text_input)(void *window, bool active);
    bool window_callback; // During window setup, events, sampling and console commands.
    GameSetTitle set_title;
    void *window;
} Game;

// Borrow from a live asset handle on this stack. NULL for invalid or released handles.
// Copy a prop definition before creating another asset, which can relocate the slots.
const Texture *game_texture_handle(struct lua_State *L, int index);
const PropDef *game_prop_handle(struct lua_State *L, int index);

// Consume a private field table and expose a global that validates assignments.
void game_register_namespace(struct lua_State *L, Game *game, const char *name);
// Push a callback namespace during setup. Raise if its global was replaced.
void game_push_namespace(struct lua_State *L, const char *name);

// Lua C function. Format results for the console, stopping after its byte limit.
// Raises on allocation or stack failure.
int game_format_result(struct lua_State *L);

// Read a regular file beneath the game root without following links.
// Close with fclose. Failure returns NULL and sets errno.
FILE *game_open_file(int root, const char *path);

// Run init.lua and optional on_role, or the menu entry point when in_menu
// is set with a borrowed lobby. One Game owns one phase of a trusted game.
// Start with a zero-initialized Game and optionally set debug and interactive. Keep the Game at
// a stable address and the directory alive through game_close. Use the main
// thread for all calls. False logs the error and releases resources acquired
// during startup.
bool game_load(const char *directory, GameRole role, Game *game);

// Call once on the host with the resolved world seed, including for replays,
// before the first tick or window. False on a wrong role or callback failure.
bool game_start_world(Game *game, uint64_t seed);

// After opening a window with game->title, forward subsequent assignments to
// set_title and run window.on_open once. Borrow window while bound.
// False means the callback failed and the caller should close the game.
bool game_bind_window(Game *game, GameSetTitle set_title, void *window);

// Release the Lua state, asset directory and catalog, then reset game. Safe for a zeroed Game.
void game_close(Game *game);

#endif
