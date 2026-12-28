#ifndef PIXELFALL_SIM_H
#define PIXELFALL_SIM_H

#include "art.h"
#include "work.h"
#include "workers.h"
#include "seed.h"

// The guarded footprint also bounds the longest single paint segment
// another grid needs to accept, independent of any player's window size.
enum {
    GUARD = 2,
    GRACE = 2 * HZ,
    VIEW_MAX_W = VIEW_W + 2 * GUARD * TILE,
    VIEW_MAX_H = VIEW_H + 2 * GUARD * TILE
};
enum {
    DEFAULT_BLAST_RADIUS = 28,
    DEFAULT_BLAST_REACH = 80,
    BLAST_RIM = 4,
    MAX_BLAST_REACH = UINT8_MAX,
    MAX_BLAST_RADIUS = MAX_BLAST_REACH - BLAST_RIM
};
enum { DIG_DEPTH = 4, DIG_RADIUS = 6 };
_Static_assert(ROOM_W % TILE == 0 && ROOM_H % TILE == 0, "world must contain whole tiles");
// Zero is installed, COLD is unrequested. Pending requests store age in ticks plus one.
enum { COLD = UINT8_MAX };
typedef enum { RESIDENT, ON_DEMAND, SLOW_CHUNKS } LoadMode;
typedef struct {
    LoadMode mode;
    uint8_t wait[TILES];
    bool limited;
    uint8_t remaining[TILES]; // Row-major ticks including the current tick. Zero pauses a tile.
} Activity;

// Keep row-major tile IDs across word boundaries.
typedef struct {
    WorkSet words[TILE_WORDS];
} TileSet;

static inline void sim_mark(TileSet *set, unsigned tile) {
    work_add(&set->words[tile / 64], tile % 64);
}

static inline bool sim_marked(const TileSet *set, unsigned tile) {
    return (set->words[tile / 64] >> (tile % 64)) & 1;
}

static inline unsigned sim_count(const TileSet *set) {
    unsigned count = 0;
    for (int i = 0; i < TILE_WORDS; ++i)
        count += work_count(set->words[i]);
    return count;
}

// Half-open tile bounds, clipped to the world by sim_rect.
typedef struct {
    int left, top, right, bottom;
} TileRect;

// Convert inclusive world cell bounds to the tiles they touch.
TileRect sim_rect(int left, int top, int right, int bottom);
// Add the portion of a local tile rectangle inside this grid. True if the set grew.
bool sim_include(TileSet *tiles, TileRect rect);

typedef uint8_t Grid[TILES][TILE * TILE];

// Transfers carry the ID and timer age or stored heat together.
typedef struct {
    uint8_t material, age;
} CellUnit;

typedef struct MapLoader MapLoader;
typedef struct MapChunk MapChunk;
typedef struct MapProps MapProps;

// Tile addressing requires in-bounds grid coordinates.
static inline int sim_tile(unsigned x, unsigned y) {
    return (y / TILE) * COLS + x / TILE;
}

static inline int sim_index(unsigned x, unsigned y) {
    return (y % TILE) * TILE + x % TILE;
}

_Static_assert(TILE *TILE <= UINT16_MAX, "tile counters must hold a full tile");
typedef struct {
    uint16_t occupied; // Non-air grid cells, excluding props.
    uint16_t mobile, gas, hot, fuses, reactive, stationary, prop_sources;
    uint16_t timed, conductors;
    uint8_t kinds;
    bool dirty, age_dirty;
    MaterialSet present;
} TileInfo;

typedef struct {
    WorkSet solid[TILES][TILE], grain[TILES][TILE], lighter[TILES][TILE];
    WorkSet extra[TILES][TILE], liquid[TILES][TILE], gas[TILES][TILE], reactive[TILES][TILE];
} CellRows;

// Host edits can precede grid relocation. Carry candidates with their tiles
// until the new owner checks support at the end of the tick.
typedef struct {
    WorkSet seeds[TILES][TILE];
    TileSet tiles;
    bool pending, detaching;
} SupportQueue;

enum { SUBCELL = 16, PLAYER_W = 6, PLAYER_H = 10 };

// Top left in sixteenths of a cell, positive down.
typedef struct {
    int x, y, vx, vy; // Velocity in subcells per tick.
    bool spawned, grounded, burning, flying, swimming, facing_left;
    uint8_t oil_ticks;     // Remaining active ticks of reduced traction.
    bool slippery_support; // Last confirmed footing for local prediction.
} Player;

// Half-open horizontal dirty rectangles, one cell high. Empty when right is zero.
typedef struct {
    int left, right;
} DirtySpan;

typedef struct {
    unsigned changed, tested, support_visits;
    TileSet colliders, scanned;
    WorkSet written[CELLS / TILE];
} SimWork;

// Track contiguous parts of row-major scratch arrays written since the last reset.
enum { BLOCK_CELLS = 256, BLOCK_WORDS = (CELLS / BLOCK_CELLS + 63) / 64 };
_Static_assert(CELLS % BLOCK_CELLS == 0, "scratch must contain whole blocks");
typedef struct {
    WorkSet words[BLOCK_WORDS];
} ScratchBlocks;

static inline void sim_touch(ScratchBlocks *blocks, int pos) {
    int block = pos / BLOCK_CELLS;
    work_add(&blocks->words[block / 64], block % 64);
}

// Reset touched blocks of a zero-initialized CELLS array with stride bytes per entry.
void sim_clear_blocks(ScratchBlocks *blocks, void *entries, size_t stride);

typedef struct Rigid Rigid;
typedef struct {
    unsigned added, converted, removed, ejected, landed, spills;
} Transfers;

typedef struct World World;
typedef enum {
    DAMAGE_KICK,
    DAMAGE_FALL,
    DAMAGE_ARROW,
    DAMAGE_IMPACT,
    DAMAGE_BURN,
    DAMAGE_BLAST,
    DAMAGE_MANUAL
} DamageKind;

// Borrowed for one synchronous call. Positions are grid cells relative to the
// world origin. A slot of -1 denotes a prop. Zero piece/instance means absent.
typedef struct {
    DamageKind kind;
    uint64_t tick;
    int slot, x, y;
    unsigned piece;
    uint64_t instance;
    uint8_t group;
    int source_slot; // -1 when absent.
    unsigned source_piece;
    uint64_t source_instance;
    bool burning;
    const char *name; // Custom kind for manual events.
    double amount;
} DamageEvent;

// Invoke the host damage handler synchronously in grid order. False stops the tick.
bool sim_damage(World *world, const DamageEvent *event, bool *carve);

typedef struct {
    unsigned players, props; // Built-in sources per target category, bit (1u << kind).
    void *context;
    // False stops the tick. Set carve to apply the shell material's damage response.
    bool (*emit)(void *context, World *w, const DamageEvent *event, bool *carve);
} DamageSink;

// Heap allocate. Cells (including queued blasts), activity, players, seed and tick persist.
// Rebuild derived caches with sim_restore_assets after loading into a staging world.
struct World {
    Workers *workers;     // Borrowed during an independent solve. NULL inside a grid job.
    WorkerJob *job;       // Routes shared effects to the host in grid order.
    DamageSink damage;    // Borrowed host policy for this tick.
    const Materials *mat; // Borrowed from textures.
    Grid cells, ages;
    Input previous[PLAYERS];    // Completed frame for brush continuity and checkpoints.
    struct RigidEvents *events; // Borrowed host queue during a tick.
    Rigid *rigid;               // optional, never shallow copy a world with a solver
    TileSet prop_tiles;         // Tiles covered by either layer of the current prop map.
    bool edits_started;         // Host commands can precede the ordinary step.
    Transfers transfers;        // this tick, excluding movement and timer decrements
    Player players[PLAYERS];
    unsigned placed; // Activate newly placed characters even without a control sample.
    GameSeeds seeds;
    // Optional game catalog. Bind before starting the loader.
    // Borrow through sim_close. Read-only during simulation.
    const TextureCatalog *textures;
    uint64_t tick, digest;
    TileInfo tiles[TILES];
    // Keep the full histograms out of the metadata scanned on every pass.
    uint16_t liquids[TILES][MATERIAL_LIMIT + 1];
    uint64_t tile_hashes[TILES]; // Cached only while state hashing is enabled.
    CellRows rows;
    SupportQueue support;
    int active;
    Activity activity;
    bool hash_state;
    bool endless;
    Origin origin;             // Signed cell at the top left of this local simulation grid.
    TileSet excluded;          // Owned by another simulation grid during split play.
    TileSet blocked;           // Temporary closed edges during a simulation step only.
    int stains;                // Cosmetic contacts handled this tick. Excluded from the digest.
    WorkSet stain_rows[TILES]; // Rows that received staining liquid or a new contact this tick.
    SimWork work; // Per-tick diagnostics. Count distinct writes and scan visits separately.
    DirtySpan dirty[ROOM_H], next[ROOM_H];
    TileSet last_props;
    Player last_players[PLAYERS]; // Poses at the last fall sweep, for waking unsupported grains.
    TileSet redraw; // Material or wall changes accumulated until the next view publication.
    ScratchBlocks visits;
    uint8_t visited[CELLS];
    MapLoader *map; // Owned by the primary grid. Additional grids receive routed chunks.
    MapProps *pending_props[TILES]; // Owned by the anchor tile until the footprint arrives.
    MapChunk *incoming[TILES];      // Owned until installation or shutdown.
    ArtGrid wall; // Texture references or inline ink on solid terrain. Zero for plain cells.
    // Write before read. Initialization and checkpoint installation omit this trailing queue.
    int component[CELLS];
};

_Static_assert(offsetof(World, wall) + sizeof(ArtGrid) == offsetof(World, component) &&
                   offsetof(World, component) + CELLS * sizeof(int) == sizeof(World),
               "the flood queue follows sparse wall storage");

// Pack signed world coordinates for stable sampling across grid moves.
static inline uint64_t sim_world_key(Origin origin) {
    return (uint64_t)(uint32_t)origin.y << 32 | (uint32_t)origin.x;
}

// Number stations from the original terrain so extending the map doesn't
// change the random drag and splash samples there. Standalone stations
// and grid fixtures start at row zero.
static inline uint64_t sim_cell_key(const World *w, int x, int y) {
    if (w->endless)
        return sim_world_key((Origin){w->origin.x + x, w->origin.y + y});
    if (w->activity.limited)
        y = (y + ROOM_H - SURFACE_Y) % ROOM_H;
    int band = y / STATION_H;
    int station = band * (ROOM_W / STATION_W) + x / STATION_W;
    return (station * STATION_H + y % STATION_H) * STATION_W + x % STATION_W;
}

// Stable sampling key for the chunk, including when a solver moves.
static inline uint64_t sim_tile_key(const World *w, int t) {
    return w->endless ? sim_cell_key(w, t % COLS * TILE, t / COLS * TILE) : (uint64_t)t;
}

// Both coordinates must be in bounds. Frozen material stays readable between ticks.
static inline bool sim_blocked(const World *w, int x, int y) {
    return sim_marked(&w->blocked, sim_tile(x, y));
}

static inline void sim_visit(World *w, int pos, uint8_t mark) {
    sim_touch(&w->visits, pos);
    w->visited[pos] = mark;
}

static inline void sim_clear_visits(World *w) {
    sim_clear_blocks(&w->visits, w->visited, sizeof *w->visited);
}

// Start of the fixed simulation footprint before adding guard columns.
int sim_view_left(const Player *player);
// Active tiles for the completed tick, including grace and transfers.
TileSet sim_active_tiles(const World *w);

// Read grid and foreground masks, returning BARRIER outside or in an unloaded tile.
// Transfers use sim_put on in-bounds grid coordinates and account separately.
uint8_t sim_at(const World *w, int x, int y);
// Powder also collides with background props and spawned players.
uint8_t sim_at_for(const World *w, int x, int y, uint8_t material);
// Fresh timers start up to a quarter of the way through their lifetime.
// Conducting liquids start at the melting point. Solids start cold.
// Use tick zero for generated terrain so loading order cannot affect its timers.
static inline uint8_t sim_initial_age(const World *w, int x, int y, uint8_t c, uint64_t tick) {
    const Material *a = &w->mat->cells[c];
    if (a->conduct && a->kind == LIQUID)
        return MELT_HEAT - LIQUID_BASE;
    unsigned limit = a->lifetime / 4;
    if (!limit)
        return 0;
    uint64_t seed = seed_word(w->seeds.lifetime, tick);
    uint32_t sample = seed_xy(seed, (uint32_t)w->origin.x + x, (uint32_t)w->origin.y + y);
    return ((uint64_t)sample * (limit + 1)) >> 32;
}

// Import a generated chunk as the first write of a tick, preserving live edits and props.
void sim_install_tile(World *w, int tile, const MapChunk *chunk);

// Write fresh material or transfer an existing unit, bypassing collision masks.
// The caller supplies valid in-bounds coordinates, material ID and age.
void sim_write(World *w, int x, int y, uint8_t c);
void sim_put(World *w, int x, int y, CellUnit unit);
static inline CellUnit sim_unit(const World *w, int x, int y) {
    int t = sim_tile(x, y), k = sim_index(x, y);
    return (CellUnit){w->cells[t][k], w->ages[t][k]};
}
// Add heat to an in-bounds conductor. True if a solid melted.
bool sim_heat(World *w, int x, int y, uint8_t amount);
// Process one exposed reactive solid after the grid sweep. The borrowed
// age byte belongs to the local mask and remains valid until fracture.
void sim_react_prop(World *w, int x, int y, uint8_t material, uint8_t *age);
// Ignite grid fuel at an in-bounds cell.
void sim_ignite_fuel(World *w, int x, int y);
// Erase a terrain crater and light sampled fuel along its rim.
// Call with an open solver before repairing the prop masks.
void sim_crater(World *w, int x, int y, int radius);
// Best-effort mark at a staining collision. Ignore out-of-room hits and excess contacts.
void sim_stain(World *w, int x, int y, uint8_t material);
// Publish dirty tiles and refresh activity counts. When hashing state, full rehashes every tile.
void sim_commit(World *w, bool full);

static inline uint64_t sim_mix(uint64_t hash, uint64_t word) {
    hash = (hash ^ word) * UINT64_C(1099511628211);
    return hash ^ (hash >> 31);
}

// One ignition attempt per tick from a stable world or prop-local pixel key.
// Directions are up, left, right, down (0..3).
bool sim_ignites(const World *w, uint64_t source, int direction, uint8_t fuel);
// First matching rule for this tagged actor and source. No callbacks.
ContactEffect sim_contact(const World *w, uint8_t c, uint64_t tags, bool player, uint64_t key);
uint64_t sim_fingerprint(void);
// Rebuild derived grid state after moving a tile-aligned simulation window.
// The caller has already restored materials, art and activity, with no solver attached.
void sim_rebuild(World *world);
// Install a new or relocated character after removing its old solver body.
// The entire footprint at this world-space top left must fit the owning grid.
void sim_place_player(World *w, int slot, Player player, Origin position);
// Remove an avatar and its grips before processing this tick's inputs.
void sim_despawn(World *w, int slot);
// Load a guarded starting area from the separate room map, or the full terrain
// without map props (RESIDENT) for isolated grid experiments.
// Enable state hashing for recordings, checkpoints and verification.
// False if the map loader cannot start. Release resources with sim_close before reuse.
bool sim_init_assets(World *world, uint64_t seed, LoadMode mode, bool hash_state,
                     const TextureCatalog *textures);
void sim_close(World *world);
// Bounded starting room for the independent region traces.
bool sim_init_station(World *world, uint64_t seed, const TextureCatalog *textures);
// Use fresh storage or call sim_close first. Initialize cells and players (zero for absent
// slots). Clears ages and wall textures and rebuilds caches. False for unknown material bytes.
// Restore saved player activity and pending loads. False on invalid data or loader failure.
bool sim_resume_assets(World *world, uint64_t seed, uint64_t tick, Activity activity,
                       const TextureCatalog *textures);
// As above, but preserve and validate the caller's age grid during restoration.
bool sim_restore_assets(World *world, uint64_t seed, uint64_t tick, Activity activity,
                        const TextureCatalog *textures);
// Start accounting for the next tick before applying optional host commands.
// A step with no commands starts accounting itself.
void sim_begin_edits(World *w);
// Place material in empty, loaded cells in a disk of nonnegative radius.
// The center is a signed world coordinate relative to this grid.
// AIR clears terrain. With cut_props, use AIR to apply each cell's hit
// product and cut nonresistant masks.
void sim_material(World *w, int64_t x, int64_t y, int radius, uint8_t material, bool cut_props);

// Reject invalid slots and out-of-sequence ticks without changing the world.
// Spawning players or loading or placing props can attach a solver. Call sim_close
// before freeing or resetting.
// An exhausted solver or particle pool also returns false. Stop that session.
// full_scan disables tile skips and cached hashes for comparison with the reference.
bool sim_step(World *world, const Frame *frame, bool full_scan);
typedef struct {
    TileSet active, forecast;
} Footprint;

// As sim_step, with extra activity for a fixed room.
bool sim_step_room(World *world, const Frame *frame, bool full_scan, const Footprint *area);

// Add a guarded view and its one-second forecast. The top left of the
// viewport is in local cells and can lie outside this grid.
void sim_include_view(Footprint *area, const Player *player, uint8_t controls, int left, int top);
// Can an external stamp or a viewport-length paint segment reach this grid
// from the given local cell? Direct picking always requires an in-bounds cell.
bool sim_brush_reaches(Operation op, int64_t x, int64_t y);
// Step one endless grid. Neighboring views can wake tiles and send edits
// across a cut. Only the owning grid handles character actions.
bool sim_step_window(World *world, const Frame *frame, unsigned slots, const Footprint *neighbors);

// Step the first STATION_W cells of each row. Each external bit identifies an edit
// from outside this page.
bool sim_step_station(World *w, const Frame *frame, bool full_scan, unsigned external);

#endif
