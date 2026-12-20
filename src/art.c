#include "art.h"

#include <assert.h>
#include <string.h>

_Static_assert(TILES + 1 <= UINT16_MAX && LOADING_INK == 1, "bounded tile slots");

void art_reset(ArtGrid *grid) {
    memset(grid, 0, offsetof(ArtGrid, pages) + sizeof(ArtTile));
    for (int i = 0; i < TILE * TILE; ++i)
        grid->pages[LOADING_INK][i] = LOADING_INK;
}

// Released pages use their first pixel as a link. There can be at most
// one private page per tile, even when every cell in a room is painted.
static unsigned acquire(ArtGrid *grid) {
    unsigned slot = grid->first_free;
    if (slot)
        grid->first_free = grid->pages[slot][0];
    else {
        assert(grid->used < TILES);
        slot = ++grid->used + 1;
    }
    return slot;
}

Texel *art_allocate(ArtGrid *grid, int t) {
    const Texel *source = art_read(grid, t);
    assert(grid->slot[t] <= 1);
    unsigned slot = acquire(grid);
    grid->slot[t] = slot;
    return memcpy(grid->pages[slot], source, sizeof(ArtTile));
}

void art_fill(ArtGrid *grid, int t, Texel uniform) {
    assert(uniform <= 1);
    unsigned slot = grid->slot[t];
    if (slot > 1) {
        grid->pages[slot][0] = grid->first_free;
        grid->first_free = slot;
    }
    grid->slot[t] = uniform;
}

void art_copy(ArtGrid *dst, int t, const ArtGrid *src, int from) {
    if (dst == src && t == from)
        return;
    if (src->slot[from] <= 1) {
        art_fill(dst, t, src->slot[from]);
        return;
    }
    if (dst->slot[t] <= 1)
        dst->slot[t] = acquire(dst);
    memcpy(dst->pages[dst->slot[t]], art_read(src, from), sizeof(ArtTile));
}

void art_clone(ArtGrid *dst, const ArtGrid *src) {
    memcpy(dst, src, offsetof(ArtGrid, pages) + (src->used + 2) * sizeof(ArtTile));
}

bool art_equal(const ArtGrid *a, const ArtGrid *b) {
    for (int t = 0; t < TILES; ++t)
        if ((a->slot[t] > 1 || a->slot[t] != b->slot[t]) &&
            memcmp(art_read(a, t), art_read(b, t), sizeof(ArtTile)))
            return false;
    return true;
}
