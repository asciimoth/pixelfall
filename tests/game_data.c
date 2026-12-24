#include "game_data.h"

#include <assert.h>
#include <lauxlib.h>
#include <lualib.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    lua_Alloc base;
    void *context;
    size_t limit, large;
    int failed;
} Allocator;

static void *limited(void *context, void *ptr, size_t old, size_t size) {
    Allocator *a = context;
    if (size > sizeof(GameDataBuffer) && size > old)
        ++a->large;
    if (size > a->limit && size > old) {
        a->failed = 1;
        return NULL;
    }
    return a->base(a->context, ptr, old, size);
}

// The function and its argument are on top of the stack.
static void fail_and_retry(lua_State *L, int result_type) {
    lua_pushvalue(L, -2);
    lua_pushvalue(L, -2);
    Allocator a = {.limit = 1024};
    a.base = lua_getallocf(L, &a.context);
    lua_setallocf(L, limited, &a);
    int status = lua_pcall(L, 1, 1, 0);
    lua_setallocf(L, a.base, a.context);
    assert(status && a.failed);
    lua_pop(L, 1);
    status = lua_pcall(L, 1, 1, 0);
    assert(!status && lua_type(L, -1) == result_type);
    lua_pop(L, 1);
}

// Pre-grow the stack and isolate the output allocation from table creation
// and string interning. The minimum size of this array fills a peer payload.
static void single_spill(lua_State *L) {
    int count = MESSAGE_PAYLOAD - 3;
    lua_createtable(L, count, 0);
    for (int i = 1; i <= count; ++i) {
        lua_pushinteger(L, i % 128);
        lua_rawseti(L, -2, i);
    }
    luaL_checkstack(L, 64, "encoding array");
    GameDataBuffer scratch;
    Allocator a = {.limit = SIZE_MAX};
    a.base = lua_getallocf(L, &a.context);
    lua_setallocf(L, limited, &a);
    MessageSpan bytes = game_data_encode_into(L, lua_gettop(L), MESSAGE_PAYLOAD, &scratch);
    lua_setallocf(L, a.base, a.context);
    assert(bytes.size == MESSAGE_PAYLOAD && a.large == 1);
    lua_pop(L, 2);
}

static void fail_output(lua_State *L, const char *name, const char *input, size_t size) {
    lua_getglobal(L, "data");
    lua_getfield(L, -1, name);
    lua_pushlstring(L, input, size);
    fail_and_retry(L, LUA_TSTRING);
    lua_pop(L, 1);
}

static void fail_index(lua_State *L, int count) {
    // Pre-grow the stack so the rejected allocation is the sort index.
    luaL_checkstack(L, 2 * count + 32, "preparing object");
    lua_getglobal(L, "data");
    lua_getfield(L, -1, "binary_encode");
    lua_createtable(L, 0, count);
    for (int i = 0; i < count; ++i) {
        lua_pushfstring(L, "key%d", i);
        lua_pushinteger(L, i);
        lua_rawset(L, -3);
    }
    fail_and_retry(L, LUA_TSTRING);
    lua_pop(L, 1);
}

// The value and output fit in scratch. Only the traversal grows.
static void fail_traversal(lua_State *L, const char *encode, const char *decode) {
    luaL_checkstack(L, 512, "preparing nested tables");
    lua_getglobal(L, "data");
    lua_getfield(L, -1, encode);
    lua_pushboolean(L, 1);
    for (int i = 0; i < 64; ++i) {
        lua_createtable(L, 1, 0);
        lua_insert(L, -2);
        lua_rawseti(L, -2, 1);
    }
    lua_pushvalue(L, -2);
    lua_pushvalue(L, -2);
    fail_and_retry(L, LUA_TSTRING);
    lua_call(L, 1, 1);
    lua_getfield(L, -2, decode);
    lua_insert(L, -2);
    fail_and_retry(L, LUA_TTABLE);
    lua_pop(L, 1);
}

int main(void) {
    lua_State *L = luaL_newstate();
    assert(L);
    luaL_openlibs(L);
    lua_newtable(L);
    game_data_register(L);
    // A second registration in the same state must recognize existing arrays.
    lua_getfield(L, -1, "array");
    lua_call(L, 0, 1);
    lua_newtable(L);
    game_data_register(L);
    lua_getfield(L, -1, "binary_encode");
    lua_pushvalue(L, -3);
    lua_call(L, 1, 1);
    assert(lua_objlen(L, -1) == 1 && (uint8_t)lua_tostring(L, -1)[0] == 0xc0);
    lua_pop(L, 3);
    lua_setglobal(L, "data");
    single_spill(L);
    // Force Lua allocation failure while the codec owns temporary storage.
    // Use distinct strings so interning cannot reuse a previous result.
    char data[4099];
    memset(data, 'x', sizeof data);
    fail_output(L, "json_encode", data, sizeof data);
    fail_output(L, "binary_encode", data, sizeof data);
    data[0] = data[sizeof data - 1] = '"';
    fail_output(L, "json_decode", data, sizeof data);
    memset(data, 'y', sizeof data);
    memcpy(data, "\xbe\x00\x10", 3); // Binary byte string of length 4096.
    fail_output(L, "binary_decode", data, sizeof data);
    fail_index(L, 128);
    fail_index(L, 1024);
    fail_index(L, 1025);
    fail_traversal(L, "binary_encode", "binary_decode");
    fail_traversal(L, "json_encode", "json_decode");

    int status = luaL_dofile(L, "tests/game_data.lua");
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(L, -1));
    assert(!status && !lua_gettop(L));
    lua_close(L);
    return 0;
}
