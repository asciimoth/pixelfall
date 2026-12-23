#include "game_data.h"
#include "binary.h"

#include <lauxlib.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

enum { MAX_BYTES = 1024 * 1024 };
#define ARRAY_SET "pixelfall.arrays"

// A Lua nil would silently remove an object field or leave a hole in an array.
static char null_token;

// Remember the shape even after the last item is removed. A weak set leaves
// the array usable by game APIs that require a plain table.
static void push_array(lua_State *L, int count) {
    lua_createtable(L, count, 0);
    lua_getfield(L, LUA_REGISTRYINDEX, ARRAY_SET);
    lua_pushvalue(L, -2);
    lua_pushboolean(L, 1);
    lua_rawset(L, -3);
    lua_pop(L, 1);
}

static int new_array(lua_State *L) {
    if (lua_gettop(L))
        return luaL_error(L, "game.array expects no arguments");
    push_array(L, 0);
    return 1;
}

static void push_table(lua_State *L, bool array, size_t count, int depth) {
    if (depth >= BINARY_DEPTH)
        luaL_error(L, "data nested too deeply");
    luaL_checkstack(L, 4, "decoding data");
    if (array)
        push_array(L, (int)count);
    else
        lua_createtable(L, 0, (int)count);
}

static void check_key(lua_State *L) {
    lua_pushvalue(L, -1);
    lua_rawget(L, -3);
    if (!lua_isnil(L, -1))
        luaL_error(L, "duplicate object key");
    lua_pop(L, 1);
}

static const char *input(lua_State *L, size_t *size) {
    luaL_checktype(L, 1, LUA_TSTRING);
    const char *data = lua_tolstring(L, 1, size);
    if (*size > MAX_BYTES)
        luaL_error(L, "input too large");
    return data;
}

enum { LOCAL_KEYS = 8 };

typedef struct {
    const char *bytes;
    size_t length;
    int value;
} Key;

static int compare_keys(const void *left, const void *right) {
    const Key *a = left, *b = right;
    return messages_compare((MessageSpan){(const uint8_t *)a->bytes, a->length},
                            (MessageSpan){(const uint8_t *)b->bytes, b->length});
}

// Hash order varies across VMs. Copy the keys into the same Lua-owned buffer
// as the sort array so finalizers cannot invalidate strings during recursion.
static Key *sorted_keys(lua_State *L, int index, size_t count, size_t bytes) {
    if (count > (SIZE_MAX - bytes) / sizeof(Key))
        luaL_error(L, "object too large");
    Key *keys = lua_newuserdata(L, count * sizeof *keys + bytes);
    char *dst = (char *)(keys + count);
    size_t i = 0;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (i == count || lua_type(L, -2) != LUA_TSTRING)
            luaL_error(L, "table changed while encoding");
        size_t size;
        const char *key = lua_tolstring(L, -2, &size);
        if (size > bytes)
            luaL_error(L, "table changed while encoding");
        memcpy(dst, key, size);
        keys[i++] = (Key){dst, size, 0};
        dst += size;
        bytes -= size;
        lua_pop(L, 1);
    }
    if (i != count || bytes)
        luaL_error(L, "table changed while encoding");
    qsort(keys, count, sizeof *keys, compare_keys);
    return keys;
}

typedef struct {
    int parents[BINARY_DEPTH];
    size_t remaining, limit;
    int buffer;
    yyjson_mut_doc *json;
    uint8_t *bytes;
    size_t size, capacity;
} Encoder;

// Charge a lower bound on the encoded size before allocating temporary storage.
// A small graph of shared tables can expand into an exponentially large tree.
static void charge(lua_State *L, Encoder *e, size_t size) {
    if (size > e->remaining)
        luaL_error(L, "encoded data too large");
    e->remaining -= size;
}

typedef struct {
    bool array;
    int count;
    Key *keys;
} Table;

static Table describe(lua_State *L, Encoder *e, int index, int depth, Key local[LOCAL_KEYS]) {
    if (depth >= BINARY_DEPTH)
        luaL_error(L, "data nested too deeply");
    for (int i = 0; i < depth; ++i)
        if (lua_rawequal(L, index, e->parents[i]))
            luaL_error(L, "cycle in data");
    e->parents[depth] = index;
    luaL_checkstack(L, 2 * LOCAL_KEYS + 4, "encoding data");
    Table t = {0};
    if (lua_getmetatable(L, index))
        luaL_error(L, "expected a plain table");

    size_t key_bytes = 0;
    int strings = 0, last = 0;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        charge(L, e, 1);
        ++t.count;
        if (lua_type(L, -2) == LUA_TSTRING) {
            size_t length;
            const char *name = lua_tolstring(L, -2, &length);
            charge(L, e, length);
            key_bytes += length;
            // Keep small objects on the Lua stack. A duplicate key advances
            // lua_next while the original pair stays rooted across recursion.
            if (++strings <= LOCAL_KEYS) {
                local[strings - 1] = (Key){name, length, lua_gettop(L)};
                lua_pushvalue(L, -2);
                continue;
            }
        } else if (lua_type(L, -2) == LUA_TNUMBER) {
            double key = lua_tonumber(L, -2);
            if (!(key >= 1 && key <= e->limit && (int)key == key))
                luaL_error(L, "invalid array index");
            if (key > last)
                last = (int)key;
            t.array = true;
        } else {
            luaL_error(L, "expected string keys or array indices");
        }
        lua_pop(L, 1);
    }
    if (!t.array) {
        lua_getfield(L, LUA_REGISTRYINDEX, ARRAY_SET);
        lua_pushvalue(L, index);
        lua_rawget(L, -2);
        t.array = lua_toboolean(L, -1);
        lua_pop(L, 2);
    }
    if (t.array && (strings || last != t.count))
        luaL_error(L, "expected a dense array");
    if (strings > LOCAL_KEYS) {
        lua_pop(L, 2 * LOCAL_KEYS);
        t.keys = sorted_keys(L, index, strings, key_bytes);
    } else if (strings) {
        t.keys = local;
        for (int i = 1; i < strings; ++i) {
            Key key = local[i];
            int j = i;
            while (j && compare_keys(&local[j - 1], &key) > 0) {
                local[j] = local[j - 1];
                --j;
            }
            local[j] = key;
        }
    }
    return t;
}

// Keep the growing binary buffer on the stack so Lua owns it on every error.
static void append(lua_State *L, Encoder *e, const void *bytes, size_t size) {
    if (size > e->limit - e->size)
        luaL_error(L, "encoded data too large");
    if (e->size + size > e->capacity) {
        while (e->size + size > e->capacity)
            e->capacity *= 2;
        if (e->capacity > e->limit)
            e->capacity = e->limit;
        uint8_t *grown = lua_newuserdata(L, e->capacity);
        memcpy(grown, e->bytes, e->size);
        lua_replace(L, e->buffer);
        e->bytes = grown;
    }
    memcpy(e->bytes + e->size, bytes, size);
    e->size += size;
}

static void binary_head(lua_State *L, Encoder *e, BinaryType type, size_t count) {
    uint8_t buf[5];
    if (count > UINT32_MAX)
        luaL_error(L, "encoded data too large");
    size_t size = binary_header(buf, type, count);
    append(L, e, buf, size);
}

static yyjson_mut_val *encode_string(lua_State *L, Encoder *e, const char *bytes, size_t size) {
    if (e->json)
        return yyjson_mut_strncpy(e->json, bytes, size);
    binary_head(L, e, BINARY_BYTES, size);
    append(L, e, bytes, size);
    return NULL;
}

static yyjson_mut_val *encode(lua_State *L, Encoder *e, int index, int depth);

// JSON builds a document for yyjson. The binary encoder writes directly into the output
// buffer and returns NULL throughout the same traversal.
static yyjson_mut_val *encode_table(lua_State *L, Encoder *e, int index, int depth) {
    yyjson_mut_doc *doc = e->json;
    Key local[LOCAL_KEYS];
    Table t = describe(L, e, index, depth, local);
    yyjson_mut_val *out = NULL;
    if (doc) {
        out = t.array ? yyjson_mut_arr(doc) : yyjson_mut_obj(doc);
        if (!out)
            luaL_error(L, "cannot allocate JSON container");
    } else {
        binary_head(L, e, t.array ? BINARY_ARRAY : BINARY_MAP, t.count);
    }
    for (int i = 0; i < t.count; ++i) {
        yyjson_mut_val *key = NULL;
        if (t.array) {
            lua_rawgeti(L, index, i + 1);
        } else {
            Key k = t.keys[i];
            key = encode_string(L, e, k.bytes, k.length);
            if (k.value)
                lua_pushvalue(L, k.value);
            else {
                lua_pushlstring(L, k.bytes, k.length);
                lua_rawget(L, index);
            }
        }
        if (lua_isnil(L, -1))
            luaL_error(L, "table changed while encoding");
        yyjson_mut_val *v = encode(L, e, lua_gettop(L), depth + 1);
        if (doc && !(t.array ? yyjson_mut_arr_append(out, v) : yyjson_mut_obj_add(out, key, v)))
            luaL_error(L, "cannot allocate JSON value");
        lua_pop(L, 1);
    }
    if (t.keys)
        lua_pop(L, t.keys == local ? 2 * t.count : 1);
    return out;
}

static yyjson_mut_val *encode(lua_State *L, Encoder *e, int index, int depth) {
    yyjson_mut_doc *doc = e->json;
    switch (lua_type(L, index)) {
    case LUA_TNIL:
    case LUA_TLIGHTUSERDATA: {
        if (lua_islightuserdata(L, index) && lua_touserdata(L, index) != &null_token)
            break;
        if (doc)
            return yyjson_mut_null(doc);
        uint8_t tag = BINARY_NULL;
        append(L, e, &tag, 1);
        return NULL;
    }
    case LUA_TBOOLEAN: {
        bool b = lua_toboolean(L, index);
        if (doc)
            return yyjson_mut_bool(doc, b);
        uint8_t tag = b ? BINARY_TRUE : BINARY_FALSE;
        append(L, e, &tag, 1);
        return NULL;
    }
    case LUA_TNUMBER: {
        double n = lua_tonumber(L, index);
        if (!isfinite(n))
            luaL_error(L, "expected a finite number");
        if (doc) {
            if (fabs(n) <= 0x1p53 && trunc(n) == n && !(n == 0 && signbit(n)))
                return yyjson_mut_sint(doc, (int64_t)n);
            return yyjson_mut_real(doc, n);
        }
        uint8_t buf[9];
        size_t size = binary_number(buf, n);
        append(L, e, buf, size);
        return NULL;
    }
    case LUA_TSTRING: {
        size_t size;
        const char *s = lua_tolstring(L, index, &size);
        charge(L, e, size);
        return encode_string(L, e, s, size);
    }
    case LUA_TTABLE:
        return encode_table(L, e, index, depth);
    }
    luaL_error(L, "cannot encode %s", luaL_typename(L, index));
    return NULL;
}

MessageSpan game_data_encode_into(lua_State *L, int index, size_t limit, GameDataBuffer *scratch) {
    luaL_checkany(L, index);
    lua_pushnil(L);
    Encoder e = {.remaining = limit,
                 .limit = limit,
                 .buffer = lua_gettop(L),
                 .bytes = scratch->bytes,
                 .capacity = sizeof scratch->bytes};
    encode(L, &e, index, 0);
    return (MessageSpan){e.bytes, e.size};
}

static int binary_encode(lua_State *L) {
    GameDataBuffer scratch;
    MessageSpan encoded = game_data_encode_into(L, 1, MAX_BYTES, &scratch);
    lua_pushlstring(L, (const char *)encoded.data, encoded.size);
    return 1;
}

static void read_binary(lua_State *L, MessageSpan *input, size_t *slots, int depth) {
    BinaryToken token;
    if (!binary_next(input, &token))
        luaL_error(L, "invalid binary value");
    switch (token.type) {
    case BINARY_NUMBER:
        lua_pushnumber(L, token.number);
        break;
    case BINARY_BYTES:
        lua_pushlstring(L, (const char *)token.bytes.data, token.bytes.size);
        break;
    case BINARY_ARRAY:
    case BINARY_MAP: {
        bool array = token.type == BINARY_ARRAY;
        // Nested tables cannot all reserve the same remaining bytes.
        size_t width = array ? 1 : 2;
        if (token.count > *slots / width)
            luaL_error(L, "truncated binary table");
        *slots -= token.count * width;
        push_table(L, array, token.count, depth);
        MessageSpan key = {0};
        for (int i = 1; i <= (int)token.count; ++i) {
            if (!array) {
                if (!binary_key(input, &key))
                    luaL_error(L, "invalid binary object key");
                lua_pushlstring(L, (const char *)key.data, key.size);
            }
            read_binary(L, input, slots, depth + 1);
            if (array)
                lua_rawseti(L, -2, i);
            else
                lua_rawset(L, -3);
        }
        break;
    }
    case BINARY_NULL:
        lua_pushlightuserdata(L, &null_token);
        break;
    case BINARY_FALSE:
    case BINARY_TRUE:
        lua_pushboolean(L, token.type == BINARY_TRUE);
        break;
    }
}

void game_data_decode(lua_State *L, MessageSpan bytes) {
    size_t slots = bytes.size;
    read_binary(L, &bytes, &slots, 0);
    if (bytes.size)
        luaL_error(L, "trailing binary data");
}

static int binary_decode(lua_State *L) {
    size_t size;
    const char *data = input(L, &size);
    game_data_decode(L, (MessageSpan){(const uint8_t *)data, size});
    return 1;
}

static void read_json(lua_State *L, yyjson_val *v, int depth) {
    size_t i, count;
    yyjson_val *key, *value;
    switch (yyjson_get_type(v)) {
    case YYJSON_TYPE_NULL:
        lua_pushlightuserdata(L, &null_token);
        break;
    case YYJSON_TYPE_BOOL:
        lua_pushboolean(L, yyjson_get_bool(v));
        break;
    case YYJSON_TYPE_NUM:
        lua_pushnumber(L, yyjson_get_num(v));
        break;
    case YYJSON_TYPE_STR:
        lua_pushlstring(L, yyjson_get_str(v), yyjson_get_len(v));
        break;
    case YYJSON_TYPE_ARR:
        push_table(L, true, yyjson_arr_size(v), depth);
        yyjson_arr_foreach(v, i, count, value) {
            read_json(L, value, depth + 1);
            lua_rawseti(L, -2, (int)i + 1);
        }
        break;
    case YYJSON_TYPE_OBJ:
        push_table(L, false, yyjson_obj_size(v), depth);
        yyjson_obj_foreach(v, i, count, key, value) {
            lua_pushlstring(L, yyjson_get_str(key), yyjson_get_len(key));
            check_key(L);
            read_json(L, value, depth + 1);
            lua_rawset(L, -3);
        }
        break;
    }
}

typedef struct {
    yyjson_doc *input;
    yyjson_mut_doc *output;
    char *text;
} Json;

static int write_json(lua_State *L) {
    Json *j = lua_touserdata(L, 2);
    j->output = yyjson_mut_doc_new(NULL);
    if (!j->output)
        return luaL_error(L, "cannot allocate JSON document");
    Encoder e = {.limit = MAX_BYTES, .remaining = MAX_BYTES, .json = j->output};
    yyjson_mut_val *root = encode(L, &e, 1, 0);
    if (!root)
        return luaL_error(L, "cannot allocate JSON value");
    yyjson_mut_doc_set_root(j->output, root);
    yyjson_write_err error;
    size_t size;
    j->text = yyjson_mut_write_opts(j->output, 0, NULL, &size, &error);
    if (!j->text)
        return luaL_error(L, "cannot encode JSON: %s", error.msg);
    if (size > MAX_BYTES)
        return luaL_error(L, "encoded data too large");
    lua_pushlstring(L, j->text, size);
    return 1;
}

static int parse_json(lua_State *L) {
    Json *j = lua_touserdata(L, 2);
    size_t size;
    const char *text = input(L, &size);
    yyjson_read_err error;
    // The default reader copies its input. Never enable in-situ parsing on a Lua string.
    j->input = yyjson_read_opts((char *)text, size, 0, NULL, &error);
    if (!j->input)
        return luaL_error(L, "invalid JSON at byte %d: %s", (int)error.pos + 1, error.msg);
    read_json(L, yyjson_doc_get_root(j->input), 0);
    return 1;
}

// Release yyjson allocations even if a Lua allocation or validation raises.
static int json_call(lua_State *L, lua_CFunction fn) {
    luaL_checkany(L, 1);
    Json j = {0};
    lua_pushcfunction(L, fn);
    lua_pushvalue(L, 1);
    lua_pushlightuserdata(L, &j);
    int status = lua_pcall(L, 2, 1, 0);
    free(j.text);
    yyjson_mut_doc_free(j.output);
    yyjson_doc_free(j.input);
    return status ? lua_error(L) : 1;
}

static int json_encode(lua_State *L) {
    return json_call(L, write_json);
}

static int json_decode(lua_State *L) {
    return json_call(L, parse_json);
}

void game_data_register(lua_State *L) {
    static const luaL_Reg functions[] = {
        {"json_encode", json_encode},
        {"json_decode", json_decode},
        {"binary_encode", binary_encode},
        {"binary_decode", binary_decode},
        {"array", new_array},
        {NULL, NULL},
    };
    luaL_register(L, NULL, functions);
    lua_pushlightuserdata(L, &null_token);
    lua_setfield(L, -2, "null");
    lua_getfield(L, LUA_REGISTRYINDEX, ARRAY_SET);
    bool installed = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (!installed) {
        lua_newtable(L);
        lua_newtable(L);
        lua_pushliteral(L, "k");
        lua_setfield(L, -2, "__mode");
        lua_setmetatable(L, -2);
        lua_setfield(L, LUA_REGISTRYINDEX, ARRAY_SET);
    }
}
