#include "sim.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void drift(World *w) {
    // Follow a single flame across both tile seams. It should rise slowly,
    // wander in both directions and expire on schedule wherever it ends up.
    int x = TILE, y = TILE;
    assert(sim_restore(w, 0, 0));
    sim_write(w, x, y, NEW_FIRE);
    bool left = false, right = false;
    for (int t = 1; t <= NEW_FIRE - FIRE; ++t) {
        assert(sim_step(w, &(Frame){.tick = t}, false));
        assert(w->active == 1 && !w->transfers.added && !w->transfers.removed &&
               !w->transfers.converted);
        int step = 0;
        if (sim_at(w, x, y) == AIR) {
            if (sim_at(w, x, y - 1) == AIR)
                step = sim_at(w, x - 1, y - 1) == AIR ? 1 : -1;
            x += step;
            --y;
        }
        left |= step < 0;
        right |= step > 0;
        assert(sim_at(w, x, y) == NEW_FIRE - t);
    }
    assert(left && right && y < TILE && y > TILE - 20);
    assert(sim_step(w, &(Frame){.tick = NEW_FIRE - FIRE + 1}, false));
    assert(w->active == 1 && sim_at(w, x, y) == NEW_SMOKE);
}

static void linger(World *w) {
    // This seed leaves the wood unlit. The flame stays beside it for half
    // its life, then takes the next available upward step.
    memset(w->cells, AIR, CELLS);
    assert(sim_restore(w, 35, 0));
    sim_write(w, 71, 64, NEW_FIRE);
    sim_write(w, 71, 65, WOOD);
    for (int t = 1; t <= 33; ++t) {
        assert(sim_step(w, &(Frame){.tick = t}, false));
        assert(sim_at(w, 71, 65) == WOOD);
        assert(sim_at(w, 71, t == 33 ? 63 : 64) == NEW_FIRE - t);
    }
}

static void obstacles(World *w, World *full) {
    memset(w->cells, AIR, CELLS);
    assert(sim_restore(w, 4909, 0));
    // These four flames all attempt to move on the first tick with this seed.
    // Leave the first in open air, seal the second with touching corners,
    // and give the third a single sideways outlet under a ceiling.
    sim_write(w, 35, 64, FIRE + 1);
    sim_write(w, 39, 64, FIRE + 1);
    sim_write(w, 39, 63, ROCK);
    sim_write(w, 38, 64, ROCK);
    sim_write(w, 40, 64, ROCK);
    sim_write(w, 46, 64, FIRE + 1);
    for (int x = 45; x <= 47; ++x)
        sim_write(w, x, 63, ROCK);
    sim_write(w, 45, 64, ROCK);
    // Quenching takes priority even with an open escape route.
    sim_write(w, 57, 64, FIRE + 1);
    sim_write(w, 57, 62, WATER);
    memcpy(full->cells, w->cells, CELLS);
    assert(sim_restore(full, 4909, 0));
    Frame f = {.tick = 1};
    assert(sim_step(w, &f, false) && sim_step(full, &f, true));
    assert(w->digest == full->digest && !memcmp(w->cells, full->cells, CELLS));
    assert(sim_at(w, 35, 64) == AIR && sim_at(w, 36, 63) == FIRE);
    assert(sim_at(w, 39, 64) == FIRE && sim_at(w, 39, 63) == ROCK);
    assert(sim_at(w, 46, 64) == AIR && sim_at(w, 47, 64) == FIRE);
    assert(sim_at(w, 57, 64) == AIR && sim_at(w, 57, 63) == NEW_SMOKE);
    assert(w->active == 4);
}

int main(void) {
    World *w = calloc(1, sizeof *w), *full = calloc(1, sizeof *full);
    assert(w && full);
    drift(w);
    linger(w);
    obstacles(w, full);
    free(full);
    free(w);
    return 0;
}
