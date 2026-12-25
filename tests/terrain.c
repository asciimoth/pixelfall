#include "terrain.h"
#include "material_ids.h"

#include <assert.h>
#include <string.h>

static void region(const Terrain *terrain, uint64_t seed, MapChunk *chunk, int left, int top,
                   int right, int bottom) {
    int64_t x = chunk->origin.x, y = chunk->origin.y;
    terrain_generate(terrain, seed, chunk,
                     (TerrainBounds){x + left, y + top, x + right, y + bottom});
}

static void generate(const Terrain *terrain, MapChunk *chunk) {
    region(terrain, 71, chunk, 0, 0, TILE, TILE);
}

// A change in the order and boundaries of clipped calls cannot change the
// result. Keep a contrasting background so stray writes are visible.
static void clipped(Terrain terrain, Origin origin) {
    MapChunk whole = {.origin = origin};
    memset(whole.cells, ROCK, sizeof whole.cells);
    for (int i = 0; i < TILE * TILE; ++i)
        whole.wall[i] = 'd';
    MapChunk parts = whole;
    generate(&terrain, &whole);
    region(&terrain, 71, &parts, 7, 11, 58, 42);
    for (int y = 0; y < TILE; ++y)
        for (int x = 0; x < TILE; ++x) {
            int k = sim_index(x, y);
            bool inside = x >= 7 && x < 58 && y >= 11 && y < 42;
            assert(parts.cells[k] == (inside ? whole.cells[k] : ROCK));
            assert(parts.wall[k] == (inside ? whole.wall[k] : 'd'));
        }
    region(&terrain, 71, &parts, 0, 42, TILE, TILE);
    region(&terrain, 71, &parts, 0, 11, 7, 42);
    region(&terrain, 71, &parts, 58, 11, TILE, 42);
    region(&terrain, 71, &parts, 0, 0, TILE, 11);
    assert(!memcmp(parts.cells, whole.cells, sizeof parts.cells));
    assert(!memcmp(parts.wall, whole.wall, sizeof parts.wall));
}

static void layers(void) {
    Terrain land = {
        .kind = TERRAIN_LANDSCAPE, .scale = 35, .surface = -32, .material = ROCK, .ink = 'g'};
    MapChunk pair[2] = {{.origin = {-TILE, -TILE}}, {.origin = {0, -TILE}}};
    for (int n = 0; n < 2; ++n) {
        generate(&land, &pair[n]);
        for (int i = 0; i < TILE * TILE; ++i) {
            bool below = i >= TILE * 32;
            assert(pair[n].cells[i] == (below ? ROCK : AIR));
            assert(pair[n].wall[i] == (below ? 'g' : 0));
        }
    }

    // Two threshold cuts in the same field nest exactly. Check both the air
    // and the paint plane, and make sure adjacent chunks sample the same
    // smooth field across the -1/0 seam.
    Terrain cave = {.kind = TERRAIN_CAVES, .scale = 35};
    int count = 0, previous = 0;
    for (int threshold = 0; threshold <= 256; threshold += 32) {
        cave.threshold = threshold;
        count = 0;
        for (int n = 0; n < 2; ++n) {
            MapChunk before = pair[n];
            generate(&land, &pair[n]);
            generate(&cave, &pair[n]);
            for (int i = TILE * 32; i < TILE * TILE; ++i) {
                bool empty = pair[n].cells[i] == AIR;
                assert(before.cells[i] == ROCK || empty);
                assert(pair[n].wall[i] == (empty ? 0 : 'g'));
                count += empty;
            }
        }
        assert(count >= previous && (threshold || count == 0));
        previous = count;
        for (int y = 32; y < TILE; ++y)
            assert(pair[0].cells[sim_index(63, y)] == pair[1].cells[sim_index(0, y)]);
    }
    assert(count == TILE * TILE);
}

// At each noise lattice point the raw sample is known exactly. A fade wider
// than a tile must continue across both axes without restarting at the seam.
static void fade(Origin origin) {
    Terrain cave = {.kind = TERRAIN_CAVES, .scale = 4, .threshold = 256, .fade = 80};
    int64_t left = origin.x, top = origin.y;
    TerrainBounds bounds = {left, top, left + 4 * TILE, top + 4 * TILE};
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            MapChunk c = {.origin = {origin.x + col * TILE, origin.y + row * TILE}};
            memset(c.cells, ROCK, sizeof c.cells);
            terrain_generate(&cave, 71, &c, bounds);
            for (int j = 0; j < TILE; j += 4)
                for (int i = 0; i < TILE; i += 4) {
                    int x = c.origin.x + i, y = c.origin.y + j;
                    int dx = x - left, dy = y - top;
                    if (dx >= 2 * TILE)
                        dx = 4 * TILE - dx - 1;
                    if (dy >= 2 * TILE)
                        dy = 4 * TILE - dy - 1;
                    int distance = dx < dy ? dx : dy;
                    int sample = seed_xy(71, x / 4, y / 4) & 255;
                    bool carved = sample * cave.fade < distance * cave.threshold;
                    assert(c.cells[sim_index(i, j)] == (carved ? AIR : ROCK));
                }
            for (int i = 0; i < TILE; ++i) {
                if (!row)
                    assert(c.cells[sim_index(i, 0)] == ROCK);
                if (row == 3)
                    assert(c.cells[sim_index(i, TILE - 1)] == ROCK);
                if (!col)
                    assert(c.cells[sim_index(0, i)] == ROCK);
                if (col == 3)
                    assert(c.cells[sim_index(TILE - 1, i)] == ROCK);
            }
        }
}

// Generate a steep basin in empty space in reverse tile order. Even where
// the bed drops several cells in one column, no grain or water can escape
// down, sideways or diagonally into the surrounding air.
static void reservoir(Origin origin) {
    Terrain t = {.kind = TERRAIN_RESERVOIR,
                 .lining = ROCK,
                 .sediment = GRAIN,
                 .material = WATER,
                 .ink = 'v',
                 .sand = 5};
    int64_t left = origin.x, top = origin.y;
    TerrainBounds bounds = {left + 56, top + 2, left + 72, top + 126};
    enum { N = 2 * TILE };
    uint8_t cells[N][N];
    for (int tile = 3; tile >= 0; --tile) {
        int ox = tile % 2 * TILE, oy = tile / 2 * TILE;
        MapChunk chunk = {.origin = {origin.x + ox, origin.y + oy}};
        terrain_generate(&t, 81, &chunk, bounds);
        for (int y = 0; y < TILE; ++y)
            for (int x = 0; x < TILE; ++x) {
                int k = y * TILE + x;
                uint8_t cell = chunk.cells[k];
                cells[oy + y][ox + x] = cell;
                assert(chunk.wall[k] == (cell == ROCK ? 'v' : 0));
                if (x + ox < 56 || x + ox >= 72 || y + oy < 2 || y + oy >= 126)
                    assert(!cell);
            }
    }
    assert(cells[42][64] == AIR && cells[43][64] == WATER);
    int sand = 0;
    for (int y = 1; y < N - 1; ++y)
        for (int x = 1; x < N - 1; ++x) {
            if (cells[y][x] != WATER && cells[y][x] != GRAIN)
                continue;
            sand += cells[y][x] == GRAIN;
            for (int dx = -1; dx <= 1; ++dx)
                assert(cells[y][x + dx] && cells[y + 1][x + dx]);
        }
    assert(sand == 50);
}

static void passages(void) {
    // Room centers are 48 cells apart. Every corridor has the requested
    // width through the plot boundary, even when it crosses a chunk seam.
    Terrain dungeon = {
        .kind = TERRAIN_DUNGEON, .material = WOOD, .ink = 'w', .scale = 48, .passage = 12};
    for (int n = -3; n <= 3; ++n) {
        MapChunk c = {.origin = {n * TILE, 0}};
        memset(c.cells, ROCK, sizeof c.cells);
        generate(&dungeon, &c);
        for (int x = 0; x < TILE; ++x) {
            for (int y = 18; y < 30; ++y)
                assert(c.cells[sim_index(x, y)] == AIR);
            if ((c.origin.x + x) % 48 == 0) {
                assert(c.cells[sim_index(x, 17)] == WOOD);
                assert(c.wall[sim_index(x, 30)] == 'w');
            }
        }
    }
}

static void houses(void) {
    Terrain house = {.kind = TERRAIN_BUILDING,
                     .material = WOOD,
                     .ink = 'w',
                     .scale = 96,
                     .surface = 16,
                     .floors = 1};
    MapChunk upper = {.origin = {0, -TILE}}, lower = {0};
    generate(&house, &lower);
    generate(&house, &upper);
    assert(upper.cells[sim_index(48, 53)] == WOOD);
    assert(upper.wall[sim_index(48, 53)] == 'w');
    assert(lower.cells[sim_index(48, 5)] == AIR);
    assert(lower.cells[sim_index(48, 16)] == AIR);
    assert(!upper.cells[sim_index(0, 53)]);
}

int main(void) {
    layers();
    fade((Origin){-2 * TILE, -2 * TILE});
    fade((Origin){INT32_MIN, INT32_MAX - 4 * TILE + 1});
    reservoir((Origin){-TILE, -TILE});
    reservoir((Origin){INT32_MIN, INT32_MAX - 2 * TILE + 1});
    passages();
    houses();
    const Origin origins[] = {
        {-64, -64}, {0, 0}, {INT32_MIN, INT32_MAX - TILE + 1}, {INT32_MAX - TILE + 1, INT32_MIN}};
    for (size_t i = 0; i < sizeof origins / sizeof *origins; ++i) {
        Origin o = origins[i];
        int base = o.y + 40;
        clipped((Terrain){TERRAIN_LANDSCAPE, ROCK, 'g', 0, 0, 65535, base, 65535, 0, 0, 0, 0, 0},
                o);
        clipped((Terrain){TERRAIN_LANDSCAPE, ROCK, 'g', 0, 0, 4, base, 32, 0, 0, 0, 0, 0}, o);
        clipped((Terrain){TERRAIN_CAVES, AIR, 0, 0, 0, 4, 0, 0, 128, 0, 0, 0, 0}, o);
        clipped((Terrain){TERRAIN_CAVES, AIR, 0, 0, 0, 65535, 0, 0, 128, 0, 0, 0, 0}, o);
        clipped((Terrain){TERRAIN_BUILDING, WOOD, 'w', 0, 0, 1024, base, 0, 0, 0, 32, 0, 0}, o);
        clipped((Terrain){TERRAIN_BUILDING, WOOD, 'w', 0, 0, 48, base, 0, 0, 0, 1, 0, 0}, o);
        clipped((Terrain){TERRAIN_DUNGEON, ROCK, 'm', 0, 0, 1024, 0, 0, 0, 341, 0, 0, 0}, o);
        clipped((Terrain){TERRAIN_DUNGEON, ROCK, 'm', 0, 0, 48, 0, 0, 0, 4, 0, 0, 0}, o);
    }
}
