#include "frame.h"

enum { WIDE = 1 << 7, SLOT_MASK = (1 << PLAYERS) - 1 };
_Static_assert(SLOT_MASK < WIDE, "slot mask must leave room for coordinate width");

void frame_put(uint8_t *dst, uint64_t value, size_t n) {
    for (size_t i = 0; i < n; ++i)
        dst[i] = (uint8_t)(value >> (8 * i));
}

uint64_t frame_get(const uint8_t *src, size_t n) {
    uint64_t value = 0;
    for (size_t i = 0; i < n; ++i)
        value |= (uint64_t)src[i] << (8 * i);
    return value;
}

bool frame_valid_slot(Input input) {
    if (!input.radius)
        return !input.x && !input.y && (input.tool == IDLE || input.tool == DESPAWN) &&
               !input.action && !input.controls;
    if (input.controls & ~(MOVEMENT | HIDE_CURSOR | BACKGROUND_PROP))
        return false;
    if ((input.controls & BACKGROUND_PROP) && !frame_places_prop(input.tool))
        return false;
    if ((input.controls & WALK_LEFT) && (input.controls & WALK_RIGHT))
        return false;
    if ((input.controls & MOVE_UP) && (input.controls & MOVE_DOWN))
        return false;
    if (input.radius > MAX_RADIUS ||
        (input.tool > SHOOT_FIRE_ARROW && !frame_places_prop(input.tool)))
        return false;
    if (input.tool == DRAG || input.tool == IDLE)
        return !input.action;
    // Brushes accept both numbered presses and unnumbered held samples.
    return input.tool < CUT || input.tool == PAINT || input.tool == POUR_BLOOD || input.action;
}

static bool local_coordinates(Input input) {
    return (unsigned)input.x < ROOM_W && (unsigned)input.y < ROOM_H;
}

bool frame_local_slot(Input input) {
    return local_coordinates(input) && frame_valid_slot(input);
}

static void write_slot(uint8_t *dst, bool wide, Input input) {
    size_t width = wide ? 4 : 2;
    frame_put(dst, input.x, width);
    frame_put(dst + width, input.y, width);
    dst += 2 * width;
    dst[0] = input.tool;
    dst[1] = input.radius;
    frame_put(dst + 2, input.action, 4);
    dst[6] = input.controls;
}

static Input read_slot(const uint8_t *src, bool wide) {
    int32_t x = wide ? frame_coord(src) : (int32_t)frame_get(src, 2);
    int32_t y = wide ? frame_coord(src + 4) : (int32_t)frame_get(src + 2, 2);
    src += wide ? 8 : 4;
    return (Input){x, y, src[0], src[1], frame_get(src + 2, 4), src[6]};
}

bool frame_write_input(uint8_t *dst, size_t size, Input input) {
    bool wide = size == WORLD_INPUT_BYTES;
    if ((!wide && size != INPUT_BYTES) || !input.radius ||
        !(wide ? frame_valid_slot(input) : frame_local_slot(input)))
        return false;
    write_slot(dst, wide, input);
    return true;
}

bool frame_read_input(Input *input, const uint8_t *src, size_t size) {
    bool wide = size == WORLD_INPUT_BYTES;
    if (!wide && size != INPUT_BYTES)
        return false;
    Input result = read_slot(src, wide);
    if (!result.radius || !(wide ? frame_valid_slot(result) : frame_local_slot(result)))
        return false;
    *input = result;
    return true;
}

size_t frame_encode(uint8_t *dst, size_t capacity, const Frame *frame) {
    if (!frame->tick || capacity < 9)
        return 0;
    frame_put(dst, frame->tick, 8);
    // Bit 7 selects wide coordinates for the entire frame.
    size_t stride = INPUT_BYTES;
    for (int i = 0; i < PLAYERS; ++i)
        if (!local_coordinates(frame->slots[i])) {
            stride = WORLD_INPUT_BYTES;
            break;
        }
    dst[8] = stride == WORLD_INPUT_BYTES ? WIDE : 0;
    size_t used = 9;
    for (int i = 0; i < PLAYERS; ++i) {
        Input input = frame->slots[i];
        if (!frame_valid_slot(input))
            return 0;
        if (!input.radius && input.tool != DESPAWN)
            continue;
        if (capacity - used < stride)
            return 0;
        write_slot(dst + used, stride == WORLD_INPUT_BYTES, input);
        dst[8] |= 1u << i;
        used += stride;
    }
    return used;
}

bool frame_decode(Frame *frame, const uint8_t *src, size_t size) {
    if (size < 9 || (src[8] & ~(WIDE | SLOT_MASK)))
        return false;
    bool wide = src[8] & WIDE;
    size_t stride = wide ? WORLD_INPUT_BYTES : INPUT_BYTES;
    bool needs_wide = false;
    Frame result = {.tick = frame_get(src, 8)};
    size_t used = 9;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(src[8] & (1u << i)))
            continue;
        if (size - used < stride)
            return false;
        Input input = read_slot(src + used, wide);
        if ((!input.radius && input.tool != DESPAWN) ||
            !(wide ? frame_valid_slot(input) : frame_local_slot(input)))
            return false;
        result.slots[i] = input;
        if (wide && !local_coordinates(input))
            needs_wide = true;
        used += stride;
    }
    if (used != size || !result.tick || (stride == WORLD_INPUT_BYTES && !needs_wide))
        return false;
    *frame = result;
    return true;
}
