#ifndef PIXELFALL_ART_H
#define PIXELFALL_ART_H

#include "frame.h"
#include "texture.h"

enum {
    TILE = 64,
    COLS = ROOM_W / TILE,
    ROWS = ROOM_H / TILE,
    TILES = COLS * ROWS,
    TILE_WORDS = (TILES + 63) / 64,
    CELLS = ROOM_W * ROOM_H
};

// A bounded pool keeps allocation out of the tick. Only touch pages as they
// are assigned. Plain and loading tiles share immutable pages 0 and 1.
typedef Texel ArtTile[TILE * TILE];
typedef struct {
    uint16_t slot[TILES];
    unsigned used, first_free;
    ArtTile pages[TILES + 2];
} ArtGrid;

// Initialize before the first use and reset to discard all private pages.
void art_reset(ArtGrid *grid);
static inline const Texel *art_read(const ArtGrid *grid, int t) {
    return grid->pages[grid->slot[t]];
}
// Materialize a private copy on the first edit. Borrow until reset or replacement.
Texel *art_allocate(ArtGrid *grid, int t);
static inline Texel *art_edit(ArtGrid *grid, int t) {
    unsigned slot = grid->slot[t];
    return slot > 1 ? grid->pages[slot] : art_allocate(grid, t);
}
// Return any private page to the pool. Uniform must be zero or LOADING_INK.
void art_fill(ArtGrid *grid, int t, Texel uniform);
void art_copy(ArtGrid *dst, int t, const ArtGrid *src, int from);
void art_clone(ArtGrid *dst, const ArtGrid *src);
bool art_equal(const ArtGrid *a, const ArtGrid *b);

#endif
