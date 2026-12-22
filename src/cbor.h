#ifndef PIXELFALL_CBOR_H
#define PIXELFALL_CBOR_H

#include "messages.h"

enum { CBOR_UINT = 0, CBOR_NEG = 1, CBOR_BYTES = 2, CBOR_ARRAY = 4, CBOR_MAP = 5, CBOR_SIMPLE = 7 };
enum { CBOR_DEPTH = 64 };
#define CBOR_INTEGER_LIMIT (UINT64_C(1) << 53)

typedef struct {
    unsigned type;
    uint64_t argument; // Container count, integer argument or simple value code.
    double number;
    MessageSpan bytes;
} CborToken;

// Consume one supported scalar or container header. False on malformed input.
bool cbor_next(MessageSpan *input, CborToken *token);
// Validate one complete wire value, including strictly byte-sorted object keys.
bool cbor_valid(MessageSpan input);

#endif
