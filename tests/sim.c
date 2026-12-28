#include "sim.h"
#include "demo.h"
#include "game_material.h"
#include "rigid.h"
#include "texture.h"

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

// A mixed row can be fully supported even though neither tile is uniform.
// Open the floor at both ends of a tile, then compare both sweep directions.
static void row_masks(World *w, World *full) {
    memset(w->cells, AIR, CELLS);
    for (int x = 0; x < 2 * TILE; ++x) {
        CELL(w, x, TILE - 1) = (uint8_t[]){GRAIN, WATER, BLOOD}[x % 3];
        CELL(w, x, TILE) = ROCK;
    }
    CELL(w, 2 * TILE, TILE - 1) = CELL(w, 2 * TILE, TILE) = ROCK;
    assert(demo_restore(w, 7, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(!w->work.tested && !w->work.changed);

    sim_write(w, TILE - 1, TILE, SMOKE);
    sim_write(w, TILE, TILE, OIL);
    sim_write(w, 2 * TILE - 1, TILE, AIR);
    sim_write(w, TILE, TILE - 1, BLOOD);
    sim_write(w, 0, TILE - 2, FIRE);
    memcpy(full->cells, w->cells, CELLS);
    memset(full->players, 0, sizeof full->players);
    memcpy(full->ages, w->ages, CELLS);
    assert(sim_restore_assets(full, w->seeds.game, w->tick, w->activity, w->textures));
    assert(!memcmp(&w->rows, &full->rows, sizeof w->rows));
    for (int t = 2; t <= 5; ++t) {
        Frame frame = {.tick = t};
        assert(sim_step(w, &frame, false) && sim_step(full, &frame, true));
        assert(w->digest == full->digest && !memcmp(w->cells, full->cells, CELLS));
        assert(w->work.tested && w->work.tested < TILE);
        sim_rebuild(full);
        assert(!memcmp(&w->rows, &full->rows, sizeof w->rows));
    }
    // A uniform row still needs validation on restore.
    memset(w->cells[TILES - 1] + TILE * (TILE - 1), UINT8_MAX, TILE);
    assert(!demo_restore(w, 7, 0));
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
    assert(demo_restore(w, 1, 0));
    for (int i = 1; i <= 120; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, WATER) == 192);
    }
    for (int x = 16; x < 112; ++x)
        assert(CELL(w, x, 70) == WATER && CELL(w, x, 71) == WATER);

    assert(!sim_count(&w->work.scanned) && !w->work.changed);
    // Open the floor on the seam. The pool must start draining immediately.
    Frame drain = {121, {{64, 73, ERASE, 1, 1, 0}}};
    assert(sim_step_window(w, &drain, 0, NULL));
    assert(CELL(w, 64, 72) == WATER && total(w, WATER) == 192);
    assert(sim_count(&w->work.scanned) && w->work.changed && w->work.tested < CELLS);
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
    assert(demo_restore(w, 1, 0));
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
    CELL(w, 64, 64) = SMOKE;
    // Solid corners seal both diagonals beneath the gas.
    CELL(w, 63, 64) = ROCK;
    CELL(w, 65, 64) = ROCK;
    CELL(w, 64, 65) = ROCK;
    assert(demo_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 64, 64) == material && total(w, SMOKE) == 1);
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
    assert(demo_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 47, 0) == liquid && CELL(w, 65, 31) == AIR);

    // Cut through the divider near the bottom, leaving the liquid intact.
    Frame open = {2, {{64, 30, ERASE, 1, 1, 0}}};
    assert(sim_step_window(w, &open, 0, NULL));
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
    assert(demo_restore(w, 1, 0));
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
    assert(demo_restore(w, 1, 0));
    for (int t = 1; t <= 320; ++t) {
        Frame f = {.tick = t};
        if (t == 1)
            f.slots[0] = (Input){64, 38, POUR_OIL, 16, 0, 0};
        if (t == 151)
            f.slots[0] = (Input){49, 38, POUR_WATER, 13, 0, 0};
        assert(sim_step_window(w, &f, 0, NULL));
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
    assert(demo_restore(w, 1, 0));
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
    assert(demo_restore(w, 1, 0));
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

// Water and blood share pressure across the divider. Compare the whole
// flow with plain water while conserving each liquid under a layer of oil.
static void mixed_pool(World *w, World *plain) {
    memset(w, 0, sizeof *w);
    memset(plain, 0, sizeof *plain);
    for (int y = 32; y <= 72; ++y)
        for (int x = 48; x <= 80; ++x) {
            uint8_t c = AIR;
            if (x == 48 || x == 80 || (x == 64 && y < 68) || y == 72)
                c = ROCK;
            else if (y >= (x < 64 ? 44 : 64))
                c = (x + y) % 2 ? WATER : BLOOD;
            else if (x < 64 && y >= 40)
                c = OIL;
            CELL(w, x, y) = c;
            CELL(plain, x, y) = material_pool(demo_materials(), c);
        }
    assert(demo_restore(w, 1, 0) && demo_restore(plain, 1, 0));
    int blood = total(w, BLOOD), water = total(w, WATER);
    for (int t = 1; t <= 80; ++t) {
        Frame f = {.tick = t};
        assert(sim_step(w, &f, false) && sim_step(plain, &f, false));
        assert(total(w, BLOOD) == blood && total(w, WATER) == water);
        for (int y = 32; y <= 72; ++y)
            for (int x = 48; x <= 80; ++x) {
                uint8_t c = CELL(w, x, y);
                assert(material_pool(demo_materials(), c) == CELL(plain, x, y));
            }
    }
    assert(CELL(w, 70, 60) != AIR);
}

// A sealed tank straddles a tile corner. Track one drop in a column to
// check step length, one across a seam, and one isolated by oil.
static void blood_diffusion(World *w, World *full) {
    memset(w->cells, ROCK, CELLS);
    for (int y = 60; y < 68; ++y)
        for (int x = 58; x < 70; ++x)
            CELL(w, x, y) = x < 64 ? BLOOD : WATER;
    for (int y = 56; y < 72; ++y)
        CELL(w, 128, y) = WATER;
    int drop = 64;
    CELL(w, 128, drop) = BLOOD;
    CELL(w, 256, 63) = WATER;
    CELL(w, 256, 64) = BLOOD;
    CELL(w, 44, 63) = WATER;
    CELL(w, 45, 63) = OIL;
    CELL(w, 46, 63) = BLOOD;
    assert(demo_restore(w, 1, 0));
    *full = *w;
    bool moved = false, spread = false;
    int crossings = 0;
    for (int t = 1; t <= 80; ++t) {
        Frame f = {.tick = t};
        uint8_t top = CELL(w, 256, 63);
        assert(sim_step(w, &f, false) && sim_step(full, &f, true));
        assert(w->digest == full->digest);
        assert(total(w, BLOOD) == 51 && total(w, WATER) == 65);
        assert(!w->transfers.converted && !w->transfers.added && !w->transfers.removed);
        assert(CELL(w, 44, 63) == WATER && CELL(w, 45, 63) == OIL && CELL(w, 46, 63) == BLOOD);
        int previous = drop;
        for (int y = 56; y < 72; ++y)
            if (CELL(w, 128, y) == BLOOD)
                drop = y;
        assert(abs(drop - previous) <= 1);
        moved |= drop != previous;
        crossings += CELL(w, 256, 63) != top;
        assert(CELL(w, 256, 63) != CELL(w, 256, 64));
        for (int y = 60; y < 68; ++y)
            spread |= CELL(w, 66, y) == BLOOD;
    }
    assert(moved && crossings >= 2 && spread);
}

// An evenly mixed pool should stay balanced. Resolving competing moves
// in scan order used to push the blood toward the lower right corner.
static void balanced_pool(World *w) {
    memset(w->cells, AIR, CELLS);
    for (int y = ROOM_H - TILE; y < ROOM_H; ++y) {
        for (int x = 0; x < TILE; ++x)
            CELL(w, x, y) = (x + y) % 2 ? WATER : BLOOD;
        CELL(w, TILE, y) = ROCK;
    }
    assert(demo_restore(w, 1, 0));
    for (int t = 1; t <= 1200; ++t)
        assert(sim_step(w, &(Frame){.tick = t}, false));
    int quadrants[4] = {0};
    for (int y = ROOM_H - TILE; y < ROOM_H; ++y)
        for (int x = 0; x < TILE; ++x)
            if (CELL(w, x, y) == BLOOD)
                ++quadrants[(y >= ROOM_H - TILE / 2) * 2 + (x >= TILE / 2)];
    for (int i = 0; i < 4; ++i)
        assert(abs(quadrants[i] - TILE * TILE / 8) < TILE);
}

// All tiles start with unlike neighbors on both axes. Check that mixing
// reaches each tile's interior on the first tick.
static void busy_pool(World *w, World *full) {
    for (int y = 0; y < ROOM_H; ++y)
        for (int x = 0; x < ROOM_W; ++x)
            CELL(w, x, y) = (x + y) % 2 ? BLOOD : WATER;
    assert(demo_restore(w, 17, 0));
    *full = *w;
    enum { CYCLE = 4 };
    for (int t = 1; t <= CYCLE; ++t) {
        Frame f = {.tick = t};
        assert(sim_step(w, &f, false));
        if (t == 1) {
            for (int i = 0; i < TILES; ++i) {
                bool changed = false;
                for (int j = 1; j < TILE - 1 && !changed; ++j) {
                    int first = j * TILE + 1;
                    changed = memcmp(&w->cells[i][first], &full->cells[i][first], TILE - 2) != 0;
                }
                assert(changed);
            }
        }
        assert(sim_step(full, &f, true) && w->digest == full->digest);
        assert(total(w, BLOOD) == CELLS / 2 && total(w, WATER) == CELLS / 2);
    }

    // The first opening beyond a full span allows a diagonal fall.
    sim_write(w, 64, 64, AIR);
    sim_write(full, 64, 64, AIR);
    for (int t = CYCLE + 1; t <= CYCLE + 5; ++t) {
        Frame f = {.tick = t};
        assert(sim_step(w, &f, false) && sim_step(full, &f, true));
        assert(w->digest == full->digest && material_buoyant(demo_materials(), CELL(w, 64, 64)));
    }
}

// Overlap hits across a tile corner. The same wall should have the same
// speckles regardless of the tick or the order of contacts.
static void stain_pattern(World *w, World *other) {
    memset(w, 0, sizeof *w);
    memset(other, 0, sizeof *other);
    w->mat = other->mat = demo_materials();
    other->tick = 70;
    for (int y = 63; y <= 67; ++y)
        for (int x = 50; x <= 78; ++x)
            CELL(w, x, y) = CELL(other, x, y) = ROCK;
    for (int x = 54; x <= 74; ++x) {
        sim_stain(w, x, 63, BLOOD);
        sim_stain(other, 128 - x, 63, BLOOD);
    }
    assert(art_equal(&w->wall, &other->wall));
    int speckles = 0;
    for (int x = 54; x <= 74; ++x) {
        assert(art_read(&w->wall, sim_tile(x, 63))[sim_index(x, 63)] == BLOOD_INK);
        speckles += art_read(&w->wall, sim_tile(x, 65))[sim_index(x, 65)] == BLOOD_EDGE;
        assert(!art_read(&w->wall, sim_tile(x, 67))[sim_index(x, 67)]);
    }
    assert(speckles > 0 && speckles < 21);
}

static void stain_contacts(World *w) {
    memset(w, 0, sizeof *w);
    for (int x = 0; x < ROOM_W; ++x) {
        CELL(w, x, 63) = BLOOD;
        CELL(w, x, 64) = ROCK;
    }
    assert(demo_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    for (int x = 0; x < ROOM_W; ++x) {
        assert(art_read(&w->wall, sim_tile(x, 64))[sim_index(x, 64)] == BLOOD_INK);
        assert(CELL(w, x, 63) == BLOOD && CELL(w, x, 64) == ROCK);
    }
    assert(w->stains == ROOM_W);
    // Settled blood sleeps.
    assert(sim_step(w, &(Frame){.tick = 2}, false));
    assert(!w->stains);
    // A newly built wall wakes a contact across the tile boundary.
    sim_write(w, 0, 64, AIR);
    assert(!art_read(&w->wall, sim_tile(0, 64))[sim_index(0, 64)]);
    sim_write(w, 0, 64, WOOD);
    assert(sim_step(w, &(Frame){.tick = 3}, false));
    assert(art_read(&w->wall, sim_tile(0, 64))[sim_index(0, 64)] == BLOOD_INK);
    assert(sim_step(w, &(Frame){.tick = 4}, false) && !w->stains);
    sim_write(w, 0, 64, AIR);
    assert(!art_read(&w->wall, sim_tile(0, 64))[sim_index(0, 64)]);

    // Moving blood wakes a previously dry wall and settles beside it.
    memset(w->cells, AIR, CELLS);
    CELL(w, 63, 62) = BLOOD;
    CELL(w, 64, 63) = ROCK;
    for (int x = 61; x <= 64; ++x)
        CELL(w, x, 64) = ROCK;
    assert(demo_restore(w, 1, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 63, 63) == BLOOD && w->stains == 2);
    assert(art_read(&w->wall, sim_tile(64, 63))[sim_index(64, 63)] == BLOOD_INK);
    assert(sim_step(w, &(Frame){.tick = 2}, false) && !w->stains);
}

// All eight changed rows make contact on the same tick.
static void simultaneous_stains(World *w) {
    memset(w->cells, ROCK, CELLS);
    assert(demo_restore(w, 1, 0));
    for (int y = 4; y < TILE; y += 8)
        sim_write(w, 24, y, BLOOD);
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    for (int y = 4; y < TILE; y += 8)
        assert(art_read(&w->wall, 0)[sim_index(24, y + 1)] == BLOOD_INK);
}

static void fixed_wood(World *w, World *other) {
    memset(w->cells, AIR, CELLS);
    // Unsupported wood across a tile seam, submerged wood and wood in oil.
    for (int y = 60; y <= 70; ++y)
        for (int x = 50; x <= 78; ++x)
            CELL(w, x, y) = y == 70 || x == 50 || x == 78 ? ROCK : y < 65 ? OIL : WATER;
    assert(demo_restore(w, 1, 0));
    sim_write(w, 64, 67, WOOD);
    sim_write(w, 64, 62, WOOD);
    *other = *w;
    int oil = total(w, OIL), water = total(w, WATER);
    for (int t = 1; t <= 30; ++t) {
        Frame frame = {.tick = t};
        if (t == 1)
            frame.slots[0] = (Input){64, 40, BUILD_WOOD, 1, 0, 0};
        if (t == 2)
            frame.slots[0] = (Input){64, 40, PAINT, 1, 1, 0};
        assert(sim_step(w, &frame, false) && sim_step(other, &frame, true));
        assert(w->digest == other->digest);
        assert(total(w, WOOD) == 7 && total(w, WATER) == water && total(w, OIL) == oil);
        assert(CELL(w, 64, 67) == WOOD && CELL(w, 64, 62) == WOOD);
        assert(CELL(w, 63, 40) == WOOD && CELL(w, 64, 41) == WOOD);
        if (t >= 2)
            assert(art_read(&w->wall, sim_tile(63, 40))[sim_index(63, 40)] == BRUSH_INK);
    }
    sim_write(w, 63, 40, AIR);
    sim_write(w, 63, 40, WOOD);
    assert(!art_read(&w->wall, sim_tile(63, 40))[sim_index(63, 40)]);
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
    assert(demo_restore(w, 1, 0));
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

static void spray_walls(World *w, World *plain) {
    demo_world(w, 1);
    demo_world(plain, 1);
    // Cover a house window, the room corner, the gate, water and air.
    Frame painted = {1,
                     {{587, SURFACE_Y + 298, SPRAY, 1, 1, 0},
                      {0, ROOM_H - 1, SPRAY, MAX_RADIUS, 1, 0},
                      {320, SURFACE_Y + 126, SPRAY, 5, 1, 0},
                      {530, SURFACE_Y + 95, SPRAY, 5, 1, 0},
                      {32, 32, SPRAY, 5, 1, 0}}};
    Frame idle = {.tick = 1};
    for (int i = 0; i < PLAYERS; ++i)
        idle.slots[i].radius = 1;
    assert(sim_step(w, &painted, false) && sim_step(plain, &idle, false));
    assert(!w->rigid && !plain->rigid && w->digest == plain->digest &&
           !memcmp(w->cells, plain->cells, CELLS));
    for (int slot = 0; slot < PLAYERS; ++slot)
        for (int j = 0; j < SPRAY_H; ++j)
            for (int i = 0; i < SPRAY_W; ++i) {
                int x = painted.slots[slot].x + i - SPRAY_W / 2;
                int y = painted.slots[slot].y + j - SPRAY_H / 2;
                if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H)
                    continue;
                int t = sim_tile(x, y), k = sim_index(x, y);
                uint8_t ink = demo_spray(i, j);
                assert(!ink || texture_color(ink));
                Texel expected = ink && (CELL(w, x, y) == ROCK || CELL(w, x, y) == WOOD)
                                     ? ink
                                     : art_read(&plain->wall, t)[k];
                assert(art_read(&w->wall, t)[k] == expected);
            }
}

static void paint_walls(World *w, World *plain) {
    demo_world(w, 1);
    demo_world(plain, 1);
    // Cross a tile seam, start again without an idle tick, then drag to a room corner.
    const Input points[] = {{50, ROOM_H - 44, PAINT, 2, 1, 0},
                            {80, ROOM_H - 44, PAINT, 2, 0, 0},
                            {20, ROOM_H - 21, PAINT, 1, 2, 0},
                            {0, ROOM_H - 1, PAINT_END, 1, 3, 0}};
    for (size_t i = 0; i < sizeof points / sizeof *points; ++i) {
        assert(sim_step(w, &(Frame){i + 1, {points[i]}}, false));
        assert(sim_step(plain, &(Frame){i + 1, {{.radius = 1}}}, false));
        assert(w->digest == plain->digest && !memcmp(w->cells, plain->cells, CELLS));
    }
    for (int x = 50; x <= 80; ++x) {
        assert(art_read(&w->wall, sim_tile(x, ROOM_H - 42))[sim_index(x, ROOM_H - 42)] ==
               BRUSH_INK);
        assert(!art_read(&w->wall, sim_tile(x, ROOM_H - 41))[sim_index(x, ROOM_H - 41)]);
    }
    assert(!art_read(&w->wall, sim_tile(50, ROOM_H - 32))[sim_index(50, ROOM_H - 32)]);
    for (int x = 0; x <= 20; ++x)
        assert(art_read(&w->wall, sim_tile(x, ROOM_H - 1 - x))[sim_index(x, ROOM_H - 1 - x)] ==
               BRUSH_INK);
    assert(!w->rigid && !plain->rigid);
}

// Compare the clipped row spans against an independent full-room distance test.
static void stroke_edges(World *w) {
    const int strokes[][5] = {{0, 0, 639, ROOM_H - 1, 1}, {639, 0, 0, ROOM_H - 1, 16},
                              {550, 371, 17, 8, 7},       {101, ROOM_H - 1, 100, 0, 3},
                              {637, 15, 1, 16, 2},        {250, 380, 250, 30, 5},
                              {0, 0, 0, 0, 16},           {490, 380, 190, 380, 6}};
    memset(w->cells, ROCK, CELLS);
    for (size_t i = 0; i < sizeof strokes / sizeof *strokes; ++i) {
        rigid_close(w);
        const int *line = strokes[i];
        int dx = line[2] - line[0], dy = line[3] - line[1], r = line[4];
        int length2 = dx * dx + dy * dy;
        assert(demo_restore(w, 1, 0));
        Frame press = {1, {{line[0], line[1], PAINT, r, 1, 0}}};
        Frame end = {2, {{line[2], line[3], PAINT_END, r, 2, 0}}};
        assert(sim_step(w, &press, false) && sim_step(w, &end, false));
        for (int y = 0; y < ROOM_H; ++y)
            for (int x = 0; x < ROOM_W; ++x) {
                int a = x - line[0], b = y - line[1], c = x - line[2], d = y - line[3];
                int64_t dot = a * dx + b * dy;
                bool hit = a * a + b * b <= r * r || c * c + d * d <= r * r;
                if (dot > 0 && dot < length2)
                    hit = (int64_t)(a * a + b * b - r * r) * length2 <= dot * dot;
                assert(art_read(&w->wall, sim_tile(x, y))[sim_index(x, y)] ==
                       (hit ? BRUSH_INK : 0));
            }
    }
}

static void wooden_house(World *w, World *plain) {
    enum { HOUSE_X = 578, HOUSE_W = 56 };
    demo_world(w, 6);
    demo_world(plain, 6);
    demo_place(w, 0);
    demo_place(plain, 0);
    art_reset(&plain->wall);
    int wood = 0;
    for (int y = SURFACE_Y + 267; y < SURFACE_Y + 315; ++y)
        for (int x = HOUSE_X; x < HOUSE_X + HOUSE_W; ++x) {
            Texel ref = art_read(&w->wall, sim_tile(x, y))[sim_index(x, y)];
            assert(!texture_id(ref));
            uint8_t texel = texture_resolve(demo_textures(), ref);
            assert(CELL(w, x, y) == (texel ? WOOD : AIR));
            assert(!texel || texture_color(texel));
            wood += texel != 0;
        }

    assert(wood == 2142);
    int roof_y = SURFACE_Y + 267;
    assert(art_read(&w->wall, sim_tile(597, roof_y))[sim_index(597, roof_y)] == '#');
    // Ignite a painted window. Check that the fire removes the artwork as it
    // spreads through the house and leaves the distant gate intact.
    const int tile = sim_tile(587, SURFACE_Y + 298), index = sim_index(587, SURFACE_Y + 298);
    assert(art_read(&w->wall, tile)[index] == 'Y');
    for (int tick = 1; tick <= 600; ++tick) {
        Frame f = {.tick = tick, .slots = {{.radius = 1}}};
        if (tick == 1)
            f.slots[0] = (Input){587, SURFACE_Y + 298, PAINT, 1, 1, 0};
        if (tick == 2)
            f.slots[0] = (Input){587, SURFACE_Y + 298, IGNITE, 1, 0, 0};
        assert(sim_step(w, &f, false) && sim_step(plain, &f, false));
        assert(w->digest == plain->digest && !memcmp(w->cells, plain->cells, CELLS));
        if (tick == 1)
            assert(art_read(&w->wall, tile)[index] == BRUSH_INK);
        if (tick == 2)
            assert(CELL(w, 587, SURFACE_Y + 298) == FIRE && !art_read(&w->wall, tile)[index]);
    }
    int remaining = 0;
    for (int y = SURFACE_Y + 267; y < SURFACE_Y + 315; ++y)
        for (int x = HOUSE_X; x < HOUSE_X + HOUSE_W; ++x) {
            bool intact = CELL(w, x, y) == WOOD;
            Texel art = art_read(&w->wall, sim_tile(x, y))[sim_index(x, y)];
            assert(intact == (art != 0));
            remaining += intact;
        }
    assert(remaining * 20 < wood);
    assert(CELL(w, 587, SURFACE_Y + 315) == ROCK && CELL(w, 320, SURFACE_Y + 123) == WOOD);
}

// A straight fire line should leave gaps, then fill some of them on later ticks.
// No fresh ignition can reach the second row in the same heat pass.
static void wood_front(World *w) {
    uint64_t previous = 0;
    for (int seed = 0; seed < 2; ++seed) {
        memset(w->cells, AIR, CELLS);
        for (int x = 32; x < 96; ++x) {
            CELL(w, x, 63) = FIRE;
            CELL(w, x, 64) = CELL(w, x, 65) = WOOD;
            CELL(w, x, 66) = ROCK; // Keep the fire front attached while it burns.
        }
        assert(demo_restore(w, seed, 0));
        uint64_t first = 0;
        for (int t = 1; t <= 6; ++t) {
            assert(sim_step(w, &(Frame){.tick = t}, false));
            uint64_t lit = 0;
            for (int x = 32; x < 96; ++x) {
                if (CELL(w, x, 64) == FIRE)
                    lit |= UINT64_C(1) << (x - 32);
                if (t == 1)
                    assert(CELL(w, x, 65) == WOOD);
            }
            if (t == 1) {
                assert(lit && lit != previous);
                first = lit;
            }
            if (t == 6)
                assert(lit != first && lit != UINT64_MAX);
        }
        previous = first;
    }
}

static void wood_spread_seams(World *w, World *full) {
    const struct {
        int fire_x, fire_y, wood_x, wood_y, rock_x, rock_y;
        uint64_t ignition;
    } cases[] = {
        {63, 60, 64, 60, 64, 61, 11},
        {64, 85, 63, 85, 63, 86, 1},
        {90, 63, 90, 64, 90, 65, 13},
        {170, 64, 170, 63, 171, 63, 6},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        memset(w->cells, 0, CELLS);
        CELL(w, cases[i].fire_x, cases[i].fire_y) = FIRE;
        CELL(w, cases[i].wood_x, cases[i].wood_y) = WOOD;
        CELL(w, cases[i].rock_x, cases[i].rock_y) = ROCK;
        memcpy(full->cells, w->cells, CELLS);
        memcpy(full->players, w->players, sizeof w->players);
        assert(demo_restore(w, 10, 0) && demo_restore(full, 10, 0));
        uint64_t ignition = cases[i].ignition;
        for (uint64_t tick = 1; tick <= ignition; ++tick) {
            Frame frame = {.tick = tick};
            assert(sim_step(w, &frame, false) && sim_step(full, &frame, true));
            assert(w->digest == full->digest && !memcmp(w->cells, full->cells, CELLS));
            assert(CELL(w, cases[i].wood_x, cases[i].wood_y) == (tick == ignition ? FIRE : WOOD));
        }
    }
}

static void mix_terrain(World *w, World *full) {
    enum { X = TILE - 20, Y = TILE, R = 24 };
    memset(w->cells, AIR, CELLS);
    memset(w->players, 0, sizeof w->players);
    memset(full->players, 0, sizeof full->players);
    for (int y = Y - R; y <= Y + R; ++y)
        for (int x = X - R; x <= X + R; ++x)
            CELL(w, x, y) = x < X ? WOOD : ROCK;
    CELL(w, X, Y) = AIR;
    memcpy(full->cells, w->cells, CELLS);
    Activity activity = {.limited = true};
    assert(sim_resume_assets(w, 7, 0, activity, demo_textures()));
    assert(sim_resume_assets(full, 7, 0, activity, demo_textures()));
    uint8_t steel = game_material_find(demo.lua, w->mat, "steel");
    sim_put(w, X - 1, Y, (CellUnit){steel, 42});
    sim_put(full, X - 1, Y, (CellUnit){steel, 42});
    for (int y = Y - R; y <= Y + R; ++y)
        for (int x = X - R; x < X; ++x) {
            int t = sim_tile(x, y), k = sim_index(x, y);
            art_edit(&w->wall, t)[k] = art_edit(&full->wall, t)[k] = BRUSH_INK;
        }

    int wood = total(w, WOOD), rock = total(w, ROCK);
    Frame frame = {1, {{X, Y, MIX_TOOL, R, 1, 0}}};
    for (; frame.tick <= 2; ++frame.tick) {
        assert(sim_step(w, &frame, false) && sim_step(full, &frame, true));
        assert(w->digest == full->digest && art_equal(&w->wall, &full->wall));
        assert(total(w, WOOD) == wood && total(w, ROCK) == rock);
        assert(total(w, steel) == 1);
        assert(!w->transfers.added && !w->transfers.removed && !w->transfers.converted);
        assert(CELL(w, X, Y) == AIR);
        int mixed_far = 0;
        for (int y = Y - R; y <= Y + R; ++y)
            for (int x = X - R; x <= X + R; ++x) {
                int dx = x - X, dy = y - Y;
                uint8_t cell = CELL(w, x, y);
                Texel ink = art_read(&w->wall, sim_tile(x, y))[sim_index(x, y)];
                assert(ink == (cell == WOOD || cell == steel ? BRUSH_INK : 0));
                if (cell == steel)
                    assert(sim_unit(w, x, y).age == 42);
                if (dx * dx + dy * dy > R * R)
                    assert(cell == (x < X ? WOOD : ROCK));
                else if (x >= TILE && cell == WOOD)
                    ++mixed_far;
            }
        assert(mixed_far && w->work.changed);
        frame.slots[0].action = 0;
    }
}

int main(void) {
    // Validate the shared game fixture before the long full-scan comparisons.
    assert(demo_textures());
    World *w = calloc(1, sizeof *w), *other = malloc(sizeof *other);
    assert(w && other);
    row_masks(w, other);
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
    mixed_pool(w, other);
    blood_diffusion(w, other);
    balanced_pool(w);
    busy_pool(w, other);
    stain_pattern(w, other);
    stain_contacts(w);
    simultaneous_stains(w);
    fixed_wood(w, other);
    rigid_close(w);
    rigid_close(other);
    mix_terrain(w, other);
    memset(w->players, 0, sizeof w->players);
    sinking_sheet(w);
    wood_front(w);
    wood_spread_seams(w, other);
    memset(w->cells, 0, CELLS);
    // A falling sheet must stay contiguous through a four-tile corner.
    for (int y = 60; y <= 68; ++y)
        for (int x = 60; x <= 68; ++x)
            CELL(w, x, y) = WATER;
    assert(demo_restore(w, 0, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    for (int y = 61; y <= 69; ++y)
        for (int x = 60; x <= 68; ++x)
            assert(CELL(w, x, y) == WATER);
    memset(w->cells, 0, CELLS);
    CELL(w, 63, 63) = GRAIN;
    CELL(w, 64, 63) = WATER;
    CELL(w, 639, ROOM_H - 1) = WATER;
    CELL(w, 0, 0) = SMOKE;
    assert(demo_restore(w, 0, 0));
    assert(!sim_step(w, &(Frame){.tick = 2}, false));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 63, 64) == GRAIN && CELL(w, 64, 64) == WATER);
    assert(total(w, SMOKE) == 1);
    for (int i = 2; i < ROOM_H; ++i) {
        assert(sim_step(w, &(Frame){.tick = i}, false));
        assert(total(w, GRAIN) == 1 && total(w, WATER) == 2);
    }
    assert(CELL(w, 63, ROOM_H - 1) == GRAIN);
    memset(w->cells, 0, CELLS);
    CELL(w, 2, 2) = WATER;
    CELL(w, 2, 4) = FIRE;
    CELL(w, 62, 62) = ROCK;
    CELL(w, 62, 63) = WOOD;
    CELL(w, 63, 63) = FIRE;
    CELL(w, 324, 60) = EMBER;
    assert(demo_restore(w, 8, 0));
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(CELL(w, 2, 3) == w->mat->vapor && CELL(w, 2, 4) == AIR);
    assert(CELL(w, 62, 63) == WOOD);
    assert(CELL(w, 324, 59) == FIRE); // Embers relight air even without nearby wood.
    CELL(w, 0, 0) = 255;
    assert(!demo_restore(w, 0, 0));

    demo_world(w, 1);
    demo_place(w, 0);
    demo_place(w, 1);
    Frame edits = {1, {{64, 64, BUILD_ROCK, 2, 0, 0}, {64, 64, POUR_WATER, 2, 0, 0}}};
    edits.slots[PLAYERS - 1] = (Input){0, 0, UINT8_MAX, 1, 1, 0};
    uint64_t initial = w->digest;
    assert(!sim_step(w, &edits, false));
    assert(!w->tick && w->digest == initial && CELL(w, 64, 64) == AIR);
    edits.slots[PLAYERS - 1] = (Input){0};
    assert(sim_step(w, &edits, false));
    for (int y = 63; y <= 65; ++y)
        for (int x = 63; x <= 65; ++x)
            assert(CELL(w, x, y) == ROCK);
    Frame cuts = {2, {{260, SURFACE_Y + 127, CUT, 4, 1, 0}, {380, SURFACE_Y + 127, CUT, 4, 1, 0}}};
    assert(sim_step(w, &cuts, false));
    assert(CELL(w, 320, SURFACE_Y + 132) == AIR && CELL(w, 320, SURFACE_Y + 123) == AIR);
    assert(rigid_at(w, 320, SURFACE_Y + 123) == WOOD);
    int wood = total(w, WOOD);
    memcpy(other->cells, w->cells, CELLS);
    memcpy(other->ages, w->ages, CELLS);
    memcpy(other->players, w->players, sizeof w->players);
    assert(sim_restore_assets(other, w->seeds.game, w->tick, w->activity, w->textures));
    size_t size = rigid_checkpoint_size(w);
    uint8_t *data = malloc(size);
    assert(data && rigid_encode(w, data, size) && rigid_decode(other, data, size));
    free(data);
    assert(other->digest == w->digest);
    for (int i = 3; i <= 400; ++i) {
        Frame f = {.tick = i, .slots = {{.radius = 1}}};
        assert(sim_step(w, &f, false) && sim_step(other, &f, true));
        assert(w->digest == other->digest && w->active == other->active);
        assert(!memcmp(w->cells, other->cells, CELLS));
        assert(total(w, WOOD) == wood);
        if (i == 30)
            assert(rigid_at(w, 320, SURFACE_Y + 123) == AIR);
    }
    assert(total(w, EMBER) < 58 * 3); // The gate and water reach the hearth.
    rigid_close(w);
    rigid_close(other);
    wooden_house(w, other);
    rigid_close(w);
    rigid_close(other);
    spray_walls(w, other);
    rigid_close(w);
    rigid_close(other);
    paint_walls(w, other);
    rigid_close(w);
    rigid_close(other);
    stroke_edges(w);
    rigid_close(w);
    free(other);
    free(w);
    return 0;
}
