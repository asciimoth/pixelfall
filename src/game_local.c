#include "game_local.h"
#include "game_input.h"
#include "game_play.h"
#include "log.h"

#include <lauxlib.h>

void game_local_number(lua_State *L, const char *key, double value) {
    lua_pushnumber(L, value);
    lua_setfield(L, -2, key);
}

void game_local_flag(lua_State *L, const char *key, bool value) {
    lua_pushboolean(L, value);
    lua_setfield(L, -2, key);
}

void game_local_string(lua_State *L, const char *key, const char *value) {
    lua_pushstring(L, value);
    lua_setfield(L, -2, key);
}

static int press(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    GameLocal *local = game->local;
    if (!local || !local->press)
        return luaL_error(L, "local controls unavailable");
    Input in = game_input_read(L, 1, game, local->manifest, true);
    if (!local->press(local->queue, in))
        return luaL_error(L, "local action queue full");
    ++local->pending;
    return 0;
}

static int margins(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (game->frozen)
        return luaL_error(L, "window margins are frozen");
    int top = game_play_integer(L, 1, 0, VIEW_H);
    int bottom = game_play_integer(L, 2, 0, VIEW_H);
    game->top = top;
    game->bottom = bottom;
    return 0;
}

void game_local_register(lua_State *L, Game *game) {
    static const luaL_Reg functions[] = {{"press", press}, {"margins", margins}, {NULL, NULL}};
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, functions, 1);
}

bool game_local_call(Game *game, lua_CFunction call, void *context) {
    if (!lua_cpcall(game->lua, call, context))
        return true;
    const char *error = lua_tostring(game->lua, -1);
    log_write(LOG_ERROR, "local script: %s", error ? error : "callback error");
    lua_pop(game->lua, 1);
    return false;
}

typedef struct {
    GameLocal *local;
    const GameEvent *event;
    bool *quit;
    bool demo, window;
    uint64_t step;
    int64_t left;
    Input *held;
} Delivery;

static int deliver(lua_State *L) {
    Delivery *d = lua_touserdata(L, 1);
    GameLocal *local = d->local;
    const GameEvent *e = d->event;
    lua_getglobal(L, "game");
    lua_getfield(L, -1, e ? "on_event" : "on_sample");
    if (lua_isnil(L, -1))
        return 0;
    lua_createtable(L, 0, e ? 26 : 10);
    game_local_number(L, "slot", local->slot);
    game_local_number(L, "pending", local->pending);
    game_local_flag(L, "editable", local->press != NULL);
    game_local_flag(L, "flying", local->flying);
    if (e) {
        game_local_string(L, "kind", e->kind);
        game_local_string(L, "key", e->key);
        game_local_string(L, "symbol", e->symbol);
        game_local_number(L, "code", e->code);
        game_local_number(L, "button", e->button);
        game_local_number(L, "clicks", e->clicks);
        game_local_flag(L, "repeated", e->repeated);
        game_local_flag(L, "shift", e->shift);
        game_local_flag(L, "ctrl", e->ctrl);
        game_local_flag(L, "alt", e->alt);
        game_local_flag(L, "gui", e->gui);
        game_local_number(L, "dx", e->dx);
        game_local_number(L, "dy", e->dy);
        game_local_number(L, "x", e->x);
        game_local_number(L, "y", e->y);
        game_local_number(L, "width", e->size.width);
        game_local_number(L, "height", e->size.height);
        game_local_number(L, "top", local->game->top);
        game_local_number(L, "bottom", local->game->bottom);
        game_local_number(L, "left", (double)e->origin.x + e->camera.left);
        game_local_number(L, "world_top", (double)e->origin.y + e->camera.top);
        game_local_number(L, "origin_x", e->origin.x);
        game_local_number(L, "origin_y", e->origin.y);
        game_local_number(L, "grid_width", ROOM_W);
        game_local_number(L, "grid_height", ROOM_H);
        lua_call(L, 1, 1);
        if (!lua_isnil(L, -1))
            luaL_checktype(L, -1, LUA_TBOOLEAN);
        *d->quit |= lua_toboolean(L, -1);
    } else {
        game_local_number(L, "step", d->step);
        game_local_number(L, "hz", HZ);
        game_local_number(L, "left", d->left);
        game_local_flag(L, "demo", d->demo);
        game_local_flag(L, "window", d->window);
        lua_call(L, 1, 1);
        if (!lua_isnil(L, -1)) {
            Input in = game_input_read(L, lua_gettop(L), local->game, local->manifest, false);
            if (in.action)
                return luaL_error(L, "use game.press for discrete actions");
            *d->held = in;
        }
    }
    return 0;
}

static bool dispatch(Delivery *d) {
    Game *game = d->local->game;
    game->local = d->local;
    bool ok = game_local_call(game, deliver, d);
    game->local = NULL;
    return ok;
}

bool game_local_event(GameLocal *local, const GameEvent *event, bool *quit) {
    return dispatch(&(Delivery){.local = local, .event = event, .quit = quit});
}

bool game_local_sample(GameLocal *local, uint64_t step, int64_t left, bool demo, bool window,
                       Input *held) {
    *held = (Input){0};
    return dispatch(&(Delivery){
        .local = local, .step = step, .left = left, .demo = demo, .window = window, .held = held});
}
