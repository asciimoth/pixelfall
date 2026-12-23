#include "game_messages.h"

#include <lauxlib.h>

MessageSpan game_messages_topic(lua_State *L, int index) {
    luaL_checktype(L, index, LUA_TSTRING);
    MessageSpan topic;
    topic.data = (const uint8_t *)lua_tolstring(L, index, &topic.size);
    if (!messages_topic(topic))
        luaL_error(L, "invalid topic");
    return topic;
}

MessageEvent game_messages_event(lua_State *L, int index, size_t capacity,
                                 GameDataBuffer *scratch) {
    if (lua_gettop(L) != index + 1)
        luaL_error(L, "expected a message topic and payload");
    MessageEvent event = {.topic = game_messages_topic(L, index)};
    if (capacity < MESSAGE_HEADER + event.topic.size)
        luaL_error(L, "message too large");
    size_t available = capacity - MESSAGE_HEADER - event.topic.size;
    if (scratch)
        event.payload = game_data_encode_into(L, index + 1, available, scratch);
    else {
        luaL_checktype(L, index + 1, LUA_TSTRING);
        event.payload.data = (const uint8_t *)lua_tolstring(L, index + 1, &event.payload.size);
        if (event.payload.size > available)
            luaL_error(L, "message too large");
    }
    return event;
}

static MessageEvent next_event(lua_State *L, MessageSpan *input) {
    MessageEvent event;
    if (!messages_next(input, &event))
        luaL_error(L, "invalid message batch");
    return event;
}

void game_messages_deliver_map(lua_State *L, int ref, MessageSpan input) {
    if (ref == LUA_REFNIL)
        return;
    while (input.size) {
        MessageEvent event = next_event(L, &input);
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        lua_pushlstring(L, (const char *)event.topic.data, event.topic.size);
        lua_pushlstring(L, (const char *)event.payload.data, event.payload.size);
        lua_call(L, 2, 0);
    }
}

void game_messages_deliver(lua_State *L, int fallback, int handlers, int slot, MessageSpan input) {
    if (!input.size || (fallback == LUA_REFNIL && handlers == LUA_REFNIL))
        return;
    // Registration is frozen. Keep the routing table below each call's arguments.
    if (handlers != LUA_REFNIL)
        lua_rawgeti(L, LUA_REGISTRYINDEX, handlers);
    while (input.size) {
        MessageEvent event = next_event(L, &input);
        const char *topic = (const char *)event.topic.data;
        bool routed = false;
        if (handlers != LUA_REFNIL) {
            lua_pushlstring(L, topic, event.topic.size);
            lua_rawget(L, -2);
            routed = !lua_isnil(L, -1);
            if (!routed)
                lua_pop(L, 1);
        }
        if (!routed) {
            if (fallback == LUA_REFNIL)
                continue;
            lua_rawgeti(L, LUA_REGISTRYINDEX, fallback);
        }
        if (slot >= 0)
            lua_pushinteger(L, slot);
        if (!routed)
            lua_pushlstring(L, topic, event.topic.size);
        game_data_decode(L, event.payload);
        lua_call(L, 1 + (slot >= 0) + !routed, 0);
    }
    if (handlers != LUA_REFNIL)
        lua_pop(L, 1);
}
