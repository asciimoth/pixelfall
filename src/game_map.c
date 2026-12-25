#include "game_map.h"
#include "game_material.h"
#include "game_assets.h"
#include "game_chunk.h"
#include "game_helpers.h"
#include "game_image.h"
#include "game_play.h"
#include "map_loader.h"
#include "terrain.h"

#include <lauxlib.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const Texture *source;
    int u, v;
    uint8_t materials[256];
    const Materials *catalog;
    uint8_t *exact;
} Stamp;

typedef enum {
    FILL,
    IMAGE,
    CALLBACK,
    LANDSCAPE,
    CAVES,
    DUNGEON,
    BUILDING,
    RESERVOIR,
    SCATTER
} LayerKind;

typedef struct {
    TerrainBounds bounds;
    LayerKind kind;
    enum { ANY, STATION, WORLD } target;
    uint64_t salt;
    Terrain terrain;
    union {
        Stamp *stamp;
        PropDef *prop;
        int callback;
    };
    int chance;
} Layer;

// Adjacent brush strokes often describe one feature. Skip whole runs while
// preserving the author's ordering, even for overlapping layers and callbacks.
enum { BLOCK = 32 };
typedef struct {
    TerrainBounds *blocks;
    Layer *items;
    size_t count;
    bool scripted;
} Plan;

typedef struct GameMap {
    MapSource source; // Stable for every loader borrowing this game's catalog.
    Game *game;
    Plan plan;
    bool configuring;
} GameMap;

static void release_plan(lua_State *L, Plan plan) {
    for (size_t i = 0; i < plan.count; ++i) {
        Layer *layer = &plan.items[i];
        if (layer->kind == IMAGE && layer->stamp) {
            texture_release(layer->stamp->source);
            free(layer->stamp->exact);
            free(layer->stamp);
        }
        if (layer->kind == SCATTER && layer->prop) {
            texture_release(layer->prop->image);
            texture_release(layer->prop->mask);
            free(layer->prop);
        }
        if (L && layer->kind == CALLBACK && layer->callback > 0)
            luaL_unref(L, LUA_REGISTRYINDEX, layer->callback);
    }
    free(plan.blocks);
    free(plan.items);
}

static int array_length(lua_State *L, int table) {
    luaL_checktype(L, table, LUA_TTABLE);
    size_t count = lua_objlen(L, table);
    if (count > INT_MAX || lua_getmetatable(L, table))
        luaL_error(L, "expected a plain array");
    size_t seen = 0;
    lua_pushnil(L);
    while (lua_next(L, table)) {
        game_play_integer(L, -2, 1, (int)count);
        ++seen;
        lua_pop(L, 1);
    }
    if (seen != count)
        luaL_error(L, "expected a dense array");
    return (int)count;
}

static int field(lua_State *L, int table, const char *name, int fallback, int low, int high) {
    lua_getfield(L, table, name);
    int result = lua_isnil(L, -1) ? fallback : game_play_integer(L, -1, low, high);
    lua_pop(L, 1);
    return result;
}

static int coordinate(lua_State *L, int table, const char *name, int fallback) {
    return field(L, table, name, fallback, INT32_MIN, INT32_MAX);
}

static void read_groups(lua_State *L, MapSource *source) {
    static const char *const fields[] = {"x", "y", "columns", "rows", NULL};
    size_t count = array_length(L, 3);
    if (!count)
        return;
    if (count > SIZE_MAX / sizeof *source->groups ||
        !(source->groups = calloc(count, sizeof *source->groups)))
        luaL_error(L, "cannot allocate map groups");
    source->count = count;
    for (size_t i = 0; i < count; ++i) {
        lua_rawgeti(L, 3, i + 1);
        int table = lua_gettop(L);
        game_validate_fields(L, table, fields);
        MapGroup *g = &source->groups[i];
        g->origin.x = coordinate(L, table, "x", 0);
        g->origin.y = coordinate(L, table, "y", 0);
        g->columns = field(L, table, "columns", 1, 1, INT32_MAX / TILE);
        g->rows = field(L, table, "rows", 1, 1, INT32_MAX / TILE);
        lua_pop(L, 1);
    }
    if (!map_loader_groups(source->groups, count))
        luaL_error(L, "invalid or overlapping map groups");
}

static uint8_t ink(lua_State *L, int index) {
    const char *byte = game_helpers_string(L, index);
    if (!byte || lua_objlen(L, index) != 1 || !texture_is_paint((uint8_t)*byte))
        luaL_error(L, "expected a single paint byte");
    return (uint8_t)*byte;
}

static uint8_t binding(lua_State *L, int table, const char *key, uint8_t fallback) {
    lua_getfield(L, table, key);
    uint8_t result = lua_isnil(L, -1) ? fallback : game_material_id(L, -1);
    lua_pop(L, 1);
    return result;
}

// A missing axis covers the entire signed world. A size alone starts at zero.
// Images have a finite natural extent and default to the world origin.
static void axis(lua_State *L, int table, const char *pos, const char *size, int available,
                 int64_t *first, int64_t *end) {
    const int64_t limit = (int64_t)INT32_MAX + 1;
    lua_getfield(L, table, size);
    bool given = !lua_isnil(L, -1);
    *first = coordinate(L, table, pos, given || available ? 0 : INT32_MIN);
    int64_t length = available ? available : limit - *first;
    if (given)
        length = game_helpers_count(L, -1, 1);
    lua_pop(L, 1);
    if (*first + length > limit || (available && length > available))
        luaL_error(L, "map extent out of range");
    *end = *first + length;
}

static int read_colors(lua_State *L, int colors) {
    const Materials *m = game_materials(L);
    int first = 1;
    while (first <= m->count && !m->map_colors[first])
        ++first;
    if (first > m->count && lua_isnil(L, colors))
        return 0;

    lua_newtable(L);
    int lookup = lua_gettop(L);
    for (int i = first; i <= m->count; ++i) {
        if (!m->map_colors[i])
            continue;
        lua_pushinteger(L, i);
        lua_rawseti(L, lookup, m->map_colors[i] - 1);
    }
    if (!lua_isnil(L, colors)) {
        lua_pushnil(L);
        while (lua_next(L, colors)) {
            int rgb = game_play_integer(L, -2, 0, 0xffffff);
            lua_pushinteger(L, game_material_id(L, -1));
            lua_rawseti(L, lookup, rgb);
            lua_pop(L, 1);
        }
    }
    return lookup;
}

static void read_stamp(lua_State *L, Game *game, Layer *layer, int index, int table) {
    Stamp *stamp = calloc(1, sizeof *stamp);
    if (!stamp)
        luaL_error(L, "cannot allocate map image");
    layer->stamp = stamp;
    if (table)
        lua_getfield(L, table, "colors");
    else
        lua_pushnil(L);
    int colors = lua_gettop(L);
    bool png = lua_type(L, index) == LUA_TSTRING;
    if (!lua_isnil(L, colors) && (!png || !lua_istable(L, colors) || lua_getmetatable(L, colors)))
        luaL_error(L, "colors requires a PNG path and a plain RGB table");
    int lookup = png ? read_colors(L, colors) : 0;
    if (lookup) {
        int w, h;
        const uint8_t *rgba = game_image_read(L, game, index, IMAGE_MAP, &w, &h);
        size_t n = (size_t)w * h;
        uint8_t *pixels = lua_newuserdata(L, n);
        stamp->exact = malloc(n);
        if (!stamp->exact)
            luaL_error(L, "cannot allocate map colors");
        uint32_t previous = UINT32_MAX;
        uint8_t paint = 0, product = BARRIER;
        for (size_t i = 0; i < n; ++i) {
            const uint8_t *p = rgba + i * 4;
            uint32_t rgb = p[0] << 16 | p[1] << 8 | p[2];
            if (rgb != previous) {
                previous = rgb;
                lua_rawgeti(L, lookup, rgb);
                product = lua_isnil(L, -1) ? BARRIER : lua_tointeger(L, -1);
                lua_pop(L, 1);
                paint = game_image_index(rgb);
            }
            pixels[i] = p[3] < 128 ? 0 : paint;
            stamp->exact[i] = pixels[i] ? product : BARRIER;
        }
        stamp->source = texture_image(w, h, pixels, n);
    } else if (png) {
        int w, h;
        const uint8_t *pixels = game_image_read(L, game, index, IMAGE_PRIVATE, &w, &h);
        stamp->source = texture_image(w, h, pixels, (size_t)w * h);
    } else {
        stamp->source = game_texture_handle(L, index);
        texture_retain(stamp->source);
    }
    lua_settop(L, colors - 1);
    if (!stamp->source)
        luaL_error(L, "expected map PNG or live image");
}

static void read_image(lua_State *L, Game *game, Layer *layer, int table) {
    layer->kind = IMAGE;
    if (table)
        lua_getfield(L, table, "source");
    read_stamp(L, game, layer, lua_gettop(L), table);
    Stamp *stamp = layer->stamp;
    const Texture *image = stamp->source;
    stamp->catalog = game_materials(L);
    uint8_t fallback = stamp->catalog->solid;
    if (table)
        fallback = binding(L, table, "material", fallback);
    memset(stamp->materials, fallback, sizeof stamp->materials);
    if (!table) {
        layer->bounds.right = image->width;
        layer->bounds.bottom = image->height;
        return;
    }
    lua_pop(L, 1);
    stamp->u = field(L, table, "src_x", 0, 0, image->width - 1);
    stamp->v = field(L, table, "src_y", 0, 0, image->height - 1);
    axis(L, table, "x", "width", image->width - stamp->u, &layer->bounds.left,
         &layer->bounds.right);
    axis(L, table, "y", "height", image->height - stamp->v, &layer->bounds.top,
         &layer->bounds.bottom);
    lua_getfield(L, table, "palette");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TTABLE);
        if (lua_getmetatable(L, -1))
            luaL_error(L, "expected a plain palette");
        lua_pushnil(L);
        while (lua_next(L, -2)) {
            stamp->materials[ink(L, -2)] = game_material_id(L, -1);
            lua_pop(L, 1);
        }
    }
    lua_pop(L, 1);
}

static void read_layer(lua_State *L, Game *game, Layer *layer) {
    static const char *const names[] = {"fill",    "image",    "lua",       "landscape", "caves",
                                        "dungeon", "building", "reservoir", "scatter",   NULL};
    static const char *const fields[][13] = {
        {"kind", "station", "x", "y", "width", "height", "material", "ink", NULL},
        {"kind", "station", "x", "y", "width", "height", "source", "material", "palette", "src_x",
         "src_y", "colors"},
        {"kind", "station", "x", "y", "width", "height", "generate", NULL},

        {"kind", "station", "x", "y", "width", "height", "material", "ink", "seed", "scale",
         "surface", "amplitude", NULL},
        {"kind", "station", "x", "y", "width", "height", "material", "ink", "seed", "scale",
         "threshold", "fade", NULL},
        {"kind", "station", "x", "y", "width", "height", "material", "ink", "seed", "scale",
         "passage", NULL},
        {"kind", "station", "x", "y", "width", "height", "material", "ink", "seed", "scale",
         "surface", "floors", NULL},
        {"kind", "station", "x", "y", "width", "height", "material", "ink", "seed", "sand",
         "lining", "sediment", NULL},
        {"kind", "station", "x", "y", "width", "height", "prop", "chance", "seed", NULL},
    };
    int table = lua_gettop(L);
    luaL_checktype(L, table, LUA_TTABLE);
    lua_pushliteral(L, "kind");
    lua_rawget(L, table);
    if (!game_helpers_string(L, -1))
        luaL_error(L, "missing or invalid map layer kind");
    layer->kind = luaL_checkoption(L, -1, NULL, names);
    lua_pop(L, 1);
    game_validate_fields(L, table, fields[layer->kind]);
    lua_getfield(L, table, "station");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TBOOLEAN);
        layer->target = lua_toboolean(L, -1) ? STATION : WORLD;
    }
    lua_pop(L, 1);
    if (layer->kind == IMAGE) {
        read_image(L, game, layer, table);
        return;
    }
    TerrainBounds *bounds = &layer->bounds;
    if (layer->kind == RESERVOIR) {
        bounds->left = coordinate(L, table, "x", 0);
        bounds->top = coordinate(L, table, "y", 0);
        bounds->right = bounds->left + field(L, table, "width", 128, 16, 65535);
        bounds->bottom = bounds->top + field(L, table, "height", 64, 24, 65535);
        if (bounds->right - 1 > INT32_MAX || bounds->bottom - 1 > INT32_MAX)
            luaL_error(L, "reservoir extent out of range");
    } else {
        axis(L, table, "x", "width", 0, &bounds->left, &bounds->right);
        axis(L, table, "y", "height", 0, &bounds->top, &bounds->bottom);
    }
    if (layer->kind == CALLBACK) {
        lua_getfield(L, table, "generate");
        luaL_checktype(L, -1, LUA_TFUNCTION);
        layer->callback = luaL_ref(L, LUA_REGISTRYINDEX);
        return;
    }
    Terrain *t = &layer->terrain;
    if (layer->kind != FILL) {
        static const TerrainKind generators[] = {
            [LANDSCAPE] = TERRAIN_LANDSCAPE, [CAVES] = TERRAIN_CAVES,
            [DUNGEON] = TERRAIN_DUNGEON,     [BUILDING] = TERRAIN_BUILDING,
            [RESERVOIR] = TERRAIN_RESERVOIR,
        };
        lua_getfield(L, table, "seed");
        if (!lua_isnil(L, -1) && !game_helpers_read_seed(L, -1, &layer->salt))
            luaL_error(L, "invalid map seed");
        lua_pop(L, 1);
        if (layer->kind == SCATTER) {
            layer->chance = field(L, table, "chance", 100, 0, 100);
            lua_getfield(L, table, "prop");
            const PropDef *prop = game_prop_handle(L, -1);
            if (!prop || prop->width > TILE || prop->height >= TILE)
                luaL_error(L, "expected a live prop fitting above a floor in one tile");
            layer->prop = malloc(sizeof *layer->prop);
            if (!layer->prop)
                luaL_error(L, "cannot allocate scatter definition");
            *layer->prop = *prop;
            texture_retain(prop->image);
            texture_retain(prop->mask);
            lua_pop(L, 1);
            return;
        }
        t->kind = generators[layer->kind];
        switch (t->kind) {
        case TERRAIN_LANDSCAPE:
            t->scale = field(L, table, "scale", 128, 4, 65535);
            t->surface = coordinate(L, table, "surface", 512);
            t->amplitude = field(L, table, "amplitude", 48, 0, 65535);
            break;
        case TERRAIN_CAVES:
            t->scale = field(L, table, "scale", 48, 4, 65535);
            t->threshold = field(L, table, "threshold", 128, 0, 256);
            t->fade = field(L, table, "fade", 0, 0, 65535);
            break;
        case TERRAIN_DUNGEON:
            t->scale = field(L, table, "scale", 96, 48, 1024);
            t->passage = field(L, table, "passage", 14, 4, t->scale / 3);
            break;
        case TERRAIN_BUILDING:
            t->scale = field(L, table, "scale", 96, 48, 1024);
            t->surface = coordinate(L, table, "surface", 512);
            t->floors = field(L, table, "floors", 3, 1, 32);
            break;
        case TERRAIN_RESERVOIR:
            t->sand = field(L, table, "sand", 0, 0, (int)(bounds->bottom - bounds->top) / 2);
            break;
        }
    }
    const Materials *m = game_materials(L);
    t->material = binding(L, table, "material",
                          t->kind == TERRAIN_CAVES       ? AIR
                          : t->kind == TERRAIN_BUILDING  ? m->prop
                          : t->kind == TERRAIN_RESERVOIR ? m->liquid
                                                         : m->solid);
    if (layer->kind == RESERVOIR) {
        t->lining = binding(L, table, "lining", m->solid);
        t->sediment = binding(L, table, "sediment", m->powder);
        if (!material_solid(m, t->lining) || (t->sand && !material_powder(m, t->sediment)) ||
            (!material_liquid(m, t->material) && !material_powder(m, t->material)))
            luaL_error(L, "expected a solid lining, powder sediment and liquid or powder fill");
    }
    lua_getfield(L, table, "ink");
    if (!lua_isnil(L, -1)) {
        if (layer->kind != RESERVOIR && !material_solid(m, t->material))
            luaL_error(L, "only solids can be painted");
        t->ink = ink(L, -1);
    }
    lua_pop(L, 1);
}

static int compile(lua_State *L) {
    GameMap *draft = lua_touserdata(L, 1);
    if (!lua_isnil(L, 3))
        read_groups(L, &draft->source);
    lua_settop(L, 2);
    bool array = lua_istable(L, 2);
    size_t count = array ? (size_t)array_length(L, 2) : 1;
    Plan *plan = &draft->plan;
    if (!count)
        return 0;
    if (count > SIZE_MAX / sizeof *plan->items ||
        !(plan->items = calloc(count, sizeof *plan->items)))
        return luaL_error(L, "cannot allocate map layers");
    if (count >= BLOCK) {
        size_t blocks = (count - 1) / BLOCK + 1;
        if (blocks > SIZE_MAX / sizeof *plan->blocks ||
            !(plan->blocks = malloc(blocks * sizeof *plan->blocks)))
            return luaL_error(L, "cannot allocate map index");
    }
    if (!array) {
        plan->count = 1;
        read_image(L, draft->game, plan->items, 0);
    } else {
        for (size_t i = 0; i < count; ++i) {
            lua_rawgeti(L, 2, i + 1);
            read_layer(L, draft->game, &plan->items[plan->count++]);
            plan->scripted |= plan->items[i].kind == CALLBACK;
            lua_pop(L, 1);
            if (plan->blocks) {
                TerrainBounds *block = &plan->blocks[i / BLOCK];
                TerrainBounds b = plan->items[i].bounds;
                if (i % BLOCK == 0)
                    *block = b;
                else {
                    if (b.left < block->left)
                        block->left = b.left;
                    if (b.top < block->top)
                        block->top = b.top;
                    if (b.right > block->right)
                        block->right = b.right;
                    if (b.bottom > block->bottom)
                        block->bottom = b.bottom;
                }
            }
        }
    }
    return 0;
}

static bool generate(const MapSource *source, uint64_t seed, bool station, MapChunk **chunks,
                     int group);

// Compile into a temporary owner so even a caught error leaves the live plan intact.
static int set_generator(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    GameMap *map = game->map;
    if (game->role != GAME_HOST || !map || map->configuring)
        return luaL_error(L, "expected host map setup");
    if (lua_gettop(L) > 2 || lua_isnoneornil(L, 1))
        return luaL_error(L, "expected a PNG, image or layer array and optional groups");
    if (game->frozen && (!game_play_context(L)->session || !lua_isnoneornil(L, 2)))
        return luaL_error(L, "map groups are fixed at startup");
    GameMap draft = {.game = game};
    lua_settop(L, 2);
    lua_pushcfunction(L, compile);
    lua_pushlightuserdata(L, &draft);
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    map->configuring = true;
    int error = lua_pcall(L, 3, 0, 0);
    map->configuring = false;
    if (error) {
        release_plan(L, draft.plan);
        free(draft.source.groups);
        return lua_error(L);
    }
    if (!game->frozen) {
        free(map->source.groups);
        map->source = draft.source;
    }
    release_plan(L, map->plan);
    map->plan = draft.plan;
    map->source.generate = map->plan.count ? generate : NULL;
    return 0;
}

static int clip(int64_t value, int limit) {
    return value <= 0 ? 0 : value >= limit ? limit : (int)value;
}

static void apply(const Layer *layer, MapChunk *chunk, uint64_t seed) {
    if (layer->kind != FILL && layer->kind != IMAGE) {
        terrain_generate(&layer->terrain, seed, chunk, layer->bounds);
        return;
    }
    Origin o = chunk->origin;
    TileRect area = terrain_clip(layer->bounds, o);
    int left = area.left, right = area.right, top = area.top, bottom = area.bottom;
    if (left >= right || top >= bottom)
        return;
    for (int y = top; y < bottom; ++y) {
        int k = y * TILE + left;
        if (layer->kind == FILL) {
            memset(chunk->cells + k, layer->terrain.material, right - left);
            for (int i = 0; i < right - left; ++i)
                chunk->wall[k + i] = layer->terrain.ink;
            continue;
        }
        const Stamp *stamp = layer->stamp;
        const Texture *image = stamp->source;
        size_t row = o.y + y - layer->bounds.top + stamp->v;
        size_t col = o.x + left - layer->bounds.left + stamp->u;
        const uint8_t *pixels = image->pixels + row * image->width + col;
        for (int i = 0; i < right - left; ++i) {
            uint8_t pixel = pixels[i];
            if (!pixel)
                continue;
            // Exact source colors select bare material, preserving its own RGB and opacity.
            if (stamp->exact && stamp->exact[row * image->width + col + i] != BARRIER) {
                chunk->cells[k + i] = stamp->exact[row * image->width + col + i];
                chunk->wall[k + i] = 0;
                continue;
            }
            uint8_t cell = stamp->materials[pixel];
            chunk->cells[k + i] = cell;
            chunk->wall[k + i] = material_solid(stamp->catalog, cell) ? pixel : 0;
        }
    }
}

static bool intersects(TerrainBounds a, TerrainBounds b) {
    return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
}

static bool generate(const MapSource *source, uint64_t seed, bool station, MapChunk **chunks,
                     int group) {
    const GameMap *map = (const GameMap *)source;
    const MapGroup *rect = group ? &source->groups[group - 1] : NULL;
    int cols = rect ? rect->columns : 1, rows = rect ? rect->rows : 1;
    int64_t x = chunks[0]->origin.x, y = chunks[0]->origin.y;
    int width = cols * TILE, height = rows * TILE;
    TerrainBounds area = {x, y, x + width, y + height};
    for (size_t i = 0; i < map->plan.count; ++i) {
        if (map->plan.blocks && i % BLOCK == 0 && !intersects(area, map->plan.blocks[i / BLOCK])) {
            i += BLOCK - 1;
            continue;
        }
        const Layer *layer = &map->plan.items[i];
        if (!intersects(area, layer->bounds) ||
            (layer->target != ANY && (layer->target == STATION) != station))
            continue;
        if (layer->kind == CALLBACK) {
            if (!game_chunk_generate(map->game, layer->callback, seed, station, chunks, width,
                                     height, group))
                return false;
            continue;
        }
        // Visit only the intersecting rows and columns of a large landmark.
        int first = clip(layer->bounds.left - x, width) / TILE;
        int last = (clip(layer->bounds.right - x, width) - 1) / TILE;
        int bottom = (clip(layer->bounds.bottom - y, height) - 1) / TILE;
        uint64_t sample = seed_word(seed, layer->salt);
        for (int row = clip(layer->bounds.top - y, height) / TILE; row <= bottom; ++row)
            for (int col = first; col <= last; ++col) {
                MapChunk *chunk = chunks[(size_t)row * cols + col];
                if (layer->kind == SCATTER) {
                    if (!terrain_scatter(chunk, layer->bounds, layer->prop, layer->chance, sample))
                        return false;
                } else {
                    apply(layer, chunk, sample);
                }
            }
    }
    return true;
}

void game_map_register(lua_State *L, Game *game) {
    if (game->role == GAME_HOST) {
        game->map = calloc(1, sizeof *game->map);
        if (!game->map)
            luaL_error(L, "cannot allocate map");
        game->map->game = game;
    }
    game_chunk_register(game);
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, set_generator, 1);
    lua_setfield(L, -2, "map_generator");
}

bool game_map_freeze(Game *game) {
    if (!game->map || map_source(game->textures))
        return false;
    texture_set_map(game->textures, &game->map->source);
    return true;
}

void game_map_close(Game *game) {
    GameMap *map = game->map;
    if (!map)
        return;
    texture_set_map(game->textures, NULL);
    release_plan(NULL, map->plan);
    free(map->source.groups);
    free(map);
    game->map = NULL;
}

bool game_map_scripted(const Game *game) {
    return game->map && game->map->plan.scripted;
}

uint64_t game_map_hash(const Game *game) {
    const GameMap *map = game->map;
    if (!map || (!map->source.count && !map->plan.count))
        return 0;
    uint64_t h = sim_mix(1, map->source.count);
    for (size_t i = 0; i < map->source.count; ++i) {
        const MapGroup *g = &map->source.groups[i];
        h = sim_mix(sim_mix(h, (uint32_t)g->origin.x), (uint32_t)g->origin.y);
        h = sim_mix(sim_mix(h, g->columns), g->rows);
    }
    h = sim_mix(h, map->plan.count);
    for (size_t i = 0; i < map->plan.count; ++i) {
        const Layer *l = &map->plan.items[i];
        const Terrain *t = &l->terrain;
        uint64_t threshold = (uint64_t)t->fade << 32 | (unsigned)t->threshold;
        const uint64_t fields[] = {
            l->kind,  l->target,  l->bounds.left, l->bounds.top, l->bounds.right, l->bounds.bottom,
            l->salt,  t->kind,    t->material,    t->lining,     t->sediment,     t->ink,
            t->scale, t->surface, t->amplitude,   threshold,     t->passage,      t->floors};
        for (size_t j = 0; j < sizeof fields / sizeof fields[0]; ++j)
            h = sim_mix(h, fields[j]);
        if (l->kind == RESERVOIR)
            h = sim_mix(h, t->sand);
        if (l->kind == SCATTER)
            h = game_assets_prop_hash(sim_mix(h, l->chance), l->prop);
        if (l->kind == IMAGE) {
            const Stamp *s = l->stamp;
            const Texture *image = s->source;
            for (size_t j = 0; j < sizeof s->materials; ++j)
                h = sim_mix(h, s->materials[j]);
            // Hash only the selected rectangle. Large atlases can supply many small stamps.
            for (int row = 0; row < l->bounds.bottom - l->bounds.top; ++row) {
                const uint8_t *pixels = image->pixels + (size_t)(s->v + row) * image->width + s->u;
                for (int col = 0; col < l->bounds.right - l->bounds.left; ++col)
                    h = sim_mix(
                        h, pixels[col] |
                               (s->exact
                                    ? (s->exact[(size_t)(s->v + row) * image->width + s->u + col] +
                                       1) << 8
                                    : 0));
            }
        }
    }
    return h;
}
