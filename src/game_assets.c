#include "game_assets.h"
#include "game_helpers.h"
#include "game_map.h"
#include "game_image.h"
#include "log.h"

#include <lauxlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COMMANDS = 256, BUCKETS = 256 };
typedef enum { IMAGE, PROP } Kind;
typedef struct {
    uint64_t generation;
    unsigned owners, next;
    char name[TEXTURE_NAME + 1];
    Kind kind;
    union {
        const Texture *image;
        PropDef prop;
    };
} Slot;

typedef struct {
    uint64_t instance;
    int x, y;
    bool remove;
    PropDef def;
} Command;

typedef struct GameAssets {
    Slot slots[TEXTURE_LIMIT + 1];
    unsigned free_slot, used, names[BUCKETS];
    bool running;
    uint64_t tick;
    unsigned count;
    Command commands[COMMANDS];
    ScriptState state;
    int on_tick, on_prop; // Registry references held until lua_close.
    uint64_t rules;
    bool writing;
    size_t pending_size;
    uint8_t pending[SCRIPT_BYTES];
} GameAssets;

typedef struct {
    GameAssets *store;
    uint64_t generation;
    unsigned index;
} Handle;

static const char *const types[] = {"pixelfall.image", "pixelfall.prop"};

static Game *host(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (game->role != GAME_HOST)
        luaL_error(L, "host assets are unavailable on clients");
    return game;
}

static const char *string(lua_State *L, int i) {
    size_t n;
    luaL_checktype(L, i, LUA_TSTRING);
    const char *s = lua_tolstring(L, i, &n);
    luaL_argcheck(L, n && n <= TEXTURE_NAME && !memchr(s, 0, n), i, "invalid name");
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
    if (s->kind == IMAGE)
        texture_release(s->image);
    else {
        texture_release(s->prop.image);
        texture_release(s->prop.mask);
    }
}

static void release(GameAssets *store, unsigned index) {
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

static unsigned *find(GameAssets *store, const char *name) {
    unsigned hash = 0;
    for (const char *s = name; *s; ++s)
        hash = hash * 31 + (uint8_t)*s;
    unsigned *link = &store->names[hash % BUCKETS];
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
    // Reclaim unreachable userdata before reporting a live capacity error.
    if (!store->free_slot && store->used == TEXTURE_LIMIT)
        lua_gc(L, LUA_GCCOLLECT, 0);
    unsigned *link = name ? find(store, name) : NULL;
    if (link && *link)
        luaL_error(L, "duplicate asset '%s'", name);
    if (!store->free_slot && store->used == TEXTURE_LIMIT)
        luaL_error(L, "asset pool full");
    unsigned i = store->free_slot;
    if (i)
        store->free_slot = store->slots[i].next;
    else
        i = ++store->used;
    Slot *slot = &store->slots[i];
    *slot = (Slot){.kind = kind, .owners = 1, .generation = slot->generation + 1};
    h->generation = slot->generation;
    h->index = i;
    if (link) {
        strcpy(slot->name, name);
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
        unsigned index = slot - store->slots;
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
    size_t length;
    luaL_checktype(L, 1, LUA_TSTRING);
    const char *path = lua_tolstring(L, 1, &length);
    luaL_argcheck(L, length && !memchr(path, 0, length), 1, "expected a path without NUL");
    int width, height;
    const char *error = game_image_read(game, path, &width, &height);
    if (error)
        return luaL_error(L, "cannot load image '%s': %s", path, error);
    return push_image(L, game->image_buffer, (size_t)width * height, width, height, 2);
}

static int publish(lua_State *L) {
    GameAssets *store = host(L)->assets;
    const char *name = string(L, 1);
    Slot *s = get(L, 2, IMAGE);
    if (!s)
        s = get(L, 2, PROP);
    unsigned *link = find(store, name);
    if (!s || *link || s->name[0])
        return luaL_error(L, "expected an unused name and an anonymous live asset");
    strcpy(s->name, name);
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
    unsigned index = *find(store, name);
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
    unsigned *link = find(store, string(L, 1)), index = *link;
    if (index) {
        Slot *s = &store->slots[index];
        *link = s->next;
        s->name[0] = 0;
        release(store, index);
    }
    lua_pushboolean(L, index != 0);
    return 1;
}

static const Texture *source(lua_State *L, int i) {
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

PropDef game_parse_prop(lua_State *L, int table,
                        const Texture *(*resolve_image)(lua_State *, int, void *), void *context) {
    static const char *const fields[] = {
        "name",     "image", "mask",      "width",  "height", "pivot",    "anchor", "sample",
        "layer",    "fuse",  "volume",    "liquid", "fill",   "material", "radius", "reach",
        "collider", "spin",  "resistant", "speed",  "attach", "burning",  NULL};
    game_validate_fields(L, table, fields);
    PropDef def = {0};
    lua_getfield(L, table, "image");
    if (!lua_isnil(L, -1))
        def.image = resolve_image(L, -1, context);
    lua_getfield(L, table, "mask");
    if (!lua_isnil(L, -1))
        def.mask = resolve_image(L, -1, context);
    lua_pop(L, 2);
    const Texture *base = def.mask ? def.mask : def.image;
    def.width = field(L, table, "width", base ? base->width : 0, UINT16_MAX);
    def.height = field(L, table, "height", base ? base->height : 0, UINT16_MAX);
    def.bottom = option(L, table, "pivot", "center", "bottom_center");
    def.rooted = option(L, table, "anchor", "none", "bottom");
    def.tile = option(L, table, "sample", "stretch", "tile");
    def.background = option(L, table, "layer", "foreground", "background");
    def.fuse = field(L, table, "fuse", 0, UINT8_MAX);
    def.radius = field(L, table, "radius", 0, 64);
    def.reach = field(L, table, "reach", 0, 128);
    def.volume = field(L, table, "volume", 0, UINT16_MAX);
    def.fill = field(L, table, "fill", 0, UINT8_MAX);
    def.circle = option(L, table, "collider", "mask", "circle");
    def.spin = flag(L, table, "spin", false);
    def.resistant = flag(L, table, "resistant", def.fuse != 0);
    def.material = option(L, table, "material", "wood", "rock") ? ROCK : WOOD;
    def.speed = field(L, table, "speed", 0, 16);
    def.attach = flag(L, table, "attach", false);
    def.burning = flag(L, table, "burning", false);
    lua_getfield(L, table, "liquid");
    if (!lua_isnil(L, -1)) {
        const char *s = string(L, -1);
        def.random_liquid = !strcmp(s, "random");
        def.liquid = !strcmp(s, "water")   ? WATER
                     : !strcmp(s, "blood") ? BLOOD
                     : !strcmp(s, "oil")   ? OIL
                                           : AIR;
        if (!def.liquid && !def.random_liquid)
            luaL_error(L, "unknown liquid");
    }
    lua_pop(L, 1);
    if (!rigid_valid_prop(&def))
        luaL_error(L, "invalid prop dimensions, mask or components");
    return def;
}

static const Texture *host_source(lua_State *L, int index, void *context) {
    (void)context;
    return source(L, index);
}

static int new_prop(lua_State *L) {
    PropDef def = game_parse_prop(L, 1, host_source, NULL);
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
static int array_length(lua_State *L, int index, int limit) {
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
    if (array_length(L, index, 4) != 4)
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

static int world_layout(lua_State *L) {
    Game *game = host(L);
    if (game->frozen || texture_layout(game->textures))
        return luaL_error(L, "world layout already set or frozen");
    int centers = array_length(L, 1, PLAYERS);
    if (centers != 1 && centers != PLAYERS)
        return luaL_error(L, "expected one spawn center or one per player");
    WorldLayout layout;
    layout.initial = start_area(L, 2);
    layout.delayed = lua_isnoneornil(L, 3) ? layout.initial : start_area(L, 3);
    for (int i = 0; i < PLAYERS; ++i) {
        lua_rawgeti(L, 1, centers == 1 ? 1 : i + 1);
        if (array_length(L, -1, 2) != 2)
            return luaL_error(L, "expected spawn center {x, y}");
        Origin center;
        center.x = array_integer(L, 1, PLAYER_W / 2, ROOM_W - PLAYER_W / 2);
        center.y = array_integer(L, 2, PLAYER_H / 2, ROOM_H - PLAYER_H / 2);
        lua_pop(L, 1);
        for (int j = 0; j < 2; ++j) {
            StartArea a = j ? layout.delayed : layout.initial;
            if (center.x - PLAYER_W / 2 < a.x || center.x + PLAYER_W / 2 > a.x + a.width ||
                center.y - PLAYER_H / 2 < a.y || center.y + PLAYER_H / 2 > a.y + a.height)
                return luaL_error(L, "spawn outside initial area");
        }
        layout.centers[i] = center;
    }
    texture_set_layout(game->textures, &layout);
    return 0;
}

static int presentation(lua_State *L) {
    Game *game = host(L);
    if (game->frozen)
        return luaL_error(L, "presentation is frozen");
    static const char *const fields[] = {"spray_width", "spray_height", "parallax_x",
                                         "parallax_y",  "flash_hold",   NULL};
    game_validate_fields(L, 1, fields);
    Presentation v = texture_presentation(game->textures);
    v.spray_w = field(L, 1, "spray_width", v.spray_w, UINT8_MAX);
    v.spray_h = field(L, 1, "spray_height", v.spray_h, UINT8_MAX);
    v.parallax_x = field(L, 1, "parallax_x", v.parallax_x, UINT8_MAX);
    v.parallax_y = field(L, 1, "parallax_y", v.parallax_y, UINT8_MAX);
    v.flash_hold = field(L, 1, "flash_hold", v.flash_hold, UINT8_MAX);
    if (!texture_valid_presentation(v))
        return luaL_error(L, "invalid stencil size, parallax or flash duration");
    texture_set_presentation(game->textures, v);
    return 0;
}

static int bind_texture(lua_State *L) {
    Game *game = host(L);
    if (game->frozen)
        return luaL_error(L, "bindings are frozen");
    const char *key = string(L, 1);
    int role = 0;
    if (!strcmp(key, "spray"))
        role = TEXTURE_SPRAY;
    if (!strcmp(key, "robe"))
        role = TEXTURE_ROBE;
    if (!strcmp(key, "sky"))
        role = TEXTURE_SKY + number(L, 3, 1, SKY_TILES) - 1;
    if (!strcmp(key, "flash"))
        role = TEXTURE_FLASH + number(L, 3, 1, FLASH_CELS) - 1;
    TextureCatalog *c = game->textures;
    const Texture *handle_image = game_texture_handle(L, 2);
    TextureId id = handle_image                    ? handle_image->id
                   : lua_type(L, 2) == LUA_TNUMBER ? number(L, 2, 1, UINT16_MAX)
                                                   : texture_find(c, string(L, 2));
    const Texture *image = texture_get(c, id);
    if (!role || !image)
        return luaL_error(L, "unknown role or shared image");
    int side = role >= TEXTURE_FLASH                             ? FLASH_SIDE
               : role >= TEXTURE_SKY && role <= TEXTURE_SKY_LAST ? SKY_TILE
                                                                 : 0;
    if (side && (image->width != side || image->height != side))
        return luaL_error(L, "wrong image dimensions for %s", key);
    texture_bind(c, role, id);
    return 0;
}

static int tool_key(lua_State *L, const char *key) {
    lua_getfield(L, 3, key);
    int value = lua_isnil(L, -1) ? 0 : number(L, -1, TOOL_FIRST_CUSTOM, TOOL_LAST_CUSTOM);
    lua_pop(L, 1);
    return value;
}

static int bind_tool(lua_State *L) {
    Game *game = host(L);
    TextureCatalog *c = game->textures;
    if (game->frozen)
        return luaL_error(L, "tool list is frozen");
    const char *label = string(L, 1);
    if (strlen(label) > PROP_LABEL)
        return luaL_error(L, "tool label too long");
    for (const char *s = label; *s; ++s)
        if (*s < 32 || *s > 126)
            return luaL_error(L, "expected printable tool label");
    PropTool binding = {.count = 1, .color = 0x89df91};
    strcpy(binding.label, label);
    int tool = 0;
    bool background = false;
    if (lua_istable(L, 3)) {
        static const char *const keys[] = {"slot",  "position",   "alternate",
                                           "color", "background", NULL};
        game_validate_fields(L, 3, keys);
        tool = tool_key(L, "slot");
        binding.position = field(L, 3, "position", 0, UINT8_MAX);
        binding.alternate = tool_key(L, "alternate");
        binding.color = field(L, 3, "color", binding.color, 0xffffff);
        background = flag(L, 3, "background", false);
    } else if (!lua_isnoneornil(L, 3))
        tool = number(L, 3, TOOL_FIRST_CUSTOM, TOOL_LAST_CUSTOM);
    if (!tool) {
        tool = TOOL_FIRST_CUSTOM;
        while (tool <= TOOL_LAST_CUSTOM && prop_binding(c, tool))
            ++tool;
    }
    if (!frame_places_prop(tool) || prop_binding(c, tool) || binding.alternate == tool)
        return luaL_error(L, "unavailable placement tool");
    bool variants = lua_istable(L, 2);
    if (variants)
        binding.count = array_length(L, 2, MAX_RADIUS);
    for (int i = 0; i < binding.count; ++i) {
        if (variants)
            lua_rawgeti(L, 2, i + 1);
        const PropDef *p = game_prop_handle(L, variants ? -1 : 2);
        if (!p || p->speed || (background && p->background))
            return luaL_error(L, "expected a live placement prop with a compatible layer");
        binding.variants[i] = *p;
        binding.variants[i].allow_background = background;
        if (variants)
            lua_pop(L, 1);
    }
    TextureId added[MAX_RADIUS];
    int count = 0;
    for (int i = 0; i < binding.count; ++i) {
        PropDef *def = &binding.variants[i];
        if (!def->mask || def->mask->id)
            continue;
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "preview-%d-%d", tool, i + 1);
        TextureId id = texture_next_id(c);
        if (!texture_register(c, id, name, def->mask->width, def->mask->height, def->mask->pixels,
                              (size_t)def->mask->width * def->mask->height)) {
            while (count)
                texture_retire(c, added[--count]);
            return luaL_error(L, "cannot publish preview mask");
        }
        added[count++] = id;
        if (def->image == def->mask)
            def->image = texture_get(c, id);
        def->mask = texture_get(c, id);
    }
    if (!prop_bind(c, tool, &binding))
        return luaL_error(L, "cannot bind prop");
    lua_pushinteger(L, tool);
    return 1;
}

static GameAssets *queue(lua_State *L) {
    GameAssets *store = host(L)->assets;
    if (!store->running || store->count == COMMANDS)
        luaL_error(L, "placement outside host tick or command buffer full");
    return store;
}

static int spawn(lua_State *L) {
    GameAssets *a = queue(L);
    const PropDef *def = game_prop_handle(L, 1);
    if (!def)
        return luaL_error(L, "expected live prop");
    Command cmd = {.def = *def};
    cmd.x = number(L, 2, INT32_MIN, INT32_MAX);
    cmd.y = number(L, 3, INT32_MIN, INT32_MAX);
    if (!lua_isnoneornil(L, 4))
        cmd.def.image = source(L, 4);
    // Tick and emission order are independent of storage and Lua collection.
    if (a->tick > UINT64_MAX / (COMMANDS + 1))
        return luaL_error(L, "instance range exhausted");
    cmd.instance = (a->tick - 1) * (COMMANDS + 1) + a->count + 1;
    game_helpers_push_seed(L, cmd.instance);
    texture_retain(cmd.def.mask);
    texture_retain(cmd.def.image);
    a->commands[a->count++] = cmd;
    return 1;
}

static int destroy(lua_State *L) {
    GameAssets *a = queue(L);
    uint64_t id;
    if (!game_helpers_read_seed(L, 1, &id) || !id)
        return luaL_error(L, "invalid prop instance");
    a->commands[a->count++] = (Command){.instance = id, .remove = true};
    return 0;
}

static void clear(GameAssets *a) {
    for (unsigned i = 0; i < a->count; ++i) {
        texture_release(a->commands[i].def.mask);
        texture_release(a->commands[i].def.image);
    }
    a->count = 0;
}

static int script_state(lua_State *L) {
    GameAssets *a = host(L)->assets;
    if (!a->running)
        return luaL_error(L, "state is available during gameplay callbacks");
    if (!lua_gettop(L)) {
        const uint8_t *data = a->writing ? a->pending : a->state.bytes;
        size_t size = a->writing ? a->pending_size : a->state.size;
        lua_pushlstring(L, (const char *)data, size);
        return 1;
    }
    luaL_checktype(L, 1, LUA_TSTRING);
    size_t n;
    const char *data = lua_tolstring(L, 1, &n);
    if (n > SCRIPT_BYTES)
        return luaL_error(L, "script state too large");
    memcpy(a->pending, data, n);
    a->pending_size = n;
    a->writing = true;
    return 0;
}

static int rules_version(lua_State *L) {
    Game *game = host(L);
    if (game->frozen)
        return luaL_error(L, "game rules are frozen");
    const char *version = string(L, 1);
    uint64_t hash = strlen(version);
    while (*version)
        hash = sim_mix(hash, (uint8_t)*version++);
    game->assets->rules = hash;
    return 0;
}

static int callbacks(lua_State *L) {
    GameAssets *a = lua_touserdata(L, 1);
    if (a->on_prop != LUA_REFNIL)
        for (size_t i = 0; i < a->state.events.count; ++i) {
            RigidEvent e = a->state.events.items[i];
            lua_rawgeti(L, LUA_REGISTRYINDEX, a->on_prop);
            game_helpers_push_seed(L, e.instance);
            lua_pushstring(L, e.exploded ? "exploded" : "fractured");
            lua_pushinteger(L, e.fragments);
            lua_call(L, 3, 0);
        }
    if (a->on_tick != LUA_REFNIL) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, a->on_tick);
        game_helpers_push_seed(L, a->tick);
        lua_call(L, 1, 0);
    }
    return 0;
}

static bool dispatch(void *context, World *const worlds[], int count, RigidStore *cold,
                     uint64_t tick) {
    Game *game = context;
    GameAssets *a = game->assets;
    a->tick = tick;
    a->writing = false;
    a->running = true;
    bool ok = lua_cpcall(game->lua, callbacks, a) == 0;
    a->running = false;
    if (!ok) {
        const char *error = lua_tostring(game->lua, -1);
        log_write(LOG_ERROR, "host script: %s", error ? error : "callback error");
        lua_pop(game->lua, 1);
        clear(a);
        return false;
    }
    a->state.events.count = 0;
    for (int j = 0; j < count; ++j) {
        sim_begin_edits(worlds[j]);
        rigid_bind_events(worlds[j], &a->state.events);
    }
    for (unsigned i = 0; ok && i < a->count; ++i) {
        Command *cmd = &a->commands[i];
        if (cmd->remove && cold)
            rigid_destroy_frozen(cold, cmd->instance);
        for (int j = 0; ok && j < count; ++j) {
            World *w = worlds[j];
            if (cmd->remove) {
                ok = rigid_destroy_prop(w, cmd->instance);
                continue;
            }
            int64_t x = (int64_t)cmd->x - w->origin.x, y = (int64_t)cmd->y - w->origin.y;
            if (x < 0 || x >= ROOM_W || y < 0 || y >= ROOM_H ||
                sim_marked(&w->excluded, sim_tile(x, y)))
                continue;
            ok = rigid_spawn_prop(w, &cmd->def, x, y, cmd->instance);
            break;
        }
    }
    if (ok && a->writing) {
        memcpy(a->state.bytes, a->pending, a->pending_size);
        a->state.size = a->pending_size;
    }
    clear(a);
    return ok;
}

void game_assets_attach(Game *game, Session *s) {
    GameAssets *a = game->assets;
    if (a && game->frozen && (a->on_tick != LUA_REFNIL || a->on_prop != LUA_REFNIL)) {
        s->script = dispatch;
        s->script_context = game;
        s->script_state = &a->state;
    }
}

void game_assets_register(lua_State *L, Game *game) {
    static const luaL_Reg functions[] = {{"state", script_state},
                                         {"rules_version", rules_version},
                                         {"presentation", presentation},
                                         {"world_layout", world_layout},
                                         {"image_load", image_load},
                                         {"publish", publish},
                                         {"bind_projectile", bind_projectile},
                                         {"image", new_image},
                                         {"prop", new_prop},
                                         {"find_image", find_image},
                                         {"find_prop", find_prop},
                                         {"unpublish", unpublish},
                                         {"bind_texture", bind_texture},
                                         {"bind_tool", bind_tool},
                                         {"spawn", spawn},
                                         {"destroy", destroy},
                                         {NULL, NULL}};
    if (game->role == GAME_HOST) {
        game->assets = calloc(1, sizeof(GameAssets));
        if (!game->assets)
            luaL_error(L, "cannot allocate asset store");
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

uint64_t game_prop_hash(uint64_t h, const PropDef *p) {
    h = sim_mix(sim_mix(h, p->width), p->height);
    const uint8_t fields[] = {
        p->bottom, p->rooted, p->background, p->allow_background, p->circle, p->spin,
        p->radius, p->reach,  p->resistant,  p->material,         p->fuse,   p->random_liquid,
        p->liquid, p->fill,   p->speed,      p->attach,           p->burning};
    for (size_t i = 0; i < sizeof fields; ++i)
        h = sim_mix(h, fields[i]);
    return mask_digest(sim_mix(h, p->volume), p->mask);
}

static int callback_ref(lua_State *L, const char *name) {
    lua_getfield(L, -1, name);
    if (!lua_isnil(L, -1) && !lua_isfunction(L, -1))
        luaL_error(L, "game.%s must be a function or nil", name);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

bool game_assets_freeze(Game *game) {
    // Dispatch exactly the functions selected for this recording, even if
    // a window callback subsequently changes the Lua globals.
    lua_State *L = game->lua;
    lua_getglobal(L, "game");
    luaL_checktype(L, -1, LUA_TTABLE);
    GameAssets *a = game->assets;
    a->on_tick = callback_ref(L, "on_tick");
    a->on_prop = callback_ref(L, "on_prop");
    lua_pop(L, 1);
    if (!game_map_freeze(game))
        return false;
    uint64_t hash = sim_mix(game_map_hash(game), a->rules);
    hash = sim_mix(hash, (a->on_tick != LUA_REFNIL) + 2 * (a->on_prop != LUA_REFNIL));
    TextureCatalog *c = game->textures;
    for (int i = 0; i < 2; ++i) {
        const PropDef *p = prop_projectile(c, i);
        if (p)
            hash = game_prop_hash(sim_mix(hash, i), p);
    }
    for (int tool = TOOL_FIRST_CUSTOM; tool <= TOOL_LAST_CUSTOM; ++tool) {
        const PropTool *binding = prop_binding(c, tool);
        if (!binding)
            continue;
        if (binding->alternate && !prop_binding(c, binding->alternate)) {
            log_write(LOG_ERROR, "Unbound alternate placement tool %d", binding->alternate);
            return false;
        }
        hash = sim_mix(sim_mix(hash, tool), binding->count);
        for (int i = 0; i < binding->count; ++i)
            hash = game_prop_hash(hash, &binding->variants[i]);
    }
    const WorldLayout *layout = texture_layout(c);
    if (layout) {
        for (int i = 0; i < PLAYERS; ++i)
            hash = sim_mix(sim_mix(hash, layout->centers[i].x), layout->centers[i].y);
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
    clear(store);
    for (unsigned i = 1; i <= store->used; ++i) {
        Slot *s = &store->slots[i];
        if (s->owners) {
            s->owners = 1;
            drop(s);
        }
    }
    free(store);
}
