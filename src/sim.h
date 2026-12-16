#ifndef PIXELFALL_SIM_H
#define PIXELFALL_SIM_H

#include "frame.h"

enum {
    TILE = 64,
    COLS = ROOM_W / TILE,
    ROWS = ROOM_H / TILE,
    TILES = COLS * ROWS,
    CELLS = ROOM_W * ROOM_H
};
// Fire and smoke count down to the first value of their respective ranges.
enum Material { AIR, ROCK, WOOD, GRAIN, WATER, EMBER, SMOKE, NEW_SMOKE = 35, FIRE, NEW_FIRE = 95 };
typedef uint8_t Grid[TILES][TILE * TILE];

static inline int sim_tile(int x, int y) {
    return (y / TILE) * COLS + x / TILE;
}
static inline int sim_index(int x, int y) {
    return (y % TILE) * TILE + x % TILE;
}

typedef struct {
    uint64_t hash;
    int mobile, hot, wood;
    bool dirty;
} TileInfo;

// Heap allocate. Only cells, seed and tick persist. The remaining fields are derived
// caches or scratch. Use sim_restore after loading cells, never edit a live grid directly.
typedef struct {
    Grid cells;
    uint64_t seed, tick, digest;
    TileInfo tiles[TILES];
    int active;
    uint8_t visited[CELLS];
    int component[CELLS];
} World;

uint64_t sim_fingerprint(void);
void sim_init(World *world, uint64_t seed);
// Rebuild caches in a staging world. False for unknown material bytes.
bool sim_restore(World *world, uint64_t seed, uint64_t tick);
// Reject invalid slots and out-of-sequence ticks without changing the world.
// full_scan disables tile skips and cached hashes for comparison with the reference.
bool sim_step(World *world, const Frame *frame, bool full_scan);

#endif
