#ifndef PIXELFALL_GAME_MESSAGES_H
#define PIXELFALL_GAME_MESSAGES_H

#include "game_data.h"

// Require a nonempty, bounded topic string. Borrow until Lua returns.
MessageSpan game_messages_topic(lua_State *L, int index);
// Encode a peer message into scratch.
// Capacity includes the header and topic. Copy the event before reusing
// scratch or popping Lua stack slots.
MessageEvent game_messages_event(lua_State *L, int index, size_t capacity, GameDataBuffer *scratch);
// Decode peer values for the registered topic handler or the fallback callback.
// Either registry reference can be LUA_REFNIL. Requests carry a sender slot.
// A negative slot omits the sender argument on client delivery.
void game_messages_deliver(lua_State *L, int fallback, int handlers, int slot, MessageSpan input);

#endif
