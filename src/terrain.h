#ifndef PIXELFALL_TERRAIN_H
#define PIXELFALL_TERRAIN_H

#include "map.h"

typedef enum {
    TERRAIN_LANDSCAPE,
    TERRAIN_CAVES,
    TERRAIN_DUNGEON,
    TERRAIN_BUILDING,
    TERRAIN_RESERVOIR
} TerrainKind;

// Parameters are in cells unless noted. Ink is zero or solid material paint.
typedef struct {
    TerrainKind kind;
    uint8_t material, ink, lining, sediment;
    int scale;     // Noise spacing (4..65535) or room/plot size (48..1024).
    int surface;   // Landscape mean height or building baseline, in signed world coordinates.
    int amplitude; // Landscape displacement (0..65535).
    int threshold; // Caves replace samples below this level (0..256).
    int passage;   // Dungeon passage width (4..scale/3).
    int floors;    // Maximum building storeys (1..32).
    int fade;      // Distance from cave region edges to full threshold (0..65535).
    int sand;      // Maximum sediment depth in a reservoir (0..height/2).
} Terrain;

typedef struct {
    int64_t left, top, right, bottom; // Half-open world cells, including INT32_MAX + 1.
} TerrainBounds;

// Intersect a layer with a tile and return tile-local cell coordinates.
TileRect terrain_clip(TerrainBounds bounds, Origin origin);

// Apply one validated layer. Its world bounds stay the same across chunks,
// including when only part of the fade band falls inside this chunk. A
// reservoir needs a finite width of 16..65535 and height of 24..65535.
void terrain_generate(const Terrain *terrain, uint64_t seed, MapChunk *chunk, TerrainBounds bounds);

// Try one seeded placement in air on a solid floor within this tile and bounds.
// A missed chance (0..100 percent) or unsuitable site is a successful no-op.
// The definition is borrowed. False on piece allocation or queue failure.
bool terrain_scatter(MapChunk *chunk, TerrainBounds bounds, const PropDef *prop, int chance,
                     uint64_t seed);

#endif
