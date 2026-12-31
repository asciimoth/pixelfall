#ifndef PIXELFALL_STREAM_H
#define PIXELFALL_STREAM_H

#include "session.h"

// Keep two tiles live on each side for camera easing and placement previews.
// The outer tile is prefetched once and may be stale until it becomes live.
enum {
    STREAM_MARGIN = 2,
    STREAM_ACTOR_BYTES = 256, // Header, crop and all visible poses.
    STREAM_MOTIONS = 32,
    STREAM_MOTION_BYTES = 3072,
    STREAM_COLS = (VIEW_MAX_W + TILE - 2) / TILE + 1 + 2 * (STREAM_MARGIN + 1),
    STREAM_ROWS = (VIEW_MAX_H + TILE - 2) / TILE + 1 + 2 * (STREAM_MARGIN + 1),
    STREAM_TILES = STREAM_COLS * STREAM_ROWS
};

typedef struct {
    uint8_t cells[TILE * TILE];
    uint64_t pickable[TILE], airborne[TILE], foreground[TILE], background[TILE];
    uint8_t art;   // 0 or LOADING_INK is uniform. Only mixed tiles touch texels.
    bool has_skin; // Conservative hint reset on eviction, uniform fills and sleep.
    ArtTile texels;
} StreamTile;

static inline Texel stream_texel(const StreamTile *tile, int index) {
    return tile->art <= LOADING_INK ? tile->art : tile->texels[index];
}

typedef struct {
    Origin origin;
    CameraRequest camera;  // Confirmed crop selection for this update.
    unsigned spawned;      // All slots, independent of actor visibility.
    PlayerLocation remote; // Viewer only, when the camera is in another grid.
    Frame frame;         // Only nearby avatars and cursor samples. Never used as simulation input.
    int widths[PLAYERS]; // Confirmed view widths of nearby players, in cells.
    Player players[PLAYERS];
    KickPose kicks[PLAYERS];
    GripPose grips[PLAYERS];
    SupportMotion support; // Only the receiving player needs the motor's reference speed.
    unsigned motion_count;
    PropMotion motions[STREAM_MOTIONS];
    bool carried;  // Follow a moving support through brief contact loss and ejection.
    TileRect live; // Refreshed area of the decoded view.
    TileRect cached;
    uint32_t accepted, sample; // Cumulative action and movement acknowledgments for this slot.
    uint64_t held;             // Extra host ticks covered by the acknowledged movement.
    uint8_t held_movement;     // Retained when the host times out the sample.
} StreamState;

// Pass the receiving slot. Rendering and prediction use the camera grid instead.
static inline PlayerLocation stream_viewer(const StreamState *state, int slot) {
    if (state->remote.player.spawned)
        return state->remote;
    return (PlayerLocation){state->origin, state->players[slot]};
}

// Avatars, placement previews and the backdrop can need images outside the tile stream.
// Collect missing IDs for the next pump. Local viewers pass NULL for wanted.
static inline const Texture *stream_texture(const TextureCatalog *catalog, TextureSet *wanted,
                                            TextureId id) {
    const Texture *image = texture_get(catalog, id);
    if (!image && wanted && !texture_dynamic(id))
        texture_mark(wanted, id);
    return image;
}

// Only geometry, layer permissions and shared mask IDs cross the wire.
enum {
    STREAM_PLACEMENT_BYTES = 6,
    STREAM_PRESENTATION_BYTES = 5,
    STREAM_MANIFEST_BYTES = 2 * TEXTURE_WORLD_LAST + STREAM_PRESENTATION_BYTES + 1 +
                            (PLACEMENT_LAST - PLACEMENT_FIRST + 1) * STREAM_PLACEMENT_BYTES
};
typedef struct {
    TextureId mask;
    uint8_t width, height;
    bool bottom, background, allow_background;
} StreamPlacement;

typedef struct {
    TextureId bindings[TEXTURE_WORLD_LAST + 1];
    Presentation presentation;
    StreamPlacement placements[PLACEMENT_LAST + 1];
} StreamManifest;

// Build the same presentation data for local play and the joining peer.
void stream_manifest(StreamManifest *manifest, const TextureCatalog *catalog);
// Write a complete manifest into STREAM_MANIFEST_BYTES or more bytes. Return
// the prefix length. Read returns zero without modifying manifest on malformed input.
size_t stream_manifest_write(const StreamManifest *manifest, uint8_t *data);
size_t stream_manifest_read(StreamManifest *manifest, const uint8_t *data, size_t size);
// Borrow the published placement for this ID and layer, or NULL if unavailable.
const StreamPlacement *stream_placement(const StreamManifest *manifest, Input input);
// Return preview bounds and the required mask (zero for geometric shapes).
// Unbound IDs and disallowed layer overrides return an empty shape.
PropShape stream_shape(const StreamManifest *manifest, Input input, TextureId *mask);

// Zero-initialize on the heap per connection. The rectangle identifies the
// valid slots. Leaving the rectangle evicts a tile even if its slot is unused.
typedef struct {
    bool station;            // Set on both endpoints for pre-cropped region views.
    StreamManifest manifest; // Published with the initial view by the transport.
    StreamState state;
    SkinCache skins; // Only live tiles retain aliases across updates.
    uint32_t versions[TEXTURE_DYNAMIC_COUNT];
    StreamTile tiles[STREAM_TILES];
    struct StreamHistory *history; // Optional, borrowed from the viewer since the first read.
} StreamView;

// Zero-initialize on the heap. Keep one earlier confirmed view for rendering.
// Only slots changed by the last decode need copying before the next one.
typedef struct StreamHistory {
    StreamView previous;
    bool dirty[STREAM_TILES];
    bool latest_only; // A receive callback or game update needs the matching frame.
} StreamHistory;

// Borrow until the next decode. Advance a single tick through a two-view burst.
// Pass UINT64_MAX for the first or final draw to select the latest confirmed view.
const StreamView *stream_display(const StreamView *latest, uint64_t displayed);

// An image can have pixels in both the live rectangle and its sleeping ring.
typedef struct {
    TextureSet textures;
    uint32_t references[UINT16_MAX + 1]; // Cached pixel count per image in this area.
    bool changed;                        // An ID entered or left during the last write.
} StreamDemand;

// Only the host schedules images for cached tiles. Zero-initialize per peer.
typedef struct {
    int widths[PLAYERS]; // Requested widths. Zero selects the reference view.
    CameraRequest camera;
    StreamView view;
    // Encoded crop and poses, excluding tick and acknowledgments.
    uint8_t actors[STREAM_ACTOR_BYTES];
    size_t actor_bytes;
    unsigned paced;        // After filling the queue, space ordinary views by two ticks.
    bool forecast;         // Include bounded body samples for clients with views in flight.
    unsigned motion;       // Extra full-rate views remaining after nearby movement.
    uint64_t message_tick; // Last tick accumulated, even if no view was sent.
    MessageQueue messages;
    Replica replica; // Last queued public snapshot.
    StreamDemand live, prefetch;
    WorkSet image_rows[STREAM_TILES]; // Only these rows contribute image references.
} StreamSender;

static inline bool stream_contains(TileRect rect, int col, int row) {
    return col >= rect.left && col < rect.right && row >= rect.top && row < rect.bottom;
}

// Coordinates must be in the cached rectangle, in tiles.
static inline int stream_index(int col, int row) {
    return (row % STREAM_ROWS) * STREAM_COLS + col % STREAM_COLS;
}

// Maximum uncompressed update. Use one reusable scratch buffer per concurrent encoder.
enum {
    STREAM_SKIN_BYTES = 4 + TEXTURE_DYNAMIC_COUNT * (7 + SKIN_PIXELS),
    STREAM_BYTES = STREAM_ACTOR_BYTES + STREAM_MOTION_BYTES + STREAM_SKIN_BYTES +
                   STREAM_TILES * (1 + TILE * TILE + 4 * TILE * 8 + 8 + sizeof(ArtTile))
};

// Keep compression off the critical path of the next physics step.
enum { STREAM_COMPRESSION = 1 };

// Camera fields shared by acknowledgments and confirmed views.
enum { STREAM_CAMERA_BYTES = 9, STREAM_HEADER = 34 + STREAM_CAMERA_BYTES };
void stream_camera_write(uint8_t data[STREAM_CAMERA_BYTES], CameraRequest request);
// False for an unknown camera mode.
bool stream_camera_read(const uint8_t data[STREAM_CAMERA_BYTES], CameraRequest *request);

// Encode the first view or the difference from the preceding reliable update.
// On success advance the sender's baseline and return the byte count. A send
// failure after encoding requires dropping this connection. Zero on error.
size_t stream_write(StreamSender *base, const Snapshot *view, int slot, uint32_t accepted,
                    uint32_t sample, uint8_t *data, size_t capacity);
// The client can confirm only samples and actions it sent. A zero stop
// tick allows any tick, including a late join.
typedef struct {
    uint64_t stop;
    uint32_t sample, action;
} StreamLimits;

// Apply one ordered update for the given local slot. On any error return
// false without altering the last published view or its sleeping ring.
bool stream_read(StreamView *base, int slot, StreamLimits limits, const uint8_t *data, size_t size);

// Retain a second of inputs to distinguish new presses from retries across
// stalls. Keep local extrapolation within the live stream margin.
enum { STREAM_LEAD = 16, STREAM_HISTORY = HZ, STREAM_PRESSES = 32 };
typedef struct {
    Input input;    // Numbered tap, indexed by (action - 1) % STREAM_PRESSES.
    uint32_t after; // Last sample sent before the tap.
} StreamPress;

typedef struct {
    uint32_t sent, discarded; // Samples through discarded belonged to an earlier role.
    Input inputs[STREAM_HISTORY];
    Origin targets[STREAM_HISTORY]; // Local drag while the wire carries a press.
    bool dragging[STREAM_HISTORY];
    StreamPress presses[STREAM_PRESSES];
} Prediction;

// Record a successfully sent sample and any local world-space drag target
// hidden by a queued press. Only a sole grab can carry it on the wire.
void stream_record(Prediction *pending, uint32_t sample, Input in, const Origin *drag);

// A role change retires unconfirmed samples without renumbering the stream.
static inline uint32_t stream_unconfirmed(const Prediction *pending, uint32_t sample) {
    uint32_t through = sample > pending->discarded ? sample : pending->discarded;
    return pending->sent > through ? pending->sent - through : 0;
}

typedef struct {
    Player player;
    KickPose kick;
    uint32_t unconfirmed;
    unsigned count;
    Input inputs[STREAM_LEAD]; // World targets and movement preserved, repeated actions removed.
    bool retries[STREAM_LEAD]; // A suppressed press is not a release of the held tool.
} StreamPreview;

// Read an in-bounds grid cell as for prediction. Foreground props use PROP_STEP,
// airborne drops are air and cells outside the live rectangle return BARRIER.
uint8_t stream_collision(const StreamView *view, int x, int y);

// Last displayed local pose in world subcells. Zero-initialize per viewer.
typedef struct {
    int64_t x, y;
    int offset_x, offset_y; // Displayed displacement from the raw replay, in subcells.
    uint32_t sample, discarded;
    int slot;
    bool valid;
} StreamCorrection;

// Replay local samples from the confirmed pose. Fall back to that pose when
// history runs out. Pass NULL for correction to inspect the raw prediction.
StreamPreview stream_predict(const Materials *m, const StreamView *view, int slot,
                             const Prediction *pending, StreamCorrection *correction);

#endif
