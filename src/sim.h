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
enum Material {
    AIR,
    ROCK,
    WOOD,
    GRAIN,
    WATER,
    OIL,
    FUSE,
    EMBER,
    SMOKE,
    NEW_SMOKE = 37,
    FIRE,
    NEW_FIRE = 97
};
typedef uint8_t Grid[TILES][TILE * TILE];

static inline int sim_tile(int x, int y) {
    return (y / TILE) * COLS + x / TILE;
}
static inline int sim_index(int x, int y) {
    return (y % TILE) * TILE + x % TILE;
}

typedef struct {
    uint64_t hash;
    int mobile, hot, wood, fuses;
    bool dirty;
} TileInfo;

enum { SUBCELL = 16, PLAYER_W = 6, PLAYER_H = 10 };

// Top left in sixteenths of a cell, positive down. Damage counts ticks in heat.
typedef struct {
    int x, y, vy;
    uint16_t damage;
    bool spawned, grounded, burning, flying, swimming;
} Player;

// Heap allocate. Cells (including queued blasts), players, seed and tick persist.
// Rebuild derived caches with sim_restore after loading into a staging world.
typedef struct {
    Grid cells;
    Player players[PLAYERS];
    uint64_t seed, tick, digest;
    TileInfo tiles[TILES];
    int active;
    uint8_t visited[CELLS];
    int component[CELLS];
} World;

uint64_t sim_fingerprint(void);
void sim_init(World *world, uint64_t seed);
// Initialize cells and players first (zero for absent slots). Rebuild caches. False for unknown
// material bytes.
bool sim_restore(World *world, uint64_t seed, uint64_t tick);
// Reject invalid slots and out-of-sequence ticks without changing the world.
// full_scan disables tile skips and cached hashes for comparison with the reference.
bool sim_step(World *world, const Frame *frame, bool full_scan);

#endif
