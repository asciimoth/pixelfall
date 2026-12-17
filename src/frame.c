#include "frame.h"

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
        return !input.x && !input.y && !input.tool && !input.action && !input.controls;
    if (input.controls & ~(MOVEMENT | HIDE_CURSOR | BACKGROUND_PROP))
        return false;
    if ((input.controls & BACKGROUND_PROP) && !frame_places_prop(input.tool))
        return false;
    if ((input.controls & WALK_LEFT) && (input.controls & WALK_RIGHT))
        return false;
    if ((input.controls & MOVE_UP) && (input.controls & MOVE_DOWN))
        return false;
    if (input.x >= ROOM_W || input.y >= ROOM_H || input.radius > MAX_RADIUS ||
        input.tool > POUR_BLOOD)
        return false;
    if (input.tool == DRAG || input.tool == IDLE)
        return !input.action;
    // Brushes accept both numbered presses and unnumbered held samples.
    return input.tool < CUT || input.tool == PAINT || input.tool == POUR_BLOOD || input.action;
}

bool frame_write_input(uint8_t *dst, size_t size, Input input) {
    if (size != INPUT_BYTES || !input.radius || !frame_valid_slot(input))
        return false;
    frame_put(dst, input.x, 2);
    frame_put(dst + 2, input.y, 2);
    dst[4] = input.tool;
    dst[5] = input.radius;
    frame_put(dst + 6, input.action, 4);
    dst[10] = input.controls;
    return true;
}

bool frame_read_input(Input *input, const uint8_t *src, size_t size) {
    if (size != INPUT_BYTES)
        return false;
    *input = (Input){
        frame_get(src, 2), frame_get(src + 2, 2), src[4], src[5], frame_get(src + 6, 4), src[10]};
    return input->radius && frame_valid_slot(*input);
}

size_t frame_encode(uint8_t *dst, size_t capacity, const Frame *frame) {
    if (!frame->tick || capacity < 9)
        return 0;
    frame_put(dst, frame->tick, 8);
    dst[8] = 0;
    size_t used = 9;
    for (int i = 0; i < PLAYERS; ++i) {
        Input input = frame->slots[i];
        if (!input.radius) {
            if (!frame_valid_slot(input))
                return 0;
            continue;
        }
        if (capacity - used < INPUT_BYTES || !frame_write_input(dst + used, INPUT_BYTES, input))
            return 0;
        dst[8] |= 1u << i;
        used += INPUT_BYTES;
    }
    return used;
}

bool frame_decode(Frame *frame, const uint8_t *src, size_t size) {
    if (size < 9 || src[8] >= (1u << PLAYERS))
        return false;
    Frame result = {.tick = frame_get(src, 8)};
    size_t used = 9;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(src[8] & (1u << i)))
            continue;
        if (size - used < INPUT_BYTES ||
            !frame_read_input(&result.slots[i], src + used, INPUT_BYTES))
            return false;
        used += INPUT_BYTES;
    }
    if (used != size || !result.tick)
        return false;
    *frame = result;
    return true;
}
