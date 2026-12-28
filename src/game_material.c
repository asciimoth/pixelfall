#include "game_material.h"
#include "game_assets.h"
#include "game_helpers.h"
#include "game_play.h"

#include <lauxlib.h>
#include <string.h>

const Materials *game_materials(lua_State *L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "pixelfall.materials");
    const Materials *m = lua_touserdata(L, -1);
    lua_pop(L, 1);
    return m;
}

static const char *name(lua_State *L, int i) {
    const char *s = game_helpers_string(L, i);
    if (!s || !*s || strlen(s) >= NAME_BYTES)
        luaL_error(L, "expected a name of 1 to %d bytes", NAME_BYTES - 1);
    return s;
}

uint8_t game_material_find(lua_State *L, const Materials *m, const char *s) {
    for (int i = 0; i <= m->count; ++i)
        if (!strcmp(m->names[i], s))
            return i;
    return luaL_error(L, "unknown material '%s'", s);
}

uint8_t game_material_id(lua_State *L, int i) {
    return game_material_find(L, game_materials(L), name(L, i));
}

const char *game_material_name(lua_State *L, uint8_t cell) {
    const Materials *m = game_materials(L);
    if (cell > m->count)
        luaL_error(L, "unknown material byte");
    return m->names[cell];
}

static int integer(lua_State *L, int t, const char *key, int fallback, int min, int max) {
    lua_getfield(L, t, key);
    int n = lua_isnil(L, -1) ? fallback : game_play_integer(L, -1, min, max);
    lua_pop(L, 1);
    return n;
}

static bool flag(lua_State *L, int t, const char *key) {
    lua_getfield(L, t, key);
    if (!lua_isnil(L, -1))
        luaL_checktype(L, -1, LUA_TBOOLEAN);
    bool value = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return value;
}

static uint8_t reference(lua_State *L, const Materials *m, int t, const char *key,
                         uint8_t fallback) {
    lua_getfield(L, t, key);
    uint8_t c = lua_isnil(L, -1) ? fallback : game_material_find(L, m, name(L, -1));
    lua_pop(L, 1);
    return c;
}

static uint64_t tag(lua_State *L, const Materials *m, const char *s) {
    for (int i = 0; i < m->tag_count; ++i)
        if (!strcmp(s, m->tag_names[i]))
            return UINT64_C(1) << i;
    return luaL_error(L, "undeclared tag '%s'", s);
}

static uint64_t tags(lua_State *L, const Materials *m, int t, const char *key) {
    lua_getfield(L, t, key);
    int n = lua_isnil(L, -1) ? 0 : game_assets_array_length(L, -1, TAG_LIMIT);
    uint64_t mask = 0;
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, -1, i);
        mask |= tag(L, m, name(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return mask;
}

uint64_t game_material_tags(lua_State *L, int t) {
    return tags(L, game_materials(L), t, "tags");
}

MaterialSet game_material_selector(lua_State *L, const Materials *m, int t, const char *key) {
    lua_getfield(L, t, key);
    const char *s = game_helpers_string(L, -1);
    if (!s || !*s || strlen(s + (*s == '#')) >= NAME_BYTES)
        luaL_error(L, "expected a material name or #tag for '%s'", key);
    MaterialSet selected = {0};
    if (*s == '#') {
        uint64_t bit = tag(L, m, s + 1);
        for (int i = 1; i <= m->count; ++i)
            if (m->tags[i] & bit)
                material_add(&selected, i);
    } else
        material_add(&selected, game_material_find(L, m, s));
    uint64_t any = 0;
    for (int i = 0; i < MATERIAL_WORDS; ++i)
        any |= selected.words[i];
    if (!any || (selected.words[0] & 1))
        luaL_error(L, "empty material selector '%s'", s);
    lua_pop(L, 1);
    return selected;
}

static void reactions(lua_State *L, Materials *m) {
    static const char *const fields[] = {"source", "target", "self", "other", "one_in", NULL};
    lua_getfield(L, 1, "reactions");
    int n = lua_isnil(L, -1) ? 0 : game_assets_array_length(L, -1, 1024);
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, -1, i);
        int t = lua_gettop(L);
        game_validate_fields(L, t, fields);
        MaterialSet sources = game_material_selector(L, m, t, "source"),
                    targets = game_material_selector(L, m, t, "target");
        Reaction r = {.self = reference(L, m, t, "self", BARRIER),
                      .other = reference(L, m, t, "other", BARRIER),
                      .odds = integer(L, t, "one_in", 1, 1, 255)};
        if (r.self == BARRIER && r.other == BARRIER)
            luaL_error(L, "reaction needs a product");
        for (int j = 0; j < MATERIAL_WORDS; ++j) {
            while (sources.words[j]) {
                int a = j * 64 + work_pop(&sources.words[j]);
                m->cells[a].reactive = m->cells[a].neighbors = true;
                for (int k = 0; k < MATERIAL_WORDS; ++k) {
                    uint64_t remaining = targets.words[k];
                    while (remaining) {
                        int b = k * 64 + work_pop(&remaining);
                        if (m->pairs[a][b].odds)
                            luaL_error(L, "overlapping reaction");
                        m->pairs[a][b] = r;
                        if (!material_liquid(m, b))
                            m->props[a].liquid_only = false;
                    }
                }
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
}

static void contacts(lua_State *L, Materials *m) {
    static const char *const fields[] = {"source", "player", "prop", "effect", "one_in", NULL};
    static const char *const effects[] = {"burn", "quench", "erase", NULL};
    lua_getfield(L, 1, "contacts");
    m->contact_count = lua_isnil(L, -1) ? 0 : game_assets_array_length(L, -1, CONTACT_LIMIT);
    for (int i = 0; i < m->contact_count; ++i) {
        lua_rawgeti(L, -1, i + 1);
        int t = lua_gettop(L);
        game_validate_fields(L, t, fields);
        Contact *c = &m->contacts[i];
        MaterialSet sources = game_material_selector(L, m, t, "source");
        lua_getfield(L, t, "player");
        lua_getfield(L, t, "prop");
        c->player = !lua_isnil(L, -2);
        if (c->player == !lua_isnil(L, -1))
            luaL_error(L, "choose player or prop");
        c->targets = tag(L, m, name(L, c->player ? -2 : -1));
        lua_pop(L, 2);
        lua_getfield(L, t, "effect");
        name(L, -1);
        c->effect = 1 + luaL_checkoption(L, -1, NULL, effects);
        if ((c->player && c->effect == CONTACT_ERASE) ||
            (!c->player &&
             (c->effect == CONTACT_QUENCH || (c->effect == CONTACT_BURN && !m->flame))))
            luaL_error(L, "invalid contact effect for target");
        c->odds = integer(L, t, "one_in", 1, 1, 255);
        for (int j = 0; j < MATERIAL_WORDS; ++j)
            while (sources.words[j]) {
                int id = 64 * j + work_pop(&sources.words[j]);
                m->contact_rules[id] |= UINT64_C(1) << i;
                if (!c->player)
                    m->cells[id].prop_source = true;
            }
        lua_pop(L, 2);
    }
    lua_pop(L, 1);
}

static uint8_t ink(lua_State *L, int t, const char *key, uint8_t fallback) {
    lua_getfield(L, t, key);
    const char *s = lua_isnil(L, -1) ? NULL : name(L, -1);
    if (s && (s[1] || !texture_is_paint((uint8_t)*s)))
        luaL_error(L, "expected a paint byte");
    uint8_t result = s ? (uint8_t)*s : fallback;
    lua_pop(L, 1);
    return result;
}

enum { MAP_COLOR_DISABLED = 0x1000001 };

// Assign IDs in array order before resolving any product names.
static void declare(lua_State *L, Materials *m, int i, int t) {
    static const char *const fields[] = {"name",
                                         "type",
                                         "color",
                                         "alpha",
                                         "density",
                                         "tags",
                                         "lifetime",
                                         "expire",
                                         "burn",
                                         "one_in",
                                         "hit",
                                         "melt",
                                         "cool",
                                         "hot",
                                         "quench",
                                         "float",
                                         "stain",
                                         "edge",
                                         "stain_one_in",
                                         "random",
                                         "surface",
                                         "pattern",
                                         "conduct",
                                         "heat_cost",
                                         "map_color",
                                         "no_cut_prop",
                                         "detach_min_pixels",
                                         "hardness",
                                         "deform",
                                         "crack",
                                         "shard_material",
                                         "shard_min_pixels",
                                         NULL};
    static const char *const kinds[] = {"solid",  "powder",    "liquid", "gas",
                                        "source", "explosive", NULL};
    game_validate_fields(L, t, fields);
    lua_getfield(L, t, "name");
    const char *s = name(L, -1);
    if (*s == '#' || !strcmp(s, "random"))
        luaL_error(L, "reserved material name");
    for (int j = 0; j < i; ++j)
        if (!strcmp(m->names[j], s))
            luaL_error(L, "duplicate material '%s'", s);
    strcpy(m->names[i], s);
    lua_pop(L, 1);
    lua_getfield(L, t, "type");
    name(L, -1);
    int kind = 1 + luaL_checkoption(L, -1, NULL, kinds);
    lua_pop(L, 1);
    int ticks = integer(L, t, "lifetime", 0, 1, 255);
    Material *a = &m->cells[i];
    *a = (Material){.lifetime = ticks,
                    .kind = kind,
                    .pool = i,
                    .density = integer(L, t, "density", kind == POWDER ? 150 : 100, 1, 255),
                    .color = integer(L, t, "color", 0xffffff, 0, 0xffffff),
                    .alpha = integer(L, t, "alpha", 255, 0, 255),
                    .ignition = integer(L, t, "one_in", 1, 1, 255),
                    .conduct = flag(L, t, "conduct"),
                    .heat_cost = integer(L, t, "heat_cost", 64, 1, UINT8_MAX - 1 - HEAT_RESERVE),
                    .hot = flag(L, t, "hot"),
                    .quench = flag(L, t, "quench"),
                    .floating = flag(L, t, "float"),
                    .stain = ink(L, t, "stain", 0),
                    .stain_odds = integer(L, t, "stain_one_in", 1, 1, 255)};
    m->props[i].no_cut_prop = flag(L, t, "no_cut_prop");
    if (m->props[i].no_cut_prop && kind != SOLID)
        luaL_error(L, "no_cut_prop requires a solid");
    m->props[i].detach_min_pixels = integer(L, t, "detach_min_pixels", 0, 1, PROP_MAX_PIXELS);
    if (m->props[i].detach_min_pixels) {
        if (!material_cut_shell(m, i))
            luaL_error(L, "detach_min_pixels requires a solid without no_cut_prop");
        m->detachable = true;
    }
    m->props[i].hardness = integer(L, t, "hardness", kind == SOLID, 1, 255);
    m->props[i].deform = flag(L, t, "deform");
    m->props[i].crack = integer(L, t, "crack", 0, 2, CRACK_LIMIT);
    if (m->props[i].crack && m->props[i].deform)
        luaL_error(L, "crack and deform are mutually exclusive");
    m->props[i].liquid_only = !a->hot;
    if (kind != SOLID && (m->props[i].hardness || m->props[i].deform || m->props[i].crack))
        luaL_error(L, "prop damage settings require a solid");
    lua_getfield(L, t, "map_color");
    if (lua_isboolean(L, -1)) {
        if (!lua_toboolean(L, -1))
            m->map_colors[i] = MAP_COLOR_DISABLED;
    } else if (!lua_isnil(L, -1)) {
        uint32_t key = game_play_integer(L, -1, 0, 0xffffff) + 1;
        for (int j = 1; j < i; ++j)
            if (m->map_colors[j] == key)
                luaL_error(L, "duplicate map_color for '%s' and '%s'", m->names[j], m->names[i]);
        m->map_colors[i] = key;
    }
    lua_pop(L, 1);
    static const char *const patterns[] = {"plain", "brick", "plank", NULL};
    lua_getfield(L, t, "pattern");
    if (!lua_isnil(L, -1)) {
        name(L, -1);
        a->pattern = luaL_checkoption(L, -1, NULL, patterns);
    }
    lua_pop(L, 1);
    if (kind != SOLID && (a->floating || a->pattern))
        luaL_error(L, "float and surface patterns require a solid");
    a->surface = integer(L, t, "surface", -1, 0, 0xffffff);
    a->edge = ink(L, t, "edge", a->stain);
    a->neighbors = a->conduct || a->hot || kind == SOURCE;
    a->reactive = ticks || a->neighbors;
    if (ticks && (kind == SOLID || kind == EXPLOSIVE || kind == SOURCE))
        luaL_error(L, "lifetime needs a mobile type");
    if (kind == SOLID && !m->solid)
        m->solid = i;
    if (kind == POWDER && !m->powder)
        m->powder = i;
    lua_getfield(L, t, "random");
    bool random = lua_isnil(L, -1) || flag(L, t, "random");
    if (kind != LIQUID && (!lua_isnil(L, -1) || a->stain))
        luaL_error(L, "random and stain require a liquid");
    lua_pop(L, 1);
    if (kind == LIQUID) {
        if (!m->liquid)
            m->liquid = i;
        if (random)
            m->liquids[m->liquid_count++] = i;
        for (int j = 1; j < i; ++j) {
            const Material *b = &m->cells[j];
            if (b->kind == LIQUID && a->density == b->density) {
                a->pool = b->pool;
                material_add(&m->mixes[i], j);
                material_add(&m->mixes[j], i);
            }
        }
    }
    if (kind == LIQUID && a->pool != m->liquid && !m->secondary) {
        m->secondary = a->pool;
        m->lighter = a->density < m->cells[m->liquid].density ? a->pool : m->liquid;
    }
    m->tags[i] = tags(L, m, t, "tags");
}

static uint64_t hash_name(uint64_t h, const char *s) {
    do
        h = sim_mix(h, (uint8_t)*s);
    while (*s++);
    return h;
}

// Explicit keys have already claimed their colors. Defaults take remaining
// colors in declaration order, so materials can share a display color.
static void default_map_colors(Materials *m) {
    for (int i = 1; i <= m->count; ++i) {
        if (m->map_colors[i] == MAP_COLOR_DISABLED) {
            m->map_colors[i] = 0;
        } else if (!m->map_colors[i]) {
            uint32_t key = m->cells[i].color + 1;
            int j = 1;
            while (j <= m->count && m->map_colors[j] != key)
                ++j;
            if (j > m->count)
                m->map_colors[i] = key;
        }
    }
}

static uint64_t fingerprint(const Materials *m) {
    uint64_t h = sim_mix(m->prop, m->flame);
    h = sim_mix(h, m->vapor);
    for (int i = 0; i < m->tag_count; ++i)
        h = hash_name(h, m->tag_names[i]);
    for (int i = 0; i < PLAYERS; ++i)
        h = sim_mix(h, m->players[i]);
    for (int i = 0; i < m->liquid_count; ++i)
        h = sim_mix(h, m->liquids[i]);
    for (int i = 1; i <= m->count; ++i) {
        const Material *a = &m->cells[i];
        h = hash_name(sim_mix(h, m->tags[i]), m->names[i]);
        h = sim_mix(h, m->contact_rules[i]);
        h = sim_mix(h, m->props[i].hardness | m->props[i].deform << 8 | m->props[i].crack << 9 |
                           m->props[i].no_cut_prop << 14 | m->props[i].detach_min_pixels << 15);
        if (m->props[i].shard_material)
            h = sim_mix(h, m->props[i].shard_material | m->props[i].shard_min_pixels << 8);
        const uint32_t fields[] = {a->kind,    a->lifetime,  a->density,
                                   a->burn,    a->ignition,  a->hit,
                                   a->melt,    a->cool,      a->expire,
                                   a->conduct, a->heat_cost, a->hot,
                                   a->quench,  a->floating,  a->kind == LIQUID && a->alpha < 255,
                                   a->stain,   a->edge,      a->stain_odds};
        for (size_t k = 0; k < sizeof fields / sizeof *fields; ++k)
            h = sim_mix(h, fields[k]);
        for (int j = 1; j <= m->count; ++j) {
            Reaction r = m->pairs[i][j];
            h = sim_mix(h, r.self | r.other << 8 | r.odds << 16);
        }
    }
    for (int i = 0; i < m->contact_count; ++i) {
        Contact c = m->contacts[i];
        h = sim_mix(sim_mix(h, c.targets), c.effect | c.odds << 8 | c.player << 16);
    }
    return h;
}

static int define(lua_State *L) {
    static const char *const fields[] = {"materials", "tags",  "players", "reactions", "contacts",
                                         "prop",      "flame", "vapor",   NULL};
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (game->frozen || game->name[0] || game_materials(L)->count)
        return luaL_error(L, "define materials once during init.lua");
    game_validate_fields(L, 1, fields);
    // Stage on the Lua stack so pcall can retry after a validation error.
    Materials *m = lua_newuserdata(L, sizeof *m);
    *m = *material_catalog(NULL);
    lua_getfield(L, 1, "tags");
    m->tag_count = lua_isnil(L, -1) ? 0 : game_assets_array_length(L, -1, TAG_LIMIT);
    for (int i = 0; i < m->tag_count; ++i) {
        lua_rawgeti(L, -1, i + 1);
        const char *s = name(L, -1);
        if (*s == '#')
            luaL_error(L, "declare tags without #");
        for (int j = 0; j < i; ++j)
            if (!strcmp(s, m->tag_names[j]))
                luaL_error(L, "duplicate tag");
        strcpy(m->tag_names[i], s);
        if (!strcmp(s, "slippery"))
            m->slippery = UINT64_C(1) << i;
        if (!strcmp(s, "wash"))
            m->wash = UINT64_C(1) << i;
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    lua_getfield(L, 1, "players");
    if (!lua_isnil(L, -1)) {
        int n = game_assets_array_length(L, -1, PLAYERS);
        for (int i = 0; i < n; ++i) {
            lua_rawgeti(L, -1, i + 1);
            static const char *const keys[] = {"tags", NULL};
            game_validate_fields(L, lua_gettop(L), keys);
            m->players[i] = tags(L, m, lua_gettop(L), "tags");
            lua_pop(L, 1);
        }
        for (int i = n; i < PLAYERS; ++i)
            m->players[i] = m->players[0];
    }
    lua_pop(L, 1);
    lua_getfield(L, 1, "materials");
    m->count = game_assets_array_length(L, -1, MATERIAL_LIMIT);
    for (int i = 1; i <= m->count; ++i) {
        lua_rawgeti(L, -1, i);
        declare(L, m, i, lua_gettop(L));
        lua_pop(L, 1);
    }
    default_map_colors(m);
    m->prop = reference(L, m, 1, "prop", m->solid);
    m->flame = reference(L, m, 1, "flame", 0);
    m->vapor = reference(L, m, 1, "vapor", 0);
    if ((m->prop && !material_solid(m, m->prop)) ||
        (m->flame && (!m->cells[m->flame].hot || m->cells[m->flame].kind != GAS ||
                      m->cells[m->flame].lifetime < 2)) ||
        (m->vapor && m->cells[m->vapor].kind != GAS))
        luaL_error(L, "invalid prop, flame or vapor");
    for (int i = 1; i <= m->count; ++i) {
        lua_rawgeti(L, -1, i);
        int t = lua_gettop(L);
        Material *a = &m->cells[i];
        a->burn = reference(L, m, t, "burn", 0);
        a->hit = reference(L, m, t, "hit", 0);
        a->melt = reference(L, m, t, "melt", 0);
        a->cool = reference(L, m, t, "cool", 0);
        a->expire = reference(L, m, t, "expire", BARRIER);
        uint8_t shard = reference(L, m, t, "shard_material", BARRIER);
        int minimum = integer(L, t, "shard_min_pixels", 0, 1, PROP_MAX_PIXELS);
        if (shard != BARRIER) {
            if (!m->props[i].crack || (!material_powder(m, shard) && !material_liquid(m, shard)))
                luaL_error(L, "shard_material requires crack and must name a powder or liquid");
            m->props[i].shard_material = shard;
            m->props[i].shard_min_pixels = minimum ? minimum : SHARD_MIN_PIXELS;
        } else if (minimum)
            luaL_error(L, "shard_min_pixels requires shard_material");
        if ((a->expire != BARRIER) != (a->lifetime != 0))
            luaL_error(L, "lifetime and expire must be specified together");
        if ((a->kind == SOURCE || a->kind == EXPLOSIVE) && !m->flame)
            luaL_error(L, "expected flame");
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    // Check both directions only after all product names have been resolved.
    for (int i = 1; i <= m->count; ++i) {
        const Material *a = &m->cells[i];
        if (!a->conduct)
            continue;
        const Material *solid = &m->cells[a->cool];
        bool melts = a->kind == SOLID && material_liquid(m, a->melt);
        bool freezes =
            a->kind == LIQUID && solid->kind == SOLID && solid->conduct && solid->melt == i;
        if (a->hot || a->lifetime || (!melts && !freezes))
            luaL_error(L, "conduct needs a solid with a liquid melt or its liquid with cool, "
                          "without hot or lifetime");
    }
    reactions(L, m);
    contacts(L, m);
    // The opacity threshold affects picking through liquids. Exact colors
    // matter for matching viewers but stay out of the simulation digest.
    m->hash = fingerprint(m);
    m->network_hash = m->hash;
    for (int i = 1; i <= m->count; ++i) {
        const Material *a = &m->cells[i];
        m->network_hash =
            sim_mix(sim_mix(m->network_hash, a->color | (uint32_t)a->alpha << 24), a->surface);
        m->network_hash = sim_mix(m->network_hash, a->pattern);
    }
    material_install(game->textures, m);
    return 0;
}

void game_material_register(lua_State *L, Game *game) {
    lua_pushlightuserdata(L, (void *)material_catalog(game->textures));
    lua_setfield(L, LUA_REGISTRYINDEX, "pixelfall.materials");
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, define, 1);
    lua_setfield(L, -2, "define_materials");
}
