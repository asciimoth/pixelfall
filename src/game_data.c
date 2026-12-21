#include "game_data.h"

#include <lauxlib.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

enum { MAX_DEPTH = 64, MAX_BYTES = 1024 * 1024 };
#define INTEGER_LIMIT (UINT64_C(1) << 53)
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
    if (depth >= MAX_DEPTH)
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

typedef struct {
    const char *bytes;
    size_t length;
} Key;

static int compare_keys(const void *left, const void *right) {
    const Key *a = left, *b = right;
    int order = memcmp(a->bytes, b->bytes, a->length < b->length ? a->length : b->length);
    return order ? order : (a->length > b->length) - (a->length < b->length);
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
        keys[i++] = (Key){dst, size};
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
    int parents[MAX_DEPTH];
    size_t remaining;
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

static Table describe(lua_State *L, Encoder *e, int index, int depth) {
    if (depth >= MAX_DEPTH)
        luaL_error(L, "data nested too deeply");
    for (int i = 0; i < depth; ++i)
        if (lua_rawequal(L, index, e->parents[i]))
            luaL_error(L, "cycle in data");
    e->parents[depth] = index;
    luaL_checkstack(L, 4, "encoding data");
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
            ++strings;
            size_t length = lua_objlen(L, -2);
            charge(L, e, length);
            key_bytes += length;
        } else if (lua_type(L, -2) == LUA_TNUMBER) {
            double key = lua_tonumber(L, -2);
            if (!(key >= 1 && key <= MAX_BYTES && (int)key == key))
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
    if (strings)
        t.keys = sorted_keys(L, index, strings, key_bytes);
    return t;
}

// Keep the growing CBOR buffer in stack slot 2 so Lua owns it on every error.
static void append(lua_State *L, Encoder *e, const void *bytes, size_t size) {
    if (size > MAX_BYTES - e->size)
        luaL_error(L, "encoded data too large");
    if (e->size + size > e->capacity) {
        while (e->size + size > e->capacity)
            e->capacity *= 2;
        uint8_t *grown = lua_newuserdata(L, e->capacity);
        memcpy(grown, e->bytes, e->size);
        lua_replace(L, 2);
        e->bytes = grown;
    }
    memcpy(e->bytes + e->size, bytes, size);
    e->size += size;
}

enum { CBOR_UINT = 0, CBOR_NEG = 1, CBOR_BYTES = 2, CBOR_ARRAY = 4, CBOR_MAP = 5, CBOR_SIMPLE = 7 };

// CBOR stores small arguments in the initial byte and larger ones big-endian.
// The only simple value written here is a double, always eight bytes.
static void cbor_head(lua_State *L, Encoder *e, int type, uint64_t n) {
    uint8_t buf[9];
    if (n < 24 && type != CBOR_SIMPLE) {
        buf[0] = (type << 5) | n;
        append(L, e, buf, 1);
        return;
    }
    int extra = 24;
    if (type == CBOR_SIMPLE || n > UINT32_MAX)
        extra = 27;
    else if (n > UINT16_MAX)
        extra = 26;
    else if (n > UINT8_MAX)
        extra = 25;
    int width = 1 << (extra - 24);
    buf[0] = (type << 5) | extra;
    for (int i = width; i > 0; --i) {
        buf[i] = (uint8_t)n;
        n >>= 8;
    }
    append(L, e, buf, width + 1);
}

static yyjson_mut_val *encode_string(lua_State *L, Encoder *e, const char *bytes, size_t size) {
    if (e->json)
        return yyjson_mut_strncpy(e->json, bytes, size);
    cbor_head(L, e, CBOR_BYTES, size);
    append(L, e, bytes, size);
    return NULL;
}

static yyjson_mut_val *encode(lua_State *L, Encoder *e, int index, int depth);

// JSON builds a document for yyjson. CBOR writes directly into the output
// buffer and returns NULL throughout the same traversal.
static yyjson_mut_val *encode_table(lua_State *L, Encoder *e, int index, int depth) {
    yyjson_mut_doc *doc = e->json;
    Table t = describe(L, e, index, depth);
    yyjson_mut_val *out = NULL;
    if (doc) {
        out = t.array ? yyjson_mut_arr(doc) : yyjson_mut_obj(doc);
        if (!out)
            luaL_error(L, "cannot allocate JSON container");
    } else {
        cbor_head(L, e, t.array ? CBOR_ARRAY : CBOR_MAP, t.count);
    }
    for (int i = 0; i < t.count; ++i) {
        yyjson_mut_val *key = NULL;
        if (t.array) {
            lua_rawgeti(L, index, i + 1);
        } else {
            Key k = t.keys[i];
            key = encode_string(L, e, k.bytes, k.length);
            lua_pushlstring(L, k.bytes, k.length);
            lua_rawget(L, index);
        }
        if (lua_isnil(L, -1))
            luaL_error(L, "table changed while encoding");
        yyjson_mut_val *v = encode(L, e, lua_gettop(L), depth + 1);
        if (doc && !(t.array ? yyjson_mut_arr_append(out, v) : yyjson_mut_obj_add(out, key, v)))
            luaL_error(L, "cannot allocate JSON value");
        lua_pop(L, 1);
    }
    if (t.keys)
        lua_pop(L, 1);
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
        append(L, e, "\xf6", 1);
        return NULL;
    }
    case LUA_TBOOLEAN: {
        bool b = lua_toboolean(L, index);
        if (doc)
            return yyjson_mut_bool(doc, b);
        append(L, e, b ? "\xf5" : "\xf4", 1);
        return NULL;
    }
    case LUA_TNUMBER: {
        double n = lua_tonumber(L, index);
        if (!isfinite(n))
            luaL_error(L, "expected a finite number");
        if (fabs(n) <= INTEGER_LIMIT && trunc(n) == n && !(n == 0 && signbit(n))) {
            if (doc)
                return yyjson_mut_sint(doc, (int64_t)n);
            cbor_head(L, e, n < 0 ? CBOR_NEG : CBOR_UINT, (uint64_t)(n < 0 ? -1 - n : n));
        } else {
            if (doc)
                return yyjson_mut_real(doc, n);
            uint64_t bits;
            memcpy(&bits, &n, sizeof bits);
            cbor_head(L, e, CBOR_SIMPLE, bits);
        }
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

static int cbor_encode(lua_State *L) {
    luaL_checkany(L, 1);
    lua_settop(L, 1);
    lua_pushnil(L);
    uint8_t local[256];
    Encoder e = {.remaining = MAX_BYTES, .bytes = local, .capacity = sizeof local};
    encode(L, &e, 1, 0);
    lua_pushlstring(L, (const char *)e.bytes, e.size);
    return 1;
}

typedef struct {
    const uint8_t *next;
    size_t left, slots;
} Reader;

static const uint8_t *take(lua_State *L, Reader *r, size_t size) {
    if (size > r->left)
        luaL_error(L, "truncated CBOR");
    const uint8_t *p = r->next;
    r->next += size;
    r->left -= size;
    return p;
}

static uint64_t argument(lua_State *L, Reader *r, int extra) {
    if (extra < 24)
        return extra;
    if (extra > 27)
        luaL_error(L, "invalid or indefinite CBOR length");
    int width = 1 << (extra - 24);
    const uint8_t *p = take(L, r, width);
    uint64_t n = 0;
    for (int i = 0; i < width; ++i)
        n = (n << 8) | p[i];
    return n;
}

static void read_cbor(lua_State *L, Reader *r, int depth) {
    uint8_t head = *take(L, r, 1);
    uint64_t n = argument(L, r, head & 31);
    int type = head >> 5;
    switch (type) {
    case CBOR_UINT:
    case CBOR_NEG:
        // Negative integers carry the argument -1 - value.
        if (n > INTEGER_LIMIT - (type == CBOR_NEG))
            luaL_error(L, "CBOR integer out of range");
        lua_pushnumber(L, type == CBOR_UINT ? (double)n : -1 - (double)n);
        return;
    case CBOR_BYTES:
        if (n > r->left)
            luaL_error(L, "truncated CBOR string");
        lua_pushlstring(L, (const char *)take(L, r, n), n);
        return;
    case CBOR_ARRAY:
    case CBOR_MAP: {
        bool array = type == CBOR_ARRAY;
        // Each item needs a header byte. Nested tables cannot all claim the
        // same remaining bytes when reserving space for their children.
        size_t width = array ? 1 : 2;
        if (n > r->left / width || n > r->slots / width)
            luaL_error(L, "truncated CBOR table");
        r->slots -= n * width;
        push_table(L, array, n, depth);
        for (int i = 1; i <= (int)n; ++i) {
            if (!array) {
                if (!r->left || *r->next >> 5 != CBOR_BYTES)
                    luaL_error(L, "expected CBOR byte string key");
                read_cbor(L, r, depth + 1);
                check_key(L);
            }
            read_cbor(L, r, depth + 1);
            if (array)
                lua_rawseti(L, -2, i);
            else
                lua_rawset(L, -3);
        }
        return;
    }
    case CBOR_SIMPLE:
        if (head == 0xf4 || head == 0xf5) {
            lua_pushboolean(L, head == 0xf5);
            return;
        }
        if (head == 0xf6) {
            lua_pushlightuserdata(L, &null_token);
            return;
        }
        if (head == 0xfb) {
            double value;
            memcpy(&value, &n, sizeof value);
            if (!isfinite(value))
                luaL_error(L, "expected a finite number");
            lua_pushnumber(L, value);
            return;
        }
    }
    luaL_error(L, "unsupported CBOR value");
}

static int cbor_decode(lua_State *L) {
    Reader r;
    r.next = (const uint8_t *)input(L, &r.left);
    r.slots = r.left;
    read_cbor(L, &r, 0);
    if (r.left)
        return luaL_error(L, "trailing CBOR data");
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
    Encoder e = {.remaining = MAX_BYTES, .json = j->output};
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
        {"json_encode", json_encode}, {"json_decode", json_decode}, {"cbor_encode", cbor_encode},
        {"cbor_decode", cbor_decode}, {"array", new_array},         {NULL, NULL},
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
