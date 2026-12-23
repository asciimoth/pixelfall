#ifndef PIXELFALL_GAME_DATA_H
#define PIXELFALL_GAME_DATA_H

#include "messages.h"
#include <lua.h>

typedef struct {
    uint8_t bytes[256];
} GameDataBuffer;

// Encode a positive stack index into scratch, spilling into a Lua-owned buffer
// for larger values. Borrow until scratch expires or the pushed slot is popped.
MessageSpan game_data_encode_into(lua_State *L, int index, size_t limit, GameDataBuffer *scratch);
// Encode a positive stack index. Borrow the bytes until the pushed buffer is popped.
// The byte budget includes CBOR framing. Both helpers raise Lua errors on failure.
MessageSpan game_data_encode(lua_State *L, int index, size_t limit);
// Push an independent Lua value for one bounded CBOR string.
void game_data_decode(lua_State *L, MessageSpan bytes);

// Install the serialization helpers in the table on top of the Lua stack.
void game_data_register(lua_State *L);

#endif
