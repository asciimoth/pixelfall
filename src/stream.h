#ifndef PIXELFALL_STREAM_H
#define PIXELFALL_STREAM_H

#include "session.h"

// Keep two tiles live on each side for camera easing and placement previews.
// The outer tile is prefetched once and may be stale until it becomes live.
enum {
    STREAM_MARGIN = 2,
    STREAM_COLS = (VIEW_W + TILE - 2) / TILE + 1 + 2 * (STREAM_MARGIN + 1),
    STREAM_ROWS = (VIEW_H + TILE - 2) / TILE + 1 + 2 * (STREAM_MARGIN + 1),
    STREAM_TILES = STREAM_COLS * STREAM_ROWS
};

typedef struct {
    uint8_t cells[TILE * TILE];
    uint64_t pickable[TILE], airborne[TILE], foreground[TILE], background[TILE];
    uint8_t art; // 0 or LOADING_INK is uniform. Only mixed tiles touch texels.
    ArtTile texels;
} StreamTile;

static inline Texel stream_texel(const StreamTile *tile, int index) {
    return tile->art <= LOADING_INK ? tile->art : tile->texels[index];
}

typedef struct {
    Origin origin;
    Frame frame; // Only nearby avatars and cursor samples. Never used as simulation input.
    Player players[PLAYERS];
    KickPose kicks[PLAYERS];
    GripPose grips[PLAYERS];
    TileRect live; // Refreshed area of the decoded view.
    TileRect cached;
    uint32_t accepted, sample; // Cumulative action and movement acknowledgments for this slot.
} StreamState;

// Accumulate references while encoding and decoding changed art planes.
// Image arrival never modifies a tile or its XOR baseline.
enum { TEXTURE_WORDS = (UINT16_MAX + 1) / 64 };
typedef struct {
    WorkSet words[TEXTURE_WORDS];
} TextureSet;

static inline void stream_reference(TextureSet *set, TextureId id) {
    if (id)
        work_add(&set->words[id / 64], id % 64);
}

static inline bool stream_referenced(const TextureSet *set, TextureId id) {
    return (set->words[id / 64] >> (id % 64)) & 1;
}

// Tool previews and the backdrop can need images outside the tile stream.
// Collect missing IDs for the next pump. Local viewers pass NULL for wanted.
static inline const Texture *stream_texture(const TextureCatalog *catalog, TextureSet *wanted,
                                            TextureId id) {
    const Texture *image = texture_get(catalog, id);
    if (!image && wanted)
        stream_reference(wanted, id);
    return image;
}

// Zero-initialize on the heap per connection. The rectangle identifies the
// valid slots. Leaving the rectangle evicts a tile even if its slot is unused.
typedef struct {
    bool station; // Set on both endpoints for pre-cropped region views.
    StreamState state;
    TextureSet textures;
    StreamTile tiles[STREAM_TILES];
} StreamView;

static inline bool stream_contains(TileRect rect, int col, int row) {
    return col >= rect.left && col < rect.right && row >= rect.top && row < rect.bottom;
}

// Coordinates must be in the cached rectangle, in tiles.
static inline int stream_index(int col, int row) {
    return (row % STREAM_ROWS) * STREAM_COLS + col % STREAM_COLS;
}

// Maximum uncompressed update. Use one reusable scratch buffer per transport.
enum {
    STREAM_BYTES = 256 + STREAM_TILES * (1 + TILE * TILE + 4 * TILE * 8 + 8 + sizeof(ArtTile)),
    STREAM_COMPRESSION = 8 // Zstandard level shared by the transport and benchmark.
};

// Encode the first view or the difference from the preceding reliable update.
// On success advance the sender's baseline and return the byte count. A send
// failure after encoding requires dropping this connection. Zero on error.
size_t stream_write(StreamView *base, const Snapshot *view, int slot, uint32_t accepted,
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

// Retain a second of inputs so a stall does not overwrite the first eight
// samples being displayed. Never extrapolate beyond that short lead.
enum { STREAM_LEAD = 8, STREAM_HISTORY = HZ };
typedef struct {
    uint32_t sent;
    Input inputs[STREAM_HISTORY];
} Prediction;

typedef struct {
    Player player;
    KickPose kick;
    uint32_t unconfirmed;
    unsigned count;
    Input inputs[STREAM_LEAD]; // Repeated actions removed, held movement preserved.
} StreamPreview;

// Rebuild only the local preview. Use the confirmed pose if history ran out.
StreamPreview stream_predict(const StreamView *view, int slot, const Prediction *pending);

#endif
