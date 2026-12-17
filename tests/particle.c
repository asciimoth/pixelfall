#include "particle.h"
#include "rigid.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

// A two-cell mask pushes liquid through the other layer to a single
// column of air. The opening is on the far side of the interface.
static void layers(World *w, Particles *p, int direction) {
    uint8_t source = direction < 0 ? WATER : OIL;
    uint8_t other = direction < 0 ? OIL : WATER;
    memset(w->cells, ROCK, CELLS);
    assert(sim_restore(w, 0, 0) && rigid_open(w));
    sim_write(w, 63, 64, AIR);
    sim_write(w, 64, 64, AIR);
    assert(rigid_add(w, 63, 64, 2, 1, 0, 0));
    sim_write(w, 63, 64, source);
    sim_write(w, 64, 64, source);
    for (int i = 1; i <= 5; ++i)
        sim_write(w, 64, 64 + i * direction, i <= 3 ? other : AIR);
    memset(w->visited, 0, sizeof w->visited);
    assert(particle_displace(w, p, 63, 64));
    assert(!p->count && !w->transfers.ejected);
    rigid_close(w);
    assert(sim_at(w, 63, 64) == AIR && sim_at(w, 64, 64) == AIR);
    for (int i = 1; i <= 5; ++i)
        assert(sim_at(w, 64, 64 + i * direction) == (i <= 2 ? source : other));
}

// An overtaking piece can carry a drop as far as its edge. The adjacent
// piece is a separate wall, even if the two masks touch at a tile seam.
static void adjacent_wall(World *w, Particles *p, bool stationary) {
    memset(w->cells, ROCK, CELLS);
    assert(sim_restore(w, 0, 0) && rigid_open(w));
    for (int x = 62; x <= 65; ++x)
        sim_write(w, x, 64, AIR);
    assert(rigid_add(w, 62, 64, 2, 1, 0, 0));
    assert(rigid_add(w, 64, 64, 1, 1, 0, 0));
    if (stationary) {
        // A retry must still reach the far edge of its own piece when
        // both pieces occupied the same cells on the preceding tick.
        assert(sim_step(w, &(Frame){.tick = 1}, false));
        assert(rigid_at(w, 62, 64) && rigid_at(w, 63, 64) && rigid_at(w, 64, 64));
    }
    sim_write(w, 62, 64, WATER);
    memset(w->visited, 0, sizeof w->visited);
    assert(particle_displace(w, p, 62, 64));
    assert(p->count == 1 && sim_at(w, 65, 64) == AIR);
    particle_step(w, p, 1);
    assert(p->count == 1 && sim_at(w, 65, 64) == AIR);
    sim_write(w, 63, 63, AIR);
    particle_step(w, p, 1);
    assert(!p->count && sim_at(w, 63, 63) == WATER && w->transfers.landed == 1);
    rigid_close(w);
}

int main(void) {
    World *w = calloc(1, sizeof *w);
    Particles *p = calloc(1, sizeof *p);
    assert(w && p && sim_restore(w, 0, 0));
    sim_write(w, 63, 60, WATER);
    Drop launch = {.x = 63, .y = 60, .vy = 8};
    assert(particle_eject(w, p, 63, 60, launch));
    assert(sim_at(w, 63, 60) == AIR && w->transfers.ejected == 1 && p->count == 1);
    // Fast drop at a tile corner, competing with a second drop. Only
    // the older one moves this tick. A one-cell floor cannot be skipped.
    sim_write(w, 63, 64, ROCK);
    sim_write(w, 64, 60, OIL);
    launch = (Drop){.x = 65, .y = 59, .vx = 3, .vy = -4};
    assert(particle_eject(w, p, 64, 60, launch));
    particle_step(w, p, 1);
    assert(p->count == 1 && p->items[0].id == 2 && p->items[0].material == OIL);
    assert(p->items[0].x == 65 && p->items[0].y == 59);
    assert(p->items[0].vx == 3 && p->items[0].vy == -4);
    assert(sim_at(w, 63, 63) == WATER && sim_at(w, 63, 64) == ROCK && w->transfers.landed == 1);
    p->items[0] = (Drop){2, 64, 63, -1, 1, OIL, 0};
    particle_step(w, p, 1);
    assert(!p->count && sim_at(w, 64, 63) == OIL && w->transfers.landed == 2);

    // Two simultaneous landings cannot overwrite the first owner.
    p->items[0] = (Drop){3, 64, 61, -1, 0, GRAIN, 0};
    p->items[1] = (Drop){4, 64, 61, -1, 0, WATER, 0};
    p->count = 2;
    sim_write(w, 63, 61, ROCK);
    particle_step(w, p, 2);
    assert(sim_at(w, 64, 61) == GRAIN && p->count == 1 && p->items[0].id == 4);
    particle_step(w, p, 1);
    particle_step(w, p, 1);
    assert(!p->count && w->transfers.spills == 1);

    // All three particles cross the same background beam. Only sand lands on it.
    memset(w->cells, AIR, CELLS);
    assert(sim_restore(w, 0, 0));
    assert(rigid_spawn(w, (Input){64, 64, SPAWN_BEAM, 2, 1, BACKGROUND_PROP}));
    for (int i = 0; i < 3; ++i)
        p->items[i] = (Drop){i + 1, 64 + i, 60, 0, 8, GRAIN + i, 0};
    p->count = 3;
    particle_step(w, p, 3);
    assert(p->count == 2 && sim_at(w, 64, 62) == GRAIN);
    assert(p->items[0].y == 68 && p->items[1].y == 68);
    p->count = 0;
    rigid_close(w);

    layers(w, p, -1);
    layers(w, p, 1);
    adjacent_wall(w, p, false);
    adjacent_wall(w, p, true);
    memset(w->cells, ROCK, CELLS);
    assert(sim_restore(w, 0, 0));
    p->items[0] = (Drop){5, 0, 0, -1, 0, WATER, 2};
    p->count = 1;
    particle_step(w, p, 1);
    assert(p->count == 1 && w->transfers.spills == 1);
    // Air immediately across the bottom of a sealed tank is unreachable.
    sim_write(w, 0, 0, WATER);
    sim_write(w, 0, 2, AIR);
    p->items[0].retries = 2;
    particle_step(w, p, 1);
    assert(p->count == 1 && sim_at(w, 0, 2) == AIR);
    sim_write(w, 1, 0, AIR);
    p->items[0].retries = 2;
    particle_step(w, p, 1);
    assert(!p->count && sim_at(w, 1, 0) == WATER);
    // A completely sealed pocket can hold displaced oil for retry. A
    // newly opened outlet receives the oil without any ballistic motion.
    memset(w->cells, ROCK, CELLS);
    assert(sim_restore(w, 0, 0) && rigid_open(w));
    sim_write(w, 0, 0, AIR);
    assert(rigid_add(w, 0, 0, 1, 1, 0, 0));
    sim_write(w, 0, 0, OIL);
    memset(w->visited, 0, sizeof w->visited);
    assert(particle_displace(w, p, 0, 0));
    assert(p->count == 1 && !p->items[0].vx && !p->items[0].vy);
    particle_step(w, p, 1);
    assert(p->count == 1 && !p->items[0].vy);
    sim_write(w, 1, 0, AIR);
    particle_step(w, p, 1);
    assert(!p->count && sim_at(w, 1, 0) == OIL && w->transfers.landed == 1);
    p->count = DROPS;
    sim_write(w, 0, 0, WATER);
    assert(!particle_displace(w, p, 0, 0) && w->cells[0][0] == WATER);
    rigid_close(w);
    assert(!particle_eject(w, p, 0, 0, launch) && sim_at(w, 0, 0) == WATER);
    free(p);
    free(w);
    return 0;
}
