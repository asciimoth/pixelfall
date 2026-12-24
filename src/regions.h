#ifndef PIXELFALL_REGIONS_H
#define PIXELFALL_REGIONS_H

#include "session.h"

typedef enum { SHARED = 1, SPLIT, TRAVEL } Route;
enum { APPROACH = 785, ROUTE_TICKS = 1092 };

typedef struct {
    unsigned tiles, pages, sleeping, frozen, loaded, changed, tested, colliders;
    unsigned abandoned, crossings, stored;
    uint64_t ejected, landed, spills;
} RegionStats;

typedef struct {
    int x, y;
} Position;

// Signed cell to global tile, with column and row in [0, TILE).
Position regions_tile(int x, int y);
// Install a five-player trace on a fresh session. The caller owns the
// region set until regions_close.
bool regions_open(Session *s, Route route);
void regions_close(Session *s);
// Optional application diagnostics. A load blocks the simulation before activation.
// The callback and context are borrowed until close. Resident mode skips eviction
// but observes the same freeze boundaries.
typedef enum { PAGE_LOAD, GRACE_BEGIN, GRACE_END } RegionEvent;
typedef void (*RegionObserver)(void *context, RegionEvent event);
void regions_configure(Session *s, bool resident, RegionObserver observe, void *context);
RegionStats regions_stats(const Session *s);
// Signed cell position of the player's center. Slot is in [0, PLAYERS).
Position regions_position(const Session *s, int slot);
// Borrow the resident page containing the signed cell until the next step.
// NULL for empty space or a nonresident page. Pages are centered on multiples
// of STATION_W and STATION_H. Each owns one solver and its interacting tiles.
const World *regions_page(const Session *s, int x, int y);
// Queue the host's next set of controls, then use the normal frame codec.
bool regions_demo(Session *s);
// Session hooks for decoded frames and verified views.
bool regions_step(Session *s, const Frame *frame, bool full_scan);
// Visit the latest station view's resident grids for diagnostics. The camera
// passed to the callback is in grid cells. Return the view origin in world cells.
typedef void (*RegionVisit)(void *context, const World *world, Camera camera);
Origin regions_visit_view(const Session *s, int slot, RegionVisit visit, void *context);

// Render the latest tick for slot in [0, PLAYERS). Only the top-left
// STATION_W by STATION_H rectangle of the cell and mask grids is valid.
void regions_draw(const Session *s, Snapshot *v, int slot);

#endif
