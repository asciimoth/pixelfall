#include "demo.h"
#include "sim.h"
#include "rigid.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define CELL(w, x, y) ((w)->cells[sim_tile(x, y)][sim_index(x, y)])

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
    free(other);
    free(w);
    return 0;
}
