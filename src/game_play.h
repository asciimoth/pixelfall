#ifndef PIXELFALL_GAME_PLAY_H
#define PIXELFALL_GAME_PLAY_H

#include "game.h"
#include "stream.h"
#include <lua.h>

// Register net and timer and retain the private game table on top of the stack.
// The play module owns registry references and queues for the lifetime of Game.
void game_play_register(lua_State *L, Game *game);
// Populate the world table on top of the stack after game_play_register.
void game_play_world(lua_State *L, Game *game);
// True for a gameplay callback in this namespace.
bool game_play_callback(const char *space, const char *name);
// Called under protection after role setup (client) or world setup (host).
unsigned game_play_freeze(Game *game);
// Borrow the game through session shutdown. Attach after opening a room or replay.
// In an unrecorded room without callbacks, attach for each pending console batch.
// Dispatch detaches again when the commands have no outstanding work.
void game_play_attach(Game *game, Session *session);
// Borrow validated events and take ownership of any staged snapshot on delivery.
// Send reply only on success.
typedef struct {
    MessageSpan events;
    Replica *replica;
    Messages reply;
} GameUpdate;

// Borrow the client baseline until the next view or shutdown.
const Replica *game_play_replica(const Game *game);
// True for commands or local requests awaiting a host tick or client view.
bool game_play_pending(const Game *game);
// Discard local gameplay requests queued under a previous lobby role.
void game_play_discard_requests(Game *game);
// Whether delivering a view can publish frame-specific Lua state.
bool game_play_observes_view(const Game *game, unsigned members);
// Deliver one decoded client view. False on callback failure.
bool game_play_view(Game *game, const StreamView *view, int slot, unsigned members,
                    GameUpdate *update);
// Run stop once before teardown. False on callback failure.
bool game_play_stop(Game *game);
void game_play_close(Game *game);

// Borrowed only while delivering callbacks. One of session and view is present.
typedef struct {
    const Session *session;
    World *const *worlds;
    int count;
    const RigidStore *cold;
    Frame *frame;
    CharacterEdit *characters;
    const StreamView *view;
    GameUpdate *update;
    int slot;
    unsigned members;
    uint64_t tick;
} GameContext;

#define GAME_PIECE "pixelfall.piece"
typedef struct {
    uint64_t tick;
    unsigned grid, id;
} GamePiece;

// Borrow the registered damage rules until game_close.
struct GameDamage *game_play_damage(Game *game);
// Require a live callback. The returned context expires when it returns.
GameContext *game_play_context(lua_State *L);
// Handle game.state with the private settings table at the given index.
// Key in slot 2. Return one string on read or consume the value in slot 3 on write.
// Raise outside host gameplay, map and damage callbacks.
int game_play_state(lua_State *L, Game *game, int settings, bool write);
// Bracket one protected generation callback. Pass its status on exit. Outside
// an active tick, publish that callback's writes immediately on success.
void game_play_generating(Game *game, bool active, bool ok);
// Add the live lobby to net or the simulation queries to world on top of the stack.
void game_play_lobby(lua_State *L, Game *game);
void game_play_queries(lua_State *L, Game *game);
// Queue a validated, tile-aligned host request with the other world commands.
void game_play_queue_chunk(lua_State *L, Origin origin);
// Require an exact integer in the inclusive range.
int game_play_integer(lua_State *L, int index, int min, int max);
// Read a plain {group=N} table at a positive index. Raise unless N is 1 through 255.
uint8_t game_play_group(lua_State *L, int index);

#endif
