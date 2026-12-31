#include "demo.h"
#include "stream_check.h"
#include "player.h"
#include "rigid.h"
#include "session.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CELL(w, x, y) ((w)->cells[sim_tile(x, y)][sim_index(x, y)])

static void advance(World *w, Input in, int ticks) {
    for (int i = 0; i < ticks; ++i)
        assert(sim_step(w, &(Frame){w->tick + 1, {in}}, false));
}

static void motion(World *w) {
    for (int x = 0; x < 64; ++x)
        CELL(w, x, 64) = ROCK;
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = SUBCELL, .y = 52 * SUBCELL, .vy = PLAYER_FALL_SPEED};
    assert(demo_restore(w, ROOM_SEED, 0));
    Input left = {.radius = 1, .controls = WALK_LEFT};
    advance(w, left, 8);
    assert(w->rigid && !p->x && p->y == (64 - PLAYER_H) * SUBCELL && p->grounded && !p->vy);
    assert(!rigid_stats(w).airborne);
    Input right = {.radius = 1, .controls = WALK_RIGHT};
    advance(w, right, 1);
    assert(p->vx > 0 && p->vx < PLAYER_SPEED);
    advance(w, right, 2);
    assert(p->vx == PLAYER_SPEED && p->grounded);
    int x = p->x;
    advance(w, (Input){0}, 1);
    assert(p->x > x && p->vx > 0 && p->vx < PLAYER_SPEED);
    advance(w, (Input){0}, 2);
    assert(!p->vx);

    for (int col = 0; col < 16; ++col)
        sim_write(w, col, 44, ROCK);
    Input jump = {.op = JUMP, .radius = 1, .action = 1};
    advance(w, jump, 1);
    assert(!p->grounded && p->vy == -PLAYER_JUMP);
    advance(w, jump, 1);
    assert(p->vy == -PLAYER_JUMP + PLAYER_GRAVITY);
    advance(w, (Input){0}, 2);
    assert(p->y >= 45 * SUBCELL - 2 && p->vy >= 0 && !p->grounded);

    *p = (Player){
        .spawned = true, .x = (ROOM_W - PLAYER_W) * SUBCELL, .y = (ROOM_H - PLAYER_H) * SUBCELL};
    sim_write(w, ROOM_W - 1, ROOM_H - 1, EMBER);
    for (int i = 0; i < 2; ++i) {
        advance(w, right, 1);
        assert(p->grounded && p->x == (ROOM_W - PLAYER_W) * SUBCELL);
        assert(p->burning);
        assert(!w->transfers.ejected);
    }
    rigid_close(w);
}

// A second player can remove the floor on the same tick as a jump.
static void lost_support(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 60; x < 60 + PLAYER_W; ++x)
        CELL(w, x, 60) = ROCK;
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL};
    assert(demo_restore(w, ROOM_SEED, 0));
    advance(w, (Input){0}, 1);
    assert(p->grounded);
    Input jump = {.op = JUMP, .radius = 1, .action = 1};
    Input erase = {63, 60, ERASE, 4, 1, 0};
    assert(sim_step(w, &(Frame){2, {jump, erase}}, false));
    assert(!p->grounded && p->vy > 0 && p->y > 50 * SUBCELL);
    rigid_close(w);
}

static void jump_at_seam(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = TILE - PLAYER_W; x <= TILE + PLAYER_W; ++x)
        CELL(w, x, TILE) = ROCK;
    Player *p = &w->players[0];
    *p = (Player){.spawned = true,
                  .x = (TILE - PLAYER_W / 2) * SUBCELL,
                  .y = (TILE - PLAYER_H) * SUBCELL - SUBCELL / 2,
                  .vy = 2};
    assert(demo_restore(w, ROOM_SEED, 0));
    Input jump = {.op = JUMP, .radius = 1, .action = 1};
    --p->y;
    assert(!player_control(w, 0, jump, 0).jump);
    ++p->y;
    p->vy = PLAYER_FALL_SPEED;
    assert(!player_control(w, 0, jump, 0).jump);
    p->vy = 2;
    advance(w, jump, 1);
    assert(p->vy == -PLAYER_JUMP && !p->grounded);
    rigid_close(w);
}

static void placement(World *w) {
    memset(w, 0, sizeof *w);
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL, .flying = true};
    assert(demo_restore(w, ROOM_SEED, 0));
    p->x += SUBCELL / 2;
    p->y += SUBCELL / 2;
    assert(!player_occupies(w->players, 60, 50)); // Outside the rounded corner.
    assert(player_occupies(w->players, 61, 50));
    p->x -= SUBCELL / 2;
    p->y -= SUBCELL / 2;
    assert(!player_occupies(w->players, 59, 55));
    advance(w, (Input){63, 55, POUR_SAND, 1, 0, 0}, 1);
    assert(!w->transfers.added);
    w->textures = demo_textures();
    Input box = {63, 55, SPAWN_BOX(6), 6, 1, 0};
    advance(w, box, 1);
    assert(!rigid_stats(w).bodies && !w->transfers.added);
    advance(w, (Input){60, 55, BUILD_WOOD, 2, 2, 0}, 1);
    assert(sim_at(w, 59, 55) == WOOD && sim_at(w, 60, 55) == AIR);
    box.controls = BACKGROUND_PROP;
    box.action = 3;
    advance(w, box, 1);
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece) && piece.background);
    assert(p->x == 60 * SUBCELL && p->y == 50 * SUBCELL);
    rigid_close(w);
}

// Walk through an idle player, then push a box until it reaches a wall.
static void push(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 128; ++x)
        CELL(w, x, 64) = ROCK;
    for (int y = 32; y < 64; ++y)
        CELL(w, 84, y) = ROCK;
    Player *a = &w->players[0], *b = &w->players[1];
    *a = (Player){.spawned = true, .x = 40 * SUBCELL, .y = 54 * SUBCELL};
    *b = *a;
    b->x += 10 * SUBCELL;
    assert(demo_restore(w, ROOM_SEED, 0) && rigid_open(w));
    assert(rigid_add(w, 62, 54, 10, 10, 0, 0));
    Input right = {.radius = 1, .controls = WALK_RIGHT};
    DemoHits events;
    demo_track_damage(w, &events);
    advance(w, right, 10);
    assert(a->x > b->x && a->x < b->x + PLAYER_W * SUBCELL && a->vx == PLAYER_SPEED);
    assert(b->x == 50 * SUBCELL && !b->vx);
    advance(w, right, 80);
    PieceInfo box;
    assert(rigid_piece(w, 0, &box) && box.x > 72 && box.x < 75);
    assert(b->x == 50 * SUBCELL && !b->vx);
    assert(a->x > 66 * SUBCELL && a->x < 69 * SUBCELL);
    assert(a->grounded && b->grounded);
    assert(!events.players[0] && !events.players[1]);
    rigid_close(w);
}

static void buried(World *w, int offset) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 128; ++x)
        CELL(w, x, 74) = ROCK;
    Player *p = &w->players[0];
    int start = 61 * SUBCELL + offset;
    *p = (Player){.spawned = true, .x = start, .y = 64 * SUBCELL};
    assert(demo_restore(w, ROOM_SEED, 0));
    Input pour = {64, 52, POUR_SAND, DEFAULT_RADIUS, 0, 0};
    Input right = {.radius = 1, .controls = WALK_RIGHT};
    unsigned grains = 0;
    for (int tick = 0; tick < 72; ++tick) {
        advance(w, tick < 36 ? pour : (Input){0}, 1);
        grains += w->transfers.added;
        assert(w->active == (int)grains);
        for (int y = 64; y < 64 + PLAYER_H; ++y)
            for (int x = 61; x <= 61 + PLAYER_W; ++x)
                assert(CELL(w, x, y) != GRAIN || !player_occupies(w->players, x, y));
    }
    assert(CELL(w, 64, 63) == GRAIN && CELL(w, 68, 69) == GRAIN);
    // With a fractional start, a grain under the toe can look like a step.
    // The player should settle against the wall without climbing through it.
    advance(w, right, 24);
    assert(p->grounded && abs(p->x - start) < SUBCELL && abs(p->y - 64 * SUBCELL) < SUBCELL);
    assert(w->active + rigid_stats(w).airborne == (int)grains);
    rigid_close(w);
}

static void sand_on_head(World *w) {
    memset(w, 0, sizeof *w);
    Player *p = &w->players[1];
    *p = (Player){.spawned = true, .flying = true, .x = 61 * SUBCELL, .y = 64 * SUBCELL};
    for (int x = 60; x < 68; ++x)
        CELL(w, x, 76) = ROCK;
    CELL(w, 64, 62) = GRAIN;
    assert(demo_restore(w, ROOM_SEED, 0));
    advance(w, (Input){0}, 6);
    assert(CELL(w, 64, 63) == GRAIN);
    assert(!w->work.tested);

    // At full speed the grain ends up more than a cell inside the new
    // pose. It must reach open air above the hood, even after braking.
    Frame rise = {0};
    rise.slots[1] = (Input){.radius = 1, .controls = MOVE_UP};
    for (int i = 0; i < 4; ++i) {
        rise.tick = w->tick + 1;
        assert(sim_step(w, &rise, false));
        assert(CELL(w, 64, p->y / SUBCELL - 1) == GRAIN && w->active == 1);
    }
    assert(p->vy == -PLAYER_SPEED);
    advance(w, (Input){0}, 6);
    assert(!p->vy && CELL(w, 64, p->y / SUBCELL - 1) == GRAIN);
    // Moving away must wake the grain without a grid edit.
    for (int i = 0; i < 26; ++i) {
        Frame leave = {.tick = w->tick + 1};
        leave.slots[1] = (Input){.radius = 1, .controls = WALK_LEFT};
        assert(sim_step(w, &leave, false));
    }
    assert(w->active == 1 && (CELL(w, 64, 75) == GRAIN || CELL(w, 65, 75) == GRAIN));
    rigid_close(w);
}

// Start near the left tile edge. The short descent tests the level
// crest where the incline meets the adjacent tile's plateau.
static void walk_slope(World *w, int length, int run, uint8_t material, bool uphill_left) {
    memset(w, 0, sizeof *w);
    for (int x = 32; x < 160; ++x) {
        int dx = x < TILE ? 0 : x >= TILE + length ? length - 1 : x - TILE;
        int rise = (uphill_left ? length - 1 - dx : dx) / run;
        for (int y = 127 - rise; y <= 130; ++y)
            CELL(w, x, y) = y < 130 ? material : ROCK;
    }
    for (int y = 60; y <= 130; ++y)
        CELL(w, 32, y) = CELL(w, 159, y) = ROCK;
    Player *p = &w->players[0];
    int height = (uphill_left ? 15 : 12) / run;
    *p = (Player){.spawned = true, .x = 70 * SUBCELL, .y = (127 - height - PLAYER_H) * SUBCELL};
    assert(demo_restore(w, ROOM_SEED, 0));
    advance(w, (Input){0}, 8);
    int x = p->x;
    advance(w, (Input){0}, 90);
    assert(p->grounded && abs(p->x - x) < SUBCELL);
    Input walk = {.radius = 1, .controls = uphill_left ? WALK_LEFT : WALK_RIGHT};
    if (uphill_left) {
        advance(w, walk, 24);
        assert(p->x < 55 * SUBCELL && p->grounded);
    } else {
        int airborne = 0, goal = (TILE + length - 13) * SUBCELL;
        for (int i = 0; i < 50 && p->x < goal; ++i) {
            advance(w, walk, 1);
            airborne += !p->grounded;
        }
        assert(p->x >= goal && airborne <= 4);
    }
    rigid_close(w);
}

static void dune(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 32; x <= 96; ++x) {
        CELL(w, x, 76) = ROCK;
        for (int y = 64 + abs(x - 64); y < 76; ++y)
            CELL(w, x, y) = GRAIN;
    }
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 41 * SUBCELL, .y = (76 - PLAYER_H) * SUBCELL};
    assert(demo_restore(w, ROOM_SEED, 0));
    Input right = {.radius = 1, .controls = WALK_RIGHT};
    DemoHits events;
    demo_track_damage(w, &events);
    advance(w, right, 20);
    assert(p->x >= 60 * SUBCELL && p->y <= (65 - PLAYER_H) * SUBCELL);
    advance(w, right, 12);
    advance(w, (Input){0}, 6);
    assert(p->grounded && p->x >= 76 * SUBCELL);
    advance(w, (Input){.radius = 1, .controls = WALK_LEFT}, 36);
    assert(p->x < 50 * SUBCELL);
    assert(!events.players[0]);
    rigid_close(w);
}

static void moving_platform(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 256; ++x)
        CELL(w, x, 100) = ROCK;
    assert(demo_restore(w, ROOM_SEED, 0) && rigid_open(w));
    assert(rigid_add(w, 32, 94, 64, 6, 0, 0));
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 61 * SUBCELL, .y = (94 - PLAYER_H) * SUBCELL};
    advance(w, (Input){0}, 10);
    assert(p->grounded);
    advance(w, (Input){64, 97, GRAB, 1, 1, 0}, 1);
    PieceInfo beam;
    assert(rigid_piece(w, 0, &beam) && rigid_grip(w, 0).id == beam.id);
    float start = (float)p->x / SUBCELL - beam.x;
    for (int i = 1; i <= 60; ++i) {
        advance(w, (Input){64 + i, 97, DRAG, 1, 0, 0}, 1);
        assert(rigid_piece(w, 0, &beam));
        assert(p->grounded && fabsf((float)p->x / SUBCELL - beam.x - start) < 0.5f);
    }
    assert(beam.x > 85);

    // Walk against the moving beam, then jump clear of it.
    for (int i = 1; i <= 8; ++i)
        advance(w, (Input){124 + i, 97, DRAG, 1, 0, WALK_LEFT}, 1);
    assert(rigid_piece(w, 0, &beam) && beam.x > 92);
    float offset = (float)p->x / SUBCELL - beam.x;
    assert(p->grounded && offset < start - 8 && offset > start - 13);
    advance(w, (Input){.op = JUMP, .radius = 1, .action = 2}, 1);
    assert(!p->grounded && p->vy == -PLAYER_JUMP);
    advance(w, (Input){145, 97, DRAG, 1, 0, 0}, 5);
    assert(!p->grounded && !p->vx);
    rigid_close(w);
}

static void ramp(World *w) {
    memset(w, 0, sizeof *w);
    CELL(w, 38, 76) = ROCK;
    CELL(w, 89, 66) = ROCK;
    assert(demo_restore(w, ROOM_SEED, 0) && rigid_open(w));
    assert(rigid_add(w, 32, 54, 64, 4, 0, 0));
    DemoHits events;
    demo_track_damage(w, &events);
    advance(w, (Input){0}, 120);
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 40 * SUBCELL, .y = 50 * SUBCELL};
    advance(w, (Input){0}, 20);
    assert(p->grounded);
    int start = p->y;
    advance(w, (Input){.radius = 1, .controls = WALK_RIGHT}, 27);
    assert(p->x > 74 * SUBCELL && p->y <= start - 6 * SUBCELL);
    advance(w, (Input){.radius = 1, .controls = WALK_LEFT}, 27);
    assert(p->x < 50 * SUBCELL && p->y > start - 2 * SUBCELL);
    assert(!events.players[0]);
    rigid_close(w);
}

static void uneven_prop(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 48; x < 80; ++x)
        CELL(w, x, 64) = ROCK;
    assert(demo_restore(w, ROOM_SEED, 0) && rigid_open(w));
    assert(rigid_add(w, 48, 58, 32, 6, 0, 0));
    // Carve a raised pixel and a ledge taller than the rounded feet.
    for (int x = 48; x < 70; ++x)
        for (int y = 58; y < 62; ++y)
            if (x != 58 || y != 61)
                rigid_edit(w, x, y, ERASE);
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 52 * SUBCELL, .y = 52 * SUBCELL};
    Input right = {.radius = 1, .controls = WALK_RIGHT};
    advance(w, right, 20);
    PieceInfo ledge;
    assert(rigid_piece(w, 0, &ledge) && ledge.x > 48);
    float relative = (float)p->x / SUBCELL - ledge.x;
    assert(relative > 15 && relative < 17 && p->grounded);
    rigid_close(w);
}

static void water(World *w) {
    demo_world(w, ROOM_SEED);
    Player *p = &w->players[0];
    demo_place(w, 0);
    const int surface = (SURFACE_Y + 67 - 4) * SUBCELL;
    for (int t = 1; t <= 60; ++t) {
        Frame f = {t, {{.radius = 1}}};
        assert(sim_step(w, &f, false));
        if (t == 1)
            assert(p->swimming && !p->grounded && p->vy < 0);
        if (t >= 48)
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
    Frame jump = {80, {{.op = JUMP, .radius = 1, .action = 2}}};
    assert(sim_step(w, &jump, false));
    assert(p->vy == -PLAYER_JUMP);

    rigid_close(w);

    demo_world(w, ROOM_SEED);
    *p = (Player){.spawned = true, .x = 303 * SUBCELL, .y = surface};
    advance(w, jump.slots[0], 1);
    assert(!p->swimming && p->vy == -PLAYER_JUMP);
    Input idle = {.radius = 1};
    advance(w, idle, 100);
    assert(p->swimming && abs(p->y - surface) <= 1);
    advance(w, (Input){.radius = 1, .controls = MOVE_DOWN}, 4);
    assert(p->swimming && p->vy > 0);
    Input toggle = {.op = TOGGLE_FLIGHT, .radius = 1, .action = 1};
    advance(w, toggle, 1);
    advance(w, idle, 3);
    int y = p->y;
    advance(w, idle, 2);
    assert(p->flying && !p->vy && p->y == y);
    advance(w, toggle, 1);
    assert(!p->flying && p->vy < 0);
    // Rising through a low ceiling is blocked even at a tile boundary.
    for (int x = 300; x < 312; ++x)
        sim_write(w, x, SURFACE_Y + 63, ROCK);
    advance(w, idle, 20);
    assert(abs(p->y - (SURFACE_Y + 64) * SUBCELL) <= 2 && !p->vy);
    rigid_close(w);

    // A narrow stream cannot hold a player in the air.
    memset(w->cells, 0, CELLS);
    for (int row = SURFACE_Y + 64; row < SURFACE_Y + 74; ++row)
        CELL(w, 305, row) = WATER;
    assert(demo_restore(w, w->seeds.game, w->tick));
    advance(w, idle, 1);
    assert(!p->swimming && p->vy == PLAYER_GRAVITY);
    rigid_close(w);
}

static void flight(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    FILE *file = tmpfile();
    TestStream *link = calloc(1, sizeof *link);
    assert(link && file && session_header(s, file, true));
    Player *p = &s->world.players[0];
    Input toggle = {.radius = 1, .op = TOGGLE_FLIGHT, .action = 1};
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
        assert(session_input(s, 0, in) && session_record(s, file));
        stream_check(link, s, 0);
        assert(p->flying == (t < 90) && !p->swimming);
        if (t <= 4)
            assert(p->grounded && p->y == (SURFACE_Y + 113) * SUBCELL && !p->vy);
        if (t == 5)
            assert(p->vy < 0 && p->vx > 0 && !p->grounded);
        if (t >= 73 && t < 90)
            assert(!p->vy && abs(p->y - (SURFACE_Y + 14) * SUBCELL) <= 1 && !p->grounded);
    }
    assert(p->vy == PLAYER_GRAVITY && !p->grounded);
    free(link);
    assert(session_finish(file));
    rewind(file);
    assert(demo_replay(s, file));
    bool done;
    for (int t = 1; t <= 90; ++t) {
        assert(session_load(s, file, &done) && !done);
        assert(p->flying == (t < 90));
    }
    fclose(file);
    session_close(s);
}

static void interaction(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    Input dig = {.op = DIG, .radius = 1, .action = 1, .controls = HIDE_CURSOR | MOVE_DOWN};
    assert(session_input(s, 0, dig) && session_seal(s));
    Player *p = &s->world.players[0];
    assert(!p->grounded && p->vy > 0 && CELL(&s->world, 306, SURFACE_Y + 127) != WOOD);
    Input walk = {.radius = 1, .controls = WALK_RIGHT | HIDE_CURSOR};
    assert(session_input(s, 1, walk));
    int x = (334 - PLAYER_W / 2) * SUBCELL;
    for (int t = 2; t <= 4; ++t) {
        assert(session_input(s, 0, dig) && session_seal(s));
        const Snapshot *v = session_view(s, UINT64_MAX);
        assert(v->frame.slots[0].op == IDLE && !v->frame.slots[0].action);
        assert(v->players[1].x > x);
        x = v->players[1].x;
    }
    // Two missed samples repeat the walk. The third starts braking.
    assert(session_seal(s));
    assert(s->world.players[1].x > x && s->world.players[1].vx < PLAYER_SPEED);
    assert(session_view(s, 5)->players[1].x == x - 24);
    assert(session_seal(s) && !s->world.players[1].vx);
    session_close(s);
}

static void kick_box(World *w, bool background, int side) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < 128; ++x)
        CELL(w, x, 100) = ROCK;
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 50 * SUBCELL, .y = (100 - PLAYER_H) * SUBCELL};
    assert(demo_restore(w, ROOM_SEED, 0));
    w->textures = demo_textures();
    demo_damage(w);
    Input box = {side > 0 ? 65 : 44, 97, SPAWN_BOX(DEFAULT_RADIUS),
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
    assert(demo_restore(w, ROOM_SEED, 0));
    Input kick = {60, 40, KICK, 1, 1, HIDE_CURSOR | WALK_LEFT};
    assert(sim_step(w, &(Frame){1, {kick}}, false) && !rigid_stats(w).airborne);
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
    for (int y = 89; y < 100; ++y)
        CELL(w, 58, y) = GRAIN;
    w->players[0] = (Player){.spawned = true, .x = 50 * SUBCELL, .y = (100 - PLAYER_H) * SUBCELL};
    assert(demo_restore(w, ROOM_SEED, 0));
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
    assert(demo_restore(w, ROOM_SEED, 0));
    assert(sim_step(w, &(Frame){1, {{.op = KICK, .radius = 1, .action = 1}}}, false));
    assert(w->transfers.ejected == 3 && rigid_stats(w).airborne == 3);
    rigid_close(w);
}

static void snapshot(World *w) {
    Player *p = &w->players[0];
    uint8_t bytes[PLAYER_BYTES];
    *p = (Player){
        .spawned = true, .x = 0x1234, .y = 0x0102, .vx = 100, .vy = -4, .facing_left = true};
    assert(demo_restore(w, w->seeds.game, w->tick));
    uint64_t digest = w->digest;
    assert(player_encode(bytes, sizeof bytes, p));
    assert(!memcmp(bytes, (uint8_t[]){52, 18, 2, 1, 186, 1, 82, 1, 33, 0}, PLAYER_BYTES));
    p->facing_left = false;
    assert(demo_restore(w, w->seeds.game, w->tick) && w->digest != digest);
    assert(player_decode(p, bytes, sizeof bytes) && p->facing_left);
    assert(demo_restore(w, w->seeds.game, w->tick) && w->digest == digest);
    assert(!player_decode(p, bytes, sizeof bytes - 1));
    p->vy = 0;
    p->flying = true;
    assert(player_encode(bytes, sizeof bytes, p) && bytes[8] == 41);
    assert(player_decode(p, bytes, sizeof bytes) && p->flying && p->facing_left && !p->swimming);
    bytes[8] = 17;
    assert(player_decode(p, bytes, sizeof bytes) && !p->flying && p->swimming);
    bytes[8] = 25; // Flight and buoyancy are mutually exclusive.
    assert(!player_decode(p, bytes, sizeof bytes));
    bytes[8] = 1;
    const int offsets[] = {1, 3, 5, 7, 8, 9};
    for (size_t i = 0; i < sizeof offsets / sizeof *offsets; ++i) {
        int offset = offsets[i];
        uint8_t saved = bytes[offset];
        bytes[offset] = 255;
        assert(!player_decode(p, bytes, sizeof bytes));
        bytes[offset] = saved;
    }
    memset(bytes, 0, sizeof bytes);
    frame_put(bytes + 4, PLAYER_MAX_SPEED, 2);
    frame_put(bytes + 6, PLAYER_MAX_SPEED, 2);
    bytes[8] = 32;
    assert(!player_decode(p, bytes, sizeof bytes));
}

int main(void) {
    Session *s = calloc(1, sizeof *s);
    assert(s);
    motion(&s->world);
    lost_support(&s->world);
    jump_at_seam(&s->world);
    buried(&s->world, 0);
    buried(&s->world, SUBCELL / 4);
    sand_on_head(&s->world);
    placement(&s->world);
    push(&s->world);
    dune(&s->world);
    walk_slope(&s->world, TILE, 1, GRAIN, false);
    walk_slope(&s->world, TILE, 16, ROCK, false);
    walk_slope(&s->world, TILE + 20, 8, GRAIN, false);
    walk_slope(&s->world, TILE + 20, 8, ROCK, false);
    walk_slope(&s->world, 20, 1, ROCK, true);
    walk_slope(&s->world, 20, 1, GRAIN, true);
    moving_platform(&s->world);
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
