#ifndef PIXELFALL_MAP_WORKER_H
#define PIXELFALL_MAP_WORKER_H

#include "map.h"

enum { LOAD_TICKS = 2, SLOW_MIN = 3 * HZ, SLOW_MAX = 4 * HZ };
_Static_assert(SLOW_MAX < (int)COLD, "pending age must fit below the sentinel");

typedef struct {
    Origin origin; // Signed tile-aligned cell coordinates.
    uint64_t key;  // Stable sampling key across solver moves.
    unsigned age;  // Ticks since request at the batch's delivery tick.
} MapRequest;

typedef struct {
    uint64_t tick;
    size_t count;
    MapChunk **chunks;
} MapBatch;

// Optional startup exchange. The worker generates props for already loaded
// tiles before returning. On success the caller owns each output list.
typedef struct {
    TileSet loaded;
    MapProps *props[TILES];
} MapStart;

enum { CASTLE_COLS = 10, CASTLE_ROWS = 5, CASTLE_TILES = CASTLE_COLS * CASTLE_ROWS };
// Use the top-left world cell, independent of which tile was requested first.
uint64_t map_worker_castle_seed(uint64_t map_seed, Origin anchor);
// Draw into CASTLE_TILES borrowed, empty chunks in row-major order. Origins
// are left untouched so a saved castle seed can be reused at any placement.
void map_worker_castle(MapChunk *chunks[CASTLE_TILES], uint64_t seed);

// One simulation producer per worker. Startup waits for the initial room only.
// NULL on failure. Close joins the thread and discards all unclaimed batches.
MapWorker *map_worker_open(uint64_t map_seed, LoadMode mode, MapStart *start);
void map_worker_close(MapWorker *worker);
// Copy the initial terrain before play. Resident fixtures use no worker.
void map_worker_fill(World *world, bool station);

// Send one batch per successive delivery tick, including empty ticks for delayed loads.
// Copies requests. Both senders retain overflow locally and retry in FIFO order.
// False on invalid input or worker/allocation failure. Stop and close the worker.
bool map_worker_submit(MapWorker *worker, uint64_t tick, const MapRequest *requests, size_t count);
// Wait only for submitted work if wait is true. Tick zero means no completion available.
// On success the caller owns the result. Clear transferred pointers before disposal.
bool map_worker_receive(MapWorker *worker, bool wait, MapBatch *batch);
void map_worker_dispose(MapBatch *batch);

#endif
