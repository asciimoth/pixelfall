#include "game_local.h"
#include "game_helpers.h"
#include "game_input.h"
#include "game_play.h"
#include "log.h"

#include <lauxlib.h>
#include <math.h>
#include <string.h>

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

void game_local_geometry(lua_State *L, const Game *game, Viewport size, double x, double y,
                         Origin origin, const Camera *camera) {
    game_local_number(L, "width", size.width);
    game_local_number(L, "height", size.height);
    game_local_number(L, "top", game->top);
    game_local_number(L, "bottom", game->bottom);
    game_local_number(L, "x", x);
    game_local_number(L, "y", y);
    if (!camera)
        return;
    double left = (double)origin.x + camera->left;
    double top = (double)origin.y + camera->top;
    game_local_number(L, "left", left);
    game_local_number(L, "world_top", top);
    game_local_number(L, "world_x", left + floor(x));
    game_local_number(L, "world_y", top + floor(y) - game->top);
    game_local_flag(L, "in_view",
                    x >= 0 && x < size.width && y >= game->top && y < game->top + size.height);
    game_local_number(L, "origin_x", origin.x);
    game_local_number(L, "origin_y", origin.y);
    game_local_number(L, "grid_width", ROOM_W);
    game_local_number(L, "grid_height", ROOM_H);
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

typedef enum { CAMERA_UNKNOWN, CAMERA_X, CAMERA_Y, CAMERA_FOLLOW } CameraField;

static CameraField camera_field(lua_State *L) {
    size_t length;
    const char *key = lua_tolstring(L, 2, &length);
    if (key && length == 1) {
        if (*key == 'x')
            return CAMERA_X;
        if (*key == 'y')
            return CAMERA_Y;
    }
    if (key && length == 6 && !memcmp(key, "follow", 6))
        return CAMERA_FOLLOW;
    return CAMERA_UNKNOWN;
}

static int read_camera(lua_State *L) {
    const Game *game = lua_touserdata(L, lua_upvalueindex(1));
    CameraRequest request = game->camera;
    CameraField field = camera_field(L);
    if (field == CAMERA_FOLLOW && request.mode && request.mode != CAMERA_FREE)
        lua_pushinteger(L, request.mode - 1);
    else if (field == CAMERA_X && request.mode == CAMERA_FREE)
        lua_pushinteger(L, request.center.x);
    else if (field == CAMERA_Y && request.mode == CAMERA_FREE)
        lua_pushinteger(L, request.center.y);
    else
        return 0;
    return 1;
}

static int write_camera(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    CameraField field = camera_field(L);
    if (field == CAMERA_X || field == CAMERA_Y) {
        int value = game_play_integer(L, 3, INT32_MIN, INT32_MAX);
        game->camera.mode = CAMERA_FREE;
        if (field == CAMERA_X)
            game->camera.center.x = value;
        else
            game->camera.center.y = value;
    } else if (field == CAMERA_FOLLOW) {
        int mode = lua_isnil(L, 3) ? 0 : 1 + game_play_integer(L, 3, 0, PLAYERS - 1);
        game->camera = (CameraRequest){.mode = mode};
    } else
        return luaL_error(L, "expected camera field x, y or follow");
    return 0;
}

void game_local_register(lua_State *L, Game *game) {
    static const luaL_Reg camera[] = {
        {"__index", read_camera}, {"__newindex", write_camera}, {NULL, NULL}};
    game_helpers_indexed(L, game, "camera", camera);
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, press, 1);
    lua_setfield(L, -2, "press");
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

static int characters(lua_State *L) {
    Game *game = lua_touserdata(L, 1);
    lua_getglobal(L, "window");
    lua_getfield(L, -1, "on_characters");
    lua_pushinteger(L, game->viewer_slot);
    lua_createtable(L, PLAYERS, 0);
    for (int i = 0; i < PLAYERS; ++i) {
        lua_pushboolean(L, game->spawned & (1u << i));
        lua_rawseti(L, -2, i + 1);
    }
    lua_call(L, 2, 0);
    return 0;
}

bool game_local_characters(Game *game, int slot, unsigned spawned) {
    if (!game->watch_characters || (game->viewer_slot == slot && game->spawned == spawned))
        return true;
    game->viewer_slot = slot;
    game->spawned = spawned;
    GameLocal local = {.game = game, .slot = slot};
    game->local = &local;
    bool ok = game_local_call(game, characters, game);
    game->local = NULL;
    return ok;
}

static int deliver(lua_State *L) {
    Delivery *d = lua_touserdata(L, 1);
    GameLocal *local = d->local;
    const GameEvent *e = d->event;
    lua_getglobal(L, "window");
    if (e && local->game->watch_motion && !strcmp(e->kind, "motion")) {
        lua_getfield(L, -1, "on_motion");
        lua_pushnumber(L, e->x);
        lua_pushnumber(L, e->y);
        lua_pushnumber(L, e->dx);
        lua_pushnumber(L, e->dy);
        lua_call(L, 4, 0);
        return 0;
    }
    lua_getfield(L, -1, e ? "on_event" : "on_sample");
    if (lua_isnil(L, -1))
        return 0;
    // The 28 shared fields plus one event payload fit in a 32-slot LuaJIT table.
    lua_createtable(L, 0, e ? 32 : 9);
    game_local_number(L, "slot", local->slot);
    game_local_number(L, "pending", local->pending);
    game_local_flag(L, "editable", local->press != NULL);
    game_local_flag(L, "flying", local->flying);
    if (e) {
        game_local_string(L, "kind", e->kind);
        game_local_number(L, "time_ms", e->time_ms);
        game_local_flag(L, "focused", e->focused);
        game_local_flag(L, "caps_lock", e->caps_lock);
        game_local_flag(L, "num_lock", e->num_lock);
        if (!strcmp(e->kind, "motion") || !strcmp(e->kind, "wheel")) {
            game_local_number(L, "dx", e->dx);
            game_local_number(L, "dy", e->dy);
        } else if (!strcmp(e->kind, "button_down") || !strcmp(e->kind, "button_up")) {
            game_local_number(L, "button", e->button);
            game_local_number(L, "clicks", e->clicks);
        } else if (!strcmp(e->kind, "key_down") || !strcmp(e->kind, "key_up")) {
            game_local_string(L, "key", e->key);
            game_local_string(L, "symbol", e->symbol);
            game_local_number(L, "code", e->code);
            game_local_flag(L, "repeated", e->repeated);
        } else if (!strcmp(e->kind, "text")) {
            game_local_string(L, "text", e->text);
        } else if (!strcmp(e->kind, "text_editing")) {
            game_local_string(L, "text", e->text);
            game_local_number(L, "start", e->start);
            game_local_number(L, "length", e->length);
        } else if (!strcmp(e->kind, "text_candidates")) {
            lua_createtable(L, e->candidate_count, 0);
            for (int i = 0; i < e->candidate_count; ++i) {
                lua_pushstring(L, e->candidates[i]);
                lua_rawseti(L, -2, i + 1);
            }
            lua_setfield(L, -2, "candidates");
            game_local_number(L, "selected", (double)e->selected + 1);
            game_local_flag(L, "horizontal", e->horizontal);
        }
        game_local_flag(L, "shift", e->shift);
        game_local_flag(L, "ctrl", e->ctrl);
        game_local_flag(L, "alt", e->alt);
        game_local_flag(L, "gui", e->gui);
        game_local_geometry(L, local->game, e->size, e->x, e->y, e->origin, &e->camera);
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
                return luaL_error(L, "use window.press for discrete actions");
            *d->held = in;
        }
    }
    return 0;
}

static bool dispatch(Delivery *d) {
    Game *game = d->local->game;
    game->local = d->local;
    game->window_callback = d->event != NULL || d->window;
    bool ok = game_local_call(game, deliver, d);
    game->window_callback = false;
    game->local = NULL;
    return ok;
}

bool game_local_event(GameLocal *local, const GameEvent *event, bool *quit) {
    return dispatch(&(Delivery){.local = local, .event = event, .quit = quit});
}

bool game_local_sample(GameLocal *local, uint64_t step, int64_t left, bool demo, bool window,
                       Input *held) {
    if (window && local->game->console_open) {
        // Replace held controls immediately, including the network prediction.
        *held = (Input){.radius = 1, .controls = HIDE_CURSOR};
        return true;
    }
    *held = (Input){0};
    return dispatch(&(Delivery){
        .local = local, .step = step, .left = left, .demo = demo, .window = window, .held = held});
}
