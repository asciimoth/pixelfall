#ifndef PIXELFALL_SIM_H
#define PIXELFALL_SIM_H

#include "frame.h"
#include "work.h"

enum {
    TILE = 64,
    COLS = ROOM_W / TILE,
    ROWS = ROOM_H / TILE,
    TILES = COLS * ROWS,
    TILE_WORDS = (TILES + 63) / 64,
    CELLS = ROOM_W * ROOM_H
};

// The live world is one viewport tall. Each scheduled column spans all rows.
enum { GUARD = 2, GRACE = 2 * HZ };
_Static_assert(COLS < 64 && ROOM_W % TILE == 0 && ROOM_H % TILE == 0,
               "the activity mask holds one bit per complete tile column");
typedef struct {
    bool limited;
    uint8_t remaining[COLS]; // Includes the current tick. Zero pauses this column.
} Activity;

// Inclusive cell range clipped to the map. Used for player and prop bounds.
static inline WorkSet sim_columns(int left, int right) {
    if (left > right || right < 0 || left >= ROOM_W)
        return 0;
    unsigned first = left <= 0 ? 0 : left / TILE;
    unsigned end = right >= ROOM_W ? COLS : right / TILE + 1;
    return (UINT64_C(1) << end) - (UINT64_C(1) << first);
}

// Rows still fit in one WorkSet. Whole-world sets keep row-major tile IDs
// across word boundaries, including when taking a rotating work budget.
typedef struct {
    WorkSet words[TILE_WORDS];
} TileSet;

static inline void sim_mark(TileSet *set, int tile) {
    work_add(&set->words[tile / 64], tile % 64);
}

static inline bool sim_marked(const TileSet *set, int tile) {
    return (set->words[tile / 64] >> (tile % 64)) & 1;
}

static inline unsigned sim_count(const TileSet *set) {
    unsigned count = 0;
    for (int i = 0; i < TILE_WORDS; ++i)
        count += work_count(set->words[i]);
    return count;
}

// Fire and smoke count down to the first value of their respective ranges.
enum Material {
    AIR,
    ROCK,
    WOOD,
    GRAIN,
    // Keep the liquid range contiguous for per-material counts and mixing.
    WATER,
    BLOOD,
    OIL,
    FUSE,
    EMBER,
    SMOKE,
    NEW_SMOKE = SMOKE + 29,
    FIRE,
    NEW_FIRE = FIRE + 59
};

// Preserve the actual byte when transferring a unit. Water and blood share
// one connected pool for all physical queries.
static inline uint8_t sim_physics(uint8_t c) {
    return c == BLOOD ? WATER : c;
}

static inline bool sim_is_solid(uint8_t c) {
    return c == ROCK || c == WOOD;
}

static inline bool sim_is_water(uint8_t c) {
    return sim_physics(c) == WATER;
}

static inline bool sim_is_liquid(uint8_t c) {
    return sim_is_water(c) || c == OIL;
}

typedef uint8_t Grid[TILES][TILE * TILE];

static inline int sim_tile(int x, int y) {
    return (y / TILE) * COLS + x / TILE;
}

// Keep the original room's random samples independent of the grid stride.
// Each additional station gets a distinct consecutive range.
static inline int sim_cell_key(int x, int y) {
    return (x / STATION_W * ROOM_H + y) * STATION_W + x % STATION_W;
}

static inline int sim_index(int x, int y) {
    return (y % TILE) * TILE + x % TILE;
}

typedef struct {
    uint64_t hash;
    int mobile, smoke, hot, wood, fuses;
    int liquids[OIL - WATER + 1];
    uint8_t mobile_count[TILE];
    WorkSet solids[TILE], fluid[TILE];
    uint8_t water_count[TILE]; // Water and blood per row, including cells at the tile edges.
    bool dirty;
} TileInfo;

enum { MIX_TILES = 6, STAIN_LIMIT = 32 };
enum { SUBCELL = 16, PLAYER_W = 6, PLAYER_H = 10 };

// Top left in sixteenths of a cell, positive down. Damage saturates at UINT16_MAX.
typedef struct {
    int x, y, vy;
    uint16_t damage;
    bool spawned, grounded, burning, flying, swimming, facing_left;
} Player;

// Half-open horizontal dirty rectangles, one cell high. Empty when right is zero.
typedef struct {
    int left, right;
} DirtySpan;

typedef struct {
    unsigned changed, tested;
    TileSet colliders, scanned;
    WorkSet written[CELLS / TILE];
} SimWork;

typedef struct Rigid Rigid;
typedef struct {
    unsigned added, converted, removed, ejected, landed, spills;
} Transfers;

// Heap allocate. Cells (including queued blasts), activity, players, seed and tick persist.
// Rebuild derived caches with sim_resume after loading into a staging world.
typedef struct {
    Grid cells;
    Grid wall; // Presentation-only palette indices for rock and grid wood, zero for plain cells.
    Input previous[PLAYERS]; // Previous frame for cosmetic brush strokes only.
    Rigid *rigid;            // optional, never shallow copy a world with a solver
    TileSet prop_tiles;      // Tiles covered by either layer of the current prop map.
    Transfers transfers;     // this tick, excluding movement and timer decrements
    Player players[PLAYERS];
    uint64_t seed, tick, digest;
    TileInfo tiles[TILES];
    int active;
    Activity activity;
    WorkSet blocked;           // Temporary closed edges during a simulation step only.
    int stains;                // Cosmetic contacts handled this tick. Excluded from the digest.
    WorkSet stain_rows[TILES]; // Rows that received blood or a new contact this tick.
    SimWork work; // Per-tick diagnostics. Count distinct writes and scan visits separately.
    DirtySpan dirty[ROOM_H], next[ROOM_H];
    TileSet last_props;
    uint8_t visited[CELLS];
    int component[CELLS];
} World;

// x must be in bounds. Frozen material stays readable between ticks.
static inline bool sim_blocked(const World *w, int x) {
    return (w->blocked >> (x / TILE)) & 1;
}

// Reset a row-major array of CELLS scratch entries in the open columns.
void sim_clear_scratch(const World *w, void *entries, size_t stride);
// The visible horizontal interval starts here, in world cells.
int sim_view_left(const Player *player);
// Active tile columns for the completed tick, including grace and transfers.
WorkSet sim_active_columns(const World *w);

// Read grid and foreground masks, returning ROCK beyond the room.
// Transfers use sim_write on in-bounds grid coordinates and account separately.
uint8_t sim_at(const World *w, int x, int y);
// Sand also collides with background props.
uint8_t sim_at_for(const World *w, int x, int y, uint8_t material);
void sim_write(World *w, int x, int y, uint8_t c);
// Best-effort mark at a blood collision. Ignore out-of-room hits and excess contacts.
void sim_stain(World *w, int x, int y);
// Refresh the tick digest after scene setup or a restore. Full recomputes every tile.
void sim_commit(World *w, bool full);
uint64_t sim_mix(uint64_t hash, uint64_t word);
// Independent deterministic sample for a stable simulation index.
uint64_t sim_random_word(uint64_t seed, uint64_t index);
uint64_t sim_fingerprint(void);
void sim_init(World *world, uint64_t seed);
// Bounded starting room for the independent region traces.
void sim_init_station(World *world, uint64_t seed);
// Grid-only world without an attached solver. Initialize cells and players first (zero for absent
// slots). Clears wall textures and rebuilds caches. False for unknown material bytes.
bool sim_restore(World *world, uint64_t seed, uint64_t tick);
// Restore the same grid with the saved player activity timers.
bool sim_resume(World *world, uint64_t seed, uint64_t tick, Activity activity);
// Reject invalid slots and out-of-sequence ticks without changing the world.
// Placing a prop, kicking loose material or taking damage can attach a solver. Call rigid_close
// before freeing or resetting.
// An exhausted solver or particle pool also returns false. Stop that session.
// full_scan disables tile skips and cached hashes for comparison with the reference.
bool sim_step(World *world, const Frame *frame, bool full_scan);

// Step the first STATION_W cells of each row. Each external bit identifies a tool
// from outside this page. Do not spawn a second avatar for that slot.
bool sim_step_station(World *w, const Frame *frame, bool full_scan, unsigned external);

#endif
