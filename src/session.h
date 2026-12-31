#ifndef PIXELFALL_SESSION_H
#define PIXELFALL_SESSION_H

#include "replica.h"
#include "rigid.h"
#include "timers.h"
#include <stdio.h>

enum { DELAY = 2, KICK_POSE_TICKS = 8 };
#define ROOM_SEED UINT64_C(57017)

typedef struct {
    uint8_t ticks_left;
    bool facing_left;
} KickPose;

// Advance the display animation once for a confirmed or predicted input.
KickPose session_kick(KickPose previous, Input input, bool facing_left);

// Small per-grid summaries let the host draw the same tick across a split
// without borrowing another solver's mutable view.
typedef struct {
    unsigned slots;
    Origin centers[PLAYERS];
} MapPlayers;

typedef struct {
    Origin origin;
    MapPlayers map;
} MapLayer;

// Keep input samples tied to the character's own grid even when the viewer
// watches another grid. Positions are in subcells relative to origin.
typedef struct {
    Origin origin;
    Player player;
} PlayerLocation;

// Project into a different grid. Return an absent player if the body does not fit.
Player session_project_player(PlayerLocation location, Origin origin);

typedef struct {
    Origin origin;
    TileSet active_tiles;
    TileSet loaded_tiles;           // Chunks installed at this snapshot's tick.
    PlayerLocation remote[PLAYERS]; // Only characters owned by other grids.
    int neighbor_count;
    MapLayer neighbors[PLAYERS - 1];
    int active_cells;
    Grid cells;
    RigidOverlay overlay;
    Player players[PLAYERS];
    Frame frame;
    KickPose kicks[PLAYERS]; // Derived from verified frames, for presentation only.
    GripPose grips[PLAYERS];
    SupportMotion supports[PLAYERS];
    bool coasting[PLAYERS]; // Still moving with the deck after losing contact.
} Snapshot;

// Preserve the source reference independently of the viewer's catalog.
static inline Texel session_texel(const Snapshot *s, int x, int y) {
    return art_read(&s->overlay.texel, sim_tile(x, y))[sim_index(x, y)];
}

typedef struct {
    Input latest;
    Origin drag_target; // Newest held target while the pickup point is still pending.
    uint64_t sampled;
    uint32_t accepted;
    bool departing, has_target;
    bool steady;        // Two successive samples held the same movement direction.
    bool accepted_grab; // The last accepted press picked up this grip.
} Control;

// Half-open signed world tile rectangles in increasing, Lua-exact ID order.
#define ZONE_ID_MAX ((UINT64_C(1) << 53) - 1)
typedef struct {
    uint64_t id;
    TileRect bounds;
} ActiveZone;

// Owned by the host game. The next edit or checkpoint restore can move items.
typedef struct {
    uint64_t serial;
    size_t count, capacity;
    ActiveZone *items;
} ActiveZones;

// Explicit game-owned bytes and undelivered events. Opaque Lua VM objects
// never cross a checkpoint boundary. Only attached games allocate this state.
enum { WORLD_COMMANDS = 256 };
typedef struct {
    RigidEvents events;
    DamageSink damage; // Borrow the host policy across grid rearrangement.
    // Client inputs live through recording. Outputs expire at the next seal.
    MessageQueue incoming[PLAYERS];
    Messages outgoing[PLAYERS];
    Replica replica;  // Public bytes, independent of the private checkpoint string.
    unsigned members; // Last lobby delivered to gameplay callbacks.
    Timers timers;    // Only the serial of an empty scheduler can cross a checkpoint.
    ActiveZones zones;
    ActiveZones pending_zones; // An owned copy only on ticks that edit zones.
    uint32_t size;
    uint8_t *bytes; // Owned by the game. Checkpoints store a 32-bit byte count.
} ScriptState;

// Discard this tick's events without clearing the last public snapshot.
void session_clear_output(ScriptState *state);

// Per-slot decisions for this tick. Removing before placement resets the character.
typedef struct {
    bool remove, place;
    Origin position;
} CharacterEdit;

// Heap allocate.
// Only verified snapshots are published, including the initial tick.
typedef struct Session {
    Workers *workers; // Optional, owned until session_close. Excluded from replay state.
    struct Frontier *frontier;
    struct Regions *regions;
    bool headless;
    bool beam; // The replay fixture is independent of map-generated rigid bodies.
    // Optional deterministic host commands, emitted once before stepping the grids.
    bool (*script)(void *context, struct Session *session, World *const grids[], int count,
                   RigidStore *cold, Frame *frame, CharacterEdit edits[PLAYERS]);
    // Commit script bytes only after all grids and their damage callbacks succeed.
    void (*script_commit)(void *context);
    unsigned members; // Lobby slots, including spectators, independent of sample timeout.
    void *script_context;
    ScriptState *script_state;
    World world;
    Snapshot views[DELAY + 1];
    TileSet pending[DELAY + 1];
    Control controls[PLAYERS];
    uint64_t verified, start;
} Session;

// Use staged edits for this step, including removal of the last zone.
static inline const ActiveZones *session_zones(const ScriptState *state) {
    return state->pending_zones.items ? &state->pending_zones : &state->zones;
}

// Project script zones onto a grid, including portions across ownership cuts.
TileSet session_zone_tiles(const Session *s, const World *world);

// The host occupies slot zero even when it never submits input.
static inline bool session_valid_members(unsigned members) {
    return (members & 1) && members < (1u << PLAYERS);
}

// Refresh one local image from a completed tick. Call art_reset on the
// overlay's texel grid before first use. Previous may alias the destination.
// Pending holds both changed and transient overlay tiles.
void session_capture(const World *world, Snapshot *view, const Snapshot *previous,
                     TileSet *pending);

// Release loaders, solvers, grids and sleeping chunks before resetting or freeing s.
void session_close(Session *s);
// Initialization defaults to ON_DEMAND. False on map initialization failure.
bool session_init_assets(Session *s, uint64_t seed, bool headless, LoadMode mode, bool hash_state,
                         const TextureCatalog *textures);
bool session_init_room(Session *s, uint64_t seed, bool headless, LoadMode mode, bool hash_state);
bool session_init(Session *s, uint64_t seed);
// Skip image publication for local simulation and replay. Only the frame is available.
bool session_init_headless(Session *s, uint64_t seed);
// Publish a validated world and its completed frame. Reset live controls and view history.
void session_start(Session *s);
// Upgrade a fresh room to the solver scene. False if the solver could not start.
// This scene, prop placement and replay can all attach a solver.
bool session_beam(Session *s);
// Submit both players' scripted controls for the next frame at the host.
bool session_beam_demo(Session *s);

// Capture a verified tick after tick zero. Requires state hashing, no live Lua
// timers and no pending client requests. Caller frees the uncompressed
// bytes. Returns NULL and sets *size to zero on failure.
uint8_t *session_checkpoint(const Session *s, size_t *size);
// Restore a local checkpoint from the same build and initial room. The
// session takes ownership of any restored solver. False leaves s intact.
bool session_join(Session *s, const uint8_t *data, size_t size);
// Supply a valid sample at the host, with sequential action IDs per connection.
// False for an invalid sample or out-of-order action. Retries update movement only.
bool session_input(Session *s, int slot, Input input);
// Submit a numbered grab with a held target in the same coordinate space.
// False for an invalid grab or target. Only a successful pickup can be steered.
bool session_grab(Session *s, int slot, Input grab, Origin target);
// Reset a connection's controls and remove its avatar on the next sealed tick.
void session_depart(Session *s, int slot);
// Seal and apply one tick locally from the host's accepted inputs. False on failure.
bool session_seal(Session *s);
// Borrow until the next step. UINT64_MAX selects the latest verified view.
const Snapshot *session_view(const Session *s, uint64_t estimate);

typedef struct {
    int left, top;
} Camera;

// Zero selects the normal camera. Slots are encoded as slot + 1.
enum { CAMERA_FREE = PLAYERS + 1 };
typedef struct {
    unsigned mode;
    Origin center; // Signed world cells for free flight.
} CameraRequest;

// All spawned slots, including characters outside this grid.
unsigned session_spawned(const Snapshot *view);
// Clamp a free camera center to this grid and return its reference crop.
Camera session_free_camera(Origin origin, Origin center);

// Keep every centered render crop within the deterministic activity guard.
// Width alone identifies a shape on the wire. Round height to the nearest cell.
enum { VIEW_AREA = VIEW_W * VIEW_H, VIEW_MIN_W = (VIEW_AREA + VIEW_MAX_H - 1) / VIEW_MAX_H };

typedef struct {
    int width, height;
} Viewport;

static inline bool session_valid_width(int width) {
    return width >= VIEW_MIN_W && width <= VIEW_MAX_W;
}

// Pass a valid width in cells.
static inline Viewport session_viewport(int width) {
    return (Viewport){width, (VIEW_AREA + width / 2) / width};
}

// Preserve the reference camera's center, including for odd crop sizes.
static inline Camera session_reframe(Camera camera, Viewport size) {
    return (Camera){camera.left + VIEW_W / 2 - size.width / 2,
                    camera.top + VIEW_H / 2 - size.height / 2};
}

// Project suit centers relative to a chart origin in local grid cells.
MapPlayers session_map_players(const Snapshot *view, Camera chart);
// Project a single client cache with its local predicted pose.
MapPlayers session_local_players(const Player players[PLAYERS], Camera chart);
// Add the neighboring grid's map metadata to a host snapshot at the same tick.
void session_add_neighbor(Snapshot *host, const Snapshot *neighbor);

// Camera target in world cells. The centered view can extend past the map.
// A NULL or unspawned avatar starts at the original western surface view.
Camera session_follow(const Player *player);
// Pass -1 to follow the first active character, or the first present if none has input.
// Return PLAYERS if there are no characters.
int session_focus(const Snapshot *view, int slot);
Camera session_camera(const Snapshot *view, int slot);

// Caller owns the stream. Pass write=true for capture, false for playback.
// Header requires a fresh session. End a capture with session_finish.
// Inspect a seekable replay before initializing seed-dependent game assets.
bool session_read_seed(FILE *file, uint64_t *seed);
bool session_header(Session *s, FILE *file, bool write);
// Advance one live tick and write it to an open recording. Requires state hashing.
// A write failure returns false after the live tick has been applied and published.
bool session_record(Session *s, FILE *file);
bool session_finish(FILE *file);
// Advance one recorded tick or report a clean end through done.
bool session_load(Session *s, FILE *file, bool *done);

#endif
