#include "binary.h"

#include <assert.h>
#include <float.h>
#include <stdlib.h>
#include <string.h>

#define SPAN(literal) ((MessageSpan){(const uint8_t *)(literal), sizeof(literal) - 1})

static void wire_values(void) {
    assert(binary_valid(SPAN("\xd2\xa0\xf6\xa1x\x02")));
    assert(!binary_valid(SPAN("\xd2\xa1x\x01\xa1x\x02")));
    assert(!binary_valid(SPAN("\xd2\xa1x\x01\xa0\x02")));
    assert(!binary_valid(SPAN("\x01\x02")));
    assert(!binary_valid(SPAN("\xcf\xff\xff\xff\xff")));
    uint8_t nested[100001];
    memset(nested, 0xc1, sizeof nested);
    nested[sizeof nested - 1] = 0xf6;
    assert(binary_valid((MessageSpan){nested, sizeof nested}));
    assert(!binary_valid((MessageSpan){nested, sizeof nested - 1}));
    // Each parent still needs its second child after validation returns.
    memset(nested, 0xc2, sizeof nested / 2);
    memset(nested + sizeof nested / 2, 0, sizeof nested - sizeof nested / 2);
    assert(binary_valid((MessageSpan){nested, sizeof nested}));
    assert(!binary_valid((MessageSpan){nested, sizeof nested - 1}));
}

// Include every two-byte integer and both transitions to wider payloads.
static void integer(double n, size_t size) {
    uint8_t data[9];
    assert(binary_number(data, n) == size);
    MessageSpan input = {data, size};
    BinaryToken token;
    assert(binary_next(&input, &token) && !input.size);
    assert(token.type == BINARY_NUMBER && token.number == n);
}

// This grammar is small enough to classify every one- and two-byte input
// without using either the writer or the token reader as the expected result.
static bool single(unsigned tag) {
    return tag <= 0xa0 || tag == 0xc0 || tag == 0xd0 || (tag >= 0xf4 && tag <= 0xf6);
}

static void short_values(void) {
    assert(!binary_valid((MessageSpan){0}));
    for (unsigned a = 0; a <= 255; ++a) {
        uint8_t input[2] = {a};
        assert(binary_valid((MessageSpan){input, 1}) == single(a));
        for (unsigned b = 0; b <= 255; ++b) {
            input[1] = b;
            bool number = (a == 0xe0 && b >= 128) || (a == 0xe8 && b >= 32) ||
                          (a > 0xe0 && a < 0xf0 && a != 0xe8);
            bool valid = number || a == 0xa1 || (a == 0xc1 && single(b));
            assert(binary_valid((MessageSpan){input, 2}) == valid);
        }
    }
}

// Exact float bits matter for signed zero, subnormals and large whole numbers.
// Offsets exercise unaligned reads. The token reader must leave the next tag.
static void floats(void) {
    static const double values[] = {-0.0,   0x1p-1074,   -0x1p-1022, 0.125,   -1.25,
                                    0x1p32, -0x1p32 - 1, 0x1p53,     DBL_MAX, -DBL_MAX};
    for (size_t i = 0; i < sizeof values / sizeof *values; ++i) {
        uint8_t buffer[18];
        uint8_t *data = buffer + i % 8;
        assert(binary_number(data, values[i]) == 9 && data[0] == 0xf7);
        uint64_t bits;
        memcpy(&bits, &values[i], sizeof bits);
        for (int j = 0; j < 8; ++j)
            assert(data[1 + j] == (uint8_t)(bits >> (8 * j)));
        for (size_t n = 0; n < 9; ++n)
            assert(!binary_valid((MessageSpan){data, n}));
        assert(binary_valid((MessageSpan){data, 9}));
        data[9] = 0xf6;
        MessageSpan input = {data, 10};
        BinaryToken token;
        assert(binary_next(&input, &token) && token.type == BINARY_NUMBER);
        assert(!memcmp(&token.number, &values[i], sizeof token.number));
        assert(input.data == data + 9 && input.size == 1);
        assert(binary_next(&input, &token) && token.type == BINARY_NULL && !input.size);
    }
    // Infinity and NaN of either sign, including a nonzero low mantissa bit.
    for (int sign = 0; sign < 2; ++sign) {
        uint8_t data[9] = {0xf7};
        data[7] = 0xf0;
        data[8] = sign ? 0xff : 0x7f;
        assert(!binary_valid((MessageSpan){data, sizeof data}));
        data[1] = 1;
        assert(!binary_valid((MessageSpan){data, sizeof data}));
        data[7] = 0xf8;
        assert(!binary_valid((MessageSpan){data, sizeof data}));
    }
}

static void lengths(BinaryType type, unsigned base, unsigned limit) {
    const uint32_t counts[] = {0, 1, limit - 1, limit, 255, 256, 65535, 65536, UINT32_MAX};
    for (size_t i = 0; i < sizeof counts / sizeof *counts; ++i) {
        uint32_t n = counts[i];
        size_t width = n < limit ? 0 : n <= 255 ? 1 : n <= 65535 ? 2 : 4;
        uint8_t header[5];
        assert(binary_header(header, type, n) == width + 1);
        unsigned tag = width ? limit + (width == 1 ? 0 : width == 2 ? 1 : 2) : n;
        assert(header[0] == base + tag);
        for (size_t j = 0; j < width; ++j)
            assert(header[1 + j] == (uint8_t)(n >> (8 * j)));
        for (size_t j = 0; j <= width; ++j)
            assert(!binary_valid((MessageSpan){header, j}));
        assert(binary_valid((MessageSpan){header, width + 1}) == (n == 0));
        if (n == UINT32_MAX)
            continue;
        // A map must have room for at least one key and one value per pair.
        size_t payload = type == BINARY_MAP ? 2 * n : n;
        size_t size = width + 1 + payload;
        uint8_t *data = calloc(size, 1);
        assert(data);
        memcpy(data, header, width + 1);
        BinaryToken token;
        MessageSpan input = {data, size - 1};
        assert(!binary_next(&input, &token));
        input = (MessageSpan){data, size};
        assert(binary_next(&input, &token) && token.type == type);
        if (type == BINARY_BYTES) {
            assert(token.bytes.data == data + width + 1 && token.bytes.size == n);
            assert(!input.size);
        } else {
            assert(token.count == n && input.size == payload && input.data == data + width + 1);
        }
        free(data);
    }
}

static void objects(void) {
    MessageSpan ordered = SPAN("\xd4\xa0\xf6\xa1\0\xf5\xa2\0\xff\xf4\xa1\x80\xc0");
    assert(binary_valid(ordered));
    for (size_t i = 0; i < ordered.size; ++i)
        assert(!binary_valid((MessageSpan){ordered.data, i}));
    assert(!binary_valid(SPAN("\xd1\xf6\xf6")));
    assert(!binary_valid(SPAN("\xd1\xa2x")));
    assert(!binary_valid(SPAN("\xd2\xa1\x80\xf6\xa1\x7f\xf6")));
    // One complete pair can consume the last byte before the next key.
    assert(!binary_valid(SPAN("\xd2\xa0\xa2xy")));
    assert(!binary_valid(SPAN("\xd2\xa0\xa1x\xa0")));
    assert(!binary_valid(SPAN("\xd2\xa0\xf6\xa1x")));
    // The two objects may use identical keys. Ordering restarts in each one.
    assert(binary_valid(SPAN("\xd1\xa1z\xd1\xa1z\xf6")));
}

int main(void) {
    short_values();
    floats();
    lengths(BINARY_BYTES, 0xa0, 29);
    lengths(BINARY_ARRAY, 0xc0, 13);
    lengths(BINARY_MAP, 0xd0, 13);
    objects();
    wire_values();
    for (int i = 0; i <= 2048; ++i) {
        integer(i, i < 128 ? 1 : i < 2048 ? 2 : 3);
        integer(-1 - i, i < 32 ? 1 : i < 2048 ? 2 : 3);
    }
    integer(65535, 3);
    integer(65536, 5);
    integer(UINT32_MAX, 5);
    integer(-0x1p32, 5);
    integer(0x1p32, 9);
    // No overlong representations of integer, float or length fields.
    assert(!binary_valid(SPAN("\xe0\x7f")));
    assert(!binary_valid(SPAN("\xe8\x1f")));
    assert(!binary_valid(SPAN("\xf0\xff\x07")));
    assert(!binary_valid(SPAN("\xf3\xff\xff\0\0")));
    assert(!binary_valid(SPAN("\xf7\0\0\0\0\0\0\xf0\x3f")));
    assert(!binary_valid(SPAN("\xbd\x01x")));
    assert(!binary_valid(SPAN("\xce\0\0")));
    assert(!binary_valid(SPAN("\xdf\0\0\0\0")));
}
