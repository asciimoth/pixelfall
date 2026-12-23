#include "game_config.h"
#include "sim.h"

#include <lauxlib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

// Table indices follow sorted keys, independent of Lua's traversal order.
// A repeated table has one copy in each VM and one entry in the configuration.
typedef struct {
    int type;
    size_t length;
    union {
        double number;
        char *bytes;
        int index;
    };
} Value;

typedef struct {
    Value key, value;
} Field;

typedef struct ConfigTable {
    struct ConfigTable *next, *parent;
    int index;
    bool complete;
    size_t count, cursor;
    Field fields[];
} Table;

static void free_value(Value *v) {
    if (v->type == LUA_TSTRING)
        free(v->bytes);
}

void game_config_free(GameConfig *config) {
    while (config->first) {
        Table *table = config->first;
        config->first = table->next;
        for (size_t i = 0; i < table->count; ++i) {
            free_value(&table->fields[i].key);
            free_value(&table->fields[i].value);
        }
        free(table);
    }
    *config = (GameConfig){0};
}

static int compare_fields(const void *left, const void *right) {
    const Value *a = &((const Field *)left)->key, *b = &((const Field *)right)->key;
    if (a->type != b->type)
        return a->type - b->type;
    if (a->type != LUA_TSTRING)
        return (a->number > b->number) - (a->number < b->number);
    size_t n = a->length < b->length ? a->length : b->length;
    int order = memcmp(a->bytes, b->bytes, n);
    return order ? order : (a->length > b->length) - (a->length < b->length);
}

static void read_scalar(lua_State *L, int index, Value *v) {
    v->type = lua_type(L, index);
    switch (v->type) {
    case LUA_TBOOLEAN:
        v->number = lua_toboolean(L, index);
        break;
    case LUA_TNUMBER:
        v->number = lua_tonumber(L, index);
        if (!isfinite(v->number))
            luaL_error(L, "map config requires finite numbers");
        break;
    case LUA_TSTRING: {
        const char *bytes = lua_tolstring(L, index, &v->length);
        v->bytes = malloc(v->length ? v->length : 1);
        if (!v->bytes)
            luaL_error(L, "cannot allocate map config string");
        memcpy(v->bytes, bytes, v->length);
        break;
    }
    default:
        luaL_error(L, "invalid map config %s", luaL_typename(L, index));
    }
}

static void push_value(lua_State *L, const Value *v, int tables) {
    switch (v->type) {
    case LUA_TBOOLEAN:
        lua_pushboolean(L, v->number != 0);
        break;
    case LUA_TNUMBER:
        lua_pushnumber(L, v->number);
        break;
    case LUA_TSTRING:
        lua_pushlstring(L, v->bytes, v->length);
        break;
    case LUA_TTABLE:
        lua_rawgeti(L, tables, v->index);
        break;
    }
}

static Table *begin_table(lua_State *L, GameConfig *config, int lookup, Table *parent) {
    int input = lua_gettop(L);
    luaL_checkstack(L, 3, "reading map config");
    if (lua_getmetatable(L, input))
        luaL_error(L, "expected plain map config tables");

    size_t count = 0;
    lua_pushnil(L);
    while (lua_next(L, input)) {
        ++count;
        lua_pop(L, 1);
    }
    if (count > (SIZE_MAX - sizeof(Table)) / sizeof(Field) || config->count == INT32_MAX)
        luaL_error(L, "map config too large");
    Table *table = calloc(1, sizeof *table + count * sizeof(Field));
    if (!table)
        luaL_error(L, "cannot allocate map config table");
    if (config->last)
        config->last->next = table;
    else
        config->first = table;
    config->last = table;
    table->parent = parent;
    table->index = ++config->count;
    lua_pushvalue(L, input);
    lua_pushlightuserdata(L, table);
    lua_rawset(L, lookup);

    lua_pushnil(L);
    while (lua_next(L, input)) {
        if (table->count == count)
            luaL_error(L, "map config changed during registration");
        read_scalar(L, -2, &table->fields[table->count++].key);
        lua_pop(L, 1);
    }
    qsort(table->fields, table->count, sizeof(Field), compare_fields);
    return table;
}

// Visit values in sorted order. Each active table has one Lua stack slot
// and a cursor in its copy, so nesting never recurses on the C stack.
void game_config_read(lua_State *L, GameConfig *config) {
    luaL_checktype(L, -1, LUA_TTABLE);
    lua_newtable(L);
    int lookup = lua_gettop(L);
    lua_pushvalue(L, -2);
    Table *table = begin_table(L, config, lookup, NULL);
    while (table) {
        if (table->cursor == table->count) {
            table->complete = true;
            table = table->parent;
            lua_pop(L, 1);
            continue;
        }
        Field *field = &table->fields[table->cursor++];
        push_value(L, &field->key, 0);
        lua_rawget(L, -2);
        if (!lua_istable(L, -1)) {
            read_scalar(L, -1, &field->value);
            lua_pop(L, 1);
            continue;
        }
        lua_pushvalue(L, -1);
        lua_rawget(L, lookup);
        Table *seen = lua_touserdata(L, -1);
        lua_pop(L, 1);
        field->value.type = LUA_TTABLE;
        if (seen) {
            if (!seen->complete)
                luaL_error(L, "cycle in map config");
            field->value.index = seen->index;
            lua_pop(L, 1);
        } else {
            table = begin_table(L, config, lookup, table);
            field->value.index = table->index;
        }
    }
    lua_pop(L, 1);
}

void game_config_push(lua_State *L, const GameConfig *config) {
    lua_createtable(L, config->count, 0);
    int tables = lua_gettop(L);
    int id = 0;
    for (const Table *t = config->first; t; t = t->next) {
        lua_newtable(L);
        lua_rawseti(L, tables, ++id);
    }
    id = 0;
    for (const Table *t = config->first; t; t = t->next) {
        lua_rawgeti(L, tables, ++id);
        for (size_t i = 0; i < t->count; ++i) {
            push_value(L, &t->fields[i].key, tables);
            push_value(L, &t->fields[i].value, tables);
            lua_rawset(L, -3);
        }
        lua_pop(L, 1);
    }
    lua_rawgeti(L, tables, 1);
    lua_remove(L, tables);
}

static uint64_t hash_value(uint64_t hash, const Value *v) {
    hash = sim_mix(hash, v->type);
    if (v->type == LUA_TTABLE)
        return sim_mix(hash, v->index);
    if (v->type == LUA_TSTRING) {
        hash = sim_mix(hash, v->length);
        for (size_t i = 0; i < v->length; ++i)
            hash = sim_mix(hash, (uint8_t)v->bytes[i]);
        return hash;
    }
    uint64_t bits;
    memcpy(&bits, &v->number, sizeof bits);
    return sim_mix(hash, bits);
}

uint64_t game_config_hash(const GameConfig *config) {
    uint64_t hash = config->count;
    for (const Table *t = config->first; t; t = t->next) {
        hash = sim_mix(hash, t->count);
        for (size_t i = 0; i < t->count; ++i) {
            hash = hash_value(hash, &t->fields[i].key);
            hash = hash_value(hash, &t->fields[i].value);
        }
    }
    return hash;
}
