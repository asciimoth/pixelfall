#include "game_messages.h"

#include <lauxlib.h>

MessageEvent game_messages_event(lua_State *L, int index) {
    if (lua_gettop(L) != index + 1)
        luaL_error(L, "expected a message topic and payload");
    luaL_checktype(L, index, LUA_TSTRING);
    luaL_checktype(L, index + 1, LUA_TSTRING);
    MessageEvent event;
    event.topic.data = (const uint8_t *)lua_tolstring(L, index, &event.topic.size);
    event.payload.data = (const uint8_t *)lua_tolstring(L, index + 1, &event.payload.size);
    if (!messages_valid(event))
        luaL_error(L, "invalid message topic or payload size");
    return event;
}

void game_messages_deliver(lua_State *L, int ref, int slot, MessageSpan input) {
    if (ref == LUA_REFNIL)
        return;
    while (input.size) {
        MessageEvent event;
        if (!messages_next(&input, &event))
            luaL_error(L, "invalid message batch");
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        if (slot)
            lua_pushinteger(L, slot);
        lua_pushlstring(L, (const char *)event.topic.data, event.topic.size);
        lua_pushlstring(L, (const char *)event.payload.data, event.payload.size);
        lua_call(L, slot ? 3 : 2, 0);
    }
}
