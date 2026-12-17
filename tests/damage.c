#include "rigid.h"

#include <assert.h>
#include <stdlib.h>

static World *empty(void) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_restore(w, 123, 0));
    return w;
}

static void release(World *w) {
    rigid_close(w);
    free(w);
}

static void step(World *w) {
    assert(sim_step(w, &(Frame){.tick = w->tick + 1}, false));
}

static void landings(void) {
    World *w = empty();
    Player *p = &w->players[0];
    int floor = ROOM_H - PLAYER_H;
    *p = (Player){.spawned = true, .y = floor * SUBCELL};
    assert(sim_step(w, &(Frame){1, {{.tool = JUMP, .radius = 1, .action = 1}}}, false));
    assert(!p->grounded);
    for (int i = 0; i < 40; ++i)
        step(w);
    assert(p->grounded && !p->damage && !w->rigid);

    // Falling 34 cells reaches terminal speed exactly on landing. One
    // extra cell takes another tick at full speed.
    p->y = (floor - 34) * SUBCELL;
    for (int i = 0; i < 16; ++i)
        step(w);
    assert(p->grounded && !p->damage);
    p->y = (floor - 35) * SUBCELL;
    for (int i = 0; i < 16; ++i)
        step(w);
    assert(!p->grounded && !p->damage);
    step(w);
    assert(p->grounded && p->damage == 1 && w->transfers.ejected == 1);
    step(w);
    assert(p->damage == 1 && !w->transfers.ejected);
    release(w);
}

static void splashdown(void) {
    for (int depth = 2; depth <= 3; ++depth) {
        World *w = empty();
        for (int y = ROOM_H - depth; y < ROOM_H; ++y)
            for (int x = 0; x < ROOM_W; ++x)
                sim_write(w, x, y, WATER);
        Player *p = &w->players[0];
        *p = (Player){.spawned = true, .y = (ROOM_H - PLAYER_H - 4) * SUBCELL, .vy = 64};
        step(w);
        assert(p->grounded && p->damage == (depth == 2));
        release(w);
    }
}

static void land_on_prop(void) {
    World *w = empty();
    assert(rigid_open(w) && rigid_add(w, 40, ROOM_H - 4, 12, 4, 0, 0));
    w->players[0] = (Player){.spawned = true, .x = 43 * SUBCELL, .y = (ROOM_H - 60) * SUBCELL};
    for (int i = 0; i < 20; ++i)
        step(w);
    assert(w->players[0].damage == 1 && w->players[0].grounded);
    assert(!rigid_at(w, 43, ROOM_H - 4) && rigid_at(w, 44, ROOM_H - 4));
    release(w);

    // A hard landing can destroy the only support under both players.
    w = empty();
    assert(rigid_open(w) && rigid_add(w, 80, ROOM_H - 1, 1, 1, 0, 0));
    w->players[0] =
        (Player){.spawned = true, .x = 80 * SUBCELL, .y = (ROOM_H - 12) * SUBCELL, .vy = 64};
    w->players[1] = w->players[0];
    step(w);
    assert(!rigid_stats(w).bodies && w->transfers.removed == 1);
    for (int i = 0; i < 2; ++i)
        assert(!w->players[i].grounded && w->players[i].damage == 1);
    release(w);
}

static void kicks(void) {
    World *w = empty();
    Player *a = &w->players[0], *b = &w->players[1];
    *a = (Player){.spawned = true, .x = 50 * SUBCELL, .y = 60 * SUBCELL, .flying = true};
    *b = *a;
    b->x = 63 * SUBCELL;
    Input kick = {.tool = KICK, .radius = 1, .action = 1};
    assert(sim_step(w, &(Frame){1, {kick}}, false));
    assert(!a->damage && !b->damage && !w->rigid);
    b->x -= SUBCELL;
    for (int y = 60; y < 70; ++y)
        sim_write(w, 58, y, ROCK);
    assert(sim_step(w, &(Frame){2, {kick}}, false));
    assert(!a->damage && !b->damage && !w->rigid);
    sim_write(w, 58, 66, AIR);
    Input left = kick;
    left.controls = WALK_LEFT;
    assert(sim_step(w, &(Frame){3, {kick, left}}, false));
    assert(a->damage == 1 && b->damage == 1 && w->transfers.ejected == 2);
    // Heat and a kick in the same tick each produce a drop, up to saturation.
    sim_write(w, 63, 64, EMBER);
    assert(sim_step(w, &(Frame){4, {kick}}, false));
    assert(a->damage == 1 && b->damage == 3 && w->transfers.ejected == 2);
    b->damage = UINT16_MAX - 1;
    assert(sim_step(w, &(Frame){5, {kick}}, false));
    assert(b->damage == UINT16_MAX && w->transfers.ejected == 1);
    release(w);
}

static void kicked_box(void) {
    World *w = empty();
    w->players[0] = (Player){.spawned = true, .flying = true, .x = 50 * SUBCELL, .y = 50 * SUBCELL};
    w->players[1] = w->players[0];
    w->players[1].x = 65 * SUBCELL;
    assert(rigid_open(w) && rigid_add(w, 58, 53, 6, 6, 0, 0));
    assert(sim_step(w, &(Frame){1, {{.tool = KICK, .radius = 1, .action = 1}}}, false));
    PieceInfo box;
    // The first chip is the kick and the second is the impact beyond kick range.
    assert(rigid_piece(w, 0, &box) && box.pixels == 34 && w->transfers.removed == 2);
    assert(!w->players[0].damage && w->players[1].damage == 1 && w->transfers.ejected == 1);
    step(w);
    assert(!w->transfers.removed && !w->transfers.ejected);
    release(w);
}

static void falling_prop(int speed) {
    World *w = empty();
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL, .flying = true};
    assert(rigid_open(w) && rigid_add(w, 60, 45, 6, 4, speed, 0));
    step(w);
    // At maximum speed both endpoints miss the player. At lower speeds
    // the beam can take several ticks to cross, but hits at most once.
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece));
    if (speed == 80)
        assert(piece.y > 60);
    unsigned hits = speed >= 12;
    assert(p->damage == hits && w->transfers.ejected == hits);
    assert(piece.pixels == 24 - hits && w->transfers.removed == hits);
    RigidSave *save = rigid_save(w);
    assert(save);
    for (int i = 0; i < 8; ++i)
        step(w);
    assert(p->damage == hits);
    uint64_t digest = w->digest;
    assert(rigid_restore(w, save));
    free(save);
    for (int i = 0; i < 8; ++i)
        step(w);
    assert(w->digest == digest);
    release(w);
}

static void short_sweep(void) {
    // The ledge stops the beam just after it clips the player's head.
    // Both speeds cover about two cells, but only the fast beam hurts.
    for (int speed = 5; speed <= 20; speed += 15) {
        World *w = empty();
        for (int x = 66; x < 128; ++x)
            sim_write(w, x, 51, ROCK);
        assert(rigid_open(w) && rigid_add(w, 60, 45, 16, 4, speed, 0));
        w->players[0] =
            (Player){.spawned = true, .flying = true, .x = 60 * SUBCELL, .y = 50 * SUBCELL};
        step(w);
        step(w);
        assert(rigid_at(w, 61, 50) && w->players[0].damage == (speed == 20));
        release(w);
    }
}

static void rotating_tip(void) {
    World *w = empty();
    // The center barely moves, but the descending tip exceeds the threshold.
    assert(rigid_open(w) && rigid_add(w, 32, 40, 64, 4, 0, 10));
    w->players[0] = (Player){.spawned = true, .flying = true, .x = 88 * SUBCELL, .y = 46 * SUBCELL};
    step(w);
    assert(w->players[0].damage == 1 && w->transfers.removed == 1);
    release(w);
}

static void wide_beam(void) {
    World *w = empty();
    assert(rigid_open(w) && rigid_add(w, 50, 20, 32, 4, 20, 0));
    for (int i = 0; i < 2; ++i)
        w->players[i] = (Player){
            .spawned = true, .flying = true, .x = (50 + 20 * i) * SUBCELL, .y = 26 * SUBCELL};
    step(w);
    assert(w->players[0].damage == 1 && w->players[1].damage == 1);
    assert(w->transfers.removed == 2 && w->transfers.ejected == 2);
    assert(!rigid_at(w, 50, 28) && rigid_at(w, 60, 28) && !rigid_at(w, 70, 28));
    step(w);
    assert(!w->transfers.removed && !w->transfers.ejected);
    release(w);
}

static void drop(bool background) {
    World *w = empty();
    w->players[0] =
        (Player){.spawned = true, .x = 60 * SUBCELL, .y = 140 * SUBCELL, .flying = true};
    Input box = {63, 40, SPAWN_BOX, 6, 1, background ? BACKGROUND_PROP : 0};
    assert(sim_step(w, &(Frame){1, {box}}, false));
    for (int i = 0; i < 50; ++i)
        step(w);
    PieceInfo p;
    assert(rigid_piece(w, 0, &p) && p.y > 150);
    assert(w->players[0].damage == !background && p.pixels == (background ? 36u : 35u));
    release(w);
}

static void collision(void) {
    World *w = empty();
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
    landings();
    splashdown();
    land_on_prop();
    kicks();
    kicked_box();
    falling_prop(8);
    falling_prop(12);
    falling_prop(80);
    short_sweep();
    rotating_tip();
    wide_beam();
    drop(false);
    drop(true);
    collision();
    return 0;
}
