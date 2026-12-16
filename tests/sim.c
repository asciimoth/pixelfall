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
    Frame drain = {121, {{64, 73, ERASE, 1, 1, 0}}};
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

static void connected_tanks(World *w, uint8_t liquid) {
    // A full left tank touches the world ceiling. The divider straddles a seam.
    memset(w->cells, 0, CELLS);
    for (int x = 46; x <= 81; ++x) {
        for (int y = 0; y <= 32; ++y) {
            if (x == 46 || x == 81 || x == 63 || x == 64 || y == 32)
                CELL(w, x, y) = ROCK;
            else if (x < 63)
                CELL(w, x, y) = liquid;
        }
    }
    assert(sim_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 47, 0) == liquid && CELL(w, 65, 31) == AIR);

    // Cut through the divider near the bottom, leaving the liquid intact.
    Frame open = {2, {{64, 30, ERASE, 1, 1, 0}}};
    assert(sim_step(w, &open, false));
    assert(total(w, liquid) == 512);
    for (int i = 3; i <= 160; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, liquid) == 512);
    }
    for (int x = 47; x <= 80; ++x) {
        if (x == 63 || x == 64)
            continue;
        assert(CELL(w, x, 15) == AIR && CELL(w, x, 17) == liquid);
    }
}

static void capped_tanks(World *w, int left) {
    // Ten rows of oil on the left. The submerged passage admits water,
    // but the oil must stay in its original tank as the level falls or rises.
    memset(w, 0, sizeof *w);
    for (int x = 47; x <= 81; ++x)
        for (int y = 0; y <= 32; ++y) {
            if (x == 47 || x == 81 || (x == 64 && y < 30) || y == 32)
                CELL(w, x, y) = ROCK;
            else if (y >= (x < 64 ? left : 32 - left))
                CELL(w, x, y) = WATER;
            else if (x < 64 && y >= left - 10)
                CELL(w, x, y) = OIL;
        }
    assert(sim_restore(w, 1, 0));
    for (int t = 1; t <= 100; ++t) {
        assert(sim_step(w, &(Frame){.tick = t}, false));
        assert(total(w, OIL) == 160 && total(w, WATER) == 514);
    }
    // Ten rows of oil weigh eight rows of water.
    for (int x = 48; x < 64; ++x)
        for (int y = 0; y < 32; ++y) {
            uint8_t cap = y < 10 ? AIR : OIL;
            assert(CELL(w, x, y) == (y < 20 ? cap : WATER));
            assert(CELL(w, x + 17, y) == (y < 12 ? AIR : WATER));
        }
}

// A partial last row can leave one cell of variation at each interface.
static void check_layers(const World *w, int water, int depth) {
    for (int x = 16; x < 112; ++x) {
        int y = 96;
        while (y && CELL(w, x, y - 1) == WATER)
            --y;
        assert(96 - y == water || 96 - y == water + 1);
        while (y && CELL(w, x, y - 1) == OIL)
            --y;
        assert(96 - y == depth || 96 - y == depth + 1);
        for (int row = 0; row < y; ++row)
            assert(CELL(w, x, row) == AIR);
    }
}

static void layers(World *w, World *other) {
    // Pour oil over water, let it settle, then pour fresh water off center.
    memset(w->cells, 0, CELLS);
    for (int x = 15; x <= 112; ++x)
        for (int y = 0; y <= 96; ++y) {
            if (x == 15 || x == 112 || y == 96)
                CELL(w, x, y) = ROCK;
            else if (y >= 88)
                CELL(w, x, y) = WATER;
        }
    assert(sim_restore(w, 1, 0));
    for (int t = 1; t <= 320; ++t) {
        Frame f = {.tick = t};
        if (t == 1)
            f.slots[0] = (Input){64, 38, POUR_OIL, 16, 0, 0};
        if (t == 151)
            f.slots[0] = (Input){49, 38, POUR_WATER, 13, 0, 0};
        assert(sim_step(w, &f, false));
        assert(total(w, WATER) == (t <= 150 ? 768 : 1297) && total(w, OIL) == 797);
        if (t == 150)
            check_layers(w, 8, 16);
    }
    check_layers(w, 13, 21);

    // A thin film on a one-cell step needs to spread across a mixed row.
    for (int x = 16; x < 112; ++x) {
        for (int y = 72; y < 94; ++y)
            CELL(w, x, y) = AIR;
        CELL(w, x, 95) = WATER;
        CELL(w, x, 94) = x < 64 ? WATER : x < 88 ? OIL : AIR;
        if (x < 40)
            CELL(w, x, 93) = OIL;
    }
    assert(sim_restore(w, 1, 0));
    for (int t = 1; t <= 60; ++t) {
        assert(sim_step(w, &(Frame){.tick = t}, false));
        assert(total(w, WATER) == 144 && total(w, OIL) == 48);
    }
    check_layers(w, 1, 2);

    // Even without an air gap, a mixed tank must separate into flat layers.
    for (int x = 16; x < 112; ++x) {
        CELL(w, x, 71) = ROCK;
        for (int y = 72; y < 96; ++y)
            CELL(w, x, y) = x % 2 ? WATER : OIL;
    }
    assert(sim_restore(w, 1, 0));
    *other = *w;
    for (int t = 1; t <= 96; ++t) {
        Frame f = {.tick = t};
        assert(sim_step(w, &f, false) && sim_step(other, &f, true));
        assert(w->digest == other->digest);
        assert(total(w, WATER) == 1152 && total(w, OIL) == 1152);
        if (t >= 80)
            for (int x = 16; x < 112; ++x)
                for (int y = 72; y < 96; ++y)
                    assert(CELL(w, x, y) == (y < 84 ? OIL : WATER));
    }
}

static void floating_wood(World *w, World *other) {
    // Two planks approach the same interface from opposite sides. The
    // third sinks to the floor in pure oil. Leave a one-cell notch in
    // each plank to exercise separate vertical runs in one column.
    memset(w->cells, 0, CELLS);
    for (int i = 0; i < 3; ++i) {
        int center = 64 + 32 * i;
        for (int x = center - 12; x <= center + 12; ++x)
            for (int y = 32; y <= 96; ++y) {
                if (abs(x - center) == 12 || y == 96)
                    CELL(w, x, y) = ROCK;
                else if (y >= 48)
                    CELL(w, x, y) = i < 2 && y >= 72 ? WATER : OIL;
            }
        int top = i == 0 ? 84 : 40;
        for (int x = center - 3; x <= center + 3; ++x)
            for (int y = top; y < top + 3; ++y)
                if (x < center || y != top + 1)
                    CELL(w, x, y) = WOOD;
    }
    assert(sim_restore(w, 1, 0));
    *other = *w;
    int oil = total(w, OIL), water = total(w, WATER);
    for (int t = 1; t <= 90; ++t) {
        Frame frame = {.tick = t};
        assert(sim_step(w, &frame, false) && sim_step(other, &frame, true));
        assert(w->digest == other->digest);
        assert(total(w, WOOD) == 51 && total(w, WATER) == water && total(w, OIL) == oil);
        if (t == 1) {
            assert(CELL(w, 64, 83) == WOOD && CELL(w, 64, 84) == WATER);
            assert(CELL(w, 64, 85) == WOOD && CELL(w, 64, 86) == WATER);
        }
    }
    for (int x = 64; x <= 96; x += 32) {
        assert(CELL(w, x, 71) == WOOD || CELL(w, x, 72) == WOOD);
        assert(CELL(w, x, 68) == OIL && CELL(w, x, 76) == WATER);
    }
    assert(CELL(w, 128, 95) == WOOD && CELL(w, 128, 92) == OIL);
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
    compare_seams(w, OIL);
    displace_smoke(w, GRAIN);
    displace_smoke(w, WATER);
    displace_smoke(w, OIL);
    level_pool(w);
    connected_tanks(w, WATER);
    connected_tanks(w, OIL);
    capped_tanks(w, 16);
    capped_tanks(w, 24);
    layers(w, other);
    floating_wood(w, other);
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
    Frame edits = {1, {{64, 64, BUILD_ROCK, 2, 0, 0}, {64, 64, POUR_WATER, 2, 0, 0}}};
    edits.slots[PLAYERS - 1] = (Input){0, 0, SPAWN_BOAT + 1, 1, 1, 0};
    uint64_t initial = w->digest;
    assert(!sim_step(w, &edits, false));
    assert(!w->tick && w->digest == initial && CELL(w, 64, 64) == AIR);
    edits.slots[PLAYERS - 1] = (Input){0};
    assert(sim_step(w, &edits, false));
    for (int y = 63; y <= 65; ++y)
        for (int x = 63; x <= 65; ++x)
            assert(CELL(w, x, y) == ROCK);
    Frame cuts = {2, {{260, 127, CUT, 4, 1, 0}, {380, 127, CUT, 4, 1, 0}}};
    assert(sim_step(w, &cuts, false));
    assert(CELL(w, 320, 132) == WOOD && CELL(w, 320, 123) == WATER);
    int wood = total(w, WOOD);
    memcpy(other->cells, w->cells, CELLS);
    memcpy(other->players, w->players, sizeof w->players);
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
