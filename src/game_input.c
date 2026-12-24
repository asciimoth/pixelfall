#include "game_input.h"
#include "game_helpers.h"

#include <lauxlib.h>
#include <string.h>

// Names in control bit order, shared by the sample reader and writer.
static const char *const controls[] = {"left", "right", "hide_cursor", "up", "down", "background"};
enum { CONTROL_COUNT = sizeof controls / sizeof controls[0] };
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
    [CUSTOM] = "custom",
    [SHOOT_ARROW] = "shoot_arrow",
    [SHOOT_FIRE_ARROW] = "shoot_fire_arrow",
};
static const char *const fills[] = {
    [POUR_SAND] = "sand",  [POUR_WATER] = "water", [BUILD_ROCK] = "rock",
    [BUILD_WOOD] = "wood", [POUR_OIL] = "oil",     [POUR_BLOOD] = "blood"};

// Scripts can catch validation errors and record the message. Keep the first
// invalid field in byte order, independent of Lua's table traversal order.
// The plain sample keeps the key and string values alive during the scan.
typedef struct {
    const char *key, *format;
    int min, max;
} FieldError;

static void reject(FieldError *error, FieldError field) {
    if (!error->key || strcmp(field.key, error->key) < 0)
        *error = field;
}

static int integer(lua_State *L, const char *key, int min, int max, FieldError *error) {
    if (lua_type(L, -1) == LUA_TNUMBER) {
        double n = lua_tonumber(L, -1);
        if (n >= min && n <= max && (int)n == n)
            return (int)n;
    }
    reject(error, (FieldError){key, "input.%s must be an integer from %d to %d", min, max});
    return 0;
}

static bool boolean(lua_State *L, const char *key, FieldError *error) {
    if (!lua_isboolean(L, -1))
        reject(error, (FieldError){.key = key, .format = "input.%s must be a boolean"});
    return lua_toboolean(L, -1);
}

static const char *name(lua_State *L, const char *key, FieldError *error) {
    const char *value = game_helpers_string(L, -1);
    if (!value || !*value)
        reject(error, (FieldError){.key = key,
                                   .format = "input.%s must be a nonempty string without NUL"});
    return value;
}

static int operation(lua_State *L, const char *op, int prop, const char *material) {
    if (prop && (!op || strcmp(op, "place")))
        return luaL_error(L, "input.prop requires op='place'");
    if (material && (!op || strcmp(op, "fill")))
        return luaL_error(L, "input.material requires op='fill'");
    if (!op)
        return IDLE;
    if (!strcmp(op, "place"))
        return prop ? prop : luaL_error(L, "op='place' requires input.prop");
    if (!strcmp(op, "fill")) {
        if (!material)
            return luaL_error(L, "op='fill' requires input.material");
        for (int i = 0; i <= POUR_BLOOD; ++i)
            if (fills[i] && !strcmp(material, fills[i]))
                return i;
        return luaL_error(L, "invalid fill material '%s'", material);
    }
    for (int i = 0; i < DESPAWN; ++i)
        if (operations[i] && !strcmp(op, operations[i]))
            return i;
    return luaL_error(L, "unknown input operation '%s'", op);
}

static Input read_sample(lua_State *L, int index, bool press) {
    luaL_checktype(L, index, LUA_TTABLE);
    if (lua_getmetatable(L, index))
        luaL_error(L, "expected a plain input table");

    // Most samples set only a few fields. Read each once, then resolve the
    // operation and tap default independently of Lua's key traversal order.
    Input in = {.radius = DEFAULT_RADIUS};
    const char *op = NULL, *material = NULL;
    int prop = 0;
    bool has_tap = false;
    FieldError error = {0};
    lua_pushnil(L);
    while (lua_next(L, index)) {
        const char *key = game_helpers_string(L, -2);
        if (!key)
            luaL_error(L, "expected an input field name without NUL");
        if (!strcmp(key, "x"))
            in.x = integer(L, key, INT32_MIN, INT32_MAX, &error);
        else if (!strcmp(key, "y"))
            in.y = integer(L, key, INT32_MIN, INT32_MAX, &error);
        else if (!strcmp(key, "radius"))
            in.radius = integer(L, key, 1, UINT8_MAX, &error);
        else if (!strcmp(key, "op"))
            op = name(L, key, &error);
        else if (!strcmp(key, "material"))
            material = name(L, key, &error);
        else if (!strcmp(key, "prop"))
            prop = integer(L, key, PLACEMENT_FIRST, PLACEMENT_LAST, &error);
        else if (!strcmp(key, "tap")) {
            has_tap = true;
            in.action = boolean(L, key, &error);
        } else {
            unsigned i = 0;
            while (i < CONTROL_COUNT && strcmp(key, controls[i]))
                ++i;
            if (i == CONTROL_COUNT)
                reject(&error, (FieldError){.key = key, .format = "unknown input field '%s'"});
            else if (boolean(L, key, &error))
                in.controls |= 1u << i;
        }
        lua_pop(L, 1);
    }
    if (error.key)
        luaL_error(L, error.format, error.key, error.min, error.max);
    in.op = operation(L, op, prop, material);
    if (press && (in.op == IDLE || in.op == DRAG))
        luaL_error(L, "use window.on_sample for '%s'", operations[in.op]);
    if (!has_tap)
        in.action = press || frame_requires_tap(in.op);
    if (press && !in.action)
        luaL_error(L, "window.press requires tap=true");
    if (!frame_valid_slot(in)) {
        if ((in.controls & WALK_LEFT) && (in.controls & WALK_RIGHT))
            luaL_error(L, "input.left and input.right conflict");
        if ((in.controls & MOVE_UP) && (in.controls & MOVE_DOWN))
            luaL_error(L, "input.up and input.down conflict");
        if ((in.controls & BACKGROUND_PROP) && !prop)
            luaL_error(L, "input.background requires op='place'");
        luaL_error(L, "input operation '%s' requires tap=%s", op ? op : "idle",
                   in.action ? "false" : "true");
    }
    return in;
}

Input game_input_read(lua_State *L, int index, const Game *game, const StreamManifest *manifest,
                      bool press) {
    Input in = read_sample(L, index, press);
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
    for (unsigned i = 0; i < CONTROL_COUNT; ++i) {
        lua_pushboolean(L, in.controls & (1u << i));
        lua_setfield(L, -2, controls[i]);
    }
}
