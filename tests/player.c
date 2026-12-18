#include "stream_check.h"
#include "player.h"
#include "rigid.h"
#include "session.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define CELL(w, x, y) ((w)->cells[sim_tile(x, y)][sim_index(x, y)])

static void motion(World *w) {
    // A fast fall onto a one-cell floor, then walk into the room boundary.
    for (int x = 0; x < 64; ++x)
        CELL(w, x, 64) = ROCK;
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = SUBCELL, .y = 52 * SUBCELL, .vy = 64};
    assert(sim_restore(w, ROOM_SEED, 0));
    Frame f = {1, {{.radius = 1, .controls = WALK_LEFT}}};
    assert(sim_step(w, &f, false));
    assert(p->x == 0 && p->y == (64 - PLAYER_H) * SUBCELL && p->grounded && !p->vy);
    assert(p->damage == 1 && w->transfers.ejected == 1);
    f = (Frame){2, {{.radius = 1, .controls = WALK_RIGHT}}};
    assert(sim_step(w, &f, false));
    assert(p->x == 24 && p->grounded);
    f = (Frame){3, {{.radius = 1, .tool = JUMP, .action = 1}}};
    assert(sim_step(w, &f, false));
    assert(!p->grounded && p->vy == -64);
    f.tick++;
    assert(sim_step(w, &f, false));
    assert(p->vy == -60); // No mid-air jump.

    rigid_close(w);
    // A half-cell overlap at the far edge still blocks the head.
    CELL(w, 7, 44) = ROCK;
    assert(sim_restore(w, w->seed, w->tick));
    assert(sim_step(w, &(Frame){.tick = 5}, false));
    assert(!p->vy && p->y == 45 * SUBCELL && !p->grounded);

    p->x = (ROOM_W - PLAYER_W) * SUBCELL;
    p->y = (ROOM_H - PLAYER_H) * SUBCELL;
    p->damage = UINT16_MAX - 1;
    CELL(w, ROOM_W - 1, ROOM_H - 1) = EMBER;
    assert(sim_restore(w, w->seed, w->tick));
    for (int t = 6; t <= 7; ++t) {
        f = (Frame){t, {{.radius = 1, .controls = WALK_RIGHT}}};
        assert(sim_step(w, &f, false));
        assert(p->grounded && p->x == (ROOM_W - PLAYER_W) * SUBCELL);
        assert(p->burning && p->damage == UINT16_MAX);
        assert(w->transfers.ejected == (t == 6));
    }
    rigid_close(w);
}

static void dune(World *w) {
    memset(w, 0, sizeof *w);
    // A settled one-to-one slope with its crest at a four-tile corner.
    for (int x = 32; x <= 96; ++x) {
        CELL(w, x, 76) = ROCK;
        for (int y = 64 + abs(x - 64); y < 76; ++y)
            CELL(w, x, y) = GRAIN;
    }
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 41 * SUBCELL, .y = (76 - PLAYER_H) * SUBCELL};
    assert(sim_restore(w, ROOM_SEED, 0));
    for (int t = 1; t <= 56; ++t) {
        int sign = t <= 28 ? 1 : -1;
        int x = p->x + sign * 24;
        Frame f = {t, {{.radius = 1, .controls = sign > 0 ? WALK_RIGHT : WALK_LEFT}}};
        assert(sim_step(w, &f, false));
        assert(p->x == x && p->grounded && !p->vy);
        int floor = 76;
        for (int col = x / SUBCELL; col * SUBCELL < x + PLAYER_W * SUBCELL; ++col)
            while (CELL(w, col, floor - 1) == GRAIN)
                --floor;
        assert(p->y == (floor - PLAYER_H) * SUBCELL);
    }

    // A fast landing and jump from the crest. Erasing the support restores gravity.
    p->x = 62 * SUBCELL;
    p->y = (61 - PLAYER_H) * SUBCELL;
    p->vy = 64;
    player_step(p, w, (Input){0});
    assert(p->grounded && p->y == (64 - PLAYER_H) * SUBCELL);
    Player landed = *p;
    player_step(p, w, (Input){.tool = JUMP});
    assert(!p->grounded && p->vy == -64);
    *p = landed;
    assert(sim_step(w, &(Frame){57, {{64, 65, ERASE, 2, 1, 0}}}, false));
    assert(!p->grounded && p->vy == 4);

    // The first rise needs headroom. Flight never auto-steps over sand.
    p->x = (53 - PLAYER_W) * SUBCELL;
    p->y = (76 - PLAYER_H) * SUBCELL;
    p->vy = 0;
    Input right = {.controls = WALK_RIGHT};
    CELL(w, 47, 65) = ROCK;
    player_step(p, w, right);
    assert(p->x == 47 * SUBCELL && p->y == 66 * SUBCELL);
    CELL(w, 47, 65) = AIR;
    p->flying = true;
    player_step(p, w, right);
    assert(p->x == 47 * SUBCELL && p->y == 66 * SUBCELL);
    p->flying = false;
    CELL(w, 53, 74) = GRAIN;
    player_step(p, w, right);
    assert(p->x == 47 * SUBCELL && p->y == 66 * SUBCELL);
}

static void ramp(World *w) {
    memset(w, 0, sizeof *w);
    // Settle a beam across uneven supports, then land near its low end.
    CELL(w, 38, 76) = ROCK;
    CELL(w, 89, 66) = ROCK;
    assert(sim_restore(w, ROOM_SEED, 0) && rigid_open(w));
    assert(rigid_add(w, 32, 54, 64, 4, 0, 0));
    for (int t = 1; t <= 120; ++t)
        assert(sim_step(w, &(Frame){.tick = t}, false));
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 40 * SUBCELL, .y = 50 * SUBCELL};
    for (int t = 121; t <= 140; ++t)
        assert(sim_step(w, &(Frame){.tick = t}, false));
    assert(p->grounded);
    int start = p->y;
    for (int t = 1; t <= 54; ++t) {
        int sign = t <= 27 ? 1 : -1;
        int x = p->x + sign * 24;
        Frame f = {w->tick + 1, {{.radius = 1, .controls = sign > 0 ? WALK_RIGHT : WALK_LEFT}}};
        assert(sim_step(w, &f, false));
        assert(p->x == x && p->grounded && !p->vy);
        if (t == 27)
            assert(p->y <= start - 6 * SUBCELL);
    }
    assert(p->y == start);
    rigid_close(w);
}

static void uneven_prop(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 48; x < 80; ++x)
        CELL(w, x, 64) = ROCK;
    assert(sim_restore(w, ROOM_SEED, 0) && rigid_open(w));
    assert(rigid_add(w, 48, 60, 32, 4, 0, 0));
    // Carve a single raised pixel at x=58 and a two-cell ledge at x=70.
    for (int x = 48; x < 70; ++x) {
        rigid_edit(w, x, 60, ERASE);
        if (x != 58)
            rigid_edit(w, x, 61, ERASE);
    }
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    Player p = {.spawned = true, .x = 52 * SUBCELL, .y = 52 * SUBCELL};
    Input right = {.controls = WALK_RIGHT};
    sim_write(w, 52, 51, ROCK);
    player_step(&p, w, right);
    assert(p.x == 52 * SUBCELL && p.y == 52 * SUBCELL);
    sim_write(w, 52, 51, AIR);
    p.flying = true;
    player_step(&p, w, right);
    assert(p.x == 52 * SUBCELL && p.y == 52 * SUBCELL);
    p.flying = false;
    for (int i = 1; i <= 8; ++i) {
        player_step(&p, w, right);
        assert(p.grounded && p.x == 52 * SUBCELL + i * 24);
        assert(p.y == (i <= 4 ? 51 : 52) * SUBCELL);
    }
    player_step(&p, w, right);
    assert(p.x == (70 - PLAYER_W) * SUBCELL && p.y == 52 * SUBCELL);
    rigid_close(w);
}

static void water(World *w) {
    sim_init(w, ROOM_SEED);
    Player *p = &w->players[0];
    const int surface = (SURFACE_Y + 67 - 4) * SUBCELL;
    for (int t = 1; t <= 60; ++t) {
        Frame f = {t, {{.radius = 1}}};
        assert(sim_step(w, &f, false));
        if (t == 1)
            assert(p->swimming && !p->grounded && p->vy < 0);
        if (t >= 36)
            assert(p->swimming && p->y == surface && !p->vy);
    }
    // Removing the gate drops the waterline by one row per tick. The player
    // should still be able to jump while riding that moving surface.
    for (int y = SURFACE_Y + 123; y < SURFACE_Y + 132; ++y)
        for (int x = 260; x < 380; ++x)
            sim_write(w, x, y, AIR);
    assert(sim_step(w, &(Frame){.tick = 61}, false));
    for (int t = 62; t < 80; ++t)
        assert(sim_step(w, &(Frame){.tick = t}, false));
    assert(p->vy == SUBCELL && p->swimming);
    Frame jump = {80, {{.tool = JUMP, .radius = 1, .action = 2}}};
    assert(sim_step(w, &jump, false));
    assert(p->vy == -64);

    // Jump clear, fall back in, then follow a receding waterline.
    sim_init(w, ROOM_SEED);
    *p = (Player){.spawned = true, .x = 303 * SUBCELL, .y = surface};
    player_step(p, w, (Input){.tool = JUMP});
    assert(!p->swimming && p->vy == -64);
    for (int i = 0; i < 60; ++i)
        player_step(p, w, (Input){0});
    assert(p->swimming && p->y == surface);
    for (int x = 260; x < 380; ++x)
        CELL(w, x, SURFACE_Y + 67) = AIR;
    assert(sim_restore(w, w->seed, w->tick));
    for (int i = 0; i < 10; ++i)
        player_step(p, w, (Input){0});
    assert(p->swimming && p->y == surface + SUBCELL);
    player_step(p, w, (Input){.controls = MOVE_DOWN});
    assert(p->swimming && p->vy > 0);
    // Toggle in mid-dive, then hover underwater without any further input.
    Input toggle = {.tool = TOGGLE_FLIGHT};
    player_step(p, w, toggle);
    int y = p->y;
    player_step(p, w, (Input){0});
    assert(p->flying && !p->vy && p->y == y);
    player_step(p, w, toggle);
    assert(!p->flying && p->vy < 0);
    // Rising through a low ceiling is blocked even at a tile boundary.
    CELL(w, 304, SURFACE_Y + 63) = ROCK;
    assert(sim_restore(w, w->seed, w->tick));
    for (int i = 0; i < 5; ++i)
        player_step(p, w, (Input){0});
    assert(p->y == (SURFACE_Y + 64) * SUBCELL && !p->vy);
    // A narrow stream cannot hold a player in the air.
    memset(w->cells, 0, CELLS);
    for (int row = SURFACE_Y + 64; row < SURFACE_Y + 74; ++row)
        CELL(w, 305, row) = WATER;
    assert(sim_restore(w, w->seed, w->tick));
    player_step(p, w, (Input){0});
    assert(!p->swimming && p->vy == 4);
}

static void flight(Session *s) {
    session_init(s, ROOM_SEED);
    FILE *file = tmpfile();
    TestStream *link = calloc(1, sizeof *link);
    assert(link && file && session_header(s, file, true));
    Player *p = &s->world.players[0];
    Input toggle = {.radius = 1, .tool = TOGGLE_FLIGHT, .action = 1};
    for (int t = 1; t <= 90; ++t) {
        Input in = {.radius = 1};
        if (t <= 2)
            in = toggle; // A retransmission cannot turn flight off.
        if (t == 4)
            in.controls = MOVE_DOWN;
        if (t >= 5 && t <= 70)
            in.controls = MOVE_UP | WALK_RIGHT;
        if (t == 90) {
            in = toggle;
            in.action = 2;
        }
        assert(session_input(s, 0, in) && session_seal(s) && session_save(s, file));
        stream_check(link, s, 0);
        assert(p->flying == (t < 90) && !p->swimming);
        if (t <= 4)
            assert(p->grounded && p->y == (SURFACE_Y + 113) * SUBCELL && !p->vy);
        if (t == 5)
            assert(p->y == (SURFACE_Y + 113) * SUBCELL - 24 && p->x == 303 * SUBCELL + 24);
        if (t >= 71 && t < 90)
            assert(!p->vy && p->y == (SURFACE_Y + 14) * SUBCELL && !p->grounded);
    }
    assert(p->vy == 4 && p->y == (SURFACE_Y + 14) * SUBCELL + 4);
    free(link);
    assert(session_finish(file));
    rewind(file);
    assert(session_header(s, file, false));
    bool done;
    for (int t = 1; t <= 90; ++t) {
        assert(session_load(s, file, &done) && !done);
        assert(p->flying == (t < 90));
    }
    fclose(file);
}

static void interaction(Session *s) {
    session_init(s, ROOM_SEED);
    Input dig = {.tool = DIG, .radius = 1, .action = 1, .controls = HIDE_CURSOR | MOVE_DOWN};
    assert(session_input(s, 0, dig) && session_seal(s));
    Player *p = &s->world.players[0];
    assert(!p->grounded && p->vy > 0 && CELL(&s->world, 306, SURFACE_Y + 127) != WOOD);
    Input walk = {.radius = 1, .controls = WALK_RIGHT | HIDE_CURSOR};
    assert(session_input(s, 1, walk));
    int x = (334 - PLAYER_W / 2) * SUBCELL;
    for (int t = 2; t <= 4; ++t) {
        assert(session_input(s, 0, dig) && session_seal(s));
        const Snapshot *v = session_view(s, UINT64_MAX);
        assert(v->frame.slots[0].tool == IDLE && !v->frame.slots[0].action);
        x += 24;
        assert(v->players[1].x == x);
    }
    // Two missed samples repeat the walk. The third stops it.
    assert(session_seal(s));
    assert(s->world.players[1].x == x);
    assert(session_view(s, 5)->players[1].x == x - 24);
}

static void kick_box(World *w, bool background, int side) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 128; ++x)
        CELL(w, x, 100) = ROCK;
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 50 * SUBCELL, .y = (100 - PLAYER_H) * SUBCELL};
    assert(sim_restore(w, ROOM_SEED, 0));
    Input box = {side > 0 ? 65 : 44, 97, SPAWN_BOX,
                 DEFAULT_RADIUS,     1,  background ? BACKGROUND_PROP : 0};
    assert(sim_step(w, &(Frame){1, {box}}, false));
    PieceInfo start, moved;
    assert(rigid_piece(w, 0, &start) && start.background == background);

    // Turning away overrides the pointer. Turning toward the box at long range still misses.
    Input kick = {box.x, 0, KICK, MAX_RADIUS, 2, side > 0 ? WALK_LEFT : WALK_RIGHT};
    assert(sim_step(w, &(Frame){2, {kick}}, false));
    assert(p->facing_left == (side > 0));
    assert(rigid_piece(w, 0, &moved) && moved.vx > -0.1f && moved.vx < 0.1f);
    kick.controls = side > 0 ? WALK_RIGHT : WALK_LEFT;
    kick.action++;
    p->x = (50 - 8 * side) * SUBCELL;
    assert(sim_step(w, &(Frame){3, {kick}}, false));
    assert(p->facing_left == (side < 0));
    p->x = 50 * SUBCELL;
    assert(rigid_piece(w, 0, &moved) && moved.vx > -0.1f && moved.vx < 0.1f);

    // A wall between the foot and the prop blocks a close kick as well.
    int wall = side > 0 ? 56 : 49;
    for (int y = 90; y < 100; ++y)
        sim_write(w, wall, y, ROCK);
    kick.controls = 0;
    kick.action++;
    assert(sim_step(w, &(Frame){4, {kick}}, false));
    assert(rigid_piece(w, 0, &moved) && moved.vx > -0.1f && moved.vx < 0.1f);
    for (int y = 90; y < 100; ++y)
        sim_write(w, wall, y, AIR);

    kick.action++;
    kick.x = side > 0 ? 0 : ROOM_W - 1;
    assert(sim_step(w, &(Frame){5, {kick}}, false));
    assert(rigid_piece(w, 0, &moved) && moved.vx * side > 10 && moved.vy < -3);
    assert(moved.omega > -2 && moved.omega < 2 && (moved.omega > 0.5f || moved.omega < -0.5f));
    for (int tick = 6; tick <= 15; ++tick)
        assert(sim_step(w, &(Frame){.tick = tick}, false));
    assert(rigid_piece(w, 0, &moved) && (moved.x - start.x) * side > 20 && moved.y < start.y - 4);
    assert(moved.pixels == DEFAULT_RADIUS * DEFAULT_RADIUS - 1);
    rigid_close(w);
}

static void kick_loose(World *w, uint8_t material) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 128; ++x)
        CELL(w, x, 100) = ROCK;
    for (int x = 0; x < 56; ++x)
        CELL(w, x, 98) = ROCK;
    for (int x = 56; x < 64; ++x)
        CELL(w, x, 99) = material;
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .y = (98 - PLAYER_H) * SUBCELL};
    assert(sim_restore(w, ROOM_SEED, 0));
    Input kick = {60, 40, KICK, 1, 1, HIDE_CURSOR | WALK_LEFT};
    assert(sim_step(w, &(Frame){1, {kick}}, false) && !w->rigid);
    p->x = 50 * SUBCELL;
    kick.controls = WALK_RIGHT;
    kick.action++;
    assert(sim_step(w, &(Frame){2, {kick}}, false));
    assert(w->transfers.ejected == 3 && rigid_stats(w).airborne > 0);
    for (int tick = 2; tick <= 15; ++tick) {
        int units = rigid_stats(w).airborne;
        for (int t = 0; t < TILES; ++t)
            for (int i = 0; i < TILE * TILE; ++i)
                units += w->cells[t][i] == material;
        assert(units == 8);
        if (tick < 15)
            assert(sim_step(w, &(Frame){.tick = tick + 1}, false));
    }
    assert(!rigid_stats(w).airborne);
    rigid_close(w);
}

static void kick_sand_face(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 128; ++x)
        CELL(w, x, 100) = ROCK;
    // The exposed side is reachable, while the top of the pile is above the kick.
    for (int y = 90; y < 100; ++y)
        CELL(w, 58, y) = GRAIN;
    w->players[0] = (Player){.spawned = true, .x = 50 * SUBCELL, .y = (100 - PLAYER_H) * SUBCELL};
    assert(sim_restore(w, ROOM_SEED, 0));
    assert(sim_step(w, &(Frame){1, {{58, 90, KICK, 1, 1, 0}}}, false));
    assert(w->transfers.ejected == 3);
    rigid_close(w);
}

static void kick_sand_slope(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 128; ++x)
        CELL(w, x, 100) = ROCK;
    // Each next column rises into the path of a forward diagonal launch.
    for (int x = 56; x < 64; ++x)
        for (int y = 99 - (x - 56); y < 100; ++y)
            CELL(w, x, y) = GRAIN;
    w->players[0] = (Player){.spawned = true, .x = 50 * SUBCELL, .y = (100 - PLAYER_H) * SUBCELL};
    assert(sim_restore(w, ROOM_SEED, 0));
    assert(sim_step(w, &(Frame){1, {{.tool = KICK, .radius = 1, .action = 1}}}, false));
    assert(w->transfers.ejected == 3 && rigid_stats(w).airborne == 3);
    rigid_close(w);
}

static void snapshot(World *w) {
    Player *p = &w->players[0];
    uint8_t bytes[PLAYER_BYTES];
    *p = (Player){
        .spawned = true, .x = 0x1234, .y = 0x0102, .vy = -4, .damage = 513, .facing_left = true};
    assert(sim_restore(w, w->seed, w->tick));
    uint64_t digest = w->digest;
    assert(player_encode(bytes, sizeof bytes, p));
    assert(!memcmp(bytes, (uint8_t[]){52, 18, 2, 1, 60, 1, 2, 33}, PLAYER_BYTES));
    p->facing_left = false;
    assert(sim_restore(w, w->seed, w->tick) && w->digest != digest);
    assert(player_decode(p, bytes, sizeof bytes) && p->facing_left);
    assert(sim_restore(w, w->seed, w->tick) && w->digest == digest);
    assert(!player_decode(p, bytes, sizeof bytes - 1));
    p->vy = 0;
    p->flying = true;
    assert(player_encode(bytes, sizeof bytes, p) && bytes[7] == 41);
    assert(player_decode(p, bytes, sizeof bytes) && p->flying && p->facing_left && !p->swimming);
    bytes[7] = 17;
    assert(player_decode(p, bytes, sizeof bytes) && !p->flying && p->swimming);
    bytes[7] = 25; // Flight and buoyancy are mutually exclusive.
    assert(!player_decode(p, bytes, sizeof bytes));
    bytes[7] = 1;
    const int offsets[] = {1, 3, 4, 7};
    for (size_t i = 0; i < sizeof offsets / sizeof *offsets; ++i) {
        int offset = offsets[i];
        uint8_t saved = bytes[offset];
        bytes[offset] = 255;
        assert(!player_decode(p, bytes, sizeof bytes));
        bytes[offset] = saved;
    }
    memset(bytes, 0, sizeof bytes);
    bytes[4] = 64;
    bytes[7] = 32;
    assert(!player_decode(p, bytes, sizeof bytes));
}

int main(void) {
    Session *s = calloc(1, sizeof *s);
    assert(s);
    motion(&s->world);
    dune(&s->world);
    ramp(&s->world);
    uneven_prop(&s->world);
    water(&s->world);
    flight(s);
    interaction(s);
    snapshot(&s->world);
    kick_box(&s->world, false, 1);
    kick_box(&s->world, true, -1);
    kick_loose(&s->world, GRAIN);
    kick_loose(&s->world, WATER);
    kick_loose(&s->world, BLOOD);
    kick_loose(&s->world, OIL);
    kick_sand_face(&s->world);
    kick_sand_slope(&s->world);
    free(s);
    return 0;
}
