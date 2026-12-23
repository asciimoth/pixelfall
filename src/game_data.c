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

enum { LOCAL_KEYS = 16, STACK_KEYS = 1024 };

typedef struct {
    union {
        const char *bytes;
        uint64_t word;
    };
    uint32_t length;
    int value; // Absolute stack slot, or zero to look up the value after sorting.
} Key;

// Short keys fit in the pointer slot. Keep their original bytes for output
// and compare them most significant byte first, breaking zero padding ties
// by length because object keys may contain NULs.
static inline Key make_key(const char *bytes, uint32_t length, int value) {
    Key k = {.length = length, .value = value};
    if (length <= sizeof k.word) {
        k.word = 0;
        memcpy(&k.word, bytes, length);
    } else {
        k.bytes = bytes;
    }
    return k;
}

static inline const char *key_data(const Key *k) {
    return k->length <= sizeof k->word ? (const char *)&k->word : k->bytes;
}

static inline uint64_t key_order(uint64_t word) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap64(word);
#else
    return word;
#endif
}

static inline int compare_keys(const Key *a, const Key *b) {
    if (a->length <= sizeof a->word && b->length <= sizeof b->word) {
        if (a->word != b->word)
            return key_order(a->word) < key_order(b->word) ? -1 : 1;
        return (int)a->length - (int)b->length;
    }
    return messages_compare((MessageSpan){(const uint8_t *)key_data(a), a->length},
                            (MessageSpan){(const uint8_t *)key_data(b), b->length});
}

static inline void insertion_sort(Key *keys, size_t n) {
    for (size_t i = 1; i < n; ++i) {
        Key key = keys[i];
        size_t j = i;
        while (j && compare_keys(&keys[j - 1], &key) > 0) {
            keys[j] = keys[j - 1];
            --j;
        }
        keys[j] = key;
    }
}

// Only the left run needs a copy. The output stays behind the unread
// right run until every key from the left run has been written.
static void sort_keys(Key *keys, size_t n, Key *scratch) {
    if (n <= LOCAL_KEYS / 2) {
        insertion_sort(keys, n);
        return;
    }
    size_t mid = n / 2;
    sort_keys(keys, mid, scratch);
    sort_keys(keys + mid, n - mid, scratch);
    memcpy(scratch, keys, mid * sizeof *keys);
    size_t i = 0, j = mid;
    for (size_t k = 0; i < mid; ++k) {
        if (j == n || compare_keys(&scratch[i], &keys[j]) < 0)
            keys[k] = scratch[i++];
        else
            keys[k] = keys[j++];
    }
}

// Include space for the left half of the largest merge.
static Key *key_index(lua_State *L, size_t count, size_t bytes) {
    size_t capacity = (SIZE_MAX - bytes) / sizeof(Key);
    if (count > capacity || count / 2 > capacity - count)
        luaL_error(L, "object too large");
    return lua_newuserdata(L, (count + count / 2) * sizeof(Key) + bytes);
}

// Hash order varies across VMs. Copy long keys after the sort array so
// finalizers cannot invalidate strings during recursion.
static Key *sorted_keys(lua_State *L, int index, size_t count, size_t long_bytes,
                        size_t short_bytes) {
    Key *keys = key_index(L, count, long_bytes);
    char *dst = (char *)(keys + count + count / 2);
    size_t i = 0;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (i == count || lua_type(L, -2) != LUA_TSTRING)
            luaL_error(L, "table changed while encoding");
        size_t size;
        const char *key = lua_tolstring(L, -2, &size);
        if (size <= sizeof(uint64_t)) {
            if (size > short_bytes)
                luaL_error(L, "table changed while encoding");
            short_bytes -= size;
        } else {
            if (size > long_bytes || size > UINT32_MAX)
                luaL_error(L, "table changed while encoding");
            memcpy(dst, key, size);
            key = dst;
            dst += size;
            long_bytes -= size;
        }
        keys[i++] = make_key(key, size, 0);
        lua_pop(L, 1);
    }
    if (i != count || long_bytes || short_bytes)
        luaL_error(L, "table changed while encoding");
    sort_keys(keys, count, keys + count);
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

// Grow once for the header and the minimum payload already known from
// the table walk. Nested values can still need extra space.
static void binary_head(lua_State *L, Encoder *e, BinaryType type, size_t count, size_t payload) {
    uint8_t buf[5];
    if (count > UINT32_MAX || payload > SIZE_MAX - sizeof buf)
        luaL_error(L, "encoded data too large");
    size_t size = binary_header(buf, type, count);
    if (size + payload > e->capacity - e->size)
        grow(L, e, size + payload);
    if (size == 1)
        e->bytes[e->size] = buf[0];
    else
        memcpy(e->bytes + e->size, buf, size);
    e->size += size;
}

static yyjson_mut_val *encode_string(lua_State *L, Encoder *e, const char *bytes, size_t size) {
    if (e->json)
        return yyjson_mut_strncpy(e->json, bytes, size);
    if (size < binary_short_limit(BINARY_BYTES)) {
        uint8_t *dst = reserve(L, e, size + 1);
        dst[0] = BINARY_BYTES + size;
        memcpy(dst + 1, bytes, size);
    } else {
        binary_head(L, e, BINARY_BYTES, size, size);
        memcpy(e->bytes + e->size, bytes, size);
        e->size += size;
    }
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

// Use lua_next only to count entries. A raw lookup in index order costs
// less than checking the type and number of each iterator key. If all
// indices 1..count exist and there are count entries, no other keys fit.
static yyjson_mut_val *encode_array(lua_State *L, Encoder *e, int index, int depth, int count) {
    charge(L, e, count);
    yyjson_mut_val *out = NULL;
    if (e->json) {
        out = yyjson_mut_arr(e->json);
        if (!out)
            luaL_error(L, "cannot allocate JSON container");
    } else {
        binary_head(L, e, BINARY_ARRAY, count, count);
    }
    int value = lua_gettop(L) + 3; // Iterator key, iterator value, indexed value.
    int i = 0;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (i == count)
            luaL_error(L, "expected a dense array");
        lua_rawgeti(L, index, ++i); // encode rejects nil below the root.
        yyjson_mut_val *v = encode(L, e, value, depth + 1);
        if (e->json && !yyjson_mut_arr_append(out, v))
            luaL_error(L, "cannot allocate JSON value");
        lua_pop(L, 2);
    }
    if (i != count)
        luaL_error(L, "expected a dense array");
    return out;
}

// Root pairs on the Lua stack while sorting an index into their value slots.
// Grow in powers of two, limiting extra slots across nested objects as well.
static Key *object_keys(lua_State *L, Encoder *e, int index, int top, Key local[LOCAL_KEYS],
                        size_t *count) {
    size_t n = 0, long_bytes = 0, short_bytes = 0, keep = LOCAL_KEYS;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (lua_type(L, -2) != LUA_TSTRING)
            luaL_error(L, "expected string keys or a dense array");
        size_t size;
        const char *name = lua_tolstring(L, -2, &size);
        if (size > UINT32_MAX)
            luaL_error(L, "object key too large");
        charge(L, e, 2); // At least one byte each for the key header and value.
        charge(L, e, size);
        if (size > sizeof(uint64_t))
            long_bytes += size;
        else
            short_bytes += size;
        ++n;
        if (n == keep + 1 && keep < STACK_KEYS && top < STACK_KEYS &&
            lua_checkstack(L, 2 * (int)keep + 4))
            keep *= 2;
        if (n <= keep) {
            if (n <= LOCAL_KEYS)
                local[n - 1] = make_key(name, size, top + (int)n * 2);
            lua_pushvalue(L, -2); // Advance lua_next with a duplicate of the key.
        } else {
            lua_pop(L, 1);
        }
    }
    *count = n;
    if (n > keep) {
        lua_settop(L, top);
        // Check both classes of keys on the second walk. Only the long
        // keys need extra storage, but every key consumed the byte budget.
        return sorted_keys(L, index, n, long_bytes, short_bytes);
    }
    if (n > LOCAL_KEYS) {
        Key *keys = key_index(L, n, 0);
        memcpy(keys, local, sizeof *keys * LOCAL_KEYS);
        for (size_t i = LOCAL_KEYS; i < n; ++i) {
            int value = top + (int)i * 2 + 2;
            size_t size;
            const char *name = lua_tolstring(L, value - 1, &size);
            keys[i] = make_key(name, size, value);
        }
        sort_keys(keys, n, keys + n);
        return keys;
    }
    insertion_sort(local, n);
    return local;
}

static yyjson_mut_val *encode_object(lua_State *L, Encoder *e, int index, int depth) {
    int top = lua_gettop(L);
    size_t count, before_keys = e->remaining;
    Key local[LOCAL_KEYS];
    Key *keys = object_keys(L, e, index, top, local, &count);
    yyjson_mut_val *out = NULL;
    if (e->json) {
        out = yyjson_mut_obj(e->json);
        if (!out)
            luaL_error(L, "cannot allocate JSON container");
    } else {
        binary_head(L, e, BINARY_MAP, count, before_keys - e->remaining);
    }
    for (size_t i = 0; i < count; ++i) {
        Key k = keys[i];
        yyjson_mut_val *key = encode_string(L, e, key_data(&k), k.length);
        int value = k.value;
        if (!value) {
            lua_pushlstring(L, key_data(&k), k.length);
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
        if (type == LUA_TNIL && depth)
            luaL_error(L, "expected a dense array");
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
    int top = lua_gettop(L);
    if (index <= 0 || index > top)
        luaL_argerror(L, index, "value expected");
    lua_pushnil(L);
    int parents[BINARY_DEPTH];
    Encoder e = {.parents = parents,
                 .remaining = limit,
                 .limit = limit,
                 .buffer = top + 1,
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
