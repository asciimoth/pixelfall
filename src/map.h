#ifndef PIXELFALL_MAP_H
#define PIXELFALL_MAP_H

#include "rigid.h"

typedef struct {
    PropRect bounds; // Relative to the anchor tile. Can extend across seams.
    struct Piece *piece;
    bool endless; // Only install in signed, streaming worlds.
} MapProp;

struct MapProps {
    size_t count, capacity;
    MapProp items[];
};

// Append a detached piece. Consumes it even on allocation failure.
bool map_append_prop(MapProps **list, MapProp prop);
// Free any unclaimed pieces along with their owner. NULL is allowed.
void map_free_props(MapProps *props);
void map_free_chunk(MapChunk *chunk);
// Mix a newly generated sleeping chunk's location, materials and placements.
// Like the live grid digest, this excludes paint and presentation IDs.
uint64_t map_hash_chunk(const MapChunk *chunk, uint64_t hash);
uint64_t map_hash_pending(const World *world, uint64_t hash);

struct MapChunk {
    Origin origin; // Signed tile-aligned cell coordinates.
    uint8_t cells[TILE * TILE];
    Texel wall[TILE * TILE];
    MapProps *props; // Optional owned array in generation order.
};

// Fill a zeroed world, or resume pending loads after restoring a checkpoint.
// False on invalid load state or startup failure. One loader per nonresident room.
bool map_start(World *world, bool station);
bool map_resume(World *world);
void map_close(World *world);
// Local index for a signed world tile, or -1 outside this grid's ownership.
int map_local_tile(const World *w, int col, int row);
// Queue cold tiles without repeating outstanding requests or activating the halo.
void map_request(World *world, const TileSet *active, TileSet forecast);
// Queue an aligned chunk if a grid owns it. True includes loaded or pending chunks.
bool map_request_chunk(World *const grids[], int count, Origin origin);
// Capture new requests with their original coordinates before moving any grids.
// Extra requests are tile-aligned signed origins outside the current grids.
bool map_submit(World *const grids[], int count, const Origin *outside, size_t outside_count);
// Route by current ownership. A successful sink takes ownership of any outlying chunk.
typedef bool (*MapSink)(void *context, MapChunk *chunk);
// Generate due chunks using the current source and route them after moving grids.
bool map_receive(World *const grids[], int count, MapSink outside, void *context);
// Install staged chunks at the start of the tick, before activation.
// False on generator, solver or allocation failure. Stop the session and call sim_close.
bool map_complete(World *world);

#endif
