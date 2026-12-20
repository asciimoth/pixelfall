#ifndef PIXELFALL_GAME_H
#define PIXELFALL_GAME_H

#include <stdbool.h>
#include <stdint.h>

enum { GAME_NAME_MAX = 255 };

typedef enum { GAME_HOST, GAME_CLIENT } GameRole;

// Borrow title for the call. Return NULL on success or an error string on failure.
typedef const char *(*GameSetTitle)(void *window, const char *title);

typedef struct {
    char name[GAME_NAME_MAX + 1];
    char title[256];
    bool seeded;
    uint64_t seed;

    struct lua_State *lua;
    const char *directory;
    GameRole role;
    GameSetTitle set_title;
    void *window;
} Game;

// Run a trusted directory's init.lua once, then its optional on_role callback.
// Start with a zeroed Game. Keep it at a stable address and directory alive
// through game_close. Use the main thread for all calls. False logs the error
// and releases any resources acquired during startup.
bool game_load(const char *directory, GameRole role, Game *game);

// After opening a window with game->title, forward subsequent assignments to
// set_title and run game.on_window once. Borrow window through game_close.
// False means the callback failed and the caller should close the game.
bool game_bind_window(Game *game, GameSetTitle set_title, void *window);

// Release the Lua state and reset game. Safe for a zeroed Game.
void game_close(Game *game);

#endif
