#include "game_assets.h"
#include "game_material.h"
#include "game_helpers.h"
#include "game_map.h"
#include "game_play.h"
#include "game_image.h"
#include "log.h"

#include <lauxlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BUCKETS = 256 };
typedef enum { IMAGE, PROP } Kind;
typedef struct {
    uint64_t generation;
    size_t owners, next;
    char *name;
    Kind kind;
    union {
        const Texture *image;
        PropDef prop;
    };
} Slot;

typedef struct GameAssets {
    Slot *slots; // Index zero denotes an empty name or free list.
    size_t capacity, free_slot, used, names[BUCKETS];
    uint64_t rules;
} GameAssets;

typedef struct {
    GameAssets *store;
    uint64_t generation;
    size_t index;
} Handle;

static const char *const types[] = {"pixelfall.image", "pixelfall.prop"};

static void require_host(lua_State *L, const Game *game) {
    if (game->role != GAME_HOST)
        luaL_error(L, "host assets are unavailable on clients");
}

static Game *host(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    require_host(L, game);
    return game;
}

static const char *string(lua_State *L, int i) {
    size_t n;
    luaL_checktype(L, i, LUA_TSTRING);
    const char *s = lua_tolstring(L, i, &n);
    luaL_argcheck(L, n && !memchr(s, 0, n), i, "invalid name");
    return s;
}

static int number(lua_State *L, int i, int min, int max) {
    luaL_checktype(L, i, LUA_TNUMBER);
    double n = lua_tonumber(L, i);
    luaL_argcheck(L, n >= min && n <= max && (int)n == n, i, "integer out of range");
    return (int)n;
}

static Slot *resolve(Handle *h, Kind kind) {
    if (!h || !h->index)
        return NULL;
    Slot *slot = &h->store->slots[h->index];
    return slot->generation == h->generation && slot->owners && slot->kind == kind ? slot : NULL;
}

static Slot *get(lua_State *L, int i, Kind kind) {
    if (lua_type(L, i) != LUA_TUSERDATA || lua_objlen(L, i) != sizeof(Handle))
        return NULL;
    return resolve(luaL_testudata(L, i, types[kind]), kind);
}

const Texture *game_texture_handle(lua_State *L, int i) {
    Slot *s = get(L, i, IMAGE);
    return s ? s->image : NULL;
}

const PropDef *game_prop_handle(lua_State *L, int i) {
    Slot *s = get(L, i, PROP);
    return s ? &s->prop : NULL;
}

static void drop(Slot *s) {
    if (--s->owners)
        return;
    free(s->name);
    if (s->kind == IMAGE)
        texture_release(s->image);
    else {
        texture_release(s->prop.image);
        texture_release(s->prop.mask);
    }
}

static void release(GameAssets *store, size_t index) {
    Slot *slot = &store->slots[index];
    drop(slot);
    if (!slot->owners && slot->generation != UINT64_MAX) {
        slot->next = store->free_slot;
        store->free_slot = index;
    }
}

static int release_handle(lua_State *L) {
    Handle *h = luaL_testudata(L, 1, types[IMAGE]);
    if (!h)
        h = luaL_checkudata(L, 1, types[PROP]);
    if (h->index && (resolve(h, IMAGE) || resolve(h, PROP))) {
        release(h->store, h->index);
        h->index = 0;
    }
    return 0;
}

static int pixels(lua_State *L) {
    const Texture *t = game_texture_handle(L, 1);
    if (!t)
        return luaL_error(L, "expected live image");
    lua_pushlstring(L, (const char *)t->pixels, (size_t)t->width * t->height);
    lua_pushinteger(L, t->width);
    lua_pushinteger(L, t->height);
    return 3;
}

static size_t *find(GameAssets *store, const char *name) {
    unsigned hash = 0;
    for (const char *s = name; *s; ++s)
        hash = hash * 31 + (uint8_t)*s;
    size_t *link = &store->names[hash % BUCKETS];
    while (*link && strcmp(store->slots[*link].name, name))
        link = &store->slots[*link].next;
    return link;
}

static Handle *handle(lua_State *L, GameAssets *store, Kind kind) {
    Handle *h = lua_newuserdata(L, sizeof *h);
    *h = (Handle){.store = store};
    luaL_getmetatable(L, types[kind]);
    lua_setmetatable(L, -2);
    return h;
}

// Reserve the Lua object first. A Lua allocation error must not leak an asset.
static Slot *create(lua_State *L, Kind kind, const char *name) {
    GameAssets *store = host(L)->assets;
    Handle *h = handle(L, store, kind);
    if (!store->free_slot && store->used + 1 >= store->capacity)
        store->slots = game_helpers_grow(L, store->slots, &store->capacity, sizeof *store->slots);
    size_t *link = name ? find(store, name) : NULL;
    if (link && *link)
        luaL_error(L, "duplicate asset '%s'", name);
    char *copy = name ? game_helpers_copy(L, name) : NULL;
    size_t i = store->free_slot;
    uint64_t generation = 1;
    if (i) {
        store->free_slot = store->slots[i].next;
        generation += store->slots[i].generation;
    } else
        i = ++store->used;
    Slot *slot = &store->slots[i];
    *slot = (Slot){.kind = kind, .owners = 1, .generation = generation, .name = copy};
    h->generation = slot->generation;
    h->index = i;
    if (link) {
        *link = i;
        ++slot->owners;
    }
    return slot;
}

// Shared startup images use the same handle and name lifecycle as private
// ones. The presentation catalog holds its own reference for the session.
static int push_image(lua_State *L, const uint8_t *pixels, size_t count, int w, int h, int arg) {
    Game *game = host(L);
    const char *name = lua_isnoneornil(L, arg) ? NULL : string(L, arg);
    if (!lua_isnoneornil(L, arg + 1))
        luaL_checktype(L, arg + 1, LUA_TBOOLEAN);
    bool shared = lua_toboolean(L, arg + 1);
    if (shared && (game->frozen || !name))
        return luaL_error(L, "shared images require a name during startup");
    Slot *slot = create(L, IMAGE, name);
    if (shared) {
        TextureId id = texture_next_id(game->textures);
        if (texture_register(game->textures, id, name, w, h, pixels, count)) {
            slot->image = texture_get(game->textures, id);
            texture_retain(slot->image);
        }
    } else
        slot->image = texture_image(w, h, pixels, count);
    if (!slot->image) {
        GameAssets *store = game->assets;
        size_t index = slot - store->slots;
        if (name) {
            *find(store, name) = 0;
            drop(slot);
        }
        release(store, index);
        return luaL_error(L, "invalid image, duplicate shared name or allocation failure");
    }
    return 1;
}

static int image_load(lua_State *L) {
    Game *game = host(L);
    lua_settop(L, 3); // Keep optional name and sharing flag below the PNG scratch.
    int width, height;
    ImageTarget target = lua_toboolean(L, 3) ? IMAGE_SHARED : IMAGE_PRIVATE;
    const uint8_t *pixels = game_image_read(L, game, 1, target, &width, &height);
    return push_image(L, pixels, (size_t)width * height, width, height, 2);
}

static int publish(lua_State *L) {
    GameAssets *store = host(L)->assets;
    const char *name = string(L, 1);
    Slot *s = get(L, 2, IMAGE);
    if (!s)
        s = get(L, 2, PROP);
    size_t *link = find(store, name);
    if (!s || *link || s->name)
        return luaL_error(L, "expected an unused name and an anonymous live asset");
    s->name = game_helpers_copy(L, name);
    s->next = 0;
    *link = s - store->slots;
    ++s->owners;
    return 0;
}

static int new_image(lua_State *L) {
    size_t count;
    luaL_checktype(L, 1, LUA_TSTRING);
    const uint8_t *data = (const uint8_t *)lua_tolstring(L, 1, &count);
    int w = number(L, 2, 1, UINT16_MAX), h = number(L, 3, 1, UINT16_MAX);
    return push_image(L, data, count, w, h, 4);
}

static int lookup(lua_State *L, Kind kind) {
    GameAssets *store = host(L)->assets;
    const char *name = string(L, 1);
    Handle *h = handle(L, store, kind);
    size_t index = *find(store, name);
    if (!index || store->slots[index].kind != kind) {
        lua_pushnil(L);
        return 1;
    }
    Slot *slot = &store->slots[index];
    ++slot->owners;
    h->index = index;
    h->generation = slot->generation;
    return 1;
}
static int find_image(lua_State *L) {
    return lookup(L, IMAGE);
}
static int find_prop(lua_State *L) {
    return lookup(L, PROP);
}

static int unpublish(lua_State *L) {
    GameAssets *store = host(L)->assets;
    size_t *link = find(store, string(L, 1)), index = *link;
    if (index) {
        Slot *s = &store->slots[index];
        *link = s->next;
        free(s->name);
        s->name = NULL;
        release(store, index);
    }
    lua_pushboolean(L, index != 0);
    return 1;
}

const Texture *game_assets_source(lua_State *L, int i) {
    const Texture *t = game_texture_handle(L, i);
    if (!t && lua_type(L, i) == LUA_TSTRING) {
        TextureCatalog *c = host(L)->textures;
        t = texture_get(c, texture_find(c, string(L, i)));
    }
    if (!t)
        luaL_error(L, "expected live image or shared image name");
    return t;
}

static int field(lua_State *L, int table, const char *key, int fallback, int max) {
    lua_getfield(L, table, key);
    int result = lua_isnil(L, -1) ? fallback : number(L, -1, 0, max);
    lua_pop(L, 1);
    return result;
}

static bool flag(lua_State *L, int table, const char *key, bool fallback) {
    lua_getfield(L, table, key);
    if (!lua_isnil(L, -1))
        luaL_checktype(L, -1, LUA_TBOOLEAN);
    bool result = lua_isnil(L, -1) ? fallback : lua_toboolean(L, -1);
    lua_pop(L, 1);
    return result;
}

static bool option(lua_State *L, int table, const char *key, const char *first,
                   const char *second) {
    lua_getfield(L, table, key);
    const char *s = lua_isnil(L, -1) ? first : string(L, -1);
    if (strcmp(s, first) && strcmp(s, second))
        luaL_error(L, "invalid %s", key);
    bool selected = !strcmp(s, second);
    lua_pop(L, 1);
    return selected;
}

void game_validate_fields(lua_State *L, int table, const char *const fields[]) {
    luaL_checktype(L, table, LUA_TTABLE);
    if (lua_getmetatable(L, table))
        luaL_error(L, "expected a plain table");
    lua_pushnil(L);
    while (lua_next(L, table)) {
        const char *key = string(L, -2);
        int i = 0;
        while (fields[i] && strcmp(fields[i], key))
            ++i;
        if (!fields[i])
            luaL_error(L, "unknown field '%s'", key);
        lua_pop(L, 1);
    }
}

void game_assets_cut_options(lua_State *L, int table, uint8_t *shards, uint8_t *fallback) {
    lua_getfield(L, table, "shards");
    *shards = lua_isnil(L, -1) ? 0 : number(L, -1, 2, CRACK_LIMIT);
    lua_pop(L, 1);
    lua_getfield(L, table, "fallback");
    *fallback = lua_isnil(L, -1) ? AIR : game_material_id(L, -1);
    if (!lua_isnil(L, -1) && !material_cut_shell(game_materials(L), *fallback))
        luaL_error(L, "fallback must be a supported solid");
    lua_pop(L, 1);
}

static PropDef parse_prop(lua_State *L, int table) {
    static const char *const fields[] = {"name",      "image",
                                         "mask",      "width",
                                         "height",    "pivot",
                                         "anchor",    "sample",
                                         "layer",     "fuse",
                                         "volume",    "liquid",
                                         "fill",      "material",
                                         "radius",    "reach",
                                         "collider",  "spin",
                                         "resistant", "damage_group",
                                         "tags",      "speed",
                                         "attach",    "burning",
                                         "cavity",    "roller_diameter",
                                         "cut",       "collide_while_anchored",
                                         NULL};
    game_validate_fields(L, table, fields);
    PropDef def = {0};
    lua_getfield(L, table, "image");
    if (!lua_isnil(L, -1))
        def.image = game_assets_source(L, -1);
    lua_getfield(L, table, "mask");
    if (!lua_isnil(L, -1))
        def.mask = game_assets_source(L, -1);
    lua_pop(L, 2);
    const Texture *base = def.mask ? def.mask : def.image;
    def.width = field(L, table, "width", base ? base->width : 0, UINT16_MAX);
    def.height = field(L, table, "height", base ? base->height : 0, UINT16_MAX);
    def.bottom = option(L, table, "pivot", "center", "bottom_center");
    def.rooted = option(L, table, "anchor", "none", "bottom");
    def.tile = option(L, table, "sample", "stretch", "tile");
    def.background = option(L, table, "layer", "foreground", "background");
    def.pass_through = !flag(L, table, "collide_while_anchored", true);
    if (def.pass_through && (!def.rooted || !def.background))
        luaL_error(L, "collide_while_anchored=false requires a bottom-anchored background prop");
    def.fuse = field(L, table, "fuse", 0, UINT8_MAX);
    def.radius = field(L, table, "radius", 0, MAX_BLAST_RADIUS);
    def.reach = field(L, table, "reach", 0, MAX_BLAST_REACH);
    def.volume = field(L, table, "volume", 0, UINT16_MAX);
    def.fill = field(L, table, "fill", 0, UINT8_MAX);
    def.cavity = flag(L, table, "cavity", false);
    def.circle = option(L, table, "collider", "mask", "circle");
    def.roller_diameter = field(L, table, "roller_diameter", 0, PROP_MAX_ROLLER_DIAMETER);
    def.spin = flag(L, table, "spin", false);
    def.damage_group = field(L, table, "damage_group", 0, UINT8_MAX);
    def.resistant = flag(L, table, "resistant", def.fuse != 0);
    def.materials = game_materials(L);
    lua_getfield(L, table, "cut");
    if (!lua_isnil(L, -1)) {
        static const char *const cut_fields[] = {"radius", "shards", "fallback", NULL};
        int cut = lua_gettop(L);
        game_validate_fields(L, cut, cut_fields);
        lua_getfield(L, cut, "radius");
        def.cut.radius = number(L, -1, 1, MAX_BLAST_REACH);
        lua_pop(L, 1);
        game_assets_cut_options(L, cut, &def.cut.shards, &def.cut.fallback);
    }
    lua_pop(L, 1);
    def.tags = game_material_tags(L, table);
    lua_getfield(L, table, "material");
    def.material = lua_isnil(L, -1) ? def.materials->prop : game_material_id(L, -1);
    lua_pop(L, 1);
    if (!material_solid(def.materials, def.material))
        luaL_error(L, "expected a solid prop material");
    if (def.materials->cells[def.material].burn && !def.materials->flame)
        luaL_error(L, "flammable props require a flame");
    def.speed = field(L, table, "speed", 0, UINT8_MAX);
    def.attach = flag(L, table, "attach", false);
    def.burning = flag(L, table, "burning", false);
    lua_getfield(L, table, "liquid");
    if (!lua_isnil(L, -1)) {
        const char *s = string(L, -1);
        def.random_liquid = !strcmp(s, "random");
        def.liquid = def.random_liquid ? AIR : game_material_id(L, -1);
        if (!def.random_liquid && !material_liquid(def.materials, def.liquid))
            luaL_error(L, "unknown liquid");
    }
    lua_pop(L, 1);
    if (!rigid_valid_prop(&def))
        luaL_error(L, "invalid prop dimensions, mask or components");
    return def;
}

static int new_prop(lua_State *L) {
    PropDef def = parse_prop(L, 1);
    lua_getfield(L, 1, "name");
    Slot *s = create(L, PROP, lua_isnil(L, -1) ? NULL : string(L, -1));
    texture_retain(def.image);
    texture_retain(def.mask);
    s->prop = def;
    return 1;
}

static int bind_projectile(lua_State *L) {
    Game *game = host(L);
    if (game->frozen || !prop_bind_projectile(game->textures, game_prop_handle(L, 1)))
        return luaL_error(L, "expected an unbound projectile at startup");
    return 0;
}

// Lua's length operator can stop at any hole. Count every key so a
// malformed array cannot silently select only a prefix of the definitions.
int game_assets_array_length(lua_State *L, int index, int limit) {
    luaL_checktype(L, index, LUA_TTABLE);
    if (lua_getmetatable(L, index))
        luaL_error(L, "expected a plain array");
    int count = 0, last = 0;
    lua_pushvalue(L, index);
    lua_pushnil(L);
    while (lua_next(L, -2)) {
        int key = number(L, -2, 1, limit);
        if (key > last)
            last = key;
        ++count;
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    if (!count || count != last)
        luaL_error(L, "expected a nonempty array without gaps");
    return count;
}

static int array_integer(lua_State *L, int index, int min, int max) {
    lua_rawgeti(L, -1, index);
    int value = number(L, -1, min, max);
    lua_pop(L, 1);
    return value;
}

static StartArea start_area(lua_State *L, int index) {
    if (game_assets_array_length(L, index, 4) != 4)
        luaL_error(L, "expected {x, y, width, height}");
    lua_pushvalue(L, index);
    StartArea area;
    area.x = array_integer(L, 1, 0, ROOM_W - 1);
    area.y = array_integer(L, 2, 0, ROOM_H - 1);
    area.width = array_integer(L, 3, 1, ROOM_W - area.x);
    area.height = array_integer(L, 4, 1, ROOM_H - area.y);
    lua_pop(L, 1);
    return area;
}

static void push_area(lua_State *L, const char *key, StartArea area) {
    const int values[] = {area.x, area.y, area.width, area.height};
    lua_createtable(L, 4, 0);
    for (int i = 0; i < 4; ++i) {
        lua_pushinteger(L, values[i]);
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, key);
}

int game_assets_read_layout(lua_State *L, Game *game) {
    const WorldLayout *layout = texture_layout(game->textures);
    if (!layout || game->role != GAME_HOST)
        return 0;
    lua_createtable(L, 0, 2);
    push_area(L, "initial", layout->initial);
    push_area(L, "delayed", layout->delayed);
    return 1;
}

void game_assets_set_layout(lua_State *L, Game *game, int value) {
    static const char *const fields[] = {"initial", "delayed", NULL};
    require_host(L, game);
    if (game->frozen || texture_layout(game->textures))
        luaL_error(L, "world layout already set or frozen");
    game_validate_fields(L, value, fields);
    lua_getfield(L, value, "initial");
    lua_getfield(L, value, "delayed");
    WorldLayout layout;
    layout.initial = start_area(L, -2);
    layout.delayed = lua_isnil(L, -1) ? layout.initial : start_area(L, -1);
    lua_pop(L, 2);
    texture_set_layout(game->textures, &layout);
}

static const char *const presentation_fields[] = {"spray_width", "spray_height", "parallax_x",
                                                  "parallax_y",  "flash_hold",   NULL};

static int read_presentation(lua_State *L) {
    if (lua_type(L, 2) != LUA_TSTRING)
        return 0;
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    Presentation v = texture_presentation(game->textures);
    const int values[] = {v.spray_w, v.spray_h, v.parallax_x, v.parallax_y, v.flash_hold};
    size_t length;
    const char *key = lua_tolstring(L, 2, &length);
    for (size_t i = 0; i < sizeof values / sizeof *values; ++i) {
        if (strlen(presentation_fields[i]) == length &&
            !memcmp(key, presentation_fields[i], length)) {
            lua_pushinteger(L, values[i]);
            return 1;
        }
    }
    return 0;
}

void game_assets_set_presentation(lua_State *L, Game *game, int value) {
    require_host(L, game);
    if (game->frozen)
        luaL_error(L, "presentation is frozen");
    Presentation v = texture_presentation(game->textures);
    game_validate_fields(L, value, presentation_fields);
    v.spray_w = field(L, value, "spray_width", v.spray_w, UINT8_MAX);
    v.spray_h = field(L, value, "spray_height", v.spray_h, UINT8_MAX);
    v.parallax_x = field(L, value, "parallax_x", v.parallax_x, UINT8_MAX);
    v.parallax_y = field(L, value, "parallax_y", v.parallax_y, UINT8_MAX);
    v.flash_hold = field(L, value, "flash_hold", v.flash_hold, UINT8_MAX);
    if (!texture_valid_presentation(v))
        luaL_error(L, "invalid stencil size, parallax or flash duration");
    texture_set_presentation(game->textures, v);
}

// The second upvalue is either the table of indexed roles or the first role in a series.
static int binding_role(lua_State *L) {
    if (lua_istable(L, lua_upvalueindex(2))) {
        const char *key = string(L, 2);
        if (!strcmp(key, "spray"))
            return TEXTURE_SPRAY;
        if (!strcmp(key, "robe"))
            return TEXTURE_ROBE;
        return 0;
    }
    int base = (int)lua_tointeger(L, lua_upvalueindex(2));
    return base + number(L, 2, 1, base == TEXTURE_SKY ? SKY_TILES : FLASH_CELS) - 1;
}

static int read_binding(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    int role = binding_role(L);
    if (!role) {
        lua_rawget(L, lua_upvalueindex(2));
        if (lua_isnil(L, -1))
            return luaL_error(L, "unknown texture role");
        return 1;
    }
    TextureId id = texture_binding(game->textures, role);
    if (!id)
        return 0;
    lua_pushinteger(L, id);
    return 1;
}

static int write_binding(lua_State *L) {
    Game *game = host(L);
    if (game->frozen)
        return luaL_error(L, "bindings are frozen");
    int role = binding_role(L);
    if (!role)
        return luaL_error(L, "expected spray, robe or an indexed sky or flash texture");
    TextureCatalog *c = game->textures;
    TextureId id;
    switch (lua_type(L, 3)) {
    case LUA_TNIL:
        texture_bind(c, role, 0);
        return 0;
    case LUA_TNUMBER:
        id = number(L, 3, 1, UINT16_MAX);
        break;
    case LUA_TSTRING:
        id = texture_find(c, string(L, 3));
        break;
    default: {
        const Texture *handle = game_texture_handle(L, 3);
        id = handle ? handle->id : 0;
        break;
    }
    }
    const Texture *image = texture_get(c, id);
    if (!image)
        return luaL_error(L, "expected a shared image");
    int side = role >= TEXTURE_FLASH                             ? FLASH_SIDE
               : role >= TEXTURE_SKY && role <= TEXTURE_SKY_LAST ? SKY_TILE
                                                                 : 0;
    if (side && (image->width != side || image->height != side))
        return luaL_error(L, "wrong image dimensions for texture role");
    texture_bind(c, role, id);
    return 0;
}

void game_assets_bindings(lua_State *L, Game *game) {
    static const luaL_Reg methods[] = {
        {"__index", read_binding}, {"__newindex", write_binding}, {NULL, NULL}};
    lua_newtable(L);
    lua_pushinteger(L, TEXTURE_SKY);
    game_helpers_indexed_value(L, game, "sky", methods);
    lua_pushinteger(L, TEXTURE_FLASH);
    game_helpers_indexed_value(L, game, "flash", methods);
    game_helpers_indexed_value(L, game, "binding", methods);
}

static int bind_placement(lua_State *L) {
    Game *game = host(L);
    TextureCatalog *c = game->textures;
    int id = number(L, 1, PLACEMENT_FIRST, PLACEMENT_LAST);
    if (game->frozen || prop_placement(c, id))
        return luaL_error(L, "placement ID unavailable");
    const PropDef *source = game_prop_handle(L, 2);
    if (!lua_isnoneornil(L, 3))
        luaL_checktype(L, 3, LUA_TBOOLEAN);
    bool allow_background = lua_toboolean(L, 3);
    if (!source || source->speed || (allow_background && (source->background || source->cavity)))
        return luaL_error(L, "expected a live placement prop with a compatible layer");
    PropDef def = *source;
    def.allow_background = allow_background;
    TextureId added = 0;
    if (def.mask && !def.mask->id) {
        const uint8_t *pixels = def.mask->pixels;
        int width = def.mask->width, height = def.mask->height;
        uint8_t scaled[PROP_MAX_PIXELS];
        if ((size_t)width * height > TEXTURE_PIXELS) {
            // Only the sampled footprint has to fit in a shared preview.
            // Keep the original image for art, which may use tiled sampling.
            width = def.width;
            height = def.height;
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x)
                    scaled[y * width + x] = texture_sample(def.mask, x, y, width, height);
            pixels = scaled;
        }
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "preview-%d", id);
        added = texture_next_id(c);
        if (!texture_register(c, added, name, width, height, pixels, (size_t)width * height))
            return luaL_error(L, "cannot publish preview mask");
        if (def.image == def.mask && pixels == def.mask->pixels)
            def.image = texture_get(c, added);
        def.mask = texture_get(c, added);
    }
    if (!prop_bind(c, id, &def)) {
        if (added)
            texture_retire(c, added);
        return luaL_error(L, "cannot bind prop");
    }
    lua_pushinteger(L, id);
    return 1;
}

void game_assets_rules_version(lua_State *L, Game *game, int value) {
    require_host(L, game);
    if (game->frozen)
        luaL_error(L, "game rules are frozen");
    luaL_checktype(L, value, LUA_TSTRING);
    size_t length;
    const char *version = lua_tolstring(L, value, &length);
    luaL_argcheck(L, length && !memchr(version, 0, length), value, "invalid rules version");
    uint64_t hash = length;
    for (size_t i = 0; i < length; ++i)
        hash = sim_mix(hash, (uint8_t)version[i]);
    game->assets->rules = hash;
}

void game_assets_register(lua_State *L, Game *game) {
    static const luaL_Reg functions[] = {{"image_load", image_load},
                                         {"publish", publish},
                                         {"bind_projectile", bind_projectile},
                                         {"image", new_image},
                                         {"prop", new_prop},
                                         {"find_image", find_image},
                                         {"find_prop", find_prop},
                                         {"unpublish", unpublish},
                                         {"bind_placement", bind_placement},
                                         {NULL, NULL}};
    if (game->role == GAME_HOST) {
        game->assets = calloc(1, sizeof(GameAssets));
        if (!game->assets)
            luaL_error(L, "cannot allocate asset store");
        lua_newuserdata(L, 0);
        lua_newtable(L);
        lua_pushlightuserdata(L, game);
        lua_pushcclosure(L, read_presentation, 1);
        lua_setfield(L, -2, "__index");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "__metatable");
        lua_setmetatable(L, -2);
        lua_setfield(L, -2, "presentation");
    }
    for (int i = IMAGE; i <= PROP; ++i) {
        luaL_newmetatable(L, types[i]);
        lua_pushcfunction(L, release_handle);
        lua_setfield(L, -2, "__gc");
        lua_pushcfunction(L, release_handle);
        lua_setfield(L, -2, "release");
        if (i == IMAGE) {
            lua_pushcfunction(L, pixels);
            lua_setfield(L, -2, "pixels");
        }
        lua_pushvalue(L, -1);
        lua_setfield(L, -2, "__index");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "__metatable");
        lua_pop(L, 1);
    }
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, functions, 1);
}

static uint64_t mask_digest(uint64_t h, const Texture *t) {
    if (!t)
        return sim_mix(h, 0);
    h = sim_mix(sim_mix(h, t->width), t->height);
    for (unsigned i = 0; i < (unsigned)t->width * t->height; ++i)
        h = sim_mix(h, !!t->pixels[i]);
    return h;
}

uint64_t game_assets_prop_hash(uint64_t h, const PropDef *p) {
    h = sim_mix(sim_mix(h, p->width), p->height);
    const uint8_t fields[] = {p->bottom,        p->rooted,       p->background, p->allow_background,
                              p->circle,        p->spin,         p->radius,     p->reach,
                              p->resistant,     p->damage_group, p->material,   p->fuse,
                              p->random_liquid, p->liquid,       p->fill,       p->speed,
                              p->attach,        p->burning,      p->cut.radius, p->cut.shards,
                              p->cut.fallback};
    for (size_t i = 0; i < sizeof fields; ++i)
        h = sim_mix(h, fields[i]);
    if (p->roller_diameter)
        h = sim_mix(h, p->roller_diameter);
    if (p->pass_through)
        h = sim_mix(h, p->pass_through);
    return mask_digest(sim_mix(sim_mix(h, p->tags), p->volume | (uint32_t)p->cavity << 16),
                       p->mask);
}

bool game_assets_freeze(Game *game) {
    GameAssets *a = game->assets;
    unsigned callbacks = game_play_freeze(game);
    if (!game_map_freeze(game))
        return false;
    uint64_t hash = sim_mix(game_map_hash(game), a->rules);
    hash = sim_mix(sim_mix(hash, callbacks), material_catalog(game->textures)->hash);
    TextureCatalog *c = game->textures;
    for (int i = 0; i < 2; ++i) {
        const PropDef *p = prop_projectile(c, i);
        if (p)
            hash = game_assets_prop_hash(sim_mix(hash, i), p);
    }
    for (int id = PLACEMENT_FIRST; id <= PLACEMENT_LAST; ++id) {
        const PropDef *def = prop_placement(c, id);
        if (def)
            hash = game_assets_prop_hash(sim_mix(hash, id), def);
    }
    const WorldLayout *layout = texture_layout(c);
    if (layout) {
        for (int i = 0; i < 2; ++i) {
            StartArea a = i ? layout->delayed : layout->initial;
            hash = sim_mix(sim_mix(hash, a.x), a.y);
            hash = sim_mix(sim_mix(hash, a.width), a.height);
        }
    }
    texture_set_rules(c, hash);
    game->frozen = true;
    return true;
}

void game_assets_close(Game *game) {
    GameAssets *store = game->assets;
    if (!store)
        return;

    for (size_t i = 1; i <= store->used; ++i) {
        Slot *s = &store->slots[i];
        if (s->owners) {
            s->owners = 1;
            drop(s);
        }
    }
    free(store->slots);
    free(store);
}
