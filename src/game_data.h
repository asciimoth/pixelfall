#ifndef PIXELFALL_GAME_DATA_H
#define PIXELFALL_GAME_DATA_H

#include "messages.h"
#include <lua.h>

typedef struct {
    uint8_t bytes[256];
} GameDataBuffer;

// Encode a positive stack index into scratch, spilling into a Lua-owned buffer
// for larger values. Borrow until scratch expires or the pushed slot is popped.
// The byte budget includes binary framing. Raise a Lua error on failure.
MessageSpan game_data_encode_into(lua_State *L, int index, size_t limit, GameDataBuffer *scratch);
// Push an independent Lua value for one bounded binary string.
void game_data_decode(lua_State *L, MessageSpan bytes);

// Install the serialization helpers in the table on top of the Lua stack.
void game_data_register(lua_State *L);

#endif
