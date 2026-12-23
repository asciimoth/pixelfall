#include "binary.h"
#include "frame.h"
#include "game_data.h"
#include "replica.h"

#include <lauxlib.h>
#include <lualib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Compare the three C consumers with the explicit Lua decoder. Frame the bytes
// independently so the encoder cannot normalize an invalid input before reading.
static int check_wire(lua_State *L) {
    size_t size;
    const char *data = luaL_checklstring(L, 1, &size);
    MessageSpan bytes = {(const uint8_t *)data, size};
    bool valid = lua_toboolean(L, 2);
    if (binary_valid(bytes) != valid)
        return luaL_error(L, "binary validator disagrees with Lua");
    MessageSpan topic = {(const uint8_t *)"x", 1};
    if (size <= MESSAGE_PAYLOAD) {
        Messages batch = {0};
        if (!messages_push(&batch, (MessageEvent){topic, bytes}) ||
            messages_batch_count((MessageSpan){batch.data, batch.size}, MESSAGE_BINARY) !=
                (valid ? 1 : -1))
            return luaL_error(L, "message reader disagrees with Lua");
    }

    // No baseline, so a zero-length value cannot be a deletion.
    luaL_argcheck(L, size <= REPLICA_BYTES - 6, 1, "record too large");
    uint8_t *record = lua_newuserdata(L, 6 + size);
    record[0] = 1;
    frame_put(record + 1, size, 4);
    record[5] = 'x';
    memcpy(record + 6, data, size);
    Replica peer = {0};
    bool accepted = replica_read(&peer, NULL, (MessageSpan){record, 6 + size});
    bool intact = accepted ? !messages_compare(replica_get(&peer, topic), bytes)
                           : !peer.single && !peer.pages && !peer.count && !peer.size;
    replica_close(&peer);
    if (accepted != valid || !intact)
        return luaL_error(L, "replica reader disagrees with Lua or changed the payload");
    return 0;
}

// Test the bounded writer used by gameplay, including ownership of spilled bytes.
static int bounded(lua_State *L) {
    GameDataBuffer scratch;
    lua_Integer limit = luaL_checkinteger(L, 2);
    luaL_argcheck(L, limit >= 0 && limit <= REPLICA_BYTES, 2, "invalid byte budget");
    MessageSpan bytes = game_data_encode_into(L, 1, limit, &scratch);
    bool local = bytes.size <= sizeof scratch.bytes;
    const void *storage = local ? scratch.bytes : lua_touserdata(L, 3);
    if (lua_gettop(L) != 3 || local != lua_isnil(L, 3) || bytes.data != storage)
        return luaL_error(L, "unexpected encoding buffer");
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_pushlstring(L, (const char *)bytes.data, bytes.size);
    return 1;
}

int main(int argc, char **argv) {
    if (argc > 3)
        return EXIT_FAILURE;
    lua_State *L = luaL_newstate();
    if (!L)
        return EXIT_FAILURE;
    luaL_openlibs(L);
    lua_newtable(L);
    game_data_register(L);
    lua_setglobal(L, "game");
    lua_register(L, "check_wire", check_wire);
    lua_register(L, "bounded", bounded);
    int status = luaL_loadfile(L, "tests/codec.lua");
    if (!status) {
        for (int i = 1; i < argc; ++i)
            lua_pushstring(L, argv[i]);
        status = lua_pcall(L, argc - 1, 0, 0);
    }
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(L, -1));
    lua_close(L);
    return status ? EXIT_FAILURE : EXIT_SUCCESS;
}
