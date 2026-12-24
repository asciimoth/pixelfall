#ifndef PIXELFALL_MAP_LOADER_H
#define PIXELFALL_MAP_LOADER_H

#include "map.h"

enum { LOAD_TICKS = 2, SLOW_MIN = 3 * HZ, SLOW_MAX = 4 * HZ };
_Static_assert(SLOW_MAX < (int)COLD, "pending age must fit below the sentinel");

typedef struct {
    Origin origin; // Signed tile-aligned cell coordinates.
    uint64_t key;  // Stable sampling key across solver moves.
    unsigned age;  // Ticks since request on the next call to map_loader_step.
} MapRequest;

typedef struct {
    size_t count;
    MapChunk **chunks;
} MapBatch;

// Each declared group is one rectangle of tiles. All members share a delay
// deadline and arrive as one row-major array, starting at the signed origin.
typedef struct {
    Origin origin;
    int columns, rows;
} MapGroup;

// Check that group IDs fit int and validate dimensions, bounds, alignment and disjointness.
bool map_loader_groups(const MapGroup *groups, size_t count);

// The game owns this stable binding, including the fixed group boundaries.
// Run on the main thread. Group zero is a single tile, groups 1..count use
// their declared rectangle. Borrow the chunks for the call. False aborts the batch.
typedef struct MapSource {
    size_t count;
    MapGroup *groups;
    // NULL generates empty tiles. The host can change the plan between ticks.
    bool (*generate)(const struct MapSource *source, uint64_t seed, bool station, MapChunk **chunks,
                     int group);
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
    bool station;
    MapBatch initial;
} MapStart;

// Borrow the source through close. Return NULL on invalid input or startup failure.
MapLoader *map_loader_open(uint64_t seed, LoadMode mode, MapStart *start);
void map_loader_close(MapLoader *loader);
// Queue one request before moving grids. False on invalid input or allocation failure.
bool map_loader_queue(MapLoader *loader, MapRequest request);
// Schedule additional requests, generate due tiles in order, then advance pending ages.
// On success the caller owns the result. On failure the batch is empty, close the loader.
bool map_loader_step(MapLoader *loader, const MapRequest *requests, size_t count, MapBatch *batch);
// Free the batch and all remaining chunks. Clear pointers after transferring ownership.
void map_loader_dispose(MapBatch *batch);
// Install the initial terrain. Keep outlying group members until a signed world opens.
void map_loader_install(World *world, MapStart *start);
// Send outlying group members to sleeping storage. False if the sink failed.
bool map_loader_outside(MapLoader *loader, MapSink sink, void *context);

#endif
