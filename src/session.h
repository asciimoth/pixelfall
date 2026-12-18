#ifndef PIXELFALL_SESSION_H
#define PIXELFALL_SESSION_H

#include "rigid.h"
#include <stdio.h>

enum {
    HISTORY = 600,
    DELAY = 2,
    RECORD_BYTES = 1 + FRAME_BYTES + 8,
    MAX_BATCH = 12,
    BATCH_BYTES = 9 + MAX_BATCH * (2 + PLAYERS * INPUT_BYTES + 8),
    KICK_POSE_TICKS = 8
};
#define ROOM_SEED UINT64_C(57017)

// A length-prefixed frame followed by its expected post-step digest.
typedef struct {
    uint64_t tick;
    uint8_t bytes[RECORD_BYTES];
} Record;

typedef struct {
    uint8_t ticks_left;
    bool facing_left;
} KickPose;

// Advance the display animation once for a confirmed or predicted input.
KickPose session_kick(KickPose previous, Input input, bool facing_left);

typedef struct {
    int x, y;
    unsigned id;
} GripPose;

typedef struct {
    TileSet active_tiles;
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

// Heap allocate. History slots are immutable until overwritten after HISTORY ticks.
// Only verified snapshots are published, including the initial tick.
typedef struct {
    struct Regions *regions;
    int camera;
    bool headless;
    World world;
    Snapshot views[DELAY + 1];
    TileSet pending[DELAY + 1];
    Record records[HISTORY];
    Control controls[PLAYERS];
    uint64_t latest, verified, verified_digest, start, initial;
    bool mismatch, expired;
} Session;

void session_init(Session *s, uint64_t seed);
// Omit image publication on headless hosts, peers and replay. Only the
// frame field of session_view is available for input confirmation and joins.
void session_init_headless(Session *s, uint64_t seed);
// Publish a validated world and its completed frame. Reset history and live controls.
void session_start(Session *s);
// Upgrade a fresh room to the solver scene. False if the solver could not start.
// This scene, prop placement and replay can all attach a solver. Release with
// rigid_close(&s->world) before reinitialization or destruction.
bool session_beam(Session *s);
// Submit both players' scripted controls for the next frame at the host.
bool session_beam_demo(Session *s);

enum { CHECKPOINT_LIMIT = 16 * 1024 * 1024 };
// Capture a verified tick after tick zero. Caller frees the uncompressed
// bytes. Returns NULL and sets *size to zero on failure or size limit.
uint8_t *session_checkpoint(const Session *s, size_t *size);
// Accept only a trusted host with the same build and initial room. The
// session takes ownership of any restored solver. False leaves s intact.
bool session_join(Session *s, const uint8_t *data, size_t size);
// A tick-limited client must reject a newer world before replacing its view.
// Zero allows any tick. Both failure results leave the session intact.
typedef enum { JOIN_INVALID, JOIN_TOO_LATE, JOIN_VERIFIED } JoinResult;
JoinResult session_join_until(Session *s, const uint8_t *data, size_t size, uint64_t limit);
// Supply a valid sample at the host, with sequential action IDs per connection.
// False for an invalid sample or out-of-order action. Retries update movement only.
bool session_input(Session *s, int slot, Input input);
// Seal, decode and apply one tick locally. Returns NULL on failure.
const Record *session_seal(Session *s);
// Validate one complete incoming record. False for a conflict or expired history.
bool session_receive(Session *s, const uint8_t *data, size_t size);
const Record *session_find(const Session *s, uint64_t tick);

// Pack 1..MAX_BATCH consecutive sealed records into one independent packet.
// Return bytes written or zero on failure. The caller supplies BATCH_BYTES.
size_t session_pack(uint8_t out[BATCH_BYTES], const Record *const records[], size_t count);
// False leaves history intact. Set expired for a valid batch beyond the ring.
bool session_receive_batch(Session *s, const uint8_t *data, size_t size);
// A digest mismatch sets mismatch and blocks stepping until a verified restore.
bool session_advance(Session *s);
// Borrow until the next step. Estimate may run ahead between packets, but the
// view always stops at the latest verified tick.
const Snapshot *session_view(const Session *s, uint64_t estimate);

typedef struct {
    int left, top;
} Camera;

// Camera target in world cells. The centered view can extend past the map.
// A NULL or unspawned avatar starts at the original western surface view.
Camera session_follow(const Player *player);
// Pass -1 to follow the first participating player in a replay.
Camera session_camera(const Snapshot *view, int slot);

// Caller owns the stream. Pass write=true for capture, false for playback.
// Header requires a fresh session. End a capture with session_finish.
bool session_header(Session *s, FILE *file, bool write);
bool session_save(const Session *s, FILE *file);
bool session_finish(FILE *file);
// Advance one recorded tick or report a clean end through done.
bool session_load(Session *s, FILE *file, bool *done);

#endif
