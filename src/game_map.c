#include "game_map.h"
#include "game_assets.h"
#include "game_config.h"
#include "game_helpers.h"
#include "game_messages.h"
#include "log.h"
#include "map_worker.h"

#include <errno.h>
#include <limits.h>
#include <lauxlib.h>
#include <lualib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Export names are local to the generator. A copied PropDef borrows only the
// immutable payloads retained by the export. No worker reads a Lua host handle.
typedef struct {
    char *name;
    const Texture *image;
    PropDef prop;
} Asset;

typedef struct {
    size_t count, capacity;
    Asset *items;
} Assets;

typedef struct GameMap {
    MapSource source; // First member, also the context passed into open.
    Assets exports;
    int root; // Borrowed from Game through the last worker shutdown.
    GameConfig config;
    char module[];
} GameMap;

typedef struct {
    lua_State *lua;
    const GameMap *map;
    MapChunk **chunks;
    uint64_t map_seed;
    bool station;
    int width, height, group;
    int callback, on_message;
    Messages *replies;
    MessageSpan requests;
    Assets locals;
} Generator;

static const char *asset_name(lua_State *L, int index) {
    luaL_checktype(L, index, LUA_TSTRING);
    size_t size;
    const char *name = lua_tolstring(L, index, &size);
    if (!size || memchr(name, 0, size))
        luaL_error(L, "invalid map asset name");
    return name;
}

static Asset *append_asset(lua_State *L, Assets *assets, const char *name) {
    if (assets->count == assets->capacity)
        assets->items =
            game_helpers_grow(L, assets->items, &assets->capacity, sizeof *assets->items);
    char *copy = game_helpers_copy(L, name);
    Asset *a = &assets->items[assets->count++];
    *a = (Asset){.name = copy};
    return a;
}

static void free_map(GameMap *map) {
    for (size_t i = 0; i < map->exports.count; ++i) {
        Asset *a = &map->exports.items[i];
        texture_release(a->image);
        texture_release(a->prop.image);
        texture_release(a->prop.mask);
        free(a->name);
    }
    free(map->exports.items);
    free(map->source.groups);
    game_config_free(&map->config);
    free(map);
}

static int compare_assets(const void *a, const void *b) {
    return strcmp(((const Asset *)a)->name, ((const Asset *)b)->name);
}

static int integer(lua_State *L, int index, int low, int high) {
    luaL_checktype(L, index, LUA_TNUMBER);
    double value = lua_tonumber(L, index);
    luaL_argcheck(L, value >= low && value <= high && (int)value == value, index,
                  "expected an integer in range");
    return (int)value;
}

static int field(lua_State *L, const char *name) {
    lua_pushstring(L, name);
    lua_rawget(L, -2);
    int value = integer(L, -1, INT32_MIN, INT32_MAX);
    lua_pop(L, 1);
    return value;
}

static void read_groups(lua_State *L, MapSource *out) {
    if (lua_isnil(L, -1))
        return;
    luaL_checktype(L, -1, LUA_TTABLE);
    size_t count = lua_objlen(L, -1);
    if (count > INT_MAX || count > SIZE_MAX / sizeof *out->groups)
        luaL_error(L, "too many map groups");
    if (count) {
        out->groups = calloc(count, sizeof *out->groups);
        if (!out->groups)
            luaL_error(L, "cannot allocate map groups");
    }
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        int index = integer(L, -2, 1, (int)count);
        luaL_checktype(L, -1, LUA_TTABLE);
        MapGroup *g = &out->groups[index - 1];
        g->origin.x = field(L, "x");
        g->origin.y = field(L, "y");
        g->columns = field(L, "columns");
        g->rows = field(L, "rows");
        ++out->count;
        lua_pop(L, 1);
    }
    if (out->count != count || !map_worker_groups(out->groups, count))
        luaL_error(L, "invalid or overlapping map groups");
}

static const char *module_name(lua_State *L, size_t *length) {
    luaL_checktype(L, 1, LUA_TSTRING);
    const char *name = lua_tolstring(L, 1, length);
    if (!*length || memchr(name, 0, *length) || strchr(name, '/') || name[0] == '.' ||
        name[*length - 1] == '.' || strstr(name, ".."))
        luaL_error(L, "invalid map module name");
    return name;
}

// Run under lua_pcall so an error at any depth releases partial configuration.
// Resolve the assets last, after all allocation and script work in the host VM.
static int read_options(lua_State *L) {
    Game *game = lua_touserdata(L, 1);
    GameMap *map = lua_touserdata(L, 2);
    static const char *const fields[] = {"config", "assets", "groups", NULL};
    game_validate_fields(L, 3, fields);
    lua_getfield(L, 3, "groups");
    read_groups(L, &map->source);
    lua_pop(L, 1);

    lua_getfield(L, 3, "config");
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
    }
    game_config_read(L, &map->config);
    lua_pop(L, 1);

    lua_getfield(L, 3, "assets");
    if (lua_isnil(L, -1))
        return 0;
    luaL_checktype(L, -1, LUA_TTABLE);
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        Asset *a = append_asset(L, &map->exports, asset_name(L, -2));
        a->image = game_texture_handle(L, -1);
        if (lua_type(L, -1) == LUA_TSTRING) {
            TextureId id = texture_find(game->textures, asset_name(L, -1));
            a->image = texture_get(game->textures, id);
        }
        if (!a->image) {
            const PropDef *prop = game_prop_handle(L, -1);
            if (!prop)
                return luaL_error(L, "map export '%s' must be a live image or prop", a->name);
            a->prop = *prop;
        }
        texture_retain(a->image);
        texture_retain(a->prop.image);
        texture_retain(a->prop.mask);
        lua_pop(L, 1);
    }
    return 0;
}

static int set_generator(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (game->role != GAME_HOST || game->map || game->frozen)
        return luaL_error(L, "set the map generator once before host startup finishes");
    size_t length;
    const char *module = module_name(L, &length);
    if (length > SIZE_MAX - sizeof(GameMap) - 1 || lua_gettop(L) > 2)
        return luaL_error(L, "expected map module and optional settings table");
    if (lua_isnoneornil(L, 2)) {
        lua_settop(L, 1);
        lua_newtable(L);
    }
    lua_pushcfunction(L, read_options);
    lua_pushlightuserdata(L, game);
    GameMap *map = calloc(1, sizeof *map + length + 1);
    if (!map)
        return luaL_error(L, "cannot allocate map source");
    lua_pushlightuserdata(L, map);
    lua_pushvalue(L, 2);
    int error = lua_pcall(L, 3, 0, 0);
    if (error || game->map) {
        free_map(map);
        if (error)
            return lua_error(L);
        return luaL_error(L, "map generator already registered");
    }
    map->root = game->root;
    memcpy(map->module, module, length + 1);
    // Lua table iteration order varies between states.
    if (map->exports.count)
        qsort(map->exports.items, map->exports.count, sizeof(Asset), compare_assets);
    game->map = map;
    return 0;
}

void game_map_register(lua_State *L, Game *game) {
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, set_generator, 1);
    lua_setfield(L, -2, "map_generator");
}

// Keep the userdata alive on the protected call's stack until Lua returns.
// A retained chunk must never refer to a later job at the same native address.
static Generator *job(lua_State *L) {
    Generator **borrow = luaL_checkudata(L, 1, "pixelfall.chunk");
    if (!*borrow || !(*borrow)->chunks)
        luaL_error(L, "expired map chunk");
    return *borrow;
}

static const Asset *lookup(const Generator *g, const char *name) {
    for (size_t i = 0; i < g->locals.count; ++i)
        if (!strcmp(g->locals.items[i].name, name))
            return &g->locals.items[i];
    size_t begin = 0, end = g->map->exports.count;
    while (begin < end) {
        size_t mid = begin + (end - begin) / 2;
        const Asset *a = &g->map->exports.items[mid];
        int cmp = strcmp(name, a->name);
        if (!cmp)
            return a;
        if (cmp < 0)
            end = mid;
        else
            begin = mid + 1;
    }
    return NULL;
}

static const Texture *image(lua_State *L, const Generator *g, int index) {
    const char *name = asset_name(L, index);
    const Asset *a = lookup(g, name);
    if (!a || !a->image)
        luaL_error(L, "unknown map image '%s'", name);
    return a->image;
}

static Asset *new_asset(lua_State *L, Generator *g, int index) {
    const char *name = asset_name(L, index);
    if (lookup(g, name))
        luaL_error(L, "duplicate map asset name");
    return append_asset(L, &g->locals, name);
}

static int make_image(lua_State *L) {
    Generator *g = job(L);
    luaL_checktype(L, 3, LUA_TSTRING);
    size_t length;
    const uint8_t *pixels = (const uint8_t *)lua_tolstring(L, 3, &length);
    int width = integer(L, 4, 1, UINT16_MAX);
    int height = integer(L, 5, 1, UINT16_MAX);
    Asset *a = new_asset(L, g, 2);
    a->image = texture_image(width, height, pixels, length);
    if (!a->image) {
        free(a->name);
        --g->locals.count;
        return luaL_error(L, "cannot create map image");
    }
    return 0;
}

static int pixels(lua_State *L) {
    const Texture *t = image(L, job(L), 2);
    lua_pushlstring(L, (const char *)t->pixels, (size_t)t->width * t->height);
    lua_pushinteger(L, t->width);
    lua_pushinteger(L, t->height);
    return 3;
}

static const Texture *resolve_image(lua_State *L, int index, void *context) {
    return image(L, context, index);
}

static int make_prop(lua_State *L) {
    Generator *g = job(L);
    // Local types borrow images only until callback return. Each detached
    // piece takes its own copy or reference when materializing the mask.
    PropDef def = game_parse_prop(L, 2, resolve_image, g);
    lua_getfield(L, 2, "name");
    Asset *a = new_asset(L, g, -1);
    a->prop = def;
    return 0;
}

static MapChunk *tile(const Generator *g, int x, int y) {
    return g->chunks[(size_t)(y / TILE) * (g->width / TILE) + x / TILE];
}

static int spawn(lua_State *L) {
    Generator *g = job(L);
    const char *name = asset_name(L, 2);
    const Asset *a = lookup(g, name);
    if (!a || a->image)
        return luaL_error(L, "unknown map prop '%s'", name);
    PropDef def = a->prop;
    int x = integer(L, 3, 0, g->width - 1);
    int y = integer(L, 4, 0, g->height - 1);
    if (!lua_isnoneornil(L, 5))
        def.image = image(L, g, 5);
    MapChunk *chunk = tile(g, x, y);
    MapProps **list = &chunk->props;
    uint64_t sample;
    if (lua_isnoneornil(L, 6)) {
        uint64_t seed = seed_xy(g->map_seed, chunk->origin.x, chunk->origin.y);
        sample = seed_word(seed, *list ? (*list)->count : 0);
    } else if (!game_helpers_read_seed(L, 6, &sample)) {
        return luaL_error(L, "expected a prop sample");
    }
    MapProp prop = {0};
    if (!lua_isnoneornil(L, 7)) {
        const char *scope = asset_name(L, 7);
        if (strcmp(scope, "endless"))
            return luaL_error(L, "invalid placement scope");
        prop.endless = true;
    }
    prop.piece = rigid_make_prop(&def, x % TILE, y % TILE, sample, &prop.bounds);
    if (!map_append_prop(list, prop))
        return luaL_error(L, "cannot queue map prop '%s'", name);
    return 0;
}

static const char *const names[] = {"air", "rock",  "wood",  "sand", "water", "blood",
                                    "oil", "ember", "smoke", "fire", NULL};
static const uint8_t types[] = {AIR,   ROCK, WOOD,  GRAIN,     WATER,
                                BLOOD, OIL,  EMBER, NEW_SMOKE, NEW_FIRE};

static int material(lua_State *L) {
    Generator *g = job(L);
    int x = integer(L, 2, 0, g->width - 1);
    int y = integer(L, 3, 0, g->height - 1);
    uint8_t cell = tile(g, x, y)->cells[sim_index(x, y)];
    for (size_t i = 0; i < sizeof types; ++i)
        if (types[i] == cell) {
            lua_pushstring(L, names[i]);
            return 1;
        }
    return luaL_error(L, "unknown material");
}

static int fill(lua_State *L) {
    Generator *g = job(L);
    const char *name = luaL_checkstring(L, 2);
    luaL_argcheck(L, strlen(name) == lua_objlen(L, 2), 2, "invalid material");
    uint8_t type = types[luaL_checkoption(L, 2, NULL, names)];
    int x = integer(L, 3, 0, g->width - 1);
    int y = integer(L, 4, 0, g->height - 1);
    int width = integer(L, 5, 1, g->width - x);
    int height = integer(L, 6, 1, g->height - y);
    for (int row = y; row < y + height; ++row)
        for (int col = x; col < x + width;) {
            int start = sim_index(col, row);
            int count = TILE - col % TILE;
            if (count > x + width - col)
                count = x + width - col;
            MapChunk *chunk = tile(g, col, row);
            memset(chunk->cells + start, type, count);
            memset(chunk->wall + start, 0, count * sizeof(Texel));
            col += count;
        }
    return 0;
}

static void draw(Generator *g, const uint8_t *pixels, int left, int top, int width, int height) {
    int right = width > g->width - (int64_t)left ? g->width : left + width;
    int bottom = height > g->height - (int64_t)top ? g->height : top + height;
    // Traverse one tile span at a time, including for clipped image stamps.
    // Inside a span both planes are contiguous and the tile stays fixed.
    for (int y = top < 0 ? 0 : top; y < bottom; ++y)
        for (int x = left < 0 ? 0 : left; x < right;) {
            MapChunk *chunk = tile(g, x, y);
            int k = sim_index(x, y);
            const uint8_t *ink = pixels + (size_t)(y - top) * width + (x - left);
            int count = TILE - x % TILE;
            if (count > right - x)
                count = right - x;
            for (int i = 0; i < count; ++i)
                if (ink[i] && sim_is_solid(chunk->cells[k + i]))
                    chunk->wall[k + i] = ink[i];
            x += count;
        }
}

static int stamp(lua_State *L) {
    Generator *g = job(L);
    const Texture *art = image(L, g, 2);
    int x = integer(L, 3, 1 - art->width, g->width - 1);
    int y = integer(L, 4, 1 - art->height, g->height - 1);
    draw(g, art->pixels, x, y, art->width, art->height);
    return 0;
}

static int paint(lua_State *L) {
    Generator *g = job(L);
    luaL_checktype(L, 2, LUA_TSTRING);
    size_t length;
    const uint8_t *pixels = (const uint8_t *)lua_tolstring(L, 2, &length);
    int x = integer(L, 3, 0, g->width - 1);
    int y = integer(L, 4, 0, g->height - 1);
    int width = integer(L, 5, 1, g->width - x);
    int height = integer(L, 6, 1, g->height - y);
    if ((size_t)width > SIZE_MAX / height || length != (size_t)width * height)
        return luaL_error(L, "wrong map paint size");
    for (size_t i = 0; i < length; ++i)
        if (pixels[i] && !texture_is_paint(pixels[i]))
            return luaL_error(L, "invalid map paint");
    draw(g, pixels, x, y, width, height);
    return 0;
}

// Avoid rounding a 64-bit seed through a Lua number.
static int seed_mod(lua_State *L) {
    uint64_t seed;
    if (!game_helpers_read_seed(L, 1, &seed))
        return luaL_error(L, "invalid seed");
    uint64_t divisor = game_helpers_count(L, 2, 1);
    unsigned shift = lua_isnoneornil(L, 3) ? 0 : integer(L, 3, 0, 63);
    lua_pushnumber(L, (seed >> shift) % divisor);
    return 1;
}

static void open_library(lua_State *L, lua_CFunction open, const char *name) {
    lua_pushcfunction(L, open);
    lua_pushstring(L, name);
    lua_call(L, 1, 0);
}

typedef struct {
    FILE *file;
    char bytes[BUFSIZ];
} ScriptReader;

static const char *read_script(lua_State *L, void *context, size_t *size) {
    (void)L;
    ScriptReader *reader = context;
    *size = fread(reader->bytes, 1, sizeof reader->bytes, reader->file);
    return *size ? reader->bytes : NULL;
}

// The host may change the process working directory during a callback.
// Stream Lua source from the game's open directory directly into this VM.
static bool load_script(lua_State *L, const GameMap *map, const char *base, const char *suffix) {
    const char *name = lua_pushfstring(L, "@%s%s", base, suffix);
    const char *path = name + 1; // Lua uses the leading @ for file and line diagnostics.
    ScriptReader reader;
    reader.file = game_open_file(map->root, path);
    if (!reader.file) {
        if (errno != ENOENT)
            luaL_error(L, "cannot open '%s': %s", path, strerror(errno));
        lua_pop(L, 1);
        return false;
    }
    int status = lua_loadx(L, read_script, &reader, name, "t");
    bool failed = ferror(reader.file);
    fclose(reader.file);
    if (failed)
        luaL_error(L, "cannot read '%s'", path);
    if (status)
        lua_error(L);
    lua_remove(L, -2);
    return true;
}

// Lua handles caching and cycles. Resolve dotted names beneath the game root.
static int search_module(lua_State *L) {
    const Generator *g = lua_touserdata(L, lua_upvalueindex(1));
    const GameMap *map = g->map;
    size_t length;
    const char *name = module_name(L, &length);
    const char *path = luaL_gsub(L, name, ".", "/");
    if (!load_script(L, map, path, ".lua") && !load_script(L, map, path, "/init.lua"))
        return luaL_error(L, "unknown map module '%s'", name);
    return 1;
}

static void open_modules(lua_State *L, Generator *g) {
    open_library(L, luaopen_package, LUA_LOADLIBNAME);
    lua_getglobal(L, "package");
    lua_newtable(L);
    lua_pushlightuserdata(L, g);
    lua_pushcclosure(L, search_module, 1);
    lua_rawseti(L, -2, 1);
    lua_setfield(L, -2, "loaders");
    lua_pushnil(L);
    lua_setfield(L, -2, "loadlib");
    lua_pop(L, 1);
    // Start with an empty cache. Only the shared extras and game modules go into it.
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "_LOADED");
    lua_pushnil(L);
    lua_setglobal(L, "package");
    lua_pushnil(L);
    lua_setglobal(L, "module");
}

static int send_main(lua_State *L) {
    Generator *g = lua_touserdata(L, lua_upvalueindex(1));
    if (!g->chunks && !g->requests.size)
        return luaL_error(L, "expected a map callback");
    MessageEvent event = game_messages_event(L, 1, MESSAGE_BYTES, NULL);
    if (g->replies && !messages_push(g->replies, event))
        return luaL_error(L, "main thread message buffer full");
    return 0;
}

static int compile(lua_State *L) {
    Generator *g = lua_touserdata(L, 1);
    open_library(L, luaopen_base, "");
    open_library(L, luaopen_string, LUA_STRLIBNAME);
    open_library(L, luaopen_table, LUA_TABLIBNAME);
    open_library(L, luaopen_math, LUA_MATHLIBNAME);
    open_library(L, luaopen_bit, LUA_BITLIBNAME);
    lua_pushnil(L);
    lua_setglobal(L, "dofile");
    lua_pushnil(L);
    lua_setglobal(L, "loadfile");
    lua_getglobal(L, "math");
    lua_pushnil(L);
    lua_setfield(L, -2, "random");
    lua_pushnil(L);
    lua_setfield(L, -2, "randomseed");
    lua_pop(L, 1);

    open_modules(L, g);
    lua_newtable(L);
    game_helpers_pure(L);
    lua_pushcfunction(L, seed_mod);
    lua_setfield(L, -2, "seed_mod");
    lua_pushlightuserdata(L, g);
    lua_pushcclosure(L, send_main, 1);
    lua_setfield(L, -2, "send_main");
    lua_setglobal(L, "game");
    static const luaL_Reg methods[] = {
        {"material", material}, {"fill", fill},        {"paint", paint},
        {"stamp", stamp},       {"image", make_image}, {"pixels", pixels},
        {"prop", make_prop},    {"spawn", spawn},      {NULL, NULL}};
    luaL_newmetatable(L, "pixelfall.chunk");
    lua_pushliteral(L, "chunk");
    lua_setfield(L, -2, "__metatable");
    lua_newtable(L);
    luaL_register(L, NULL, methods);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
    lua_getglobal(L, "require");
    lua_pushstring(L, g->map->module);
    lua_call(L, 1, 1);
    if (!lua_isfunction(L, -1))
        return luaL_error(L, "map module '%s' must return a function", g->map->module);
    game_config_push(L, &g->map->config);
    game_helpers_push_seed(L, g->map_seed);
    lua_pushboolean(L, g->station);
    lua_call(L, 3, 1);
    if (!lua_isfunction(L, -1))
        return luaL_error(L, "map generator must return a function");
    g->callback = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_getglobal(L, "game");
    lua_getfield(L, -1, "on_main_message");
    if (!lua_isnil(L, -1) && !lua_isfunction(L, -1))
        return luaL_error(L, "game.on_main_message must be a function or nil");
    g->on_message = luaL_ref(L, LUA_REGISTRYINDEX);
    return 0;
}

static bool call(Generator *g, lua_CFunction function) {
    if (!lua_cpcall(g->lua, function, g))
        return true;
    const char *why =
        lua_type(g->lua, -1) == LUA_TSTRING ? lua_tostring(g->lua, -1) : luaL_typename(g->lua, -1);
    if (g->chunks)
        log_write(LOG_ERROR, "Map generator failed at (%d,%d): %s", g->chunks[0]->origin.x,
                  g->chunks[0]->origin.y, why);
    else
        log_write(LOG_ERROR, "Map generator failed: %s", why);
    return false;
}

static void shutdown(void *state) {
    Generator *g = state;
    lua_close(g->lua);
    free(g->locals.items);
    free(g);
}

static void *startup(const MapSource *source, uint64_t seed, bool station) {
    Generator *g = calloc(1, sizeof *g);
    if (!g)
        return NULL;
    g->map = (const GameMap *)source;
    g->map_seed = seed;
    g->station = station;
    g->lua = luaL_newstate();
    if (!g->lua) {
        free(g);
        return NULL;
    }
    if (!call(g, compile)) {
        shutdown(g);
        return NULL;
    }
    return g;
}

static int deliver(lua_State *L) {
    Generator *g = lua_touserdata(L, 1);
    game_messages_deliver_map(L, g->on_message, g->requests);
    return 0;
}

static bool receive(void *state, MessageSpan requests, Messages *replies) {
    Generator *g = state;
    g->replies = replies;
    g->requests = requests;
    bool ok = call(g, deliver);
    g->replies = NULL;
    g->requests = (MessageSpan){0};
    return ok;
}

static int invoke(lua_State *L) {
    Generator *g = lua_touserdata(L, 1);
    Generator **borrow = lua_newuserdata(L, sizeof *borrow);
    *borrow = g;
    luaL_getmetatable(L, "pixelfall.chunk");
    lua_setmetatable(L, -2);
    lua_rawgeti(L, LUA_REGISTRYINDEX, g->callback);
    lua_pushvalue(L, 2);
    Origin origin = g->chunks[0]->origin;
    lua_pushinteger(L, origin.x);
    lua_pushinteger(L, origin.y);
    game_helpers_push_seed(L, seed_xy(g->map_seed, origin.x, origin.y));
    lua_pushinteger(L, g->width);
    lua_pushinteger(L, g->height);
    lua_pushinteger(L, g->group);
    lua_call(L, 7, 0);
    *borrow = NULL;
    return 0;
}

static bool generate(void *state, MapChunk **chunks, int group, Messages *replies) {
    Generator *g = state;
    g->replies = replies;
    g->chunks = chunks;
    g->group = group;
    const MapGroup *rect = group ? &g->map->source.groups[group - 1] : NULL;
    g->width = rect ? rect->columns * TILE : TILE;
    g->height = rect ? rect->rows * TILE : TILE;
    bool ok = call(g, invoke);
    g->replies = NULL;
    g->chunks = NULL;
    while (g->locals.count) {
        Asset *a = &g->locals.items[--g->locals.count];
        texture_release(a->image);
        free(a->name);
    }
    return ok;
}

bool game_map_freeze(Game *game) {
    if (map_source(game->textures))
        return false;
    if (!game->map)
        return true;
    MapSource *source = &game->map->source;
    source->open = startup;
    source->receive = receive;
    source->generate = generate;
    source->close = shutdown;
    texture_set_map(game->textures, source);
    return true;
}

void game_map_close(Game *game) {
    GameMap *map = game->map;
    if (!map)
        return;
    texture_set_map(game->textures, NULL);
    free_map(map);
    game->map = NULL;
}

static uint64_t hash_bytes(uint64_t h, const void *data, size_t length) {
    const uint8_t *bytes = data;
    h = sim_mix(h, length);
    for (size_t i = 0; i < length; ++i)
        h = sim_mix(h, bytes[i]);
    return h;
}

static uint64_t hash_image(uint64_t h, const Texture *t) {
    if (!t)
        return sim_mix(h, 0);
    return hash_bytes(sim_mix(h, t->width), t->pixels, (size_t)t->width * t->height);
}

uint64_t game_map_hash(const Game *game) {
    const GameMap *map = game->map;
    if (!map)
        return 0;
    uint64_t h = hash_bytes(1, map->module, strlen(map->module));
    h = sim_mix(h, game_config_hash(&map->config));
    h = sim_mix(h, map->source.count);
    for (size_t i = 0; i < map->source.count; ++i) {
        const MapGroup *g = &map->source.groups[i];
        h = sim_mix(sim_mix(h, (uint32_t)g->origin.x), (uint32_t)g->origin.y);
        h = sim_mix(sim_mix(h, g->columns), g->rows);
    }
    for (size_t i = 0; i < map->exports.count; ++i) {
        const Asset *a = &map->exports.items[i];
        h = hash_bytes(h, a->name, strlen(a->name));
        h = hash_image(h, a->image);
        if (!a->image)
            h = game_prop_hash(h, &a->prop);
    }
    return h;
}
