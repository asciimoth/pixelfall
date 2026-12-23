#include "game_data.h"
#include "binary.h"

#include <lauxlib.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

enum { MAX_BYTES = 1024 * 1024 };

// A Lua nil would silently remove an object field or leave a hole in an array.
static char null_token;

// Each Lua state owns its weak set. A private pointer key avoids looking
// up a string on every object encode and array decode.
static char array_set_key;

static void push_array_set(lua_State *L) {
    lua_pushlightuserdata(L, &array_set_key);
    lua_rawget(L, LUA_REGISTRYINDEX);
}

// Remember the shape even after the last item is removed. A weak set leaves
// the array usable by game APIs that require a plain table.
static void push_array(lua_State *L, int count) {
    lua_createtable(L, count, 0);
    push_array_set(L);
    lua_pushvalue(L, -2);
    lua_pushboolean(L, 1);
    lua_rawset(L, -3);
    lua_pop(L, 1);
}

static bool marked_array(lua_State *L, int index) {
    push_array_set(L);
    lua_pushvalue(L, index);
    lua_rawget(L, -2);
    bool marked = lua_toboolean(L, -1);
    lua_pop(L, 2);
    return marked;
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

enum { LOCAL_KEYS = 16, STACK_KEYS = 512 };

typedef struct {
    const char *bytes;
    uint32_t length;
    int value; // Absolute stack slot, or zero to look up the value after sorting.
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
        if (size > bytes || size > UINT32_MAX)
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
    int *parents; // Only slots below the current depth have been written.
    size_t remaining, limit;
    int buffer;
    yyjson_mut_doc *json;
    uint8_t *bytes;
    size_t size, capacity; // Writable capacity never exceeds the byte limit.
} Encoder;

// Charge a lower bound on the encoded size before allocating temporary storage.
// A small graph of shared tables can expand into an exponentially large tree.
static void charge(lua_State *L, Encoder *e, size_t size) {
    if (size > e->remaining)
        luaL_error(L, "encoded data too large");
    e->remaining -= size;
}

// Keep the growing binary buffer on the stack so Lua owns it on every error.
static void grow(lua_State *L, Encoder *e, size_t size) {
    if (size > e->limit - e->size)
        luaL_error(L, "encoded data too large");
    size_t capacity = e->capacity;
    while (capacity < e->size + size)
        capacity = capacity > e->limit / 2 ? e->limit : 2 * capacity;
    uint8_t *grown = lua_newuserdata(L, capacity);
    memcpy(grown, e->bytes, e->size);
    lua_replace(L, e->buffer);
    e->bytes = grown;
    e->capacity = capacity;
}

static inline uint8_t *reserve(lua_State *L, Encoder *e, size_t size) {
    if (size > e->capacity - e->size)
        grow(L, e, size);
    uint8_t *dst = e->bytes + e->size;
    e->size += size;
    return dst;
}

// Reserve strings together with their headers so they grow the buffer at most once.
static uint8_t *binary_head(lua_State *L, Encoder *e, BinaryType type, size_t count) {
    uint8_t buf[5];
    if (count > UINT32_MAX || count > SIZE_MAX - sizeof buf)
        luaL_error(L, "encoded data too large");
    size_t size = binary_header(buf, type, count);
    size_t payload = type == BINARY_BYTES ? count : 0;
    uint8_t *dst = reserve(L, e, size + payload);
    if (size == 1)
        *dst = buf[0];
    else
        memcpy(dst, buf, size);
    return dst + size;
}

static yyjson_mut_val *encode_string(lua_State *L, Encoder *e, const char *bytes, size_t size) {
    if (e->json)
        return yyjson_mut_strncpy(e->json, bytes, size);
    memcpy(binary_head(L, e, BINARY_BYTES, size), bytes, size);
    return NULL;
}

static yyjson_mut_val *encode_other(lua_State *L, Encoder *e, int index, int depth, int type);

// Keep the common number path out of the recursive table call.
static inline yyjson_mut_val *encode(lua_State *L, Encoder *e, int index, int depth) {
    int type = lua_type(L, index);
    if (type != LUA_TNUMBER)
        return encode_other(L, e, index, depth, type);
    yyjson_mut_doc *doc = e->json;
    double n = lua_tonumber(L, index);
    if (!isfinite(n))
        luaL_error(L, "expected a finite number");
    if (doc) {
        if (fabs(n) <= 0x1p53 && trunc(n) == n && !(n == 0 && signbit(n)))
            return yyjson_mut_sint(doc, (int64_t)n);
        return yyjson_mut_real(doc, n);
    }
    // Near the buffer end, reserve only the bytes this number needs.
    uint8_t buf[9];
    if (e->capacity - e->size >= sizeof buf) {
        e->size += binary_number(e->bytes + e->size, n);
        return NULL;
    }
    size_t size = binary_number(buf, n);
    memcpy(reserve(L, e, size), buf, size);
    return NULL;
}

// Lua's length is only a candidate until we verify every index and the total
// number of entries. Use the value from lua_next when it is already in order.
static yyjson_mut_val *encode_array(lua_State *L, Encoder *e, int index, int depth, int count) {
    charge(L, e, count);
    yyjson_mut_val *out = NULL;
    if (e->json) {
        out = yyjson_mut_arr(e->json);
        if (!out)
            luaL_error(L, "cannot allocate JSON container");
    } else {
        binary_head(L, e, BINARY_ARRAY, count);
    }
    int value = lua_gettop(L) + 2; // lua_next pushes a key and a value.
    int i = 0;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (i == count || lua_type(L, -2) != LUA_TNUMBER)
            luaL_error(L, "expected a dense array");
        ++i;
        if (lua_tonumber(L, -2) != i) {
            // Hash entries can arrive out of order. Keep the iterator key and
            // fetch the required index, rejecting holes even if counts match.
            lua_pop(L, 1);
            lua_rawgeti(L, index, i);
            if (lua_isnil(L, -1))
                luaL_error(L, "expected a dense array");
        }
        yyjson_mut_val *v = encode(L, e, value, depth + 1);
        if (e->json && !yyjson_mut_arr_append(out, v))
            luaL_error(L, "cannot allocate JSON value");
        lua_pop(L, 1);
    }
    if (i != count)
        luaL_error(L, "expected a dense array");
    return out;
}

// Root pairs on the Lua stack while sorting an index into their value slots.
// Grow in powers of two, limiting extra slots across nested objects as well.
static Key *object_keys(lua_State *L, Encoder *e, int index, int top, Key local[LOCAL_KEYS],
                        size_t *count) {
    size_t n = 0, key_bytes = 0, keep = LOCAL_KEYS;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (lua_type(L, -2) != LUA_TSTRING)
            luaL_error(L, "expected string keys or a dense array");
        size_t size;
        const char *name = lua_tolstring(L, -2, &size);
        if (size > UINT32_MAX)
            luaL_error(L, "object key too large");
        charge(L, e, 1);
        charge(L, e, size);
        key_bytes += size;
        ++n;
        if (n == keep + 1 && keep < STACK_KEYS && top < 2 * STACK_KEYS &&
            lua_checkstack(L, 2 * (int)keep + 4))
            keep *= 2;
        if (n <= keep) {
            if (n <= LOCAL_KEYS)
                local[n - 1] = (Key){name, size, top + (int)n * 2};
            lua_pushvalue(L, -2); // Advance lua_next with a duplicate of the key.
        } else {
            lua_pop(L, 1);
        }
    }
    *count = n;
    if (n > keep) {
        lua_settop(L, top);
        return sorted_keys(L, index, n, key_bytes);
    }
    if (n > LOCAL_KEYS) {
        // n is bounded by STACK_KEYS. Only the index needs an allocation.
        Key *keys = lua_newuserdata(L, n * sizeof *keys);
        memcpy(keys, local, sizeof *keys * LOCAL_KEYS);
        for (size_t i = LOCAL_KEYS; i < n; ++i) {
            int value = top + (int)i * 2 + 2;
            size_t size;
            const char *name = lua_tolstring(L, value - 1, &size);
            keys[i] = (Key){name, size, value};
        }
        qsort(keys, n, sizeof *keys, compare_keys);
        return keys;
    }
    for (size_t i = 1; i < n; ++i) {
        Key key = local[i];
        size_t j = i;
        while (j && compare_keys(&local[j - 1], &key) > 0) {
            local[j] = local[j - 1];
            --j;
        }
        local[j] = key;
    }
    return local;
}

static yyjson_mut_val *encode_object(lua_State *L, Encoder *e, int index, int depth) {
    int top = lua_gettop(L);
    size_t count;
    Key local[LOCAL_KEYS];
    Key *keys = object_keys(L, e, index, top, local, &count);
    yyjson_mut_val *out = NULL;
    if (e->json) {
        out = yyjson_mut_obj(e->json);
        if (!out)
            luaL_error(L, "cannot allocate JSON container");
    } else {
        binary_head(L, e, BINARY_MAP, count);
    }
    for (size_t i = 0; i < count; ++i) {
        Key k = keys[i];
        yyjson_mut_val *key = encode_string(L, e, k.bytes, k.length);
        int value = k.value;
        if (!value) {
            lua_pushlstring(L, k.bytes, k.length);
            lua_rawget(L, index);
            if (lua_isnil(L, -1))
                luaL_error(L, "table changed while encoding");
            value = lua_gettop(L);
        }
        yyjson_mut_val *v = encode(L, e, value, depth + 1);
        if (e->json && !yyjson_mut_obj_add(out, key, v))
            luaL_error(L, "cannot allocate JSON value");
        if (!k.value)
            lua_pop(L, 1);
    }
    lua_settop(L, top);
    return out;
}

// JSON builds a document for yyjson. The binary encoder writes directly into the output
// buffer and returns NULL throughout the same traversal.
static yyjson_mut_val *encode_table(lua_State *L, Encoder *e, int index, int depth) {
    if (depth >= BINARY_DEPTH)
        luaL_error(L, "data nested too deeply");
    for (int i = 0; i < depth; ++i)
        if (lua_rawequal(L, index, e->parents[i]))
            luaL_error(L, "cycle in data");
    e->parents[depth] = index;
    luaL_checkstack(L, 2 * LOCAL_KEYS + 4, "encoding data");
    if (lua_getmetatable(L, index))
        luaL_error(L, "expected a plain table");

    size_t length = lua_objlen(L, index);
    if (length > INT_MAX)
        luaL_error(L, "array too large");
    if (length || marked_array(L, index))
        return encode_array(L, e, index, depth, (int)length);
    return encode_object(L, e, index, depth);
}

static yyjson_mut_val *encode_other(lua_State *L, Encoder *e, int index, int depth, int type) {
    yyjson_mut_doc *doc = e->json;
    switch (type) {
    case LUA_TNIL:
    case LUA_TLIGHTUSERDATA: {
        if (type == LUA_TLIGHTUSERDATA && lua_touserdata(L, index) != &null_token)
            break;
        if (doc)
            return yyjson_mut_null(doc);
        *reserve(L, e, 1) = BINARY_NULL;
        return NULL;
    }
    case LUA_TBOOLEAN: {
        bool b = lua_toboolean(L, index);
        if (doc)
            return yyjson_mut_bool(doc, b);
        *reserve(L, e, 1) = b ? BINARY_TRUE : BINARY_FALSE;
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
    int parents[BINARY_DEPTH];
    Encoder e = {.parents = parents,
                 .remaining = limit,
                 .limit = limit,
                 .buffer = lua_gettop(L),
                 .bytes = scratch->bytes,
                 .capacity = limit < sizeof scratch->bytes ? limit : sizeof scratch->bytes};
    encode(L, &e, index, 0);
    return (MessageSpan){e.bytes, e.size};
}

static int binary_encode(lua_State *L) {
    GameDataBuffer scratch;
    MessageSpan encoded = game_data_encode_into(L, 1, MAX_BYTES, &scratch);
    lua_pushlstring(L, (const char *)encoded.data, encoded.size);
    return 1;
}

static void read_binary_table(lua_State *L, MessageSpan *input, size_t *slots, int depth,
                              bool array, size_t count);

static inline void read_binary(lua_State *L, MessageSpan *input, size_t *slots, int depth) {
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
    case BINARY_MAP:
        read_binary_table(L, input, slots, depth, token.type == BINARY_ARRAY, token.count);
        break;
    case BINARY_NULL:
        lua_pushlightuserdata(L, &null_token);
        break;
    case BINARY_FALSE:
    case BINARY_TRUE:
        lua_pushboolean(L, token.type == BINARY_TRUE);
        break;
    }
}

static void read_binary_table(lua_State *L, MessageSpan *input, size_t *slots, int depth,
                              bool array, size_t count) {
    // Nested tables cannot all reserve the same remaining bytes.
    size_t width = array ? 1 : 2;
    if (count > *slots / width)
        luaL_error(L, "truncated binary table");
    *slots -= count * width;
    push_table(L, array, count, depth);
    MessageSpan key = {0};
    for (int i = 1; i <= (int)count; ++i) {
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
    int parents[BINARY_DEPTH];
    Encoder e = {.parents = parents, .limit = MAX_BYTES, .remaining = MAX_BYTES, .json = j->output};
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
    push_array_set(L);
    bool installed = !lua_isnil(L, -1);
    lua_pop(L, 1);
    if (!installed) {
        lua_pushlightuserdata(L, &array_set_key);
        lua_newtable(L);
        lua_newtable(L);
        lua_pushliteral(L, "k");
        lua_setfield(L, -2, "__mode");
        lua_setmetatable(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}
