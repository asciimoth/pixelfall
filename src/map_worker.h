#ifndef PIXELFALL_MAP_WORKER_H
#define PIXELFALL_MAP_WORKER_H

#include "map.h"
#include "messages.h"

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

// Each declared group is one rectangle of tiles. All members share a delay
// deadline and arrive as one row-major array, starting at the signed origin.
enum { MAP_GROUPS = 64, MAP_GROUP_TILES = 1024, MAP_RESULT_BYTES = 128 * 1024 * 1024 };
typedef struct {
    Origin origin;
    int columns, rows;
} MapGroup;

// Check dimensions, signed bounds, tile alignment and pairwise disjointness.
bool map_worker_groups(const MapGroup *groups, size_t count);

// Immutable generator configuration. Its owner outlives all workers. Open,
// generate and close run on the worker thread. Group zero is a single tile,
// groups 1..count use the corresponding rectangle. False discards the batch.
typedef struct MapSource {
    size_t count;
    MapGroup groups[MAP_GROUPS];
    void *(*open)(const struct MapSource *source, uint64_t seed, bool station);
    // Borrow buffers for each call. Receive runs before generation. A NULL
    // reply buffer suppresses events during checkpoint reconstruction.
    bool (*receive)(void *state, MessageSpan messages, Messages *replies);
    bool (*generate)(void *state, MapChunk **chunks, int group, Messages *replies);
    void (*close)(void *state);
} MapSource;

// Associate the borrowed configuration with a game before world creation.
// A NULL catalog or unconfigured game generates empty chunks.
const MapSource *map_source(const TextureCatalog *catalog);
void texture_set_map(TextureCatalog *catalog, const MapSource *source);

// Optional startup exchange. The caller owns the initial batch on success.
// Loaded tiles can bring along extra members of a declared group.
typedef struct {
    const MapSource *source;
    TileSet loaded;
    bool station, restoring;
    MapBatch initial;
} MapStart;

// One simulation producer per worker. Startup waits for the initial room only.
// NULL on failure. Close joins the thread and discards all unclaimed batches.
MapWorker *map_worker_open(uint64_t map_seed, LoadMode mode, MapStart *start);
void map_worker_close(MapWorker *worker);
// Transfer loaded anchors and optionally pristine terrain. Disposes the batch.
void map_worker_install(World *world, MapStart *start, bool initial);
// Build a resident terrain fixture without leaving an active worker.
bool map_worker_resident(World *world, bool station);

// Simulation thread only. Stage a copy for the next submission. False on an
// empty or invalid batch, allocation failure, duplicate staging or a missing receiver.
bool map_worker_send(MapWorker *worker, const Messages *messages);
// Borrow completed messages until map_receive starts the next round. NULL
// for a room without a persistent worker. Only map_receive clears the queue.
MessageQueue *map_worker_inbox(MapWorker *worker);
// True while requests are in flight or replies await gameplay dispatch.
bool map_worker_pending(const MapWorker *worker);

// Send one batch per successive delivery tick, including empty ticks for delayed loads.
// Copies requests. The sender retains overflow and retries in FIFO order.
// A result above 128 MiB fails the worker. At that many queued bytes, the
// worker waits for receive to release capacity before starting another batch.
// False on invalid input or worker/allocation failure. Stop and close the worker.
bool map_worker_submit(MapWorker *worker, uint64_t tick, const MapRequest *requests, size_t count);
// As above, for signed worlds. Carry excess requests over to later ticks
// in request order, keeping each structure group together.
enum { MAP_BATCH_TILES = 5 * TILES };
_Static_assert((int)MAP_GROUP_TILES <= MAP_BATCH_TILES, "a group must fit in one batch");
bool map_worker_stream(MapWorker *worker, uint64_t tick, const MapRequest *requests, size_t count);
// Wait only for submitted work if wait is true. Tick zero means no completion available.
// On success the caller owns the result. Clear transferred pointers before disposal.
bool map_worker_receive(MapWorker *worker, bool wait, MapBatch *batch);
void map_worker_dispose(MapBatch *batch);

#endif
