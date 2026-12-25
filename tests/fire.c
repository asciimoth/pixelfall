#include "sim.h"
#include "demo.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void drift(World *w) {
    // Follow a single flame across both tile seams. It should rise slowly,
    // wander in both directions and expire on schedule wherever it ends up.
    int x = TILE, y = TILE;
    assert(demo_restore(w, 0, 0));
    sim_put(w, x, y, (CellUnit){FIRE, 0});
    bool left = false, right = false;
    for (int t = 1; t <= (FIRE_TICKS - 1); ++t) {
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
        assert(sim_at(w, x, y) == FIRE && sim_unit(w, x, y).age == t);
    }
    assert(left && right && y < TILE && y > TILE - 20);
    assert(sim_step(w, &(Frame){.tick = FIRE_TICKS}, false));
    assert(w->active == 1 && sim_at(w, x, y) == SMOKE);
}

static void linger(World *w) {
    // This seed leaves the wood unlit. The flame stays beside it for half
    // its life, then takes the next available upward step.
    memset(w->cells, AIR, CELLS);
    assert(demo_restore(w, 35, 0));
    sim_put(w, 71, 64, (CellUnit){FIRE, 0});
    sim_write(w, 71, 65, WOOD);
    for (int t = 1; t <= 33; ++t) {
        assert(sim_step(w, &(Frame){.tick = t}, false));
        assert(sim_at(w, 71, 65) == WOOD);
        assert(sim_at(w, 71, t == 33 ? 63 : 64) == FIRE &&
               sim_unit(w, 71, t == 33 ? 63 : 64).age == t);
    }
}

static void obstacles(World *w, World *full) {
    memset(w->cells, AIR, CELLS);
    assert(demo_restore(w, 4909, 0));
    // These four flames all attempt to move on the first tick with this seed.
    // Leave the first in open air, seal the second with touching corners,
    // and give the third a single sideways outlet under a ceiling.
    sim_put(w, 35, 64, (CellUnit){FIRE, FIRE_TICKS - 2});
    sim_put(w, 39, 64, (CellUnit){FIRE, FIRE_TICKS - 2});
    sim_write(w, 39, 63, ROCK);
    sim_write(w, 38, 64, ROCK);
    sim_write(w, 40, 64, ROCK);
    sim_put(w, 46, 64, (CellUnit){FIRE, FIRE_TICKS - 2});
    for (int x = 45; x <= 47; ++x)
        sim_write(w, x, 63, ROCK);
    sim_write(w, 45, 64, ROCK);
    // Quenching takes priority even with an open escape route.
    sim_put(w, 57, 64, (CellUnit){FIRE, FIRE_TICKS - 2});
    sim_write(w, 57, 62, WATER);
    memcpy(full->cells, w->cells, CELLS);
    memcpy(full->ages, w->ages, CELLS);
    assert(sim_restore_assets(full, 4909, 0, (Activity){0}, demo_textures()));
    Frame f = {.tick = 1};
    assert(sim_step(w, &f, false) && sim_step(full, &f, true));
    assert(w->digest == full->digest && !memcmp(w->cells, full->cells, CELLS));
    assert(sim_at(w, 35, 64) == AIR && sim_at(w, 36, 63) == FIRE);
    assert(sim_at(w, 39, 64) == FIRE && sim_at(w, 39, 63) == ROCK);
    assert(sim_at(w, 46, 64) == AIR && sim_at(w, 47, 64) == FIRE);
    assert(sim_at(w, 57, 64) == AIR && sim_at(w, 57, 63) == w->mat->vapor);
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
