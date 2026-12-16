#ifndef PIXELFALL_FRAME_H
#define PIXELFALL_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    ROOM_W = 640,
    ROOM_H = 384,
    PLAYERS = 5,
    HZ = 60,
    MAX_RADIUS = 16,
    INPUT_BYTES = 10,
    FRAME_BYTES = 9 + PLAYERS * INPUT_BYTES
};

typedef enum { IDLE, POUR_SAND, POUR_WATER, BUILD_ROCK, BUILD_WOOD, IGNITE, ERASE, CUT } Tool;

typedef struct {
    uint16_t x, y;
    uint8_t tool, radius; // radius zero hides this slot
    uint32_t action;      // nonzero for a single stamp, zero for held input
} Input;

typedef struct {
    uint64_t tick;
    Input slots[PLAYERS];
} Frame;

// Little-endian primitives. Caller provides n bytes, 1 <= n <= 8.
void frame_put(uint8_t *dst, uint64_t value, size_t n);
uint64_t frame_get(const uint8_t *src, size_t n);

// A frame slot is either entirely zero (absent) or a valid player sample.
bool frame_valid_slot(Input input);
// Encode into the indicated capacity. Return bytes used or zero for invalid input.
// Decoders require an exact length. Tick zero is reserved for the initial world.
size_t frame_encode(uint8_t *dst, size_t capacity, const Frame *frame);
bool frame_decode(Frame *frame, const uint8_t *src, size_t size);
bool frame_write_input(uint8_t *dst, size_t size, Input input);
bool frame_read_input(Input *input, const uint8_t *src, size_t size);

#endif
