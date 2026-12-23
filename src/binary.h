#ifndef PIXELFALL_BINARY_H
#define PIXELFALL_BINARY_H

#include "messages.h"

// Tags below 0xa0 encode 0..127 and -1..-32 directly. For each string or
// container range the final three tags introduce an 8, 16 or 32-bit length.
typedef enum {
    BINARY_NUMBER = 0,
    BINARY_BYTES = 0xa0,
    BINARY_ARRAY = 0xc0,
    BINARY_MAP = 0xd0,
    BINARY_FALSE = 0xf4,
    BINARY_TRUE,
    BINARY_NULL
} BinaryType;

typedef struct {
    BinaryType type;
    union {
        size_t count;
        double number;
        MessageSpan bytes;
    };
} BinaryToken;

// Write a finite number to caller-owned space and return the byte count.
size_t binary_number(uint8_t out[9], double number);

// First length that needs a separate payload after the tag.
static inline unsigned binary_short_limit(BinaryType type) {
    return type == BINARY_BYTES ? 29 : 13;
}

// Write a string or container header and return the byte count. Only use
// the long form for counts at or above binary_short_limit(type).
size_t binary_long_header(uint8_t out[5], BinaryType type, uint32_t count);
static inline size_t binary_header(uint8_t out[5], BinaryType type, uint32_t count) {
    unsigned limit = binary_short_limit(type);
    if (count < limit) {
        out[0] = type + count;
        return 1;
    }
    return binary_long_header(out, type, count);
}

// Consume one scalar or container header. Strings borrow the input bytes.
bool binary_next(MessageSpan *input, BinaryToken *token);
// Consume a string key in strictly increasing byte order. Start with {0}.
bool binary_key(MessageSpan *input, MessageSpan *previous);
// Validate one complete wire value. Return false on invalid input or allocation failure.
bool binary_valid(MessageSpan input);

#endif
