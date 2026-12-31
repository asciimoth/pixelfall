#include "demo.h"

#include <assert.h>
#include <string.h>

static void fixture(Frame frame, const uint8_t *bytes, size_t n) {
    uint8_t out[FRAME_BYTES];
    assert(frame_encode(out, n - 1, &frame) == 0);
    assert(frame_encode(out, sizeof out, &frame) == n);
    assert(!memcmp(out, bytes, n));
    Frame decoded;
    assert(frame_decode(&decoded, bytes, n));
    assert(frame_encode(out, sizeof out, &decoded) == n && !memcmp(out, bytes, n));
    for (size_t i = 0; i < n; ++i)
        assert(!frame_decode(&decoded, bytes, i));
    assert(!frame_decode(&decoded, out, n + 1));
}

// A single distant cursor changes the stride of every earlier slot, including
// when all five players fill the packet. Exercise every sparse layout too.
static void layouts(void) {
    for (unsigned mask = 0; mask < (1u << PLAYERS); ++mask) {
        Frame frame = {.tick = UINT64_MAX};
        int count = 0, last = -1;
        for (int i = 0; i < PLAYERS; ++i) {
            if (!(mask & (1u << i)))
                continue;
            frame.slots[i] =
                (Input){i, ROOM_H - i - 1, SHOOT_ARROW, i + 1, UINT32_MAX - i, MOVE_UP};
            ++count;
            last = i;
        }
        for (int wide = 0; wide < (count ? 2 : 1); ++wide) {
            if (wide)
                frame.slots[last].x = -1;
            size_t n = 9 + count * (wide ? WORLD_INPUT_BYTES : INPUT_BYTES);
            uint8_t bytes[FRAME_BYTES + 1] = {0}, short_buffer[FRAME_BYTES];
            assert(frame_encode(bytes, n, &frame) == n);
            assert(bytes[8] == (mask | (wide ? 128u : 0u)));
            Frame decoded = {.tick = 123};
            for (size_t len = 0; len < n; ++len) {
                assert(!frame_decode(&decoded, bytes, len));
                assert(decoded.tick == 123);
                assert(!frame_encode(short_buffer, len, &frame));
            }
            assert(!frame_decode(&decoded, bytes, n + 1));
            assert(frame_decode(&decoded, bytes, n) && decoded.tick == frame.tick);
            for (int i = 0; i < PLAYERS; ++i) {
                Input a = frame.slots[i], b = decoded.slots[i];
                assert(a.x == b.x && a.y == b.y && a.op == b.op && a.radius == b.radius);
                assert(a.action == b.action && a.controls == b.controls);
            }
        }
    }
}

int main(void) {
    layouts();
    Input place = {51, 75, SPAWN_BOX(8), 8, 7, HIDE_CURSOR | BACKGROUND_PROP | WALK_LEFT};
    Input turn = frame_steer(place, WALK_RIGHT | MOVE_UP);
    assert(turn.x == place.x && turn.y == place.y && turn.op == place.op);
    assert(turn.action == place.action && turn.radius == place.radius);
    assert(turn.controls == (HIDE_CURSOR | BACKGROUND_PROP | WALK_RIGHT | MOVE_UP));
    Input stop = frame_steer((Input){.controls = WALK_RIGHT}, HIDE_CURSOR | BACKGROUND_PROP);
    assert(stop.controls == 0);

    for (int id = 1; id <= MATERIAL_LIMIT; ++id) {
        for (int wide = 0; wide <= 1; ++wide) {
            uint8_t buf[WORLD_INPUT_BYTES];
            size_t n = wide ? WORLD_INPUT_BYTES : INPUT_BYTES;
            Input sent = {wide ? -1 : 0, 45, frame_fill(id), 3, id % 2, WALK_LEFT | MOVE_UP};
            Input got;
            assert(frame_write_input(buf, n, sent) && frame_read_input(&got, buf, n));
            assert(frame_fills(got.op) && frame_material(got.op) == id &&
                   !frame_places_prop(got.op));
            assert(sent.controls == got.controls && sent.action == got.action);
            buf[n - 7] = 0;
            assert(!frame_read_input(&got, buf, n));
            buf[n - 7] = 254;
            assert(!frame_read_input(&got, buf, n));
        }
    }
    uint8_t empty[] = {1, 0, 0, 0, 0, 0, 0, 0, 0};
    fixture((Frame){.tick = 1}, empty, sizeof empty);
    uint8_t departure[] = {1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, DESPAWN, 0, 0, 0, 0, 0, 0};
    Input event = {.op = DESPAWN};
    fixture((Frame){.tick = 1, .slots = {[1] = event}}, departure, sizeof departure);
    assert(!frame_read_input(&event, departure + 9, INPUT_BYTES));
    assert(!frame_write_input(departure + 9, INPUT_BYTES, event));
    departure[14] = 1;
    assert(!frame_decode(&(Frame){0}, departure, sizeof departure));
    uint8_t world[] = {1,   0,   0,   0,   0,   0,    0, 0, 129, 0, 0, 0,
                       128, 255, 255, 255, 127, ROCK, 2, 1, 0,   0, 0, 64};
    fixture((Frame){1, {{INT32_MIN, INT32_MAX, BUILD_ROCK, 2, 1, 0}}}, world, sizeof world);
    // Only coordinates outside the compact range can select the wide frame.
    memset(world + 9, 0, 8);
    assert(!frame_decode(&(Frame){0}, world, sizeof world));
    world[8] = 128;
    assert(!frame_decode(&(Frame){0}, world, 9));
    uint8_t conflict[] = {0xa4, 1, 0, 0, 0,  0, 0,  0, 3,      63, 0, 64, 0, CUT, 4, 1,
                          0,    0, 0, 2, 63, 0, 64, 0, IGNITE, 3,  0, 0,  0, 0,   0};
    fixture((Frame){420, {{63, 64, CUT, 4, 1, WALK_RIGHT}, {63, 64, IGNITE, 3, 0, 0}}}, conflict,
            sizeof conflict);
    uint8_t corner[] = {8, 7, 6, 5, 4, 3, 2, 1, 16, 64, 1, 0, 1, ROCK, 2, 4, 3, 2, 1, 64};
    fixture((Frame){UINT64_C(0x0102030405060708), {[4] = {320, 256, BUILD_ROCK, 2, 0x01020304, 0}}},
            corner, sizeof corner);
    uint8_t prop[] = {2, 0, 0, 0, 0, 0, 0, 0, 1, 64, 0, 32, 0, 111, 16, 3, 0, 0, 0, 0};
    fixture((Frame){2, {{64, 32, SPAWN_BOAT(MAX_RADIUS), MAX_RADIUS, 3, 0}}}, prop, sizeof prop);
    prop[19] = BACKGROUND_PROP | MOVE_DOWN;
    fixture(
        (Frame){2, {{64, 32, SPAWN_BOAT(MAX_RADIUS), MAX_RADIUS, 3, BACKGROUND_PROP | MOVE_DOWN}}},
        prop, sizeof prop);
    prop[13] = 127;
    fixture(
        (Frame){2,
                {{64, 32, SPAWN_BARREL(MAX_RADIUS), MAX_RADIUS, 3, BACKGROUND_PROP | MOVE_DOWN}}},
        prop, sizeof prop);
    assert(!frame_valid_slot((Input){.radius = 1, .op = SPAWN_BARREL(1)}));
    prop[13] = SPRAY;
    prop[19] = MOVE_DOWN;
    fixture((Frame){2, {{64, 32, SPRAY, MAX_RADIUS, 3, MOVE_DOWN}}}, prop, sizeof prop);
    assert(!frame_valid_slot((Input){.radius = 1, .op = SPRAY}));
    prop[13] = PAINT;
    fixture((Frame){2, {{64, 32, PAINT, MAX_RADIUS, 3, MOVE_DOWN}}}, prop, sizeof prop);
    prop[15] = 0;
    fixture((Frame){2, {{64, 32, PAINT, MAX_RADIUS, 0, MOVE_DOWN}}}, prop, sizeof prop);
    prop[13] = PAINT_END;
    prop[15] = 4;
    fixture((Frame){2, {{64, 32, PAINT_END, MAX_RADIUS, 4, MOVE_DOWN}}}, prop, sizeof prop);
    assert(!frame_valid_slot((Input){.radius = 1, .op = PAINT_END}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = PAINT, .controls = BACKGROUND_PROP}));
    prop[13] = MIX_TOOL;
    fixture((Frame){2, {{64, 32, MIX_TOOL, MAX_RADIUS, 4, MOVE_DOWN}}}, prop, sizeof prop);
    prop[15] = 0;
    fixture((Frame){2, {{64, 32, MIX_TOOL, MAX_RADIUS, 0, MOVE_DOWN}}}, prop, sizeof prop);
    prop[15] = 4;
    uint8_t blood[] = {2, 0, 0, 0, 0, 0, 0, 0, 1, 64, 0, 32, 0, BLOOD, 6, 1, 0, 0, 0, 64};
    fixture((Frame){2, {{64, 32, POUR_BLOOD, DEFAULT_RADIUS, 1, 0}}}, blood, sizeof blood);
    blood[15] = 0;
    fixture((Frame){2, {{64, 32, POUR_BLOOD, DEFAULT_RADIUS, 0, 0}}}, blood, sizeof blood);
    prop[13] = 143;
    fixture((Frame){2, {{64, 32, SPAWN_FIR(MAX_RADIUS), MAX_RADIUS, 4, MOVE_DOWN}}}, prop,
            sizeof prop);
    assert(!frame_valid_slot((Input){.radius = 1, .op = SPAWN_FIR(1)}));
    prop[13] = CUSTOM;
    fixture((Frame){2, {{64, 32, CUSTOM, MAX_RADIUS, 4, MOVE_DOWN}}}, prop, sizeof prop);
    assert(!frame_valid_slot((Input){.radius = 1, .op = CUSTOM}));
    prop[13] = 144;
    fixture((Frame){2, {{64, 32, SPAWN_BOMB, MAX_RADIUS, 4, MOVE_DOWN}}}, prop, sizeof prop);
    assert(!frame_valid_slot((Input){.radius = 1, .op = SPAWN_BOMB}));
    uint8_t kick[] = {3, 0, 0, 0, 0, 0, 0, 0, 1, 64, 0, 32, 0, KICK, 6, 4, 0, 0, 0, 1};
    fixture((Frame){3, {{64, 32, KICK, DEFAULT_RADIUS, 4, WALK_LEFT}}}, kick, sizeof kick);
    assert(!frame_valid_slot((Input){64, 32, POUR_WATER, 1, 1, BACKGROUND_PROP}));
    Frame f;
    corner[14] = UINT8_MAX;
    assert(frame_decode(&f, corner, sizeof corner) && f.slots[4].radius == UINT8_MAX);
    const int offsets[] = {8, 10, 12, 13, 19};
    for (size_t i = 0; i < sizeof offsets / sizeof *offsets; ++i) {
        uint8_t old = corner[offsets[i]];
        corner[offsets[i]] = 255;
        assert(!frame_decode(&f, corner, sizeof corner));
        corner[offsets[i]] = old;
    }
    empty[0] = 0;
    assert(!frame_decode(&f, empty, sizeof empty));
    conflict[15] = 0;
    assert(!frame_decode(&f, conflict, sizeof conflict));
    // An absent slot has no encoded input. An explicit zero sample isn't canonical.
    uint8_t bytes[INPUT_BYTES] = {0};
    assert(frame_valid_slot((Input){0}));
    assert(!frame_read_input(&f.slots[0], bytes, sizeof bytes));
    assert(!frame_write_input(bytes, sizeof bytes, (Input){0}));
    Input distant = {ROOM_W, -1, CUT, 1, 1, 0};
    uint8_t signed_bytes[WORLD_INPUT_BYTES];
    assert(!frame_write_input(signed_bytes, INPUT_BYTES, distant));
    assert(!frame_write_input(signed_bytes, WORLD_INPUT_BYTES - 1, distant));
    assert(frame_write_input(signed_bytes, WORLD_INPUT_BYTES, distant));
    assert(!frame_read_input(&distant, signed_bytes, WORLD_INPUT_BYTES - 1));
    assert(!frame_encode(corner, sizeof corner, &(Frame){.tick = 1, .slots = {{.x = 1}}}));
    assert(!frame_valid_slot((Input){.op = ERASE}));
    assert(!frame_valid_slot((Input){.controls = WALK_RIGHT}));
    assert(!frame_valid_slot((Input){.radius = 1, .controls = WALK_LEFT | WALK_RIGHT}));
    assert(!frame_valid_slot((Input){.radius = 1, .controls = MOVE_UP | MOVE_DOWN}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = TOGGLE_FLIGHT}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = SPAWN_BEAM(1)}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = SPAWN_BOAT(1)}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = GRAB}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = TOSS}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = DRAG, .action = 1}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = DIG}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = JUMP}));
    assert(!frame_valid_slot((Input){.radius = 1, .op = KICK}));
    assert(!frame_valid_slot((Input){.radius = 1, .action = 1}));
    assert(frame_valid_slot((Input){ROOM_W - 1, ROOM_H - 1, CUT, MAX_RADIUS, UINT32_MAX, 0}));
    return 0;
}
