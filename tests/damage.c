#include "demo.h"
#include "rigid.h"
#include "player.h"

#include <assert.h>
#include <stdlib.h>

static World *empty(DemoHits *events) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_restore(w, 87, 0));
    if (events)
        demo_track_damage(w, events);
    return w;
}

static void release(World *w) {
    rigid_close(w);
    free(w);
}

static void step(World *w) {
    assert(sim_step(w, &(Frame){.tick = w->tick + 1}, false));
}

// Mechanics run even when the corresponding sources have no subscribers.
static void disabled(void) {
    World *w = empty(NULL);
    assert(!w->damage.emit && !w->damage.players && !w->damage.props);
    w->players[0] = (Player){.spawned = true, .flying = true, .x = 50 * SUBCELL, .y = 50 * SUBCELL};
    w->players[1] = w->players[0];
    w->players[1].x = 65 * SUBCELL;
    assert(rigid_open(w) && rigid_add(w, 58, 53, 6, 6, 0, 0));
    assert(sim_step(w, &(Frame){1, {{.op = KICK, .radius = 1, .action = 1}}}, false));
    PieceInfo box;
    assert(rigid_piece(w, 0, &box) && box.vx > 0 && box.pixels == 36);
    DemoHits events;
    demo_track_damage(w, &events);
    w->damage.props = 0;
    w->damage.players = 1u << DAMAGE_BURN;
    w->players[0].burning = true;
    step(w);
    assert(w->players[1].vx > 0 && !events.players[1]);
    assert(events.players[0] == 1 && events.player_kinds[DAMAGE_BURN] == 1);
    assert(rigid_piece(w, 0, &box) && box.pixels == 36 && !events.prop_kinds[DAMAGE_IMPACT]);
    assert(!w->transfers.ejected && !w->transfers.removed);
    release(w);
}

static void manual(void) {
    DemoHits events;
    World *w = empty(&events);
    w->damage.props = 0;
    assert(rigid_open(w) && rigid_add(w, 60, 60, 4, 4, 0, 0));
    sim_begin_edits(w);
    DamageEvent hit = {.kind = DAMAGE_MANUAL,
                       .name = "chip",
                       .tick = 1,
                       .amount = 1,
                       .slot = -1,
                       .piece = 1,
                       .source_slot = -1,
                       .x = 60 + 1024,
                       .y = 60};
    // A distant point would alias the first pixel if the inverse transform overflowed.
    assert(rigid_damage(w, hit, true));
    assert(events.prop_kinds[DAMAGE_MANUAL] == 1 && rigid_at(w, 60, 60) == WOOD);
    hit.x = 60;
    assert(rigid_damage(w, hit, true));
    assert(events.prop_kinds[DAMAGE_MANUAL] == 2 && rigid_at(w, 60, 60) == AIR);
    step(w);
    PieceInfo box;
    assert(rigid_piece(w, 0, &box) && box.pixels == 15 && w->transfers.removed == 1);
    sim_begin_edits(w);
    PropDef prop = {.width = 4, .height = 4};
    assert(rigid_spawn_prop(w, &prop, 100, 100, 123));
    hit.instance = 123;
    assert(rigid_damage(w, hit, false) && w->transfers.removed == 1);
    assert(rigid_destroy_prop(w, 123) && w->transfers.removed == 16);
    release(w);
}

static void fire_expiry(void) {
    for (int enabled = 0; enabled <= 1; ++enabled) {
        DemoHits events;
        World *w = empty(&events);
        if (!enabled)
            w->damage.props = 0;
        int y = ROOM_H - 1;
        assert(rigid_open(w) && rigid_add(w, 40, y, 4, 1, 0, 0));
        for (int x = 40; x < 44; ++x)
            rigid_edit(w, x, y, IGNITE);
        for (int i = FIRE; i <= NEW_FIRE; ++i)
            step(w);
        assert(events.prop_kinds[DAMAGE_BURN] == 4u * enabled);
        assert(w->transfers.converted == (enabled ? 0u : 4u));
        assert(rigid_at(w, 40, y) == (enabled ? AIR : WOOD));
        release(w);
    }
}

static void burning(uint8_t liquid) {
    DemoHits events;
    World *w = empty(&events);
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL, .flying = true};
    // A flame across a gap misses. Touching a side starts a lasting burn.
    sim_write(w, 58, 55, NEW_FIRE);
    step(w);
    assert(!p->burning && !events.players[0]);
    sim_write(w, 58, 55, AIR);
    sim_write(w, 59, 55, NEW_FIRE);
    step(w);
    assert(p->burning && events.players[0] == 1 && !w->transfers.ejected);
    sim_write(w, 59, 55, AIR);
    step(w);
    assert(events.player_kinds[DAMAGE_BURN] == 2);
    assert(p->burning && events.players[0] == 2 && !rigid_stats(w).airborne && !w->active);

    // Even one wet cell at the feet overrides an ember at the head.
    sim_write(w, 62, 50, EMBER);
    sim_write(w, 62, 59, liquid);
    step(w);
    assert(sim_at(w, 62, 60) == liquid && !p->burning && events.players[0] == 2);
    sim_write(w, 62, 50, AIR);
    step(w);
    assert(!p->burning && events.players[0] == 2);
    release(w);
}

static void spread(uint8_t fuel, bool prop) {
    DemoHits events;
    World *w = empty(&events);
    int y = ROOM_H - 1;
    if (prop)
        assert(rigid_open(w) && rigid_add(w, 60, y, PLAYER_W, 1, 0, 0));
    else {
        sim_write(w, 62, y, fuel);
        sim_write(w, 61, y, ROCK);
        sim_write(w, 63, y, ROCK);
    }
    Player *p = &w->players[0];
    *p =
        (Player){.spawned = true, .x = 60 * SUBCELL, .y = (y - PLAYER_H) * SUBCELL, .flying = true};
    // A second player sharing the surface sees the ignition on the next tick.
    Player *other = &w->players[1];
    *other = *p;
    p->burning = true;
    sim_write(w, 58, y - 4, WOOD);
    // With this seed the first successful roll is on tick 2.
    const unsigned ignition_tick = 2;
    for (unsigned t = 1; t <= ignition_tick; ++t) {
        step(w);
        assert(p->burning && events.players[0] == t && !w->transfers.ejected);
        assert(!other->burning && !events.players[1]);
        assert(sim_at(w, 58, y - 4) == WOOD && w->transfers.converted == (t == ignition_tick));
        if (prop)
            assert(rigid_stats(w).burning == (t == ignition_tick));
        else
            assert(sim_at(w, 62, y) == (t < ignition_tick ? fuel : fuel == OIL ? FUSE : NEW_FIRE));
    }
    if (fuel == WOOD) {
        step(w);
        assert(other->burning && events.players[1] == 1 && !w->transfers.ejected);
    }
    release(w);
}

static void landings(void) {
    DemoHits events;
    World *w = empty(&events);
    Player *p = &w->players[0];
    int floor = ROOM_H - PLAYER_H;
    *p = (Player){.spawned = true, .y = floor * SUBCELL};
    assert(sim_step(w, &(Frame){1, {{.op = JUMP, .radius = 1, .action = 1}}}, false));
    assert(!p->grounded);
    int height = 0;
    for (int i = 0; i < 40; ++i) {
        if (floor * SUBCELL - p->y > height)
            height = floor * SUBCELL - p->y;
        step(w);
    }
    assert(p->grounded && !events.players[0]);

    // Drop from rest at one and a half measured jumps, then two jumps.
    assert(height > 0);
    p->y = floor * SUBCELL - (3 * height + 1) / 2;
    for (int i = 0; i < 30; ++i)
        step(w);
    assert(p->grounded && !events.players[0]);
    p->y = floor * SUBCELL - 2 * height;
    for (int i = 0; i < 30 && !events.players[0]; ++i)
        step(w);
    assert(p->grounded && events.players[0] == 1 && !w->transfers.ejected);
    assert(events.player_kinds[DAMAGE_FALL] == 1);
    step(w);
    assert(events.players[0] == 1 && !w->transfers.ejected);
    release(w);
}

static void splashdown(void) {
    for (int depth = 2; depth <= 3; ++depth) {
        DemoHits events;
        World *w = empty(&events);
        for (int y = ROOM_H - depth; y < ROOM_H; ++y)
            for (int x = 0; x < ROOM_W; ++x)
                sim_write(w, x, y, WATER);
        Player *p = &w->players[0];
        *p = (Player){
            .spawned = true, .y = (ROOM_H - PLAYER_H - 4) * SUBCELL, .vy = PLAYER_FALL_SPEED};
        step(w);
        step(w);
        assert(p->grounded && events.players[0] == (depth == 2));
        release(w);
    }
}

static void land_on_prop(void) {
    DemoHits events;
    World *w = empty(&events);
    assert(rigid_open(w) && rigid_add(w, 40, ROOM_H - 4, 12, 4, 0, 0));
    Player *p = &w->players[0];
    int floor = ROOM_H - 4 - PLAYER_H;
    *p = (Player){.spawned = true, .x = 43 * SUBCELL, .y = (floor - 49) * SUBCELL};
    for (int i = 0; i < 30; ++i)
        step(w);
    PieceInfo piece;
    assert(p->grounded && !events.players[0]);
    assert(rigid_piece(w, 0, &piece) && piece.pixels == 48);
    p->y = (floor - 65) * SUBCELL;
    for (int i = 0; i < 45; ++i)
        step(w);
    assert(events.players[0] == 1 && p->grounded);
    assert(rigid_piece(w, 0, &piece) && piece.pixels == 47);
    release(w);

    // A hard landing destroys the only support under the rounded feet.
    w = empty(&events);
    assert(rigid_open(w) && rigid_add(w, 80, ROOM_H - 1, 1, 1, 0, 0));
    w->players[0] = (Player){
        .spawned = true, .x = 77 * SUBCELL, .y = (ROOM_H - 11) * SUBCELL, .vy = PLAYER_FALL_SPEED};
    step(w);
    assert(!rigid_stats(w).bodies && w->transfers.removed == 1);
    assert(!w->players[0].grounded && events.players[0] == 1);
    release(w);
}

static void falling_together(void) {
    DemoHits events;
    World *w = empty(&events);
    // Both bodies are fast, but the player barely catches up with the box.
    assert(rigid_open(w) && rigid_add(w, 40, 50, 12, 4, 20, 0));
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 43 * SUBCELL, .y = 40 * SUBCELL, .vy = PLAYER_FALL_SPEED};
    step(w);
    assert(p->grounded && !events.players[0] && !w->transfers.removed);
    release(w);
}

static void kicks(void) {
    DemoHits events;
    World *w = empty(&events);
    Player *a = &w->players[0], *b = &w->players[1];
    *a = (Player){.spawned = true, .x = 50 * SUBCELL, .y = 60 * SUBCELL, .flying = true};
    *b = *a;
    b->x = 63 * SUBCELL;
    Input kick = {.op = KICK, .radius = 1, .action = 1};
    assert(sim_step(w, &(Frame){1, {kick}}, false));
    assert(!events.players[0] && !events.players[1]);
    b->x -= SUBCELL;
    for (int y = 60; y < 70; ++y)
        sim_write(w, 58, y, ROCK);
    assert(sim_step(w, &(Frame){2, {kick}}, false));
    assert(!events.players[0] && !events.players[1]);
    sim_write(w, 58, 66, AIR);
    Input left = kick;
    left.controls = WALK_LEFT;
    assert(sim_step(w, &(Frame){3, {kick, left}}, false));
    assert(events.players[0] == 1 && events.players[1] == 1 && !w->transfers.ejected);
    assert(a->vx < 0 && b->vx > 0 && a->vy < 0 && b->vy < 0);
    RigidSave *save = rigid_save(w);
    assert(save);
    for (int tick = 0; tick < 4; ++tick)
        step(w);
    assert(a->x < 40 * SUBCELL && b->x > 72 * SUBCELL);
    assert(events.players[0] == 1 && events.players[1] == 1);
    uint64_t digest = w->digest;
    assert(rigid_restore(w, save));
    free(save);
    demo_damage(w);
    w->damage.context = &events;
    for (int tick = 0; tick < 4; ++tick)
        step(w);
    assert(w->digest == digest);

    // Heat and a kick in the same tick are independent events.
    *a = (Player){.spawned = true, .x = 50 * SUBCELL, .y = 60 * SUBCELL, .flying = true};
    *b = *a;
    b->x = 62 * SUBCELL;
    sim_write(w, 72, 64, EMBER);
    assert(sim_step(w, &(Frame){8, {kick}}, false));
    assert(events.players[0] == 1 && b->burning && events.players[1] == 3 && !w->transfers.ejected);
    assert(events.player_kinds[DAMAGE_KICK] == 3 && events.player_kinds[DAMAGE_BURN] == 1);
    release(w);
}

// The target flies through a bystander and lands safely on level ground.
static void kick_through(int side) {
    DemoHits events;
    World *w = empty(&events);
    Player *p = w->players;
    for (int i = 0; i < 3; ++i)
        p[i] = (Player){.spawned = true,
                        .x = (300 + side * 9 * i) * SUBCELL,
                        .y = (ROOM_H - PLAYER_H) * SUBCELL,
                        .facing_left = side < 0};
    step(w);
    int start = p[1].x, bystander = p[2].x;
    Input kick = {.op = KICK, .radius = 1, .action = 1};
    assert(sim_step(w, &(Frame){2, {kick}}, false));
    assert(p[1].vy < 0 && side * p[1].vx > 0);
    for (int i = 0; i < 14; ++i)
        step(w);
    assert(p[1].y < p[0].y - 2 * PLAYER_H * SUBCELL);
    for (int i = 0; i < 32; ++i)
        step(w);
    assert(side * (p[1].x - start) > 100 * SUBCELL);
    assert(p[2].x == bystander && !p[2].vx);
    assert(!events.players[0] && events.players[1] == 1 && !events.players[2]);
    assert(p[0].grounded && p[1].grounded && p[2].grounded);
    release(w);
}

static void kick_overlap(void) {
    DemoHits events;
    World *w = empty(&events);
    Player *a = &w->players[0], *b = &w->players[1];
    *a = (Player){.spawned = true, .x = 50 * SUBCELL, .y = 60 * SUBCELL, .flying = true};
    *b = *a;
    b->x -= 1;
    Input kick = {.op = KICK, .radius = 1, .action = 1};
    assert(sim_step(w, &(Frame){1, {kick}}, false));
    assert(!events.players[1] && b->x == a->x - 1);
    b->x = a->x;
    ++kick.action;
    assert(sim_step(w, &(Frame){2, {kick}}, false));
    assert(!events.players[0] && !a->vx && events.players[1] == 1 && b->vx > 0);
    release(w);
}

// Miss one row beyond the vertical limit, then hit at the limit while moving.
static void kick_height(int offset) {
    DemoHits events;
    World *w = empty(&events);
    Player *a = &w->players[0], *b = &w->players[1];
    *a = (Player){.spawned = true, .x = 50 * SUBCELL, .y = 60 * SUBCELL, .flying = true};
    *b = *a;
    b->x += 9 * SUBCELL;
    b->y += (offset + (offset < 0 ? -1 : 1)) * SUBCELL;
    Input kick = {.op = KICK, .radius = 1, .action = 1, .controls = WALK_RIGHT};
    assert(sim_step(w, &(Frame){1, {kick}}, false));
    assert(!events.players[1]);
    b->y = a->y + offset * SUBCELL;
    ++kick.action;
    assert(sim_step(w, &(Frame){2, {kick}}, false));
    assert(events.players[1] == 1 && b->vx > 0 && b->vy < 0);
    release(w);
}

static void kicked_box(bool player_impact, bool prop_impact) {
    DemoHits events;
    World *w = empty(&events);
    w->players[0] = (Player){.spawned = true, .flying = true, .x = 50 * SUBCELL, .y = 50 * SUBCELL};
    w->players[1] = w->players[0];
    w->players[1].x = 65 * SUBCELL;
    assert(rigid_open(w) && rigid_add(w, 58, 53, 6, 6, 0, 0));
    assert(sim_step(w, &(Frame){1, {{.op = KICK, .radius = 1, .action = 1}}}, false));
    PieceInfo box;
    assert(events.prop_kinds[DAMAGE_KICK] == 1);
    // The first chip is the kick and the second is the impact beyond kick range.
    assert(rigid_piece(w, 0, &box) && box.pixels == 35 && w->transfers.removed == 1);
    w->damage.players = player_impact ? 1u << DAMAGE_IMPACT : 0;
    w->damage.props = prop_impact ? 1u << DAMAGE_IMPACT : 0;
    step(w);
    assert(rigid_piece(w, 0, &box) && box.pixels == 35u - prop_impact);
    assert(w->transfers.removed == prop_impact);
    assert(events.prop_kinds[DAMAGE_IMPACT] == prop_impact);
    assert(events.player_kinds[DAMAGE_IMPACT] == player_impact);
    assert(w->players[1].x > 65 * SUBCELL && w->players[1].vx > 0 && box.vx < 10);
    assert(!events.players[0] && events.players[1] == player_impact && !w->transfers.ejected);
    w->damage.players = w->damage.props = 0;
    step(w);
    assert(!w->transfers.removed && !w->transfers.ejected);
    release(w);
}

static void falling_prop(int speed) {
    DemoHits events;
    World *w = empty(&events);
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL, .flying = true};
    assert(rigid_open(w) && rigid_add(w, 60, 45, 6, 4, speed, 0));
    step(w);
    // Even the fastest beam stops at the head instead of tunnelling.
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece) && piece.y < 47);
    step(w);
    assert(rigid_piece(w, 0, &piece) && piece.vy < speed);
    assert(p->y > 50 * SUBCELL && p->vy > 0);
    unsigned hits = speed >= 12;
    assert(events.players[0] == hits && !w->transfers.ejected);
    assert(piece.pixels == 24 - hits && w->transfers.removed == hits);
    RigidSave *save = rigid_save(w);
    assert(save);
    for (int i = 0; i < 8; ++i)
        step(w);
    assert(events.players[0] == hits);
    uint64_t digest = w->digest;
    assert(rigid_restore(w, save));
    free(save);
    demo_damage(w);
    w->damage.context = &events;
    for (int i = 0; i < 8; ++i)
        step(w);
    assert(w->digest == digest);
    release(w);
}

// A rising player can cross the incoming prop's starting position within
// one tick. A falling player can also be overtaken by the same prop.
static void moving_target(int vy) {
    DemoHits events;
    World *w = empty(&events);
    Player *p = w->players;
    *p = (Player){.spawned = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL, .vy = vy};
    assert(rigid_open(w) && rigid_add(w, 60, 45, 6, 4, 80, 0));
    step(w);
    PieceInfo beam;
    assert(rigid_piece(w, 0, &beam) && beam.y + 2 < (float)p->y / SUBCELL);
    assert(p->vy > vy && events.players[0] == 1 && !w->transfers.ejected);
    assert(beam.pixels == 23 && w->transfers.removed == 1);
    step(w);
    assert(events.players[0] == 1 && !w->transfers.removed);
    release(w);
}

static void short_sweep(void) {
    // The ledge stops the beam just after it clips the player's head.
    // Both speeds cover about two cells, but only the fast beam hurts.
    for (int speed = 5; speed <= 20; speed += 15) {
        DemoHits events;
        World *w = empty(&events);
        for (int x = 66; x < 128; ++x)
            sim_write(w, x, 51, ROCK);
        assert(rigid_open(w) && rigid_add(w, 60, 45, 16, 4, speed, 0));
        w->players[0] =
            (Player){.spawned = true, .flying = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL};
        step(w);
        step(w);
        assert(w->players[0].y > 50 * SUBCELL && events.players[0] == (speed == 20));
        release(w);
    }
}

static void rotating_tip(void) {
    DemoHits events;
    World *w = empty(&events);
    // The center barely moves, but the descending tip exceeds the threshold.
    assert(rigid_open(w) && rigid_add(w, 32, 40, 64, 4, 0, 10));
    w->players[0] = (Player){.spawned = true, .flying = true, .x = 88 * SUBCELL, .y = 46 * SUBCELL};
    step(w);
    step(w);
    assert(events.players[0] == 1 && w->transfers.removed == 1);
    release(w);
}

static void wide_beam(void) {
    DemoHits events;
    World *w = empty(&events);
    assert(rigid_open(w) && rigid_add(w, 50, 20, 32, 4, 20, 0));
    for (int i = 0; i < 2; ++i)
        w->players[i] = (Player){
            .spawned = true, .flying = true, .x = (50 + 20 * i) * SUBCELL, .y = 26 * SUBCELL};
    step(w);
    step(w);
    assert(events.players[0] == 1 && events.players[1] == 1);
    assert(w->transfers.removed == 2 && !w->transfers.ejected);
    assert(w->players[0].vy > 0 && w->players[1].vy > 0);
    step(w);
    assert(!w->transfers.removed && !w->transfers.ejected);
    release(w);
}

static void drop(bool background) {
    DemoHits events;
    World *w = empty(&events);
    w->players[0] =
        (Player){.spawned = true, .x = 60 * SUBCELL, .y = 140 * SUBCELL, .flying = true};
    w->textures = demo_textures();
    Input box = {63, 40, SPAWN_BOX(6), 6, 1, background ? BACKGROUND_PROP : 0};
    assert(sim_step(w, &(Frame){1, {box}}, false));
    for (int i = 0; i < 50; ++i)
        step(w);
    PieceInfo p;
    assert(rigid_piece(w, 0, &p));
    if (background)
        assert(p.y > 150 && w->players[0].y == 140 * SUBCELL);
    else
        assert(w->players[0].y > 140 * SUBCELL);
    assert(events.players[0] == !background && p.pixels == (background ? 36u : 35u));
    release(w);
}

static void press_or_throw(int gap, Operation op, bool hit) {
    DemoHits events;
    World *w = empty(&events);
    assert(rigid_open(w) && rigid_add(w, 40, 41, 9, 9, 0, 0));
    assert(sim_step(w, &(Frame){1, {{44, 45, GRAB, 1, 1, 0}}}, false));
    assert(rigid_grip(w, 0).id);
    // A new shelf creates fresh contacts even when the box has barely moved.
    // Leave room for the same pull to accelerate the box on release.
    for (int x = 30; x < 60; ++x)
        sim_write(w, x, 50 + gap, ROCK);
    Input pull = {44, 110, op, 1, op == TOSS ? 2 : 0, 0};
    for (int i = 0; i < 12; ++i) {
        assert(sim_step(w, &(Frame){w->tick + 1, {pull}}, false));
        if (op == TOSS)
            pull = (Input){0};
    }
    PieceInfo box;
    assert(rigid_piece(w, 0, &box) && box.pixels == (hit ? 80u : 81u));
    assert(rigid_stats(w).points);
    release(w);
}

static void throw_at_player(int gap, bool hit) {
    DemoHits events;
    World *w = empty(&events);
    assert(rigid_open(w) && rigid_add(w, 40, 41, 9, 9, 0, 0));
    assert(sim_step(w, &(Frame){1, {{44, 45, GRAB, 1, 1, 0}}}, false));
    Player *p = &w->players[1];
    *p = (Player){.spawned = true, .x = 41 * SUBCELL, .y = (50 + gap) * SUBCELL, .flying = true};
    // The same release pushes a touching player and strikes a distant one.
    assert(sim_step(w, &(Frame){2, {{44, 110, TOSS, 1, 2, 0}}}, false));
    for (int i = 0; i < 10 && !p->vy; ++i)
        step(w);
    assert(p->vy > 0 && events.players[1] == hit && w->transfers.removed == hit);
    assert(!w->transfers.ejected);
    release(w);
}

static void collision(void) {
    DemoHits events;
    World *w = empty(&events);
    assert(rigid_open(w));
    assert(rigid_add(w, 40, ROOM_H - 6, 6, 6, 0, 0));
    assert(rigid_add(w, 40, ROOM_H - 12, 6, 6, 20, 0));
    step(w);
    assert(w->transfers.removed == 2);
    // Both chips must be on the touching faces, before the boxes tumble.
    PieceInfo a, b;
    assert(rigid_piece(w, 0, &a) && rigid_piece(w, 1, &b));
    assert(a.pixels == 35 && b.pixels == 35);
    int missing = 0;
    for (int x = 40; x < 46; ++x) {
        missing += !rigid_at(w, x, ROOM_H - 6);
        missing += !rigid_at(w, x, ROOM_H - 7);
    }
    assert(missing == 2);
    for (int i = 0; i < 120; ++i)
        step(w);
    assert(rigid_piece(w, 0, &a) && rigid_piece(w, 1, &b));
    assert(!a.awake && !b.awake && a.pixels == 35 && b.pixels == 35);
    release(w);
}

int main(void) {
    disabled();
    manual();
    fire_expiry();
    burning(WATER);
    burning(BLOOD);
    spread(WOOD, false);
    spread(OIL, false);
    spread(WOOD, true);
    landings();
    splashdown();
    land_on_prop();
    falling_together();
    kicks();
    kick_through(-1);
    kick_through(1);
    kick_overlap();
    kick_height(1 - PLAYER_H);
    kick_height(PLAYER_H + 2);
    kicked_box(true, true);
    kicked_box(true, false);
    kicked_box(false, true);
    kicked_box(false, false);
    falling_prop(8);
    falling_prop(12);
    falling_prop(80);
    moving_target(-48);
    moving_target(48);
    short_sweep();
    rotating_tip();
    wide_beam();
    drop(false);
    drop(true);
    press_or_throw(0, DRAG, false);
    press_or_throw(1, DRAG, false);
    press_or_throw(0, TOSS, false);
    press_or_throw(20, TOSS, true);
    throw_at_player(0, false);
    throw_at_player(20, true);
    collision();
    return 0;
}
