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
    CUT_RADIUS = 16,
    INPUT_BYTES = 11,
    WORLD_INPUT_BYTES = 15,
    FRAME_BYTES = 9 + PLAYERS * WORLD_INPUT_BYTES
};

// Simulation operations. A placement ID occupies one opcode on the wire.
typedef enum {
    IDLE,
    IGNITE,
    HEAT_TOOL,
    COOL_TOOL,
    ERASE,
    CUT,
    DIG,
    JUMP,
    TOGGLE_FLIGHT,
    GRAB,
    TOSS,
    DRAG,
    KICK,
    SPRAY,
    PAINT,
    PAINT_END,
    CUSTOM, // A numbered press interpreted by the host script.
    SHOOT_ARROW,
    SHOOT_FIRE_ARROW,
    MIX_TOOL,
    DESPAWN,            // Host-only frame event. All other input fields must be zero.
    FILL_FLAG = 1 << 8, // Low byte is a material ID when this bit is set.
    MATERIAL_LIMIT = 253,
    PLACEMENT_FIRST = 64,
    PLACEMENT_LAST = 254
} Operation;

// A numbered placement chooses a definition published at startup.
static inline bool frame_places_prop(int op) {
    return op >= PLACEMENT_FIRST && op <= PLACEMENT_LAST;
}

static inline bool frame_fills(int op) {
    return op > FILL_FLAG && op <= FILL_FLAG + MATERIAL_LIMIT;
}

static inline int frame_fill(uint8_t id) {
    return id ? FILL_FLAG | id : IDLE;
}

// Only for a validated fill operation.
static inline uint8_t frame_material(int op) {
    return (uint8_t)op;
}

// True when a player operation requires a numbered press.
static inline bool frame_requires_tap(int op) {
    return op >= CUT && op != DRAG && op != PAINT && op != MIX_TOOL && !frame_fills(op);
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
    int32_t x, y;
} Origin;

// Signed world cells on the wire. Simulation and display use cells relative to
// a tile-aligned origin so even very distant bodies keep subcell precision.
typedef struct {
    int32_t x, y;
    uint16_t op;
    uint8_t radius;   // radius zero means absent unless op is DESPAWN
    uint32_t action;  // nonzero for a single stamp, zero for held input
    uint8_t controls; // movement, cursor visibility and placement layer
} Input;

// A newer sample can steer a queued press without moving its target or
// changing its placement layer and cursor visibility.
static inline Input frame_steer(Input in, uint8_t controls) {
    in.controls = (in.controls & ~MOVEMENT) | (controls & MOVEMENT);
    return in;
}

// Retain the pointer and movement when a numbered action has already run.
static inline Input frame_idle(Input in) {
    in.op = IDLE;
    in.action = 0;
    in.controls &= ~BACKGROUND_PROP;
    return in;
}

typedef struct {
    uint64_t tick;
    Input slots[PLAYERS];
} Frame;

// Little-endian primitives. Caller provides n bytes, 1 <= n <= 8.
static inline void frame_put(uint8_t *dst, uint64_t value, size_t n) {
    for (size_t i = 0; i < n; ++i)
        dst[i] = (uint8_t)(value >> (8 * i));
}

static inline uint64_t frame_get(const uint8_t *src, size_t n) {
    uint64_t value = 0;
    for (size_t i = 0; i < n; ++i)
        value |= (uint64_t)src[i] << (8 * i);
    return value;
}

// Convert a two's-complement wire coordinate without an out-of-range signed cast.
static inline int32_t frame_coord(const uint8_t *src) {
    int64_t word = frame_get(src, 4);
    return word <= INT32_MAX ? word : word - INT64_C(4294967296);
}

// A frame slot is absent, a player sample, or a host departure.
bool frame_valid_slot(Input input);
// True for slots that can be passed directly to a local simulation grid.
bool frame_local_slot(Input input);
// Encode into the indicated capacity. Return bytes used or zero for invalid input.
// Decoders require an exact length. Tick zero is reserved for the initial world.
size_t frame_encode(uint8_t *dst, size_t capacity, const Frame *frame);
bool frame_decode(Frame *frame, const uint8_t *src, size_t size);
// Exactly INPUT_BYTES for compact local coordinates or WORLD_INPUT_BYTES
// for signed world coordinates. Only player samples have standalone encodings.
bool frame_write_input(uint8_t *dst, size_t size, Input input);
bool frame_read_input(Input *input, const uint8_t *src, size_t size);

#endif
