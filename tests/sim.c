#include "sim.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define CELL(w, x, y) ((w)->cells[sim_tile(x, y)][sim_index(x, y)])

static int total(const World *w, int material) {
    int n = 0;
    for (int t = 0; t < TILES; ++t)
        for (int j = 0; j < TILE * TILE; ++j)
            n += w->cells[t][j] == material;
    return n;
}

static void level_pool(World *w) {
    // Release a column across a tile corner. There is enough water for exactly
    // two layers between the walls, including the far ends of both tiles.
    memset(w->cells, 0, CELLS);
    for (int x = 16; x < 112; ++x)
        CELL(w, x, 72) = ROCK;
    for (int y = 50; y <= 72; ++y) {
        CELL(w, 15, y) = ROCK;
        CELL(w, 112, y) = ROCK;
    }
    for (int y = 56; y < 72; ++y)
        for (int x = 58; x < 70; ++x)
            CELL(w, x, y) = WATER;
    assert(sim_restore(w, 1, 0));
    for (int i = 1; i <= 120; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, WATER) == 192);
    }
    for (int x = 16; x < 112; ++x)
        assert(CELL(w, x, 70) == WATER && CELL(w, x, 71) == WATER);

    // Open the floor on the seam. The pool must start draining immediately.
    Frame drain = {121, {{64, 73, ERASE, 1, 1}}};
    assert(sim_step(w, &drain, false));
    assert(CELL(w, 64, 72) == WATER && total(w, WATER) == 192);
    for (int i = 122; i <= 460; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, WATER) == 192);
    }
    for (int x = 16; x < 112; ++x)
        assert(CELL(w, x, 71) == AIR);
}

static void compare_seams(World *w, uint8_t material) {
    // Identical piles inside one tile and spanning each parity of tile corner.
    memset(w->cells, 0, CELLS);
    const int centers[] = {32, 128, 192};
    for (int i = 0; i < 3; ++i) {
        int center = centers[i];
        for (int x = -24; x <= 24; ++x)
            CELL(w, center + x, center + 6) = ROCK;
        for (int y = -10; y <= 5; ++y) {
            CELL(w, center - 24, center + y) = ROCK;
            CELL(w, center + 24, center + y) = ROCK;
            for (int x = -5; x <= 5; ++x)
                CELL(w, center + x, center + y) = material;
        }
    }
    assert(sim_restore(w, 1, 0));
    for (int t = 1; t <= 48; ++t) {
        assert(sim_step(w, &(Frame){.tick = t}, false));
        assert(total(w, material) == 3 * 11 * 16);
        for (int y = -10; y <= 5; ++y)
            for (int x = -23; x <= 23; ++x) {
                uint8_t c = CELL(w, centers[0] + x, centers[0] + y);
                assert(c == CELL(w, centers[1] + x, centers[1] + y));
                assert(c == CELL(w, centers[2] + x, centers[2] + y));
            }
    }
}

static void displace_smoke(World *w, uint8_t material) {
    memset(w->cells, 0, CELLS);
    CELL(w, 64, 63) = material;
    CELL(w, 64, 64) = NEW_SMOKE;
    // Solid corners seal both diagonals beneath the gas.
    CELL(w, 63, 64) = ROCK;
    CELL(w, 65, 64) = ROCK;
    CELL(w, 64, 65) = ROCK;
    assert(sim_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 64, 64) == material && total(w, NEW_SMOKE - 1) == 1);
    assert(sim_step(w, &(Frame){.tick = 2}, false));
    assert(CELL(w, 64, 64) == material && total(w, material) == 1);
}

static void connected_tanks(World *w) {
    // A full left tank touches the world ceiling. The divider straddles a seam.
    memset(w->cells, 0, CELLS);
    for (int x = 46; x <= 81; ++x) {
        for (int y = 0; y <= 32; ++y) {
            if (x == 46 || x == 81 || x == 63 || x == 64 || y == 32)
                CELL(w, x, y) = ROCK;
            else if (x < 63)
                CELL(w, x, y) = WATER;
        }
    }
    assert(sim_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 47, 0) == WATER && CELL(w, 65, 31) == AIR);

    // Cut through the divider near the bottom, leaving the water intact.
    Frame open = {2, {{64, 30, ERASE, 1, 1}}};
    assert(sim_step(w, &open, false));
    assert(total(w, WATER) == 512);
    for (int i = 3; i <= 160; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, WATER) == 512);
    }
    for (int x = 47; x <= 80; ++x) {
        if (x == 63 || x == 64)
            continue;
        assert(CELL(w, x, 15) == AIR && CELL(w, x, 17) == WATER);
    }
}

static void sinking_sheet(World *w) {
    memset(w->cells, 0, CELLS);
    for (int x = 32; x < 96; ++x) {
        CELL(w, x, 63) = GRAIN;
        for (int y = 64; y < 80; ++y)
            CELL(w, x, y) = WATER;
        CELL(w, x, 80) = ROCK;
    }
    for (int y = 62; y < 81; ++y) {
        CELL(w, 31, y) = ROCK;
        CELL(w, 96, y) = ROCK;
    }
    assert(sim_restore(w, 1, 0));
    for (int i = 1; i <= 100; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, GRAIN) == 64 && total(w, WATER) == 1024);
        if (i == 1) {
            int submerged = 0;
            for (int x = 32; x < 96; ++x)
                submerged += CELL(w, x, 64) == GRAIN;
            assert(submerged > 0 && submerged < 64);
        }
    }
    for (int x = 32; x < 96; ++x)
        assert(CELL(w, x, 79) == GRAIN);
}

int main(void) {
    World *w = calloc(1, sizeof *w), *other = malloc(sizeof *other);
    assert(w && other);
    compare_seams(w, GRAIN);
    compare_seams(w, WATER);
    displace_smoke(w, GRAIN);
    displace_smoke(w, WATER);
    level_pool(w);
    connected_tanks(w);
    sinking_sheet(w);
    memset(w->cells, 0, CELLS);
    // A falling sheet must stay contiguous through a four-tile corner.
    for (int y = 60; y <= 68; ++y)
        for (int x = 60; x <= 68; ++x)
            CELL(w, x, y) = WATER;
    assert(sim_restore(w, 0, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    for (int y = 61; y <= 69; ++y)
        for (int x = 60; x <= 68; ++x)
            assert(CELL(w, x, y) == WATER);
    memset(w->cells, 0, CELLS);
    CELL(w, 63, 63) = GRAIN;
    CELL(w, 64, 63) = WATER;
    CELL(w, 639, 383) = WATER;
    CELL(w, 0, 0) = NEW_SMOKE;
    assert(sim_restore(w, 0, 0));
    assert(!sim_step(w, &(Frame){.tick = 2}, false));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 63, 64) == GRAIN && CELL(w, 64, 64) == WATER);
    assert(total(w, NEW_SMOKE - 1) == 1);
    for (int i = 2; i < 400; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, GRAIN) == 1 && total(w, WATER) == 2);
    }
    assert(CELL(w, 63, 383) == GRAIN);
    memset(w->cells, 0, CELLS);
    CELL(w, 2, 2) = WATER;
    CELL(w, 2, 4) = NEW_FIRE;
    CELL(w, 62, 62) = ROCK;
    CELL(w, 62, 63) = WOOD;
    CELL(w, 63, 63) = NEW_FIRE;
    assert(sim_restore(w, 5, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 2, 3) == NEW_SMOKE && CELL(w, 2, 4) == AIR);
    assert(CELL(w, 62, 63) == NEW_FIRE);
    CELL(w, 0, 0) = 255;
    assert(!sim_restore(w, 0, 0));

    sim_init(w, 1);
    Frame edits = {1, {{64, 64, BUILD_ROCK, 2, 0}, {64, 64, POUR_WATER, 2, 0}}};
    edits.slots[PLAYERS - 1] = (Input){0, 0, CUT + 1, 1, 0};
    uint64_t initial = w->digest;
    assert(!sim_step(w, &edits, false));
    assert(!w->tick && w->digest == initial && CELL(w, 64, 64) == AIR);
    edits.slots[PLAYERS - 1] = (Input){0};
    assert(sim_step(w, &edits, false));
    for (int y = 63; y <= 65; ++y)
        for (int x = 63; x <= 65; ++x)
            assert(CELL(w, x, y) == ROCK);
    Frame cuts = {2, {{260, 127, CUT, 4, 1}, {380, 127, CUT, 4, 1}}};
    assert(sim_step(w, &cuts, false));
    assert(CELL(w, 320, 132) == WOOD && CELL(w, 320, 123) == WATER);
    int wood = total(w, WOOD);
    memcpy(other->cells, w->cells, CELLS);
    assert(sim_restore(other, w->seed, w->tick) && other->digest == w->digest);
    for (int i = 3; i <= 400; ++i) {
        Frame f = {.tick = i};
        assert(sim_step(w, &f, false) && sim_step(other, &f, true));
        assert(w->digest == other->digest && w->active == other->active);
        assert(!memcmp(w->cells, other->cells, CELLS));
        assert(total(w, WOOD) <= wood);
        wood = total(w, WOOD);
    }
    assert(wood < 100 && total(w, EMBER) == 0); // Water reaches the hearth after the plank burns.
    free(other);
    free(w);
    return 0;
}
