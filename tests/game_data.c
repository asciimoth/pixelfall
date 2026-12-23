#include "game_data.h"

#include <assert.h>
#include <lauxlib.h>
#include <lualib.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    lua_Alloc base;
    void *context;
    int failed;
} Allocator;

static void *limited(void *context, void *ptr, size_t old, size_t size) {
    Allocator *a = context;
    if (size > 1024 && size > old) {
        a->failed = 1;
        return NULL;
    }
    return a->base(a->context, ptr, old, size);
}

static void fail_output(lua_State *L, const char *name, const char *input, size_t size) {
    lua_getglobal(L, "game");
    lua_getfield(L, -1, name);
    lua_pushlstring(L, input, size);
    lua_pushvalue(L, -2);
    lua_pushvalue(L, -2);
    Allocator a = {0};
    a.base = lua_getallocf(L, &a.context);
    lua_setallocf(L, limited, &a);
    int status = lua_pcall(L, 1, 1, 0);
    lua_setallocf(L, a.base, a.context);
    assert(status && a.failed);
    lua_pop(L, 1);
    status = lua_pcall(L, 1, 1, 0);
    assert(!status && lua_type(L, -1) == LUA_TSTRING);
    lua_pop(L, 2);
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
    lua_setglobal(L, "game");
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

    int status = luaL_dofile(L, "tests/game_data.lua");
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(L, -1));
    assert(!status && !lua_gettop(L));
    lua_close(L);
    return 0;
}
