#include "demo.h"
#include "particle.h"
#include "rigid.h"
#include "texture.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

// A two-cell mask pushes liquid through the other layer to a single
// column of air. The opening is on the far side of the interface.
static void layers(World *w, Particles *p, int direction, bool mixed) {
    uint8_t source = direction < 0 ? WATER : OIL;
    uint8_t other = direction < 0 ? OIL : WATER;
    memset(w->cells, ROCK, CELLS);
    assert(demo_restore(w, 0, 0) && rigid_open(w));
    sim_write(w, 63, 64, AIR);
    sim_write(w, 64, 64, AIR);
    assert(rigid_add(w, 63, 64, 2, 1, 0, 0));
    sim_write(w, 63, 64, mixed && source == WATER ? BLOOD : source);
    sim_write(w, 64, 64, source);
    for (int i = 1; i <= 7; ++i)
        sim_write(w, 64, 64 + i * direction, i <= 5 ? other : AIR);
    if (mixed && other == WATER) {
        sim_write(w, 64, 65, BLOOD);
        sim_write(w, 64, 69, BLOOD);
    }
    memset(w->visited, 0, sizeof w->visited);
    assert(particle_displace(w, p, 63, 64));
    assert(!p->count && !w->transfers.ejected);
    rigid_close(w);
    assert(sim_at(w, 63, 64) == AIR && sim_at(w, 64, 64) == AIR);
    int blood = 0;
    for (int i = 1; i <= 7; ++i) {
        uint8_t c = sim_at(w, 64, 64 + i * direction);
        blood += c == BLOOD;
        assert(material_pool(demo_materials(), c) == (i <= 2 ? source : other));
    }
    if (mixed && other == WATER) {
        // Oil displaces the first two cells. A blood unit further along
        // the pressure path stays put, and the displaced one fills air.
        assert(blood == 2);
        assert(sim_at(w, 64, 69) == BLOOD);
        assert(sim_at(w, 64, 70) == BLOOD || sim_at(w, 64, 71) == BLOOD);
    } else
        assert(blood == mixed);
}

// Sixteen pieces enter the same tank across two tile seams. Each search
// raises the oil cap and changes which cells the next one can exchange.
static void crowded_pool(World *w, Particles *p) {
    Grid *expected = malloc(sizeof *expected);
    assert(expected);
    enum { WIDTH = 144, FLOOR = 96 };
    for (int batch = 0; batch < 2; ++batch) {
        memset(w->cells, AIR, CELLS);
        assert(demo_restore(w, 0, 0) && rigid_open(w));
        for (int x = 0; x < WIDTH; x += 9)
            assert(rigid_add(w, x, 62, 8, 8, 0, 0));
        int remaining[OIL + 1] = {0};
        for (int y = 0; y <= FLOOR; ++y) {
            sim_write(w, WIDTH, y, ROCK);
            for (int x = 0; x < WIDTH; ++x) {
                if (y == FLOOR)
                    sim_write(w, x, y, ROCK);
                else if (y >= 20) {
                    uint8_t c = y < 40 ? OIL : x % 3 ? WATER : BLOOD;
                    sim_write(w, x, y, c);
                    ++remaining[c];
                }
            }
        }
        sim_clear_visits(w);
        for (int x = 0; x < WIDTH; x += 9) {
            if (!batch)
                sim_clear_visits(w);
            assert(particle_displace(w, p, x, 62));
            assert(!p->count);
        }
        rigid_close(w);
        for (int y = 0; y < FLOOR; ++y)
            for (int x = 0; x < WIDTH; ++x) {
                uint8_t c = sim_at(w, x, y);
                if (y >= 62 && y < 70 && x % 9 < 8)
                    assert(c == AIR);
                if (material_liquid(demo_materials(), c))
                    --remaining[c];
            }
        assert(!remaining[OIL] && !remaining[WATER] && !remaining[BLOOD]);
        if (!batch)
            memcpy(*expected, w->cells, CELLS);
        else
            assert(!memcmp(*expected, w->cells, CELLS));
    }
    free(expected);
}

// The pool search sees another solid pixel to the right. The cavity search
// can still pass through it to escape the same piece at the world edge.
static void closed_face(World *w, Particles *p) {
    memset(w->cells, ROCK, CELLS);
    assert(demo_restore(w, 0, 0) && rigid_open(w));
    for (int x = 0; x < 3; ++x)
        sim_write(w, x, 0, AIR);
    assert(rigid_add(w, 0, 0, 2, 1, 0, 0));
    sim_write(w, 0, 0, BLOOD);
    sim_clear_visits(w);
    assert(particle_displace(w, p, 0, 0));
    assert(!p->count && sim_at(w, 2, 0) == BLOOD);
    rigid_close(w);
    assert(sim_at(w, 0, 0) == AIR && sim_at(w, 1, 0) == AIR);
}

// An overtaking piece can carry a drop as far as its edge. The adjacent
// piece is a separate wall, even if the two masks touch at a tile seam.
static void adjacent_wall(World *w, Particles *p, bool stationary) {
    memset(w->cells, ROCK, CELLS);
    assert(demo_restore(w, 0, 0) && rigid_open(w));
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

static void blood_impacts(World *w, Particles *p) {
    memset(w->cells, AIR, CELLS);
    assert(sim_resume_assets(w, 1, 0, (Activity){0}, demo_textures()) && rigid_open(w));
    assert(rigid_add(w, 64, 64, 8, 4, 0, 0));
    assert(rigid_add(w, 80, 64, 8, 4, 0, 0));
    assert(rigid_set_texture(w, 1, demo_id(TEXTURE_GRAIN)));
    assert(rigid_set_texture(w, 2, demo_id(TEXTURE_GRAIN)));
    sim_write(w, 60, 63, ROCK);
    sim_write(w, 60, 62, ROCK);
    sim_write(w, 60, 64, ROCK);
    sim_write(w, 61, 64, ROCK);
    p->items[0] = (Drop){1, 55, 63, 8, 0, BLOOD, 0, 0};
    p->items[1] = (Drop){2, 67, 60, 0, 8, BLOOD, 0, 0};
    p->items[2] = (Drop){3, 83, 60, 0, 8, WATER, 0, 0};
    p->count = 3;
    particle_step(w, p, 3);
    assert(!p->count && w->transfers.landed == 3);
    assert(sim_at(w, 59, 63) == BLOOD && sim_at(w, 67, 63) == BLOOD);
    assert(art_read(&w->wall, sim_tile(60, 63))[sim_index(60, 63)] == BLOOD_INK);
    assert(art_read(&w->wall, sim_tile(60, 64))[sim_index(60, 64)] == BLOOD_EDGE);
    assert(art_read(&w->wall, sim_tile(61, 64))[sim_index(61, 64)] == BLOOD_EDGE);
    assert(!art_read(&w->wall, sim_tile(61, 63))[sim_index(61, 63)]);
    // Removing the liquid leaves the stain on the falling piece alone.
    sim_write(w, 67, 63, AIR);
    sim_write(w, 83, 63, AIR);
    for (int t = 1; t <= 15; ++t)
        assert(sim_step(w, &(Frame){.tick = t}, false));
    RigidOverlay *overlay = malloc(sizeof *overlay);
    Grid *view = malloc(sizeof *view);
    assert(overlay && view);
    memcpy(*view, w->cells, CELLS);
    rigid_draw(w, *view, overlay);
    int y = 64;
    while (y < ROOM_H && !rigid_at(w, 67, y))
        ++y;
    assert(y > 64 && y < ROOM_H);
    assert(art_read(&overlay->texel, sim_tile(67, y))[sim_index(67, y)] == BLOOD_INK);
    assert(art_read(&overlay->texel, sim_tile(67, y + 2))[sim_index(67, y + 2)] == BLOOD_EDGE);
    assert(texture_id(art_read(&overlay->texel, sim_tile(66, y + 2))[sim_index(66, y + 2)]) ==
           demo_id(TEXTURE_GRAIN));
    assert(texture_id(art_read(&overlay->texel, sim_tile(83, y))[sim_index(83, y)]) ==
           demo_id(TEXTURE_GRAIN));
    free(view);
    free(overlay);
    rigid_close(w);
}

static void sand_through_fire(World *w, Particles *p) {
    memset(w->cells, AIR, CELLS);
    assert(demo_restore(w, 0, 0));
    for (int x = 63; x <= 64; ++x) {
        sim_put(w, x, 64, (CellUnit){FIRE, 10});
        sim_write(w, x, 67, ROCK);
    }
    assert(particle_spawn(w, p, (Drop){.x = 63, .y = 60, .vy = 8, .material = GRAIN}));
    assert(particle_spawn(w, p, (Drop){.x = 64, .y = 60, .vy = 8, .material = WATER}));
    particle_step(w, p, 2);
    assert(!p->count && w->transfers.landed == 2);
    assert(sim_at(w, 63, 66) == GRAIN && sim_at(w, 64, 63) == WATER);
    assert(sim_at(w, 63, 64) == FIRE && sim_unit(w, 63, 64).age == 10);
}

static void sand_and_players(World *w, Particles *p) {
    memset(w->cells, AIR, CELLS);
    assert(sim_resume_assets(w, 0, 0, (Activity){0}, demo_textures()));
    w->players[0] = (Player){.spawned = true, .x = 61 * SUBCELL, .y = 64 * SUBCELL};
    // All four drops reach the hood in one tick. Only the grain lands.
    for (int i = 0; i < 4; ++i)
        p->items[i] = (Drop){i + 1, 63 + i, 60, 0, 8, GRAIN + i, 0, 0};
    p->count = 4;
    particle_step(w, p, 4);
    assert(p->count == 3 && sim_at(w, 63, 63) == GRAIN);
    for (int i = 0; i < p->count; ++i)
        assert(p->items[i].y == 68 && material_liquid(demo_materials(), p->items[i].material));

    // A player overtakes a grain in a shaft. A background box overlaps the
    // upper body and another player seals the bottom. Neither is an outlet.
    sim_write(w, 63, 63, AIR);
    for (int y = 64; y < 84; ++y) {
        sim_write(w, 60, y, ROCK);
        sim_write(w, 67, y, ROCK);
    }
    assert(rigid_spawn(w, (Input){64, 67, SPAWN_BOX(6), 6, 1, BACKGROUND_PROP}));
    assert(rigid_at(w, 64, 69) == WOOD);
    w->players[1] = (Player){.spawned = true, .x = 61 * SUBCELL, .y = 74 * SUBCELL};
    p->items[0] = (Drop){5, 64, 71, 0, 8, GRAIN, 0, 0};
    p->count = 1;
    particle_step(w, p, 1);
    assert(p->count == 1 && p->items[0].y == 71);
    w->players[1] = (Player){0};
    particle_step(w, p, 1);
    assert(!p->count && sim_at(w, 64, 74) == GRAIN);
    w->players[0] = (Player){0};
    rigid_close(w);
}

// A window move can leave particles from two players in different grids.
// Reload one tile at a time and check positions, velocities and ownership.
static void moving_grid(World *w, Particles *expected) {
    RigidStore store = {0};
    w->origin = (Origin){-3 * TILE, -2 * TILE};
    assert(rigid_open(w));
    for (int i = 0; i < 2; ++i) {
        w->players[i] =
            (Player){.spawned = true, .x = (80 + i * TILE) * SUBCELL, .y = 90 * SUBCELL};
        assert(rigid_particle(w, BLOOD, 80 + i * TILE, 90, i + 1, -2));
    }
    assert(rigid_stats(w).airborne == 2 && rigid_unload(w, &store));
    assert(!w->rigid && store.drops);
    rigid_discard_transients(&store);

    w->origin = (Origin){-4 * TILE, -TILE};
    sim_mark(&w->excluded, sim_tile(3 * TILE, 0));
    for (int i = 0; i < 2; ++i) {
        w->players[i].x += TILE * SUBCELL;
        w->players[i].y -= TILE * SUBCELL;
        assert(particle_spawn(w, expected,
                              (Drop){.material = BLOOD,
                                     .x = 80 + (i + 1) * TILE,
                                     .y = 90 - TILE,
                                     .vx = i + 1,
                                     .vy = -2}));
        assert(rigid_reload(w, &store) && w->rigid);
        assert(rigid_stats(w).airborne == i + 1);
        assert(rigid_stats(w).particles == particle_digest(expected));
        w->excluded = (TileSet){0};
    }
    assert(!store.drops && rigid_reload(w, &store));
    assert(rigid_stats(w).airborne == 2);
    assert(rigid_unload(w, &store));
    rigid_discard(&store);
    assert(!store.drops);
}

// At a deep fork prefer the path up, but keep the side branch available
// when the first unit has filled the top outlet.
static void deep_outlet(World *w, Particles *p) {
    memset(w->cells, ROCK, CELLS);
    assert(demo_restore(w, 0, 0) && rigid_open(w));
    // A full chamber leads to a narrow pipe with two outlets.
    sim_write(w, 64, 192, AIR);
    assert(rigid_add(w, 64, 192, 1, 1, 0, 0));
    for (int y = 128; y < 192; ++y)
        for (int x = 64; x < 128; ++x)
            sim_write(w, x, y, WATER);
    for (int y = 70; y < 128; ++y)
        sim_write(w, 127, y, WATER);
    sim_write(w, 127, 69, AIR);
    sim_write(w, 126, 88, WATER);
    sim_write(w, 125, 88, AIR);
    sim_write(w, 64, 192, WATER);
    assert(particle_displace(w, p, 64, 192));
    assert(!p->count && sim_at(w, 127, 69) == WATER && sim_at(w, 125, 88) == AIR);
    sim_clear_visits(w);
    sim_write(w, 64, 192, WATER);
    assert(particle_displace(w, p, 64, 192));
    assert(!p->count && sim_at(w, 125, 88) == WATER && !w->transfers.ejected);
    rigid_close(w);
    assert(sim_at(w, 64, 192) == AIR);
}

int main(void) {
    World *w = calloc(1, sizeof *w);
    Particles *p = calloc(1, sizeof *p);
    assert(w && p && demo_restore(w, 0, 0));
    moving_grid(w, p);
    memset(p, 0, sizeof *p);
    memset(w->players, 0, sizeof w->players);
    assert(demo_restore(w, 0, 0));
    sim_write(w, 63, 60, WATER);
    Drop launch = {.x = 63, .y = 60, .vy = 8};
    assert(!particle_spawn(w, p, (Drop){.material = PROP_STEP}));
    assert(!particle_spawn(w, p, (Drop){.material = WATER, .age = 1}));
    assert(!particle_eject(w, p, 63, 60, (Drop){.x = ROOM_W}));
    assert(!p->count && !p->next && !w->transfers.ejected && sim_at(w, 63, 60) == WATER);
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
    p->items[0] = (Drop){2, 64, 63, -1, 1, OIL, 0, 0};
    particle_step(w, p, 1);
    assert(!p->count && sim_at(w, 64, 63) == OIL && w->transfers.landed == 2);

    // Two simultaneous landings cannot overwrite the first owner.
    p->items[0] = (Drop){3, 64, 61, -1, 0, GRAIN, 0, 0};
    p->items[1] = (Drop){4, 64, 61, -1, 0, WATER, 0, 0};
    p->count = 2;
    sim_write(w, 63, 61, ROCK);
    particle_step(w, p, 2);
    assert(sim_at(w, 64, 61) == GRAIN && p->count == 1 && p->items[0].id == 4);
    particle_step(w, p, 1);
    particle_step(w, p, 1);
    assert(!p->count && w->transfers.spills == 1);

    // All four particles cross the same background beam. Only sand lands on it.
    memset(w->cells, AIR, CELLS);
    assert(sim_resume_assets(w, 0, 0, (Activity){0}, demo_textures()));
    assert(rigid_spawn(w, (Input){64, 64, SPAWN_BEAM(2), 2, 1, BACKGROUND_PROP}));
    for (int i = 0; i < 4; ++i)
        p->items[i] = (Drop){i + 1, 64 + i, 60, 0, 8, GRAIN + i, 0, 0};
    p->count = 4;
    particle_step(w, p, 4);
    assert(p->count == 3 && sim_at(w, 64, 62) == GRAIN);
    assert(p->items[0].y == 68 && p->items[1].y == 68 && p->items[2].y == 68);
    p->count = 0;
    rigid_close(w);

    sand_through_fire(w, p);
    sand_and_players(w, p);
    layers(w, p, -1, false);
    layers(w, p, 1, false);
    layers(w, p, -1, true);
    layers(w, p, 1, true);
    crowded_pool(w, p);
    deep_outlet(w, p);
    closed_face(w, p);
    blood_impacts(w, p);
    adjacent_wall(w, p, false);
    adjacent_wall(w, p, true);
    memset(w->cells, ROCK, CELLS);
    assert(demo_restore(w, 0, 0));
    p->items[0] = (Drop){5, 0, 0, -1, 0, WATER, 2, 0};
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
    assert(demo_restore(w, 0, 0) && rigid_open(w));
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
