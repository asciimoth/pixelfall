#ifndef PIXELFALL_FORECAST_H
#define PIXELFALL_FORECAST_H

#include "stream.h"

// Presentation-only copies of changed tiles. Allocate zeroed on the heap.
enum { FORECAST_TILES = 48 };
typedef struct {
    const StreamView *source;
    uint64_t tick;
    unsigned attempted, lead, count;
    uint32_t pending;
    int rider_dx, rider_dy;
    GripPose grips[PLAYERS];
    StreamTile *changed[STREAM_TILES];
    StreamTile tiles[FORECAST_TILES];
} Forecast;

// Advance a single client's displayed view by a bounded number of pending
// samples. Pass a fresh input preview each draw. Reuses the projection for
// the same confirmed tick and horizon without mutating the confirmed view.
void forecast_update(Forecast *f, const StreamView *view, const Materials *mat, int slot,
                     StreamPreview *preview);

// Use only for live tiles from the last forecast_update. A NULL forecast
// returns the confirmed tile.
static inline const StreamTile *forecast_tile(const Forecast *f, const StreamView *view,
                                              int index) {
    return f && f->changed[index] ? f->changed[index] : &view->tiles[index];
}
#endif
