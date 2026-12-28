#include "demo.h"
#include "checkpoint.h"
#include "game_material.h"
#include "player.h"
#include "sim.h"
#include "rigid.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define CELL(w, x, y) ((w)->cells[sim_tile(x, y)][sim_index(x, y)])

static void tick(World *w, uint8_t controls) {
    Frame f = {.tick = w->tick + 1, .slots = {{.controls = controls, .radius = 1}}};
    assert(sim_step(w, &f, false));
}

static void floor_at(World *w, uint8_t material) {
    memset(w->cells, AIR, CELLS);
    memset(w->players, 0, sizeof w->players);
    for (int x = 0; x < 160; ++x)
        CELL(w, x, 60) = material;
    assert(demo_restore(w, 1, 0));
}

// The same impulse on identical boxes isolates friction from mass and drag.
// A background box lets the liquid remain at the exact contact points.
static float slide(World *w, uint8_t floor, uint8_t shell, uint64_t tags, int oil_end) {
    floor_at(w, floor);
    PropDef box = {.width = 16,
                   .height = 4,
                   .background = true,
                   .material = shell,
                   .materials = w->mat,
                   .tags = tags};
    assert(rigid_spawn_prop(w, &box, 32, 58, 1));
    tick(w, 0);
    // Change the liquid under a cached contact. The box spans x=24..40.
    for (int x = 12; x < oil_end; ++x)
        sim_write(w, x, 59, OIL);
    rigid_force(w, 1, 0, 30, 0);
    tick(w, 0);
    PieceInfo info;
    assert(rigid_piece(w, 0, &info));
    sim_close(w);
    return info.vx;
}

// Walk directly into a foreground beam from rest. Its right end must
// pass the tile boundary at x=192 unless a wall rises from that edge.
static float push_beam(World *w, int size, uint8_t floor, bool oil, bool wall) {
    memset(w->cells, AIR, CELLS);
    memset(w->players, 0, sizeof w->players);
    for (int x = 0; x < 420; ++x)
        CELL(w, x, 100) = floor;
    if (wall)
        for (int y = 80; y < 100; ++y)
            CELL(w, 192, y) = ROCK;
    assert(demo_restore(w, 1, 0));
    assert(rigid_spawn(
        w, (Input){100 + size * 4, 100 - size + size / 2, SPAWN_BEAM(size), size, 1, 0}));
    if (oil) {
        sim_write(w, 1, 99, ROCK);
        sim_write(w, 400, 99, ROCK);
        for (int x = 2; x < 400; ++x)
            if (!rigid_at(w, x, 99))
                sim_write(w, x, 99, OIL);
    }
    sim_place_player(w, 0, (Player){0}, (Origin){100 - PLAYER_W, 100 - PLAYER_H});
    for (int i = 0; i < 45; ++i)
        tick(w, WALK_RIGHT);
    PieceInfo beam;
    assert(rigid_piece(w, 0, &beam));
    sim_close(w);
    return beam.x - 100;
}

static void surfaces(World *w) {
    const Materials *m = demo_materials();
    uint8_t ice = game_material_find(demo.lua, m, "ice");
    float pushed = push_beam(w, 8, ROCK, false, false);
    assert(pushed > 10);
    assert(push_beam(w, 8, ice, false, false) > pushed + 15);
    assert(push_beam(w, 8, ROCK, true, false) > pushed + 10);
    assert(push_beam(w, 10, ice, false, false) > 30);
    float blocked = push_beam(w, 10, ice, false, true);
    assert(blocked > 10 && blocked < 13);

    float dry = slide(w, ROCK, ROCK, 0, 0);
    float half = slide(w, ROCK, ROCK, 0, 32);
    float wet = slide(w, ROCK, ROCK, 0, 52);
    assert(dry + 0.03f < half && half + 0.03f < wet);
    assert(slide(w, ROCK, ROCK, 0, 16) == dry);
    assert(slide(w, ice, ROCK, 0, 0) == wet);
    assert(slide(w, ROCK, ice, 0, 0) == wet);
    assert(slide(w, ROCK, ROCK, m->slippery, 0) == wet);

    // A dry foreground box also slides on a prop with an ice shell.
    floor_at(w, ROCK);
    PropDef platform = {.width = 48, .height = 4, .material = ice, .materials = m, .rooted = true};
    PropDef box = {.width = 16, .height = 4, .material = ROCK, .materials = m};
    assert(rigid_spawn_prop(w, &platform, 32, 58, 1));
    assert(rigid_spawn_prop(w, &box, 32, 54, 2));
    tick(w, 0);
    rigid_force(w, 2, 0, 30, 0);
    tick(w, 0);
    PieceInfo info;
    assert(rigid_piece(w, 1, &info) && info.vx > half);
    sim_close(w);

    // Compare braking on rock, ice terrain and a rooted ice prop.
    for (int i = 0; i < 3; ++i) {
        floor_at(w, i == 1 ? ice : ROCK);
        if (i == 2) {
            PropDef shelf = {
                .width = 80, .height = 4, .rooted = true, .material = ice, .materials = m};
            assert(rigid_spawn_prop(w, &shelf, 48, 58, 1));
        }
        sim_place_player(w, 0, (Player){0}, (Origin){20, i == 2 ? 46 : 50});
        Player *p = &w->players[0];
        for (int j = 0; j < 26; ++j)
            tick(w, WALK_RIGHT);
        assert(p->grounded && p->vx == PLAYER_SPEED);
        int release = p->x;
        for (int j = 0; j < 12; ++j)
            tick(w, 0);
        assert(!p->oil_ticks && p->vx == (i ? PLAYER_SPEED - 6 : 0));
        assert(i ? p->x > release + 12 * SUBCELL : p->x < release + 2 * SUBCELL);
        tick(w, WALK_LEFT);
        assert(i ? p->vx == PLAYER_SPEED - 7 : p->vx < 0);
        sim_close(w);
    }
}

// Oil can reach an existing contact without changing the terrain collider.
static void incline(World *w) {
    floor_at(w, ROCK);
    for (int x = 0; x < TILE; ++x)
        for (int y = 32 + x / 4; y < 60; ++y)
            sim_write(w, x, y, ROCK);
    PropDef box = {
        .width = 12, .height = 4, .background = true, .material = ROCK, .materials = w->mat};
    assert(rigid_spawn_prop(w, &box, 20, 30, 1));
    for (int i = 0; i < 90; ++i)
        tick(w, 0);
    PieceInfo before, after;
    assert(rigid_piece(w, 0, &before) && !before.awake);
    for (int x = 0; x < TILE; ++x)
        for (int y = 24; y < 32 + x / 4; ++y)
            sim_write(w, x, y, OIL);
    for (int i = 0; i < 12; ++i)
        tick(w, 0);
    assert(rigid_piece(w, 0, &after) && after.x > before.x + 0.5f);
    sim_close(w);
}

static void coating(World *w) {
    floor_at(w, ROCK);
    sim_place_player(w, 0, (Player){0}, (Origin){30, 50});
    Player *p = &w->players[0];
    tick(w, 0);
    assert(p->grounded);
    // Either scan order must favor oil. Clean water immediately restores grip.
    for (int i = 0; i < 2; ++i) {
        sim_write(w, 32 + i, 55, OIL);
        sim_write(w, 33 - i, 55, WATER);
        player_finish(p, w, 0);
        assert(p->oil_ticks == PLAYER_OIL_TICKS);
        sim_write(w, 32 + i, 55, AIR);
        sim_write(w, 33 - i, 55, BLOOD);
        player_finish(p, w, 0);
        assert(p->oil_ticks == PLAYER_OIL_TICKS);
        sim_write(w, 33 - i, 55, WATER);
        player_finish(p, w, 0);
        assert(!p->oil_ticks);
        sim_write(w, 33 - i, 55, AIR);
    }
    sim_write(w, 32, 55, OIL);
    tick(w, 0);
    assert(p->oil_ticks == PLAYER_OIL_TICKS);
    for (int y = 50; y < 60; ++y)
        for (int x = 25; x < 42; ++x)
            if (CELL(w, x, y) == OIL)
                sim_write(w, x, y, AIR);
    tick(w, WALK_RIGHT);
    assert(p->oil_ticks == PLAYER_OIL_TICKS - 1 && p->vx == PLAYER_ACCELERATION);
    size_t size;
    uint8_t *bytes = checkpoint_encode(w, SIZE_MAX, &size);
    assert(bytes);
    World *peer = checkpoint_decode(bytes, size, 1, w->tick, true, demo_textures());
    free(bytes);
    assert(peer && peer->players[0].oil_ticks == p->oil_ticks);
    tick(w, 0);
    tick(peer, 0);
    assert(p->vx >= PLAYER_ACCELERATION - 1);
    assert(w->digest == peer->digest);
    sim_close(peer);
    free(peer);
    for (int i = 2; i < PLAYER_OIL_TICKS; ++i) {
        assert(p->oil_ticks == PLAYER_OIL_TICKS - i);
        tick(w, 0);
    }
    assert(!p->oil_ticks);
    tick(w, WALK_RIGHT);
    assert(p->vx == PLAYER_ACCELERATION);
    sim_close(w);
}

int main(void) {
    World *w = calloc(1, sizeof *w), *other = calloc(1, sizeof *other);
    assert(w && other);
    // Trapped under water, oil floats across a tile boundary without loss.
    CELL(w, 64, 63) = WATER;
    CELL(w, 64, 64) = OIL;
    for (int x = 62; x <= 66; ++x)
        CELL(w, x, 65) = ROCK;
    assert(demo_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 64, 63) == OIL && CELL(w, 64, 64) == WATER);

    // A full tile of oil resting on water needs no scan. Open the first
    // diagonal outlet across the seam, then put heavier liquid in the oil.
    memset(w->cells, AIR, CELLS);
    for (int y = 0; y <= TILE; ++y) {
        for (int x = 0; x < TILE; ++x)
            CELL(w, x, y) = y == TILE ? WATER : OIL;
        CELL(w, TILE, y) = ROCK;
    }
    for (int x = 0; x <= TILE; ++x)
        CELL(w, x, TILE + 1) = ROCK;
    assert(demo_restore(w, 1, 0));
    *other = *w;
    for (int t = 1; t <= 3; ++t) {
        if (t == 2) {
            // Smoke allows a diagonal fall without letting the water
            // spread sideways into the opening on the previous row.
            sim_write(w, TILE, TILE, SMOKE);
            sim_write(other, TILE, TILE, SMOKE);
        }
        if (t == 3) {
            sim_write(w, 20, 10, BLOOD);
            sim_write(other, 20, 10, BLOOD);
        }
        Frame f = {.tick = t};
        assert(sim_step(w, &f, false) && sim_step(other, &f, true));
        assert(w->digest == other->digest);
        if (t == 1)
            assert(!sim_marked(&w->work.scanned, 0));
        if (t == 2)
            assert(CELL(w, TILE, TILE) == OIL);
    }
    assert(CELL(w, 20, 11) == BLOOD);

    // Two overlapping blasts reach the same fuel across the tile corner.
    // The next two charges must fire on successive ticks, even after a join.
    memset(w->cells, 0, CELLS);
    for (int x = 50; x <= 80; ++x)
        CELL(w, x, 65) = ROCK;
    CELL(w, 60, 64) = OIL;
    CELL(w, 62, 64) = OIL;
    CELL(w, 64, 64) = OIL;
    CELL(w, 68, 64) = OIL;
    CELL(w, 72, 64) = ROCK;
    CELL(w, 59, 64) = EMBER;
    assert(demo_restore(w, 1, 0));
    assert(rigid_open(w));
    Frame light = {1, {{62, 63, IGNITE, 1, 0, 0}}};
    assert(sim_step(w, &light, false));
    assert(CELL(w, 60, 64) == FUSE && CELL(w, 62, 64) == FUSE);
    assert(CELL(w, 64, 64) == OIL && CELL(w, 62, 65) == ROCK);
    memcpy(other->cells, w->cells, CELLS);
    memcpy(other->ages, w->ages, CELLS);
    memcpy(other->players, w->players, sizeof w->players);
    assert(sim_restore_assets(other, w->seeds.game, w->tick, w->activity, w->textures));
    size_t size = rigid_checkpoint_size(w);
    uint8_t *data = malloc(size);
    assert(data && rigid_encode(w, data, size) && rigid_decode(other, data, size));
    free(data);
    assert(other->digest == w->digest);
    for (int t = 2; t <= 4; ++t) {
        Frame f = {.tick = t};
        assert(sim_step(w, &f, false) && sim_step(other, &f, true));
        assert(w->digest == other->digest && w->active == other->active);
        assert(CELL(w, 62, 65) != ROCK);
        assert((CELL(w, 64, 64) == FUSE) == (t == 2));
        assert((CELL(w, 68, 64) == FUSE) == (t == 3));
        assert((CELL(w, 72, 64) == ROCK) == (t < 4));
    }
    // Slot order permits pouring and lighting the same oil before it falls.
    rigid_close(w);
    rigid_close(other);
    demo_world(w, 1);
    Frame edits = {1, {{0, 0, POUR_OIL, 1, 0, 0}, {0, 0, IGNITE, 1, 0, 0}}};
    assert(sim_step(w, &edits, false) && CELL(w, 0, 0) == FUSE);
    assert(sim_step(w, &(Frame){.tick = 2}, false) && CELL(w, 0, 0) == FIRE);

    // The queue can hold every cell, including both room edges.
    rigid_close(w);
    memset(w->players, 0, sizeof w->players);
    memset(w->cells, FUSE, CELLS);
    assert(demo_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    for (int t = 0; t < TILES; ++t)
        assert(!w->tiles[t].fuses && w->tiles[t].hot == TILE * TILE);
    rigid_close(w);
    surfaces(w);
    incline(w);
    coating(w);
    free(other);
    free(w);
    return 0;
}
