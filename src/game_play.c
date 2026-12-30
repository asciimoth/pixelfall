#include "game_play.h"
#include "game_material.h"
#include "frontier.h"
#include "game_assets.h"
#include "game_damage.h"
#include "game_data.h"
#include "game_helpers.h"
#include "game_local.h"
#include "game_messages.h"
#include "game_map.h"
#include "log.h"
#include "console.h"
#include "map.h"
#include "timers.h"
#include "work.h"

#include <float.h>
#include <lauxlib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    SPAWN,
    REMOVE,
    MATERIAL,
    CARVE,
    CUT_INTO_PROP,
    FORCE,
    LOAD_CHUNK,
    DAMAGE
} CommandKind;
typedef struct {
    CommandKind kind;
    uint64_t instance;
    int x, y, radius;
    uint8_t material;
    unsigned grid, piece;
    float fx, fy;
    PropDef def;
    PropCut cut;
    int mask_ref; // Keep the immutable Lua string alive until command cleanup.
    DamageEvent damage;
    bool positioned;
    char *name; // Owned until the manual damage command is discarded.
} Command;

enum Callback {
    TICK,
    PROP_EVENT,
    START,
    STOP,
    JOIN,
    LEAVE,
    VIEW,
    CLIENT_MESSAGE,
    HOST_MESSAGE,
    CALLBACKS
};
typedef struct {
    const char *space, *name;
} CallbackField;

static const CallbackField callbacks[CALLBACKS] = {
    [TICK] = {"game", "on_tick"},
    [PROP_EVENT] = {"world", "on_prop"},
    [START] = {"game", "on_start"},
    [STOP] = {"game", "on_stop"},
    [JOIN] = {"game", "on_player_join"},
    [LEAVE] = {"game", "on_player_leave"},
    [VIEW] = {"game", "on_view"},
    [CLIENT_MESSAGE] = {"net", "on_client_message"},
    [HOST_MESSAGE] = {"net", "on_host_message"},
};

typedef struct GamePlay {
    int refs[CALLBACKS], handlers;
    unsigned mask;
    bool started, stopped, generating, in_tick;
    GameContext *context;
    GameDamage *rules;
    World *damage_world; // Borrowed only during protected damage callbacks.
    unsigned count;
    Command commands[WORLD_COMMANDS];
    ScriptState state;
    int settings, state_key;
    enum { STATE_UNREAD, STATE_READ, STATE_CACHED } state_access;
    bool writing, replicating, decoding;
    Replica pending_replica;
    size_t pending_size;
    uint8_t *pending;
} GamePlay;

bool game_play_callback(const char *space, const char *name) {
    for (int i = 0; i < CALLBACKS; ++i)
        if (!strcmp(name, callbacks[i].name) && !strcmp(space, callbacks[i].space))
            return true;
    return false;
}

static int callback_ref(lua_State *L, CallbackField field) {
    game_push_namespace(L, field.space);
    lua_getfield(L, -1, field.name);
    lua_remove(L, -2);
    if (!lua_isnil(L, -1) && !lua_isfunction(L, -1))
        luaL_error(L, "%s.%s must be a function or nil", field.space, field.name);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

unsigned game_play_freeze(Game *game) {
    GamePlay *a = game->play;
    lua_State *L = game->lua;
    for (int i = 0; i < CALLBACKS; ++i) {
        a->refs[i] = callback_ref(L, callbacks[i]);
        bool active = game->role == GAME_HOST ? i != VIEW && i != HOST_MESSAGE
                                              : i != TICK && i != PROP_EVENT && i != CLIENT_MESSAGE;
        if (a->refs[i] != LUA_REFNIL && active)
            a->mask |= 1u << i;
    }
    if (a->handlers != LUA_REFNIL)
        a->mask |= 1u << (game->role == GAME_HOST ? CLIENT_MESSAGE : HOST_MESSAGE);
    if (game_damage_active(a->rules))
        a->mask |= 1u << CALLBACKS;
    if (game->role == GAME_HOST && game_map_scripted(game))
        a->mask |= 1u << (CALLBACKS + 1);
    return a->mask;
}

GameDamage *game_play_damage(Game *game) {
    return game->play->rules;
}

GameContext *game_play_context(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (!game->play->context)
        luaL_error(L, "expected a live gameplay callback");
    return game->play->context;
}

static GamePlay *host_play(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (!game_play_context(L)->session)
        luaL_error(L, "expected a host gameplay callback");
    return game->play;
}

int game_play_integer(lua_State *L, int i, int min, int max) {
    luaL_checktype(L, i, LUA_TNUMBER);
    double value = lua_tonumber(L, i);
    luaL_argcheck(L, value >= min && value <= max && (int)value == value, i,
                  "integer out of range");
    return (int)value;
}

uint8_t game_play_group(lua_State *L, int index) {
    // A scope contains exactly one field. Reject extra keys in any iteration order.
    if (lua_istable(L, index) && !lua_getmetatable(L, index)) {
        lua_pushnil(L);
        if (lua_next(L, index)) {
            const char *key = game_helpers_string(L, -2);
            bool number = lua_type(L, -1) == LUA_TNUMBER;
            double group = lua_tonumber(L, -1);
            lua_pop(L, 1);
            if (key && !strcmp(key, "group") && number && group >= 1 && group <= UINT8_MAX &&
                (int)group == group && !lua_next(L, index))
                return (uint8_t)group;
        }
    }
    return luaL_error(L, "expected a plain {group=N} table with one integer from 1 to %d",
                      UINT8_MAX);
}

static GamePlay *queue(lua_State *L) {
    GamePlay *store = host_play(L);
    if (store->count == WORLD_COMMANDS)
        luaL_error(L, "game command buffer full");
    return store;
}

void game_play_queue_chunk(lua_State *L, Origin origin) {
    GamePlay *a = host_play(L);
    for (unsigned i = 0; i < a->count; ++i) {
        const Command *cmd = &a->commands[i];
        if (cmd->kind == LOAD_CHUNK && cmd->x == origin.x && cmd->y == origin.y)
            return;
    }
    if (a->count == WORLD_COMMANDS)
        luaL_error(L, "game command buffer full");
    a->commands[a->count++] = (Command){.kind = LOAD_CHUNK, .x = origin.x, .y = origin.y};
}

static int spawn(lua_State *L) {
    GamePlay *a = queue(L);
    const PropDef *def = game_prop_handle(L, 1);
    if (!def)
        return luaL_error(L, "expected live prop");
    Command cmd = {.kind = SPAWN, .def = *def};
    cmd.x = game_play_integer(L, 2, INT32_MIN, INT32_MAX);
    cmd.y = game_play_integer(L, 3, INT32_MIN, INT32_MAX);
    if (!lua_isnoneornil(L, 4))
        cmd.def.image = game_assets_source(L, 4);
    // Tick and emission order are independent of storage and Lua collection.
    if (a->context->frame->tick > UINT64_MAX / (WORLD_COMMANDS + 1))
        return luaL_error(L, "instance range exhausted");
    cmd.instance = (a->context->frame->tick - 1) * (WORLD_COMMANDS + 1) + a->count + 1;
    game_helpers_push_seed(L, cmd.instance);
    texture_retain(cmd.def.mask);
    texture_retain(cmd.def.image);
    a->commands[a->count++] = cmd;
    return 1;
}

static int destroy(lua_State *L) {
    GamePlay *a = queue(L);
    uint64_t id;
    if (!game_helpers_read_seed(L, 1, &id) || !id)
        return luaL_error(L, "invalid prop instance");
    a->commands[a->count++] = (Command){.instance = id, .kind = REMOVE};
    return 0;
}

static void clear(GamePlay *a, lua_State *L) {
    for (unsigned i = 0; i < a->count; ++i) {
        if (L && a->commands[i].cut.mask)
            luaL_unref(L, LUA_REGISTRYINDEX, a->commands[i].mask_ref);
        free(a->commands[i].name);
        texture_release(a->commands[i].def.mask);
        texture_release(a->commands[i].def.image);
    }
    a->count = 0;
}

int game_play_state(lua_State *L, Game *game, int settings, bool write) {
    GamePlay *a = game->play;
    if (!a->generating && !a->damage_world && (!a->context || !a->context->session))
        return luaL_error(L, "expected a host gameplay, map or damage callback");

    if (!write) {
        const uint8_t *data = a->writing ? a->pending : a->state.bytes;
        size_t size = a->writing ? a->pending_size : a->state.size;
        lua_pushlstring(L, size ? (const char *)data : "", size);
        // Only repeated reads justify updating and clearing the private table.
        // Cache the immutable string until the end of this delivery.
        if (a->state_access == STATE_UNREAD) {
            a->state_access = STATE_READ;
            return 1;
        }
        lua_pushvalue(L, 2);
        lua_pushvalue(L, -2);
        lua_rawset(L, settings);
        a->state_access = STATE_CACHED;
        return 1;
    }
    if (lua_type(L, 3) != LUA_TSTRING)
        return luaL_error(L, "game.state must be a string");
    size_t n;
    const char *data = lua_tolstring(L, 3, &n);
    if (n > UINT32_MAX)
        return luaL_error(L, "script state too large");
    if (n > a->pending_size) {
        uint8_t *bytes = realloc(a->pending, n);
        if (!bytes)
            return luaL_error(L, "cannot allocate script state");
        a->pending = bytes;
    }
    if (n)
        memcpy(a->pending, data, n);
    a->pending_size = n;
    a->writing = true;
    if (a->state_access == STATE_CACHED)
        lua_rawset(L, settings);
    return 0;
}

static int read_handler(lua_State *L) {
    game_messages_topic(L, 2);
    lua_rawget(L, lua_upvalueindex(2));
    return 1;
}

static int write_handler(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (game->frozen)
        return luaL_error(L, "message handlers are frozen");
    game_messages_topic(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    lua_rawget(L, lua_upvalueindex(2));
    if (!lua_isnil(L, -1))
        return luaL_error(L, "duplicate message handler");
    lua_pop(L, 1);
    // Keep delivery disabled until a script registers its first handler.
    if (game->play->handlers == LUA_REFNIL) {
        lua_pushvalue(L, lua_upvalueindex(2));
        game->play->handlers = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    lua_rawset(L, lua_upvalueindex(2));
    return 0;
}

static int send_host(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    GameContext *c = game->play->context;
    GameDataBuffer scratch;
    Messages *batch;
    if (c && c->view && !c->view->station)
        batch = &c->update->reply;
    else if (game->role == GAME_CLIENT && game->local && game->local->press)
        batch = &game->play->state.outgoing[0]; // Destination zero is the host.
    else if (game->role == GAME_HOST && game->local && game->local->press &&
             game->local->slot == 0 && (game->play->mask & (1u << CLIENT_MESSAGE))) {
        MessageQueue *queue = &game->play->state.incoming[0];
        if (!messages_push_local(queue, game_messages_event(L, 1, sizeof queue->data, &scratch)))
            return luaL_error(L, "host message buffer full");
        return 0;
    } else
        return luaL_error(
            L, "expected a playable client view or editable local input with a host handler");
    if (!messages_push(batch, game_messages_event(L, 1, MESSAGE_BYTES, &scratch)))
        return luaL_error(L, "host message buffer full");
    return 0;
}

static int send_client(lua_State *L) {
    GamePlay *a = host_play(L);
    int slot = game_play_integer(L, 1, 1, PLAYERS - 1);
    if (!(a->context->members & (1u << slot)))
        return luaL_error(L, "expected a remote lobby member");
    GameDataBuffer scratch;
    if (!messages_push(&a->state.outgoing[slot],
                       game_messages_event(L, 2, MESSAGE_BYTES, &scratch)))
        return luaL_error(L, "client message buffer full");
    return 0;
}

static int broadcast(lua_State *L) {
    GamePlay *a = host_play(L);
    unsigned recipients = a->context->members & ~1u;
    GameDataBuffer scratch;
    if (!messages_broadcast(a->state.outgoing, PLAYERS, recipients,
                            game_messages_event(L, 1, MESSAGE_BYTES, &scratch)))
        return luaL_error(L, "client message buffer full");
    return 0;
}

typedef struct {
    Game *game;
    MessageSpan topic; // The closure also holds the Lua topic string.
    ReplicaEntry *entry;
    bool initialized;
} TopicReader;

static int release_reader(lua_State *L) {
    TopicReader *reader = luaL_checkudata(L, 1, "pixelfall.topic_reader");
    replica_hold(&reader->entry, NULL);
    reader->initialized = false;
    return 0;
}

// Only local readers opt into sharing a decoded table across frames. Holding
// the previous entry prevents address reuse from looking like a cache hit.
static int read_cached_topic(lua_State *L) {
    TopicReader *reader = lua_touserdata(L, lua_upvalueindex(1));
    Game *game = reader->game;
    if (!game->local && !game->draw)
        return luaL_error(L, "expected an input or drawing callback");
    if (lua_gettop(L))
        return luaL_error(L, "topic reader takes no arguments");
    ReplicaEntry *entry = replica_lookup(&game->play->state.replica, reader->topic);
    bool changed = !reader->initialized || reader->entry != entry;
    if (changed) {
        if (entry)
            game_data_decode(L, replica_value(entry));
        else
            lua_pushnil(L);
        lua_replace(L, lua_upvalueindex(3));
        replica_hold(&reader->entry, entry);
        reader->initialized = true;
    }
    lua_pushvalue(L, lua_upvalueindex(3));
    lua_pushboolean(L, changed);
    return 2;
}

static int topic_reader(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (lua_gettop(L) != 1)
        return luaL_error(L, "expected one topic");
    MessageSpan topic = game_messages_topic(L, 1);
    TopicReader *reader = lua_newuserdata(L, sizeof *reader);
    *reader = (TopicReader){.game = game, .topic = topic};
    if (luaL_newmetatable(L, "pixelfall.topic_reader")) {
        lua_pushcfunction(L, release_reader);
        lua_setfield(L, -2, "__gc");
    }
    lua_setmetatable(L, -2);
    lua_pushvalue(L, 1);
    lua_pushnil(L);
    lua_pushcclosure(L, read_cached_topic, 3);
    return 1;
}

static int decode_pending(lua_State *L) {
    game_data_decode(L, replica_value(lua_touserdata(L, 1)));
    return 1;
}

static int read_topic(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    GamePlay *a = game->play;
    bool live = a->context || a->damage_world || a->generating;
    if (!live && !game->local && !game->draw)
        return luaL_error(L, "expected a gameplay, damage, map, input or drawing callback");
    // Validate here so errors point to the indexing expression in the script.
    MessageSpan topic = game_messages_topic(L, 2);
    bool pending = live && a->replicating;
    const Replica *store = pending ? &a->pending_replica : &a->state.replica;
    ReplicaEntry *entry = replica_lookup(store, topic);
    if (!entry) {
        lua_pushnil(L);
        return 1;
    }
    if (!pending) {
        game_data_decode(L, replica_value(entry));
        return 1;
    }

    // Finalizers can run during decoding. Protect the borrowed pending entry
    // from replacement and restore the guard on nested reads and Lua errors.
    lua_pushvalue(L, lua_upvalueindex(2));
    lua_pushlightuserdata(L, entry);
    bool previous = a->decoding;
    a->decoding = true;
    int status = lua_pcall(L, 1, 1, 0);
    a->decoding = previous;
    return status ? lua_error(L) : 1;
}

static int write_topic(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    GamePlay *a = game->play;
    if (game->role != GAME_HOST || (!a->context && !a->damage_world && !a->generating))
        return luaL_error(L, "expected a host gameplay, map or damage callback");
    if (a->decoding)
        return luaL_error(L, "cannot write while decoding a topic");
    MessageSpan topic = game_messages_topic(L, 2);
    MessageSpan value = {0};
    GameDataBuffer scratch;
    if (!lua_isnil(L, 3))
        value = game_data_encode_into(L, 3, REPLICA_BYTES, &scratch);
    const Replica *base = a->replicating ? NULL : &a->state.replica;
    ReplicaChange change = replica_set(&a->pending_replica, base, topic, value);
    if (change == REPLICA_ERROR)
        return luaL_error(L, "public topic store exceeds its 32-bit length or is out of memory");
    if (change == REPLICA_CHANGED)
        a->replicating = true;
    return 0;
}

static void register_topics(lua_State *L, Game *game) {
    // A userdata has no raw fields that could shadow a topic or bypass writes.
    lua_newuserdata(L, 0);
    lua_newtable(L);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    // Bind the protected decoder once so pending reads need no new closure.
    lua_pushlightuserdata(L, game);
    lua_pushcfunction(L, decode_pending);
    lua_pushcclosure(L, read_topic, 2);
    lua_setfield(L, -2, "__index");
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, write_topic, 1);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "topic");
}

static int material(lua_State *L) {
    GamePlay *a = queue(L);
    Command cmd = {.kind = MATERIAL, .material = game_material_id(L, 1)};
    cmd.x = game_play_integer(L, 2, INT32_MIN, INT32_MAX);
    cmd.y = game_play_integer(L, 3, INT32_MIN, INT32_MAX);
    if (!lua_isnoneornil(L, 4))
        cmd.radius = game_play_integer(L, 4, 0, INT32_MAX);
    a->commands[a->count++] = cmd;
    return 0;
}

static int cut(lua_State *L) {
    GamePlay *a = queue(L);
    Command cmd = {.kind = CARVE};
    cmd.x = game_play_integer(L, 1, INT32_MIN, INT32_MAX);
    cmd.y = game_play_integer(L, 2, INT32_MIN, INT32_MAX);
    cmd.radius = game_play_integer(L, 3, 0, INT32_MAX);
    a->commands[a->count++] = cmd;
    return 0;
}

static int cut_into_prop(lua_State *L) {
    static const char *const fields[] = {"mask", "filter", "fallback", "delete", "shards", NULL};
    GamePlay *a = queue(L);
    GameGridBounds b = game_helpers_grid_bounds(L, 1);
    Command cmd = {.kind = CUT_INTO_PROP, .cut.area = {b.x, b.y, b.width, b.height}};
    if (!lua_isnoneornil(L, 5)) {
        game_validate_fields(L, 5, fields);
        const Materials *m = game_materials(L);
        lua_getfield(L, 5, "filter");
        cmd.cut.filtered = !lua_isnil(L, -1);
        if (cmd.cut.filtered)
            cmd.cut.filter = game_material_selector(L, m, 5, "filter");
        lua_pop(L, 1);
        game_assets_cut_options(L, 5, &cmd.cut.shards, &cmd.cut.fallback);
        lua_getfield(L, 5, "delete");
        if (!lua_isnil(L, -1)) {
            const char *mode = game_helpers_string(L, -1);
            if (!mode || (strcmp(mode, "solids") && strcmp(mode, "others") && strcmp(mode, "all")))
                return luaL_error(L, "expected delete='solids', 'others' or 'all'");
            cmd.cut.delete_solids = strcmp(mode, "others") != 0;
            cmd.cut.delete_others = strcmp(mode, "solids") != 0;
            if (cmd.cut.delete_solids && cmd.cut.fallback)
                return luaL_error(L, "cannot both replace and delete unsupported solids");
        }
        lua_pop(L, 1);
        lua_getfield(L, 5, "mask");
        if (!lua_isnil(L, -1)) {
            luaL_checktype(L, -1, LUA_TSTRING);
            cmd.cut.mask = (const uint8_t *)lua_tolstring(L, -1, &cmd.cut.mask_size);
            if (cmd.cut.mask_size != (size_t)b.width * b.height)
                return luaL_error(L, "expected one mask byte per cell");
            cmd.mask_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        }
    }
    a->commands[a->count++] = cmd;
    return 0;
}

static float component(lua_State *L, int i) {
    luaL_checktype(L, i, LUA_TNUMBER);
    double f = lua_tonumber(L, i);
    luaL_argcheck(L, f >= -FLT_MAX && f <= FLT_MAX, i, "force out of range");
    return (float)f;
}

static void prop_target(lua_State *L, const GamePlay *a, Command *cmd) {
    GamePiece *p = luaL_testudata(L, 1, GAME_PIECE);
    if (p && lua_objlen(L, 1) == sizeof *p) {
        if (p->tick != a->context->frame->tick)
            luaL_error(L, "expired prop reference");
        cmd->grid = p->grid;
        cmd->piece = p->id;
    } else if (!game_helpers_read_seed(L, 1, &cmd->instance) || !cmd->instance)
        luaL_error(L, "expected a prop reference or instance");
}

static int damage(lua_State *L) {
    static const char *const fields[] = {"kind", "amount", "x", "y", "source", NULL};
    GamePlay *a = queue(L);
    Command cmd = {.kind = DAMAGE};
    DamageEvent *event = &cmd.damage;
    *event = (DamageEvent){.kind = DAMAGE_MANUAL,
                           .tick = a->context->frame->tick,
                           .amount = 1,
                           .slot = -1,
                           .source_slot = -1};
    if (lua_type(L, 1) == LUA_TNUMBER)
        event->slot = game_play_integer(L, 1, 0, PLAYERS - 1);
    else
        prop_target(L, a, &cmd);
    game_validate_fields(L, 2, fields);
    lua_getfield(L, 2, "kind");
    luaL_checktype(L, -1, LUA_TSTRING);
    size_t size;
    const char *name = lua_tolstring(L, -1, &size);
    if (!size || strlen(name) != size)
        return luaL_error(L, "expected a nonempty damage kind without NUL");
    lua_getfield(L, 2, "amount");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TNUMBER);
        event->amount = lua_tonumber(L, -1);
        if (!isfinite(event->amount) || event->amount < 0)
            return luaL_error(L, "expected finite nonnegative damage");
    }
    lua_getfield(L, 2, "source");
    if (lua_type(L, -1) == LUA_TNUMBER)
        event->source_slot = game_play_integer(L, -1, 0, PLAYERS - 1);
    else if (!lua_isnil(L, -1) &&
             (!game_helpers_read_seed(L, -1, &event->source_instance) || !event->source_instance))
        return luaL_error(L, "expected a source slot or prop instance");
    lua_getfield(L, 2, "x");
    lua_getfield(L, 2, "y");
    if (!lua_isnil(L, -2) || !lua_isnil(L, -1)) {
        cmd.positioned = true;
        cmd.x = game_play_integer(L, -2, INT32_MIN, INT32_MAX);
        cmd.y = game_play_integer(L, -1, INT32_MIN, INT32_MAX);
    }
    // Departing characters can still be present in the pre-step grid.
    if (event->slot < 0 || (a->context->members & (1u << event->slot))) {
        cmd.name = game_helpers_copy(L, name);
        a->commands[a->count++] = cmd;
    }
    return 0;
}

static int particle(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    World *w = game->play->damage_world;
    if (!w)
        return luaL_error(L, "expected a damage handler");
    uint8_t material = game_material_id(L, 1);
    if (!material_powder(w->mat, material) && !material_liquid(w->mat, material))
        return luaL_error(L, "expected powder or liquid");
    int64_t x = (int64_t)game_play_integer(L, 2, INT32_MIN, INT32_MAX) - w->origin.x;
    int64_t y = (int64_t)game_play_integer(L, 3, INT32_MIN, INT32_MAX) - w->origin.y;
    int vx = game_play_integer(L, 4, INT8_MIN, INT8_MAX);
    int vy = game_play_integer(L, 5, INT8_MIN, INT8_MAX);
    lua_pushboolean(L, (uint64_t)x < ROOM_W && (uint64_t)y < ROOM_H &&
                           rigid_particle(w, material, x, y, vx, vy));
    return 1;
}

static int force(lua_State *L) {
    GamePlay *a = queue(L);
    Command cmd = {.kind = FORCE};
    prop_target(L, a, &cmd);
    cmd.fx = component(L, 2);
    cmd.fy = component(L, 3);
    a->commands[a->count++] = cmd;
    return 0;
}

static int select_work(lua_State *L) {
    uint64_t round = host_play(L)->context->tick;
    luaL_checktype(L, 1, LUA_TTABLE);
    uint64_t limit = game_helpers_count(L, 2, 0);
    if (!lua_isnoneornil(L, 3) && !game_helpers_read_seed(L, 3, &round))
        return luaL_argerror(L, 3, "expected an unsigned round number or decimal string");

    // Check the entire array, including keys beyond a hole. Only the ID bits
    // affect selection, so Lua table traversal order cannot affect the result.
    WorkSet ready = 0;
    int count = 0, last = 0;
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        int index = game_play_integer(L, -2, 1, INT32_MAX);
        if (index > last)
            last = index;
        ++count;
        work_add(&ready, game_play_integer(L, -1, 0, 63));
        lua_pop(L, 1);
    }
    luaL_argcheck(L, count == last, 1, "expected a dense array of job IDs");

    WorkSet jobs = work_slice(ready, round, limit);
    lua_createtable(L, work_count(jobs), 0);
    int index = 0;
    while (jobs) {
        lua_pushinteger(L, work_pop(&jobs));
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

static int schedule(lua_State *L, bool repeat) {
    GamePlay *a = host_play(L);
    uint64_t delay = game_helpers_count(L, 1, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (a->context->tick > UINT64_MAX - delay)
        return luaL_error(L, "timer deadline overflow");
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    uint64_t id = timers_add(&a->state.timers, a->context->tick + delay, repeat ? delay : 0, ref);
    if (!id) {
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        return luaL_error(L, "cannot allocate timer");
    }
    lua_pushnumber(L, id);
    return 1;
}

static int after(lua_State *L) {
    return schedule(L, false);
}

static int every(lua_State *L) {
    return schedule(L, true);
}

static int cancel(lua_State *L) {
    GamePlay *a = host_play(L);
    uint64_t id;
    luaL_checktype(L, 1, LUA_TNUMBER);
    if (!game_helpers_read_seed(L, 1, &id) || !id)
        return luaL_error(L, "expected a timer ID");
    int ref = timers_cancel(&a->state.timers, id);
    if (ref)
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
    lua_pushboolean(L, ref != 0);
    return 1;
}

static void run_timers(lua_State *L, GamePlay *a) {
    uint64_t id;
    bool final;
    int ref;
    int tick = 0;
    while ((ref = timers_pop(&a->state.timers, &id, &final))) {
        if (!tick) {
            game_helpers_push_seed(L, a->context->tick);
            tick = lua_gettop(L);
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        if (final)
            luaL_unref(L, LUA_REGISTRYINDEX, ref);
        lua_pushnumber(L, id);
        lua_pushvalue(L, tick);
        lua_call(L, 2, 0);
    }
    if (tick)
        lua_pop(L, 1);
}

static int deliver(lua_State *L) {
    GamePlay *a = lua_touserdata(L, 1);
    GameContext *c = a->context;
    if (!c) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, a->refs[STOP]);
        lua_call(L, 0, 0);
        return 0;
    }
    bool starting = !a->started;
    if (starting && a->refs[START] != LUA_REFNIL) {
        if (c->session)
            c->tick = 0;
        lua_rawgeti(L, LUA_REGISTRYINDEX, a->refs[START]);
        lua_call(L, 0, 0);
        if (c->session)
            c->tick = c->frame->tick;
    }
    a->started = true;
    unsigned changed = c->members ^ a->state.members;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(changed & (1u << i)))
            continue;
        int ref = a->refs[c->members & (1u << i) ? JOIN : LEAVE];
        if (ref != LUA_REFNIL) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            lua_pushinteger(L, i);
            lua_call(L, 1, 0);
        }
    }
    if (c->view) {
        game_messages_deliver(L, a->refs[HOST_MESSAGE], a->handlers, -1, c->update->events);
        if (a->refs[VIEW] != LUA_REFNIL) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, a->refs[VIEW]);
            game_helpers_push_seed(L, c->tick);
            lua_call(L, 1, 0);
        }
        return 0;
    }
    for (int slot = 0; slot < PLAYERS; ++slot) {
        const MessageQueue *requests = &a->state.incoming[slot];
        game_messages_deliver(L, a->refs[CLIENT_MESSAGE], a->handlers, slot,
                              (MessageSpan){requests->data, requests->size});
    }
    if (a->refs[PROP_EVENT] != LUA_REFNIL)
        for (size_t i = 0; i < a->state.events.count; ++i) {
            RigidEvent e = a->state.events.items[i];
            lua_rawgeti(L, LUA_REGISTRYINDEX, a->refs[PROP_EVENT]);
            game_helpers_push_seed(L, e.instance);
            lua_pushstring(L, e.exploded ? "exploded" : "fractured");
            lua_pushinteger(L, e.fragments);
            lua_call(L, 3, 0);
        }
    // Start can schedule a timer for tick one. Later callbacks can only
    // schedule in the future, including during cancellation and rescheduling.
    if (starting && a->state.timers.count)
        timers_prepare(&a->state.timers, c->tick);
    run_timers(L, a);
    if (a->refs[TICK] != LUA_REFNIL) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, a->refs[TICK]);
        game_helpers_push_seed(L, a->context->tick);
        lua_call(L, 1, 0);
    }
    return 0;
}

// Drop the cached value even after a Lua error. The next read must check
// callback access again and may see a different checkpoint.
static void clear_cached_state(lua_State *L, GamePlay *a) {
    bool cached = a->state_access == STATE_CACHED;
    a->state_access = STATE_UNREAD;
    if (!cached)
        return;
    lua_rawgeti(L, LUA_REGISTRYINDEX, a->settings);
    lua_rawgeti(L, LUA_REGISTRYINDEX, a->state_key);
    lua_pushnil(L);
    lua_rawset(L, -3);
    lua_pop(L, 1);
}

static bool invoke(Game *game, GameContext *context) {
    GamePlay *a = game->play;
    a->context = context;
    if (context && console_pending(game))
        console_run(game);
    bool ok = lua_cpcall(game->lua, deliver, a) == 0;
    clear_cached_state(game->lua, a);
    a->context = NULL;
    if (!ok) {
        const char *error = lua_tostring(game->lua, -1);
        log_write(LOG_ERROR, "game script: %s", error ? error : "callback error");
        lua_pop(game->lua, 1);
        clear(a, game->lua);
    }
    return ok;
}

static bool apply_command(const Command *cmd, Session *s, World *const worlds[], int count,
                          RigidStore *cold) {
    if (cmd->kind == LOAD_CHUNK) {
        Origin origin = {cmd->x, cmd->y};
        return map_request_chunk(worlds, count, origin) ||
               (s->frontier && frontier_request_chunk(s, origin));
    }
    if (cmd->kind == REMOVE && cold)
        rigid_destroy_frozen(cold, cmd->instance);
    for (int i = 0; i < count; ++i) {
        World *w = worlds[i];
        if (cmd->kind == REMOVE) {
            if (!rigid_destroy_prop(w, cmd->instance))
                return false;
            continue;
        }
        if (cmd->kind == FORCE) {
            if (cmd->instance || cmd->grid == (unsigned)i)
                rigid_force(w, cmd->instance, cmd->piece, cmd->fx, cmd->fy);
            continue;
        }
        int64_t x = (int64_t)cmd->x - w->origin.x, y = (int64_t)cmd->y - w->origin.y;
        if (cmd->kind == DAMAGE) {
            if ((cmd->piece && cmd->grid != (unsigned)i) ||
                (cmd->positioned && ((uint64_t)x >= ROOM_W || (uint64_t)y >= ROOM_H)))
                continue;
            DamageEvent event = cmd->damage;
            event.name = cmd->name;
            event.piece = cmd->piece;
            event.instance = cmd->instance;
            if (cmd->positioned) {
                event.x = x;
                event.y = y;
            }
            if (!rigid_damage(w, event, cmd->positioned))
                return false;
        } else if (cmd->kind == CUT_INTO_PROP) {
            if (!rigid_cut_into_prop(w, &cmd->cut))
                return false;
        } else if (cmd->kind == MATERIAL || cmd->kind == CARVE) {
            // A disk can overlap more than one grid. Each writes only its owned cells.
            sim_material(w, x, y, cmd->radius, cmd->material, cmd->kind == CARVE);
        } else if (x >= 0 && x < ROOM_W && y >= 0 && y < ROOM_H &&
                   !sim_marked(&w->excluded, sim_tile(x, y)))
            return rigid_spawn_prop(w, &cmd->def, x, y, cmd->instance);
    }
    return true;
}

static void commit_state(void *context) {
    Game *game = context;
    GamePlay *a = game->play;
    if (a->replicating) {
        replica_close(&a->state.replica);
        a->state.replica = a->pending_replica;
        a->pending_replica = (Replica){0};
    }
    if (a->writing) {
        // Keep the previous buffer for the next tick's first write.
        uint8_t *old = a->state.bytes;
        size_t size = a->state.size;
        a->state.bytes = a->pending;
        a->state.size = a->pending_size;
        a->pending = old;
        a->pending_size = size;
    }
    a->writing = a->replicating = a->in_tick = false;
}

void game_play_generating(Game *game, bool active, bool ok) {
    GamePlay *a = game->play;
    a->generating = active;
    if (active)
        return;
    clear_cached_state(game->lua, a);
    // During play the session commits all state together after the last grid.
    // Startup and standalone generators have no surrounding tick.
    if (a->in_tick)
        return;
    if (ok)
        commit_state(game);
    else {
        a->writing = a->replicating = false;
        replica_close(&a->pending_replica);
    }
}

static bool damage_event(void *context, World *w, const DamageEvent *event, bool *carve) {
    Game *game = context;
    GamePlay *a = game->play;
    a->damage_world = w;
    bool ok = game_damage_emit(a->rules, game->lua, w, event, carve);
    clear_cached_state(game->lua, a);
    a->damage_world = NULL;
    return ok;
}

// A console command can borrow a gameplay context in a room without callbacks.
// Private state stays in GamePlay between commands. Keep the session attached
// for staged edits, scheduled callbacks and state visible to the world or peers.
static bool needs_session(const GamePlay *a) {
    const ScriptState *state = &a->state;
    if (a->count || a->writing || a->replicating || state->timers.count || state->replica.count ||
        state->zones.count || state->pending_zones.items)
        return true;
    for (int i = 1; i < PLAYERS; ++i)
        if (state->incoming[i].size || state->outgoing[i].size)
            return true;
    return false;
}

static bool dispatch(void *context, Session *s, World *const worlds[], int count, RigidStore *cold,
                     Frame *frame, CharacterEdit edits[PLAYERS]) {
    Game *game = context;
    GamePlay *a = game->play;
    // A newly connected peer can share a slot with this tick's departure.
    // Keep DESPAWN immutable and report the new member on the following tick.
    unsigned members = s->members;
    for (int i = 0; i < PLAYERS; ++i)
        if (frame->slots[i].op == DESPAWN)
            members &= ~(1u << i);
    GameContext c = {.session = s,
                     .worlds = worlds,
                     .count = count,
                     .cold = cold,
                     .frame = frame,
                     .characters = edits,
                     .members = members,
                     .tick = frame->tick};
    session_clear_output(&a->state);
    a->writing = a->replicating = false;
    bool messages = false;
    if (a->mask & (1u << CLIENT_MESSAGE))
        for (int i = 0; i < PLAYERS; ++i)
            messages |= a->state.incoming[i].size != 0;
    // A restored checkpoint has already run startup.
    a->started |= frame->tick > 1;
    Timers *timers = &a->state.timers;
    bool ready = a->started && timers->count && timers_prepare(timers, frame->tick);
    bool props = a->state.events.count && a->refs[PROP_EVENT] != LUA_REFNIL;
    bool run = !a->started || ready || messages || props || a->refs[TICK] != LUA_REFNIL ||
               members != a->state.members;
    if ((run || console_pending(game)) && !invoke(game, &c)) {
        session_clear_output(&a->state);
        return false;
    }
    a->state.members = members;
    // The console can install a Lua layer after the startup mask was frozen.
    // Its future writes need the same tick commit and replication as gameplay.
    if (!a->mask && !game_map_scripted(game) && !needs_session(a)) {
        for (int j = 0; j < count; ++j) {
            rigid_bind_events(worlds[j], NULL);
            worlds[j]->damage = (DamageSink){0};
        }
        s->script = NULL;
        s->script_commit = NULL;
        s->script_context = NULL;
        s->script_state = NULL;
        return true;
    }
    bool ok = true;
    a->in_tick = true;
    a->state.events.count = 0;
    a->state.damage = (DamageSink){.context = game, .emit = damage_event};
    game_damage_sources(a->rules, &a->state.damage);
    for (int j = 0; j < count; ++j) {
        sim_begin_edits(worlds[j]);
        rigid_bind_events(worlds[j], &a->state.events);
        worlds[j]->damage = a->state.damage;
    }
    for (unsigned i = 0; ok && i < a->count; ++i)
        ok = apply_command(&a->commands[i], s, worlds, count, cold);
    clear(a, game->lua);
    if (!ok)
        session_clear_output(&a->state);
    return ok;
}

void game_play_attach(Game *game, Session *s) {
    GamePlay *a = game->play;
    if (game->role == GAME_HOST && game->frozen && (a->mask || console_pending(game))) {
        s->script = dispatch;
        s->script_commit = commit_state;
        s->script_context = game;
        s->script_state = &a->state;
    }
}

const Replica *game_play_replica(const Game *game) {
    return game->play ? &game->play->state.replica : NULL;
}

bool game_play_pending(const Game *game) {
    return console_pending(game) ||
           (game->play && (game->role == GAME_HOST ? game->play->state.incoming[0].count
                                                   : game->play->state.outgoing[0].count));
}

void game_play_discard_requests(Game *game) {
    ScriptState *state = &game->play->state;
    if (game->role == GAME_HOST)
        state->incoming[0].size = state->incoming[0].count = 0;
    else
        state->outgoing[0].size = state->outgoing[0].count = 0;
}

bool game_play_observes_view(const Game *game, unsigned members) {
    const GamePlay *a = game->play;
    if (console_pending(game))
        return true;
    if (!a)
        return false;
    unsigned changed = members ^ a->state.members;
    return (a->mask & (1u << VIEW)) || ((changed & members) && (a->mask & (1u << JOIN))) ||
           ((changed & a->state.members) && (a->mask & (1u << LEAVE)));
}

bool game_play_view(Game *game, const StreamView *view, int slot, unsigned members,
                    GameUpdate *update) {
    update->reply.size = update->reply.count = 0;
    GamePlay *a = game->play;
    if (!a) {
        if (update->replica)
            replica_close(update->replica);
        return true;
    }
    if (update->replica) {
        replica_close(&a->state.replica);
        a->state.replica = *update->replica;
        *update->replica = (Replica){0};
        update->replica = NULL;
    }
    // Input can run many times between views. Start the acknowledgment with
    // those events even if the client has no gameplay callbacks. View handlers
    // append to the same bounded batch in call order.
    Messages *pending = &a->state.outgoing[0];
    if (pending->count) {
        memcpy(update->reply.data, pending->data, pending->size);
        update->reply.size = pending->size;
        update->reply.count = pending->count;
        pending->size = pending->count = 0;
    }
    if (!a->mask && !console_pending(game))
        return true;
    GameContext c = {.update = update,
                     .view = view,
                     .slot = slot,
                     .members = members,
                     .tick = view->state.frame.tick};
    if (!invoke(game, &c))
        return false;
    a->state.members = members;
    return true;
}

bool game_play_stop(Game *game) {
    GamePlay *a = game->play;
    if (!a || !a->started || a->stopped)
        return true;
    a->stopped = true;
    return a->refs[STOP] == LUA_REFNIL || invoke(game, NULL);
}

void game_play_register(lua_State *L, Game *game) {
    static const luaL_Reg handlers[] = {
        {"__index", read_handler}, {"__newindex", write_handler}, {NULL, NULL}};
    static const luaL_Reg messages[] = {{"send_host", send_host},
                                        {"send_client", send_client},
                                        {"broadcast", broadcast},
                                        {"topic_reader", topic_reader},
                                        {NULL, NULL}};
    static const luaL_Reg timers[] = {{"work_slice", select_work},
                                      {"after", after},
                                      {"every", every},
                                      {"cancel", cancel},
                                      {NULL, NULL}};
    game->play = calloc(1, sizeof(GamePlay));
    if (!game->play)
        luaL_error(L, "cannot allocate gameplay state");
    game->play->handlers = LUA_REFNIL;
    lua_pushvalue(L, -1);
    game->play->settings = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushliteral(L, "state");
    game->play->state_key = luaL_ref(L, LUA_REGISTRYINDEX);

    lua_newtable(L);
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, messages, 1);
    lua_newtable(L);
    game_helpers_indexed_value(L, game, "on_message", handlers);
    register_topics(L, game);
    game_play_lobby(L, game);
    game_register_namespace(L, game, "net");

    lua_newtable(L);
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, timers, 1);
    game_register_namespace(L, game, "timer");
}

void game_play_world(lua_State *L, Game *game) {
    static const luaL_Reg functions[] = {{"spawn", spawn},
                                         {"destroy", destroy},
                                         {"spawn_material", material},
                                         {"cut", cut},
                                         {"cut_into_prop", cut_into_prop},
                                         {"apply_force", force},
                                         {"damage", damage},
                                         {"particle", particle},
                                         {NULL, NULL}};
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, functions, 1);
    game->play->rules = game_damage_register(L, game);
    game_play_queries(L, game);
}

void game_play_close(Game *game) {
    if (!game->play)
        return;
    clear(game->play, NULL);
    free(game->play->pending);
    free(game->play->state.bytes);
    free(game->play->state.pending_zones.items);
    free(game->play->state.zones.items);
    timers_close(&game->play->state.timers);
    replica_close(&game->play->state.replica);
    replica_close(&game->play->pending_replica);
    free(game->play);
}
