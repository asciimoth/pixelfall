#ifndef PIXELFALL_GAME_MESSAGES_H
#define PIXELFALL_GAME_MESSAGES_H

#include "messages.h"
#include <lua.h>

// Read exactly a topic and binary payload starting at index. Borrow until Lua returns.
MessageEvent game_messages_event(lua_State *L, int index);
// Deliver validated events under the caller's protected call. Only client requests
// have a positive source slot. A nil registry reference ignores the batch.
void game_messages_deliver(lua_State *L, int ref, int slot, MessageSpan input);

#endif
