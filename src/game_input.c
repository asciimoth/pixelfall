#include "game_input.h"
#include "game_assets.h"
#include "game_play.h"

#include <lauxlib.h>
#include <string.h>

static const char *const fields[] = {"left",       "right", "hide_cursor", "up", "down",
                                     "background", "x",     "y",           "op", "radius",
                                     "tap",        "prop",  "material",    NULL};
static const char *const operations[DESPAWN] = {
    [IDLE] = "idle",
    [IGNITE] = "ignite",
    [ERASE] = "erase",
    [CUT] = "cut",
    [DIG] = "dig",
    [JUMP] = "jump",
    [TOGGLE_FLIGHT] = "toggle_flight",
    [GRAB] = "grab",
    [TOSS] = "toss",
    [DRAG] = "drag",
    [KICK] = "kick",
    [SPRAY] = "spray",
    [PAINT] = "paint",
    [PAINT_END] = "paint_end",
    [RETURN_TO_SPAWN] = "return_to_spawn",
    [SHOOT_ARROW] = "shoot_arrow",
    [SHOOT_FIRE_ARROW] = "shoot_fire_arrow",
};
static const char *const fills[] = {
    [POUR_SAND] = "sand",  [POUR_WATER] = "water", [BUILD_ROCK] = "rock",
    [BUILD_WOOD] = "wood", [POUR_OIL] = "oil",     [POUR_BLOOD] = "blood"};

static int field(lua_State *L, int index, const char *key, int fallback, int min, int max) {
    lua_getfield(L, index, key);
    int result = lua_isnil(L, -1) ? fallback : game_play_integer(L, -1, min, max);
    lua_pop(L, 1);
    return result;
}

static bool boolean(lua_State *L, int index, const char *key, bool fallback) {
    lua_getfield(L, index, key);
    if (!lua_isnil(L, -1))
        luaL_checktype(L, -1, LUA_TBOOLEAN);
    bool result = lua_isnil(L, -1) ? fallback : lua_toboolean(L, -1);
    lua_pop(L, 1);
    return result;
}

static const char *name(lua_State *L, int index, const char *fallback) {
    if (fallback && lua_isnil(L, index))
        return fallback;
    luaL_checktype(L, index, LUA_TSTRING);
    const char *value = lua_tostring(L, index);
    if (strlen(value) != lua_objlen(L, index))
        luaL_error(L, "invalid input name");
    return value;
}

// The top three values are op, prop and material, in that order.
static int operation(lua_State *L) {
    const char *op = name(L, -3, "idle");
    if (!strcmp(op, "place") && lua_isnil(L, -1))
        return game_play_integer(L, -2, PLACEMENT_FIRST, PLACEMENT_LAST);
    if (lua_isnil(L, -2)) {
        if (!strcmp(op, "fill")) {
            const char *material = name(L, -1, NULL);
            for (int i = 0; i <= POUR_BLOOD; ++i)
                if (fills[i] && !strcmp(material, fills[i]))
                    return i;
        } else if (lua_isnil(L, -1)) {
            for (int i = 0; i < DESPAWN; ++i)
                if (operations[i] && !strcmp(op, operations[i]))
                    return i;
        }
    }
    return luaL_error(L, "invalid input operation or arguments");
}

Input game_input_read(lua_State *L, int index, const Game *game, const StreamManifest *manifest,
                      bool press) {
    game_validate_fields(L, index, fields);
    Input in = {.x = field(L, index, "x", 0, INT32_MIN, INT32_MAX),
                .y = field(L, index, "y", 0, INT32_MIN, INT32_MAX),
                .radius = field(L, index, "radius", DEFAULT_RADIUS, 1, MAX_RADIUS)};
    for (unsigned i = 0; i < 6; ++i)
        if (boolean(L, index, fields[i], false))
            in.controls |= 1u << i;
    lua_getfield(L, index, "op");
    lua_getfield(L, index, "prop");
    lua_getfield(L, index, "material");
    in.op = operation(L);
    lua_pop(L, 3);
    if (frame_places_prop(in.op)) {
        if (manifest) {
            if (!stream_placement(manifest, in))
                luaL_error(L, "unavailable placement");
        } else {
            const PropDef *def = prop_placement(game->textures, in.op);
            if (!def || ((in.controls & BACKGROUND_PROP) && !def->allow_background))
                luaL_error(L, "unavailable placement");
        }
    }
    in.action = boolean(L, index, "tap", press || frame_requires_tap(in.op));
    if ((press && !in.action) || !frame_valid_slot(in))
        luaL_error(L, "invalid player input");
    return in;
}

void game_input_push(lua_State *L, Input in, Origin origin, bool include_hidden) {
    lua_createtable(L, 0, 12);
    if (include_hidden || !(in.controls & HIDE_CURSOR)) {
        lua_pushnumber(L, (double)in.x + origin.x);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, (double)in.y + origin.y);
        lua_setfield(L, -2, "y");
    }
    lua_pushinteger(L, in.radius);
    lua_setfield(L, -2, "radius");
    if (frame_places_prop(in.op)) {
        lua_pushinteger(L, in.op);
        lua_setfield(L, -2, "prop");
        lua_pushliteral(L, "place");
    } else if (in.op <= POUR_BLOOD && fills[in.op]) {
        lua_pushstring(L, fills[in.op]);
        lua_setfield(L, -2, "material");
        lua_pushliteral(L, "fill");
    } else {
        if (in.op >= DESPAWN || !operations[in.op])
            luaL_error(L, "invalid operation in player sample");
        lua_pushstring(L, operations[in.op]);
    }
    lua_setfield(L, -2, "op");
    lua_pushboolean(L, in.action != 0);
    lua_setfield(L, -2, "tap");
    for (unsigned i = 0; i < 6; ++i) {
        lua_pushboolean(L, in.controls & (1u << i));
        lua_setfield(L, -2, fields[i]);
    }
}
