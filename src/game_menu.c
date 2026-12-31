#include "game_menu.h"
#include "game_data.h"
#include "game_helpers.h"
#include "game_local.h"
#include "game_play.h"
#include "seed.h"

#include <errno.h>
#include <lauxlib.h>
#include <string.h>
#include <sys/stat.h>

static const char *const roles[] = {"absent", "waiting", "player", "spectator"};
static const char *const links[] = {"offline", "host", "connecting", "client"};

static Game *binding(lua_State *L) {
    return lua_touserdata(L, lua_upvalueindex(1));
}

static Lobby *authority(lua_State *L) {
    Lobby *l = binding(L)->lobby;
    if (l->slot)
        luaL_error(L, "expected lobby host");
    return l;
}

static void store(lua_State *L, int index, LobbyValue *value) {
    if (lua_isnoneornil(L, index)) {
        value->size = 0;
        return;
    }
    GameDataBuffer scratch;
    MessageSpan bytes = game_data_encode_into(L, index, LOBBY_VALUE, &scratch);
    value->size = bytes.size;
    memcpy(value->bytes, bytes.data, bytes.size);
    lua_pop(L, 1);
}

static void field(lua_State *L, const char *name, const LobbyValue *value) {
    if (value->size) {
        game_data_decode(L, (MessageSpan){value->bytes, value->size});
        lua_setfield(L, -2, name);
    }
}

static int info(lua_State *L) {
    Game *game = binding(L);
    Lobby *l = game->lobby;
    lua_newtable(L);
    game_local_number(L, "slot", l->slot);
    game_local_number(L, "port", l->port);
    game_local_number(L, "round", l->round);
    game_local_string(L, "link", links[l->link]);
    game_local_string(L, "name", l->name);
    game_local_string(L, "address", l->address);
    game_local_string(L, "mode", l->mode);
    game_local_flag(L, "coop", l->coop);
    game_local_flag(L, "advertise", l->discovery.advertise);
    game_local_string(L, "lobby_name", l->discovery.name);
    lua_createtable(L, (int)l->discovery.count, 0);
    for (size_t i = 0; i < l->discovery.count; ++i) {
        const LanServer *server = &l->discovery.servers[i];
        lua_createtable(L, 0, 3);
        game_local_string(L, "name", server->name);
        game_local_string(L, "address", server->address);
        game_local_number(L, "port", server->port);
        lua_rawseti(L, -2, (int)i + 1);
    }
    lua_setfield(L, -2, "servers");
    game_local_flag(L, "host", l->slot == 0);
    game_local_flag(L, "playing", l->playing);
    game_local_flag(L, "in_menu", game->in_menu);
    game_local_flag(L, "headless", !game->interactive);
    if (l->notice)
        game_local_string(L, "notice", l->notice);
    game_helpers_push_seed(L, l->seed);
    lua_setfield(L, -2, "seed");
    field(L, "options", &l->options);
    field(L, "shared", &l->shared);
    field(L, "saved", &l->saved);
    lua_newtable(L);
    for (int i = 0; i < PLAYERS; ++i) {
        if (!l->roles[i])
            continue;
        lua_pushstring(L, roles[l->roles[i]]);
        lua_rawseti(L, -2, i);
    }
    lua_setfield(L, -2, "roles");
    return 1;
}

static int modes(lua_State *L) {
    Game *game = binding(L);
    const char *list = game_helpers_string(L, 1);
    if (!game->in_menu || game->frozen || !list || !lobby_valid_modes(list))
        return luaL_error(L, "expected mode list during menu setup");
    strcpy(game->lobby->modes[0], list);
    return 0;
}

static int supports(lua_State *L) {
    Lobby *l = authority(L);
    int slot = game_play_integer(L, 1, 0, PLAYERS - 1);
    const char *mode = game_helpers_string(L, 2);
    lua_pushboolean(L, l->roles[slot] && mode && lobby_supports(l->modes[slot], mode));
    return 1;
}

static int seed(lua_State *L) {
    Lobby *l = authority(L);
    if (!binding(L)->in_menu || l->playing)
        return luaL_error(L, "seed requires an idle menu");
    uint64_t value;
    if (!lua_gettop(L)) {
        if (!seed_random(&value))
            return luaL_error(L, "cannot choose a seed");
    } else if (!game_helpers_read_seed(L, 1, &value))
        return luaL_error(L, "expected an unsigned 64-bit seed");
    if (value != l->seed) {
        l->seed = value;
        lobby_changed(l);
    }
    return game_helpers_push_seed(L, value);
}

static int start(lua_State *L) {
    Lobby *l = authority(L);
    const char *mode = lua_isnoneornil(L, 1) ? "default" : game_helpers_string(L, 1);
    if (!binding(L)->in_menu || l->playing || l->command || !mode ||
        !lobby_supports(l->modes[0], mode))
        return luaL_error(L, "expected idle menu and supported mode");
    store(L, 2, &l->options);
    strcpy(l->mode, mode);
    ++l->round;
    l->playing = true;
    for (int i = 0; i < PLAYERS; ++i)
        lobby_assign(l, i, PLAYER);
    return 0;
}

static int assign(lua_State *L) {
    Lobby *l = authority(L);
    int slot = game_play_integer(L, 1, 0, PLAYERS - 1);
    const char *name = game_helpers_string(L, 2);
    for (int role = WAITING; name && role <= SPECTATOR; ++role) {
        if (!strcmp(roles[role], name)) {
            lua_pushboolean(L, lobby_assign(l, slot, role));
            return 1;
        }
    }
    return luaL_error(L, "expected waiting, player or spectator");
}

static int kick(lua_State *L) {
    Lobby *l = authority(L);
    int slot = game_play_integer(L, 1, 1, PLAYERS - 1);
    if (l->roles[slot])
        l->kicks |= 1u << slot;
    return 0;
}

static int command(lua_State *L, LobbyCommand op) {
    Game *g = binding(L);
    Lobby *l = g->lobby;
    bool available = op == LOBBY_LEAVE ? l->link != OFFLINE : l->link == OFFLINE;
    if (!l->coop || !g->in_menu || l->command || lobby_active(l) || !available)
        return luaL_error(L, "network action unavailable");
    if (op != LOBBY_LEAVE) {
        int port = game_play_integer(L, op == CONNECT ? 2 : 1, 1, UINT16_MAX);
        if (op == CONNECT) {
            const char *ip = game_helpers_string(L, 1);
            if (!lobby_valid_address(ip))
                return luaL_error(L, "expected IPv4 address");
            strcpy(l->address, ip);
        }
        l->port = port;
    }
    l->command = op;
    return 0;
}

static int advertise(lua_State *L) {
    Lobby *l = authority(L);
    if (!l->coop)
        return luaL_error(L, "advertising requires coop");
    luaL_checktype(L, 1, LUA_TBOOLEAN);
    bool enabled = lua_toboolean(L, 1);
    if (enabled != l->discovery.advertise) {
        l->discovery.advertise = enabled;
        l->changed = l->redraw = true;
    }
    return 0;
}

static int host(lua_State *L) {
    return command(L, LISTEN);
}
static int join(lua_State *L) {
    return command(L, CONNECT);
}
static int leave(lua_State *L) {
    return command(L, LOBBY_LEAVE);
}

static int save(lua_State *L) {
    store(L, 1, &binding(L)->lobby->saved);
    return 0;
}

static int finish(lua_State *L) {
    Game *g = binding(L);
    if (g->in_menu)
        return luaL_error(L, "expected gameplay");
    if (lua_gettop(L))
        save(L);
    g->lobby->returning = true;
    return 0;
}

static int publish(lua_State *L) {
    Lobby *l = authority(L);
    LobbyValue value;
    store(L, 1, &value);
    if (l->shared.size != value.size || memcmp(l->shared.bytes, value.bytes, value.size)) {
        memcpy(l->shared.bytes, value.bytes, value.size);
        l->shared.size = value.size;
        lobby_changed(l);
    }
    return 0;
}

static int request(lua_State *L) {
    Lobby *l = binding(L)->lobby;
    if (l->link != CONNECTED || lua_isnoneornil(L, 1))
        return luaL_error(L, "expected a connected client and request");
    bool free_slot = !l->request.size;
    if (free_slot)
        store(L, 1, &l->request);
    lua_pushboolean(L, free_slot);
    return 1;
}

void game_menu_register(lua_State *L, Game *game) {
    static const luaL_Reg functions[] = {
        {"info", info},           {"modes", modes},     {"supports", supports}, {"seed", seed},
        {"start", start},         {"assign", assign},   {"kick", kick},         {"host", host},
        {"join", join},           {"leave", leave},     {"save", save},         {"finish", finish},
        {"advertise", advertise}, {"publish", publish}, {"request", request},   {NULL, NULL}};
    lua_newtable(L);
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, functions, 1);
    game_local_number(L, "capacity", PLAYERS);
    lua_setglobal(L, "menu");
    static const unsigned char helpers[] = {
#include "../build/embedded/menu.lua.inc"
    };
    if (luaL_loadbuffer(L, (const char *)helpers, sizeof helpers, "@pixelfall/menu.lua"))
        lua_error(L);
    lua_call(L, 0, 0);
}

void game_menu_load(lua_State *L, Game *game) {
    strcpy(game->name, game->lobby->name);
    game->title = game_helpers_copy(L, game->name);
    game->render_world = false;
    struct stat st;
    if (stat("menu.lua", &st) && errno == ENOENT) {
        lua_getglobal(L, "menu");
        lua_getfield(L, -1, "default");
    } else if (luaL_loadfile(L, "menu.lua"))
        lua_error(L);
    lua_call(L, 0, 0);
}

typedef struct {
    int slot;
    MessageSpan value;
} Delivery;

static int deliver(lua_State *L) {
    Delivery *event = lua_touserdata(L, 1);
    lua_getglobal(L, "menu");
    lua_getfield(L, -1, event->slot < 0 ? "on_change" : "on_request");
    if (lua_isnil(L, -1))
        return 0;
    if (event->slot < 0) {
        lua_getfield(L, -2, "info");
        lua_call(L, 0, 1);
        lua_call(L, 1, 0);
    } else {
        lua_pushinteger(L, event->slot);
        game_data_decode(L, event->value);
        lua_call(L, 2, 0);
    }
    return 0;
}

bool game_menu_notify(Game *game) {
    Lobby *l = game->lobby;
    if (!l || !l->changed)
        return true;
    l->changed = false;
    return game_local_call(game, deliver, &(Delivery){.slot = -1});
}

bool game_menu_request(Game *game, int slot, MessageSpan value) {
    return game_local_call(game, deliver, &(Delivery){slot, value});
}
