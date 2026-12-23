#include "binary.h"
#include "frame.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(double) == sizeof(uint64_t), "binary numbers need 64-bit doubles");

// The two-byte form stores the sign and high three bits in the tag.
// All wider payloads are little endian. Reject longer encodings of the
// same value so byte equality is sufficient for replica comparisons.
enum {
    SMALL_NEG = 0x80,
    POS12 = 0xe0,
    NEG12 = 0xe8,
    POS16 = 0xf0,
    NEG16,
    POS32,
    NEG32,
    FLOAT64 = 0xf7
};

// Float payloads may be unaligned. Copy their bits without rounding.
static uint64_t little_endian(uint64_t bits) {
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap64(bits);
#else
    return bits;
#endif
}

static bool compact_integer(double number) {
    return number >= -0x1p32 && number <= UINT32_MAX && (int64_t)number == number &&
           !(number == 0 && signbit(number));
}

size_t binary_number(uint8_t out[9], double number) {
    if (compact_integer(number)) {
        // Negative integers encode -1-n, so both signs use an unsigned argument.
        bool neg = number < 0;
        uint32_t n = neg ? -1 - number : number;
        if (n < (neg ? 32u : 128u)) {
            out[0] = (neg ? SMALL_NEG : 0) + n;
            return 1;
        }
        if (n < 2048) {
            out[0] = (neg ? NEG12 : POS12) + (n >> 8);
            out[1] = n;
            return 2;
        }
        if (n <= UINT16_MAX) {
            out[0] = POS16 + neg;
            frame_put(out + 1, n, 2);
            return 3;
        }
        out[0] = POS32 + neg;
        frame_put(out + 1, n, 4);
        return 5;
    }
    uint64_t bits;
    memcpy(&bits, &number, sizeof bits);
    out[0] = FLOAT64;
    bits = little_endian(bits);
    memcpy(out + 1, &bits, sizeof bits);
    return 9;
}

static unsigned length_width(uint32_t count) {
    return count <= UINT8_MAX ? 1 : count <= UINT16_MAX ? 2 : 4;
}

size_t binary_long_header(uint8_t out[5], BinaryType type, uint32_t count) {
    unsigned limit = binary_short_limit(type);
    unsigned width = length_width(count);
    out[0] = type + limit + (width == 4 ? 2 : width - 1);
    frame_put(out + 1, count, width);
    return 1 + width;
}

// Extended lengths cannot be zero, so zero signals a truncated or overlong field.
static uint32_t extended_length(MessageSpan *input, unsigned limit, unsigned code) {
    unsigned width = 1u << (code - limit);
    if (input->size < width)
        return 0;
    uint32_t n = frame_get(input->data, width);
    input->data += width;
    input->size -= width;
    return n >= limit && width == length_width(n) ? n : 0;
}

static inline bool read_length(MessageSpan *input, BinaryType type, unsigned tag, size_t *count) {
    unsigned limit = binary_short_limit(type);
    uint32_t n = tag - type;
    if (n >= limit) {
        n = extended_length(input, limit, n);
        if (!n)
            return false;
    }
    *count = n;
    return n <= input->size / (type == BINARY_MAP ? 2 : 1);
}

static inline bool read_string(MessageSpan *input, unsigned tag, MessageSpan *bytes) {
    size_t size;
    if (!read_length(input, BINARY_BYTES, tag, &size))
        return false;
    *bytes = (MessageSpan){input->data, size};
    input->data += size;
    input->size -= size;
    return true;
}

// Inlining lets validation skip materializing scalar values while sharing
// all canonical encoding checks with the Lua decoder.
static inline bool next_token(MessageSpan *input, BinaryToken *token) {
    if (!input->size)
        return false;
    unsigned tag = *input->data++;
    --input->size;
    token->type = BINARY_NUMBER;
    if (tag < BINARY_BYTES) {
        token->number = tag < SMALL_NEG ? (int)tag : SMALL_NEG - 1 - (int)tag;
        return true;
    }
    if (tag < BINARY_ARRAY) {
        token->type = BINARY_BYTES;
        return read_string(input, tag, &token->bytes);
    }
    if (tag < POS12) {
        token->type = tag < BINARY_MAP ? BINARY_ARRAY : BINARY_MAP;
        return read_length(input, token->type, tag, &token->count);
    }
    if (tag < POS16) {
        if (!input->size)
            return false;
        int n = ((tag & 7) << 8) | *input->data++;
        --input->size;
        token->number = tag < NEG12 ? n : -1 - n;
        return n >= (tag < NEG12 ? 128 : 32);
    }
    if (tag <= NEG32) {
        unsigned width = tag < POS32 ? 2 : 4;
        if (input->size < width)
            return false;
        uint32_t n = width == 2 ? frame_get(input->data, 2) : frame_get(input->data, 4);
        input->data += width;
        input->size -= width;
        token->number = tag & 1 ? -1.0 - n : n;
        return n >= (width == 2 ? 2048u : 65536u);
    }
    if (tag <= BINARY_NULL) {
        token->type = tag;
        return true;
    }
    if (tag != FLOAT64 || input->size < 8)
        return false;
    uint64_t bits;
    memcpy(&bits, input->data, sizeof bits);
    bits = little_endian(bits);
    input->data += 8;
    input->size -= 8;
    memcpy(&token->number, &bits, sizeof bits);
    return isfinite(token->number) && !compact_integer(token->number);
}

bool binary_next(MessageSpan *input, BinaryToken *token) {
    return next_token(input, token);
}

bool binary_key(MessageSpan *input, MessageSpan *previous) {
    if (!input->size)
        return false;
    unsigned tag = *input->data++;
    --input->size;
    MessageSpan key;
    if (tag < BINARY_BYTES || tag >= BINARY_ARRAY || !read_string(input, tag, &key) ||
        (previous->data && messages_compare(*previous, key) >= 0))
        return false;
    *previous = key;
    return true;
}

typedef struct {
    size_t remaining;
    bool map;
    MessageSpan key;
} Container;

// Save a parent only when siblings follow the nested value. Even a very
// long chain of single-child containers needs no extra storage.
bool binary_valid(MessageSpan input) {
    Container local[16], *parents = local, current = {.remaining = 1};
    size_t depth = 0, capacity = sizeof local / sizeof *local;
    bool valid = false;
    for (;;) {
        if (current.map && !binary_key(&input, &current.key))
            break;
        BinaryToken token;
        if (!next_token(&input, &token))
            break;
        --current.remaining;
        if ((token.type == BINARY_ARRAY || token.type == BINARY_MAP) && token.count) {
            if (current.remaining) {
                if (depth == capacity) {
                    if (capacity > SIZE_MAX / 2 / sizeof *parents)
                        break;
                    Container *grown = malloc(2 * capacity * sizeof *parents);
                    if (!grown)
                        break;
                    memcpy(grown, parents, depth * sizeof *parents);
                    if (parents != local)
                        free(parents);
                    parents = grown;
                    capacity *= 2;
                }
                parents[depth++] = current;
            }
            current = (Container){.remaining = token.count, .map = token.type == BINARY_MAP};
        } else if (!current.remaining) {
            if (!depth) {
                valid = !input.size;
                break;
            }
            current = parents[--depth];
        }
    }
    if (parents != local)
        free(parents);
    return valid;
}
