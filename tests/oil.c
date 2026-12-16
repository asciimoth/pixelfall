#include "sim.h"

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
    assert(sim_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 64, 63) == OIL && CELL(w, 64, 64) == WATER);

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
    assert(sim_restore(w, 1, 0));
    Frame light = {1, {{62, 63, IGNITE, 1, 0, 0}}};
    assert(sim_step(w, &light, false));
    assert(CELL(w, 60, 64) == FUSE && CELL(w, 62, 64) == FUSE);
    assert(CELL(w, 64, 64) == OIL && CELL(w, 62, 65) == ROCK);
    memcpy(other->cells, w->cells, CELLS);
    memcpy(other->players, w->players, sizeof w->players);
    assert(sim_restore(other, w->seed, w->tick) && other->digest == w->digest);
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
    sim_init(w, 1);
    Frame edits = {1, {{0, 0, POUR_OIL, 1, 0, 0}, {0, 0, IGNITE, 1, 0, 0}}};
    assert(sim_step(w, &edits, false) && CELL(w, 0, 0) == FUSE);
    assert(sim_step(w, &(Frame){.tick = 2}, false) && CELL(w, 0, 0) >= FIRE);

    // The queue can hold every cell, including both room edges.
    memset(w->cells, FUSE, CELLS);
    assert(sim_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    for (int t = 0; t < TILES; ++t)
        assert(!w->tiles[t].fuses && w->tiles[t].hot == TILE * TILE);
    free(other);
    free(w);
    return 0;
}
