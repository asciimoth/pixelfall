#include "game_chunk.h"
#include "game_material.h"
#include "game_assets.h"
#include "game_helpers.h"
#include "game_play.h"
#include "log.h"

#include <lauxlib.h>
#include <string.h>

typedef struct {
    MapChunk **chunks;
    const Materials *materials;
    uint64_t map_seed;
    int width, height, group, callback;
    bool station;
} Generator;

static Generator *job(lua_State *L) {
    Generator *g = luaL_checkudata(L, 1, "pixelfall.chunk");
    if (!g->chunks)
        luaL_error(L, "expired map chunk");
    return g;
}

static MapChunk *tile(const Generator *g, int x, int y) {
    return g->chunks[(size_t)(y / TILE) * (g->width / TILE) + x / TILE];
}

static int spawn(lua_State *L) {
    Generator *g = job(L);
    const PropDef *handle = game_prop_handle(L, 2);
    if (!handle)
        return luaL_error(L, "expected a live prop");
    PropDef def = *handle;
    int x = game_play_integer(L, 3, 0, g->width - 1);
    int y = game_play_integer(L, 4, 0, g->height - 1);
    if (!lua_isnoneornil(L, 5))
        def.image = game_assets_source(L, 5);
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
        const char *scope = game_helpers_string(L, 7);
        if (!scope || strcmp(scope, "endless"))
            return luaL_error(L, "invalid placement scope");
        prop.endless = true;
    }
    prop.piece = rigid_make_prop(&def, x % TILE, y % TILE, sample, &prop.bounds);
    if (!map_append_prop(list, prop))
        return luaL_error(L, "cannot queue map prop");
    return 0;
}

static int material(lua_State *L) {
    Generator *g = job(L);
    int x = game_play_integer(L, 2, 0, g->width - 1);
    int y = game_play_integer(L, 3, 0, g->height - 1);
    uint8_t cell = tile(g, x, y)->cells[sim_index(x, y)];
    lua_pushstring(L, game_material_name(L, cell));
    return 1;
}

static int fill(lua_State *L) {
    Generator *g = job(L);
    uint8_t type = game_material_id(L, 2);
    int x = game_play_integer(L, 3, 0, g->width - 1);
    int y = game_play_integer(L, 4, 0, g->height - 1);
    int width = game_play_integer(L, 5, 1, g->width - x);
    int height = game_play_integer(L, 6, 1, g->height - y);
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
                if (ink[i] && material_solid(g->materials, chunk->cells[k + i]))
                    chunk->wall[k + i] = ink[i];
            x += count;
        }
}

static int stamp(lua_State *L) {
    Generator *g = job(L);
    const Texture *art = game_assets_source(L, 2);
    int x = game_play_integer(L, 3, 1 - art->width, g->width - 1);
    int y = game_play_integer(L, 4, 1 - art->height, g->height - 1);
    draw(g, art->pixels, x, y, art->width, art->height);
    return 0;
}

static int paint(lua_State *L) {
    Generator *g = job(L);
    luaL_checktype(L, 2, LUA_TSTRING);
    size_t length;
    const uint8_t *pixels = (const uint8_t *)lua_tolstring(L, 2, &length);
    int x = game_play_integer(L, 3, 0, g->width - 1);
    int y = game_play_integer(L, 4, 0, g->height - 1);
    int width = game_play_integer(L, 5, 1, g->width - x);
    int height = game_play_integer(L, 6, 1, g->height - y);
    if ((size_t)width > SIZE_MAX / height || length != (size_t)width * height)
        return luaL_error(L, "wrong map paint size");
    for (size_t i = 0; i < length; ++i)
        if (pixels[i] && !texture_is_paint(pixels[i]))
            return luaL_error(L, "invalid map paint");
    draw(g, pixels, x, y, width, height);
    return 0;
}

void game_chunk_register(Game *game) {
    lua_State *L = game->lua;
    static const luaL_Reg methods[] = {{"material", material}, {"fill", fill},   {"paint", paint},
                                       {"stamp", stamp},       {"spawn", spawn}, {NULL, NULL}};
    luaL_newmetatable(L, "pixelfall.chunk");
    lua_pushliteral(L, "chunk");
    lua_setfield(L, -2, "__metatable");
    lua_newtable(L);
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, methods, 1);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
}

// Keep the userdata rooted below the function. Even a failing script can save
// a reference to it, so revoke access before propagating a Lua error.
static int invoke(lua_State *L) {
    Generator *input = lua_touserdata(L, 1);
    Generator *g = lua_newuserdata(L, sizeof *g);
    *g = *input;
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
    game_helpers_push_seed(L, g->map_seed);
    lua_pushboolean(L, g->station);
    int error = lua_pcall(L, 9, 0, 0);
    g->chunks = NULL;
    return error ? lua_error(L) : 0;
}

bool game_chunk_generate(Game *game, int callback, uint64_t seed, bool station, MapChunk **chunks,
                         int width, int height, int group) {
    Generator job = {chunks, material_catalog(game->textures), seed, width, height, group, callback,
                     station};
    lua_State *L = game->lua;
    game_play_generating(game, true, false);
    bool ok = lua_cpcall(L, invoke, &job) == 0;
    game_play_generating(game, false, ok);
    if (!ok) {
        const char *why =
            lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : luaL_typename(L, -1);
        log_write(LOG_ERROR, "Map generator failed at (%d,%d): %s", chunks[0]->origin.x,
                  chunks[0]->origin.y, why);
        lua_pop(L, 1);
    }
    return ok;
}
