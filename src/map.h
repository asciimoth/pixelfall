#ifndef PIXELFALL_MAP_H
#define PIXELFALL_MAP_H

#include "sim.h"

enum { LOAD_TICKS = 2, SLOW_MIN = 3 * HZ, SLOW_MAX = 4 * HZ };
_Static_assert(SLOW_MAX < (int)COLD, "load timers must fit below the sentinel");

typedef struct {
    TileRect bounds;        // Half-open signed tile coordinates.
    const MapChunk *chunks; // Row-major, borrowed until the next generation call.
} MapBatch;

// Build the backing image and reset the cache. The station is the regions fixture.
void map_build(RoomMap *map, bool station);
// Request a signed, tile-aligned cell origin. The response always includes it.
// Use map_batch_bounds to route the same response without generating pixels.
MapBatch map_generate(RoomMap *map, Origin origin);
TileRect map_batch_bounds(Origin origin);
static inline bool map_spans_tiles(TileRect bounds) {
    return bounds.right - bounds.left > 1 || bounds.bottom - bounds.top > 1;
}

// Select the pristine chunk at a tile-aligned cell origin inside the batch.
const MapChunk *map_chunk(MapBatch batch, Origin origin);
// Convert signed tile coordinates to a local tile ID, or -1 if the grid does not own it.
int map_local_tile(const World *w, int col, int row);
// Complete outstanding requests at the start of a tick, before activation.
// False on solver or prop allocation failure. Stop the session.
bool map_complete(World *w);
// Queue cold tiles without resetting outstanding requests or activating the halo.
void map_request(World *w, const TileSet *active, TileSet forecast);

#endif
