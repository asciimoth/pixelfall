#ifndef PIXELFALL_FRAME_H
#define PIXELFALL_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    STATION_W = 640,
    STATION_H = 384,
    VIEW_W = 640,
    VIEW_H = 384,
    ROOM_W = 5 * STATION_W,
    SURFACE_Y = STATION_H, // Top of the original terrain, in world cells.
    ROOM_H = 3 * STATION_H,
    PLAYERS = 5,
    HZ = 60,
    DEFAULT_RADIUS = 6,
    MAX_RADIUS = 16,
    INPUT_BYTES = 11,
    FRAME_BYTES = 9 + PLAYERS * INPUT_BYTES
};

typedef enum {
    IDLE,
    POUR_SAND,
    POUR_WATER,
    BUILD_ROCK,
    BUILD_WOOD,
    IGNITE,
    POUR_OIL,
    ERASE,
    CUT,
    DIG,
    JUMP,
    TOGGLE_FLIGHT,
    SPAWN_BEAM,
    SPAWN_BOX,
    GRAB,
    TOSS,
    DRAG,
    SPAWN_BOAT,
    KICK,
    SPAWN_BARREL,
    SPRAY,
    PAINT,
    PAINT_END,
    POUR_BLOOD,
    SPAWN_FIR
} Tool;

static inline bool frame_places_prop(Tool tool) {
    return tool == SPAWN_BEAM || tool == SPAWN_BOX || tool == SPAWN_BOAT || tool == SPAWN_BARREL ||
           tool == SPAWN_FIR;
}

enum {
    WALK_LEFT = 1,
    WALK_RIGHT = 2,
    HIDE_CURSOR = 4,
    MOVE_UP = 8,
    MOVE_DOWN = 16,
    BACKGROUND_PROP = 32,
    MOVEMENT = WALK_LEFT | WALK_RIGHT | MOVE_UP | MOVE_DOWN
};

typedef struct {
    uint16_t x, y;
    uint8_t tool, radius; // radius zero means absent
    uint32_t action;      // nonzero for a single stamp, zero for held input
    uint8_t controls;     // movement, cursor visibility and placement layer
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
