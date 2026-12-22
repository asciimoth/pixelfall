#include "cbor.h"

#include <math.h>
#include <string.h>

bool cbor_next(MessageSpan *input, CborToken *token) {
    if (!input->size)
        return false;
    uint8_t head = *input->data++;
    --input->size;
    unsigned extra = head & 31;
    uint64_t n = extra;
    if (extra >= 24) {
        if (extra > 27)
            return false;
        size_t width = 1u << (extra - 24);
        if (width > input->size)
            return false;
        n = 0;
        for (size_t i = 0; i < width; ++i)
            n = (n << 8) | *input->data++;
        input->size -= width;
    }
    token->type = head >> 5;
    token->argument = n;
    switch (token->type) {
    case CBOR_UINT:
    case CBOR_NEG:
        if (n > CBOR_INTEGER_LIMIT - (token->type == CBOR_NEG))
            return false;
        token->number = token->type == CBOR_UINT ? (double)n : -1 - (double)n;
        return true;
    case CBOR_BYTES:
        if (n > input->size)
            return false;
        token->bytes = (MessageSpan){input->data, n};
        input->data += n;
        input->size -= n;
        return true;
    case CBOR_ARRAY:
        return n <= input->size;
    case CBOR_MAP:
        return n <= input->size / 2;
    case CBOR_SIMPLE:
        token->argument = extra;
        if (head == 0xfb) {
            memcpy(&token->number, &n, sizeof n);
            return isfinite(token->number);
        }
        return head == 0xf4 || head == 0xf5 || head == 0xf6;
    default:
        return false;
    }
}

// Check before queuing a peer's request, without allocating a Lua table.
static bool value(MessageSpan *input, int depth) {
    CborToken token;
    if (!cbor_next(input, &token))
        return false;
    if (token.type != CBOR_ARRAY && token.type != CBOR_MAP)
        return true;
    if (depth >= CBOR_DEPTH)
        return false;
    MessageSpan previous = {0};
    for (uint64_t i = 0; i < token.argument; ++i) {
        if (token.type == CBOR_MAP) {
            CborToken key;
            if (!cbor_next(input, &key) || key.type != CBOR_BYTES)
                return false;
            if (i && messages_compare(previous, key.bytes) >= 0)
                return false;
            previous = key.bytes;
        }
        if (!value(input, depth + 1))
            return false;
    }
    return true;
}

bool cbor_valid(MessageSpan input) {
    return value(&input, 0) && !input.size;
}
