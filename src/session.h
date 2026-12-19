#ifndef PIXELFALL_SESSION_H
#define PIXELFALL_SESSION_H

#include "rigid.h"
#include <stdio.h>

enum { DELAY = 2, RECORD_BYTES = 1 + FRAME_BYTES + 8, KICK_POSE_TICKS = 8 };
#define ROOM_SEED UINT64_C(57017)

// A length-prefixed frame followed by its expected post-step digest.
typedef struct {
    uint64_t tick;
    uint64_t map_tick; // Last accepted map completion for signed world replay.
    uint8_t bytes[RECORD_BYTES];
} Record;

typedef struct {
    uint8_t ticks_left;
    bool facing_left;
} KickPose;

// Advance the display animation once for a confirmed or predicted input.
KickPose session_kick(KickPose previous, Input input, bool facing_left);

// Small per-grid summaries let the host draw the same tick across a split
// without borrowing another solver's mutable view.
typedef struct {
    TileSet active, loaded;
    unsigned slots;
    Origin centers[PLAYERS];
} Minimap;

typedef struct {
    Origin origin;
    Minimap map;
} MapLayer;

typedef struct {
    Origin origin;
    TileSet active_tiles;
    TileSet loaded_tiles; // Chunks installed at this snapshot's tick.
    int neighbor_count;
    MapLayer neighbors[PLAYERS - 1];
    int active_cells;
    Grid cells;
    RigidOverlay overlay;
    Player players[PLAYERS];
    Frame frame;
    KickPose kicks[PLAYERS]; // Derived from verified frames, for presentation only.
    GripPose grips[PLAYERS];
} Snapshot;

static inline uint8_t session_texel(const Snapshot *s, int x, int y) {
    return s->overlay.texel[sim_tile(x, y)][sim_index(x, y)];
}

typedef struct {
    Input latest;
    uint64_t sampled;
    uint32_t accepted;
} Control;

// Heap allocate. Only the latest record is retained for capture.
// Only verified snapshots are published, including the initial tick.
typedef struct {
    struct Frontier *frontier;
    struct Regions *regions;
    bool headless;
    bool poll_map; // Live signed worlds keep stepping if the map worker falls behind.
    World world;
    Snapshot views[DELAY + 1];
    TileSet pending[DELAY + 1];
    Record record;
    Control controls[PLAYERS];
    uint64_t verified, verified_digest, start;
} Session;

// Refresh one local image from a completed tick. Previous may alias the
// destination. Pending holds both changed and transient overlay tiles.
void session_capture(const World *world, Snapshot *view, const Snapshot *previous,
                     TileSet *pending);

// Release workers, solvers, grids and sleeping chunks before resetting or freeing s.
void session_close(Session *s);
// Initialization defaults to ON_DEMAND. False on worker startup failure.
bool session_init_room(Session *s, uint64_t seed, bool headless, LoadMode mode);
bool session_init(Session *s, uint64_t seed);
// Skip image publication for local simulation and replay. Only the frame is available.
bool session_init_headless(Session *s, uint64_t seed);
// Publish a validated world and its completed frame. Reset capture and live controls.
void session_start(Session *s);
// Upgrade a fresh room to the solver scene. False if the solver could not start.
// This scene, prop placement and replay can all attach a solver.
bool session_beam(Session *s);
// Submit both players' scripted controls for the next frame at the host.
bool session_beam_demo(Session *s);

enum { CHECKPOINT_LIMIT = 16 * 1024 * 1024 };
// Capture a verified tick after tick zero. Caller frees the uncompressed
// bytes. Returns NULL and sets *size to zero on failure or size limit.
uint8_t *session_checkpoint(const Session *s, size_t *size);
// Restore a local checkpoint from the same build and initial room. The
// session takes ownership of any restored solver. False leaves s intact.
bool session_join(Session *s, const uint8_t *data, size_t size);
// Optionally reject a newer world before replacing the current view.
// Zero allows any tick. Both failure results leave the session intact.
typedef enum { JOIN_INVALID, JOIN_TOO_LATE, JOIN_VERIFIED } JoinResult;
JoinResult session_join_until(Session *s, const uint8_t *data, size_t size, uint64_t limit);
// Supply a valid sample at the host, with sequential action IDs per connection.
// False for an invalid sample or out-of-order action. Retries update movement only.
bool session_input(Session *s, int slot, Input input);
// Seal, decode and apply one tick locally. Borrow until next step. NULL on failure.
const Record *session_seal(Session *s);
// Borrow until the next step. UINT64_MAX selects the latest verified view.
const Snapshot *session_view(const Session *s, uint64_t estimate);

typedef struct {
    int left, top;
} Camera;

// Project installed chunks and suit centers onto a tile-aligned chart relative
// to the primary grid. Centers in the result are relative to the chart.
Minimap session_minimap(const Snapshot *view, Camera chart);
// Project a single client cache with its local predicted pose.
Minimap session_local_map(const Frame *frame, const Player players[PLAYERS], TileSet active,
                          TileSet loaded, Camera chart);
// Add the neighboring grid's map metadata to a host snapshot at the same tick.
void session_add_neighbor(Snapshot *host, const Snapshot *neighbor);

// Camera target in world cells. The centered view can extend past the map.
// A NULL or unspawned avatar starts at the original western surface view.
Camera session_follow(const Player *player);
// Pass -1 to follow the first participating player in a replay.
// Return PLAYERS if no one participates.
int session_focus(const Snapshot *view, int slot);
Camera session_camera(const Snapshot *view, int slot);

// Caller owns the stream. Pass write=true for capture, false for playback.
// Header requires a fresh session. End a capture with session_finish.
bool session_header(Session *s, FILE *file, bool write);
bool session_save(const Session *s, FILE *file);
bool session_finish(FILE *file);
// Advance one recorded tick or report a clean end through done.
bool session_load(Session *s, FILE *file, bool *done);

#endif
