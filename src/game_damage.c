#include "game_damage.h"
#include "game_assets.h"
#include "game_helpers.h"
#include "game_play.h"
#include "log.h"

#include <lauxlib.h>
#include <string.h>

static const char *const names[] = {
    [DAMAGE_KICK] = "kick",     [DAMAGE_FALL] = "fall", [DAMAGE_ARROW] = "arrow",
    [DAMAGE_IMPACT] = "impact", [DAMAGE_BURN] = "burn", [DAMAGE_BLAST] = "blast",
    [DAMAGE_MANUAL] = NULL,
};

enum { CARVE_ONLY = -1 };

typedef struct {
    bool override;
    unsigned sources;
    int handlers; // Zero for none, CARVE_ONLY for native, positive registry ref for a list.
} Rule;

typedef struct {
    uint64_t id;
    Rule rule;
} Instance;

// Count registrations separately so e.g. a player handler never turns on prop collisions.
typedef struct {
    size_t sources[DAMAGE_MANUAL];
    size_t handlers;
} Registrations;

struct GameDamage {
    Rule players[PLAYERS + 1]; // Last entry applies to every player.
    Rule props[UINT8_MAX + 1]; // Entry zero applies to every prop.
    Instance *instances;
    size_t count, capacity;
    int storage;
    Registrations player_rules, prop_rules;
};

static size_t lower_bound(const GameDamage *rules, uint64_t id) {
    size_t lo = 0, hi = rules->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (rules->instances[mid].id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

// Keep the sparse instance list in VM-owned storage. A failed growth leaves the old list rooted.
static void reserve(lua_State *L, GameDamage *rules) {
    if (rules->count < rules->capacity)
        return;
    if (rules->capacity > SIZE_MAX / sizeof(Instance) / 2)
        luaL_error(L, "too many damage overrides");
    size_t capacity = rules->capacity ? rules->capacity * 2 : 16;
    Instance *items = lua_newuserdata(L, capacity * sizeof *items);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    // A Lua finalizer may have registered rules during allocation.
    if (rules->capacity >= capacity) {
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        return;
    }
    if (rules->instances) {
        memcpy(items, rules->instances, rules->count * sizeof *items);
        luaL_unref(L, LUA_REGISTRYINDEX, rules->storage);
    }
    rules->instances = items;
    rules->capacity = capacity;
    rules->storage = ref;
}

static bool named(lua_State *L, int index, const char *name) {
    return lua_type(L, index) == LUA_TSTRING && lua_objlen(L, index) == strlen(name) &&
           !strcmp(lua_tostring(L, index), name);
}

static Rule *scope(lua_State *L, GameDamage *rules, bool *player, uint64_t *instance) {
    *player = true;
    if (lua_type(L, 1) == LUA_TNUMBER)
        return &rules->players[game_play_integer(L, 1, 0, PLAYERS - 1)];
    if (named(L, 1, "players"))
        return &rules->players[PLAYERS];
    *player = false;
    if (named(L, 1, "props"))
        return &rules->props[0];
    if (lua_istable(L, 1)) {
        static const char *const fields[] = {"group", NULL};
        game_validate_fields(L, 1, fields);
        lua_getfield(L, 1, "group");
        int group = game_play_integer(L, -1, 1, UINT8_MAX);
        lua_pop(L, 1);
        return &rules->props[group];
    }
    if (!game_helpers_read_seed(L, 1, instance) || !*instance)
        luaL_error(L, "invalid damage scope");
    return NULL;
}

static unsigned read_sources(lua_State *L, bool player, int top) {
    unsigned mask = 0;
    for (int i = 2; i <= top; ++i) {
        luaL_checktype(L, i, LUA_TSTRING);
        int kind = luaL_checkoption(L, i, NULL, names);
        luaL_argcheck(L, named(L, i, names[kind]) && kind != (player ? DAMAGE_BLAST : DAMAGE_FALL),
                      i, "invalid source for damage scope");
        mask |= 1u << kind;
    }
    return mask;
}

// Validate the whole replacement before releasing any previous callback.
static int read_handlers(lua_State *L, bool player, int top) {
    if (top == 1)
        return 0;
    bool custom = false;
    for (int i = 2; i <= top; ++i) {
        if (lua_isfunction(L, i))
            custom = true;
        else if (player || !named(L, i, "carve"))
            return luaL_argerror(L, i, "invalid damage handler");
    }
    if (!custom)
        return CARVE_ONLY;
    lua_createtable(L, top - 1, 0);
    for (int i = 2; i <= top; ++i) {
        lua_pushvalue(L, i);
        lua_rawseti(L, -2, i - 1);
    }
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

static int configure(lua_State *L, bool sources) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    if (game->role != GAME_HOST)
        return luaL_error(L, "only the host can configure damage");
    if (game->frozen)
        game_play_context(L);
    GameDamage *rules = lua_touserdata(L, lua_upvalueindex(2));
    uint64_t id = 0;
    bool player;
    Rule *rule = scope(L, rules, &player, &id);
    int top = lua_gettop(L);
    bool reset = top == 2 && lua_isnil(L, 2);
    if (id && !reset && (sources || top > 1))
        reserve(L, rules);
    unsigned mask = sources && !reset ? read_sources(L, player, top) : 0;
    int handlers = !sources && !reset ? read_handlers(L, player, top) : 0;
    size_t index = 0;
    if (id) {
        index = lower_bound(rules, id);
        Instance *items = rules->instances;
        if (index == rules->count || items[index].id != id) {
            if (reset || (!sources && !handlers))
                return 0;
            if (rules->count == rules->capacity) {
                if (handlers > 0)
                    luaL_unref(L, LUA_REGISTRYINDEX, handlers);
                return luaL_error(L, "damage overrides changed during registration");
            }
            memmove(items + index + 1, items + index, (rules->count - index) * sizeof *items);
            ++rules->count;
            items[index] = (Instance){.id = id};
        }
        rule = &items[index].rule;
    }

    Registrations *registered = player ? &rules->player_rules : &rules->prop_rules;
    if (sources) {
        for (int i = 0; i < DAMAGE_MANUAL; ++i) {
            registered->sources[i] -= (rule->sources >> i) & 1;
            registered->sources[i] += (mask >> i) & 1;
        }
        rule->sources = mask;
        rule->override = !reset;
    } else {
        registered->handlers -= rule->handlers != 0;
        registered->handlers += handlers != 0;
        if (rule->handlers > 0)
            luaL_unref(L, LUA_REGISTRYINDEX, rule->handlers);
        rule->handlers = handlers;
    }
    if (id && !rule->override && !rule->handlers) {
        --rules->count;
        memmove(rules->instances + index, rules->instances + index + 1,
                (rules->count - index) * sizeof *rules->instances);
    }
    return 0;
}

static int damage_sources(lua_State *L) {
    return configure(L, true);
}

static int damage_handlers(lua_State *L) {
    return configure(L, false);
}

GameDamage *game_damage_register(lua_State *L, Game *game) {
    static const luaL_Reg functions[] = {
        {"damage_sources", damage_sources}, {"damage_handlers", damage_handlers}, {NULL, NULL}};
    lua_pushlightuserdata(L, game);
    GameDamage *rules = lua_newuserdata(L, sizeof *rules);
    memset(rules, 0, sizeof *rules);
    // Host dispatch retains this pointer even if Lua replaces its global game table.
    lua_pushvalue(L, -1);
    luaL_ref(L, LUA_REGISTRYINDEX);
    luaL_setfuncs(L, functions, 2);
    return rules;
}

static unsigned enabled(const Registrations *registered) {
    if (!registered->handlers)
        return 0;
    unsigned mask = 0;
    for (int i = 0; i < DAMAGE_MANUAL; ++i)
        if (registered->sources[i])
            mask |= 1u << i;
    return mask;
}

void game_damage_sources(const GameDamage *rules, DamageSink *sink) {
    sink->players = enabled(&rules->player_rules);
    sink->props = enabled(&rules->prop_rules);
}

bool game_damage_active(const GameDamage *rules) {
    return rules->player_rules.handlers || rules->prop_rules.handlers;
}

typedef struct {
    Origin origin;
    const DamageEvent *event;
    int chain[3]; // Player or instance, optional group, then category.
    bool carve;
} Dispatch;

static void number(lua_State *L, const char *key, double n) {
    lua_pushnumber(L, n);
    lua_setfield(L, -2, key);
}

static void push_event(lua_State *L, Origin origin, const DamageEvent *e) {
    lua_createtable(L, 0, 14);
    bool manual = e->kind == DAMAGE_MANUAL;
    lua_pushboolean(L, manual);
    lua_setfield(L, -2, "manual");
    lua_pushstring(L, manual ? e->name : names[e->kind]);
    lua_setfield(L, -2, "kind");
    game_helpers_push_seed(L, e->tick);
    lua_setfield(L, -2, "tick");
    number(L, "amount", e->amount);
    number(L, "x", (double)origin.x + e->x);
    number(L, "y", (double)origin.y + e->y);
    lua_pushstring(L, e->slot >= 0 ? "player" : "prop");
    lua_setfield(L, -2, "target");
    if (e->slot >= 0)
        number(L, "slot", e->slot);
    else {
        number(L, "piece", e->piece);
        number(L, "group", e->group);
        if (e->instance) {
            game_helpers_push_seed(L, e->instance);
            lua_setfield(L, -2, "instance");
        }
    }
    if (e->source_slot >= 0)
        number(L, "source_slot", e->source_slot);
    if (e->source_piece)
        number(L, "source_piece", e->source_piece);
    if (e->source_instance) {
        game_helpers_push_seed(L, e->source_instance);
        lua_setfield(L, -2, "source_instance");
    }
    if (e->kind == DAMAGE_ARROW) {
        lua_pushboolean(L, e->burning);
        lua_setfield(L, -2, "burning");
    }
}

static int deliver(lua_State *L) {
    Dispatch *d = lua_touserdata(L, 1);
    push_event(L, d->origin, d->event);
    for (int i = 0; i < 3; ++i) {
        int ref = d->chain[i];
        if (ref <= 0) {
            d->carve |= ref == CARVE_ONLY;
            continue;
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        int count = (int)lua_objlen(L, -1);
        for (int j = 1; j <= count; ++j) {
            lua_rawgeti(L, -1, j);
            if (lua_isfunction(L, -1)) {
                lua_pushvalue(L, 2);
                lua_call(L, 1, 1);
                if (!lua_isnil(L, -1)) {
                    if (!lua_isboolean(L, -1))
                        return luaL_error(L, "damage handler must return nil or a boolean");
                    if (!lua_toboolean(L, -1))
                        return 0;
                }
            } else
                d->carve = true;
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    return 0;
}

bool game_damage_emit(GameDamage *rules, lua_State *L, World *w, const DamageEvent *event,
                      bool *carve) {
    *carve = false;
    const Rule *chain[3] = {0};
    if (event->slot >= 0) {
        chain[0] = &rules->players[event->slot];
        chain[2] = &rules->players[PLAYERS];
    } else {
        if (event->instance) {
            size_t i = lower_bound(rules, event->instance);
            if (i < rules->count && rules->instances[i].id == event->instance)
                chain[0] = &rules->instances[i].rule;
        }
        if (event->group)
            chain[1] = &rules->props[event->group];
        chain[2] = &rules->props[0];
    }

    Dispatch d = {.origin = w->origin, .event = event};
    unsigned sources = 0;
    bool custom = false, native = false;
    for (int i = 2; i >= 0; --i) {
        if (!chain[i])
            continue;
        if (chain[i]->override)
            sources = chain[i]->sources;
        int ref = d.chain[i] = chain[i]->handlers;
        custom |= ref > 0;
        native |= ref == CARVE_ONLY;
    }
    if (event->kind != DAMAGE_MANUAL && !(sources & (1u << event->kind)))
        return true;
    if (!custom) {
        *carve = native;
        return true;
    }
    if (lua_cpcall(L, deliver, &d)) {
        const char *error = lua_tostring(L, -1);
        log_write(LOG_ERROR, "game damage: %s", error ? error : "callback failed");
        lua_pop(L, 1);
        return false;
    }
    *carve = d.carve;
    return true;
}
