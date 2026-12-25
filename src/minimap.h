#ifndef PIXELFALL_MINIMAP_H
#define PIXELFALL_MINIMAP_H

#include "stream.h"

enum { MAP_SCALE = 8, MAP_W = 160, MAP_H = 96, MAP_BUCKETS = 4096 };

// Zero-initialize per viewer. Owns one small sample grid per explored world chunk
// until minimap_close. The canvas and player markers use MAP_SCALE cells per pixel.
typedef struct {
    struct MapTile *buckets[MAP_BUCKETS];
    TileRect visible;
    Origin center; // World coordinates in map pixels.
    uint32_t pixels[MAP_H][MAP_W];
    uint64_t tick;
    bool dirty;
} Minimap;

// Borrow exactly one displayed source. Camera is relative to its grid, in cells.
// Keep observing while hidden. False on allocation failure, safe to close or retry.
bool minimap_update(Minimap *map, const Snapshot *full, const StreamView *local, Camera camera,
                    Viewport size);
// Rebuild the XRGB8888 terrain canvas only when needed. True if it needs uploading.
bool minimap_render(Minimap *map, const Materials *m);
void minimap_close(Minimap *map);

#endif
