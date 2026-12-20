#include "art.h"

#include <assert.h>
#include <stdlib.h>

int main(void) {
    ArtGrid *a = malloc(sizeof *a), *b = malloc(sizeof *b);
    assert(a && b);
    art_reset(a);
    art_reset(b);
    assert(!a->used && art_read(a, 0) == art_read(a, 1));
    art_fill(a, 0, LOADING_INK);
    art_fill(a, 1, LOADING_INK);
    assert(!a->used && art_read(a, 0) == art_read(a, 1));
    art_edit(a, 0)[0] = BRUSH_INK;
    assert(art_read(a, 0)[TILE * TILE - 1] == LOADING_INK);
    assert(art_read(a, 1)[0] == LOADING_INK);
    art_copy(b, 1, a, 0);
    art_fill(a, 0, 0);
    assert(art_read(b, 1)[0] == BRUSH_INK && !art_read(a, 0)[0]);

    for (int t = 0; t < TILES; ++t)
        art_edit(a, t)[0] = texture_ref(UINT16_MAX, t);
    assert(a->used == TILES);
    art_fill(a, TILES - 1, 0);
    art_fill(a, 0, LOADING_INK);
    art_clone(b, a);
    assert(art_equal(a, b));
    art_edit(b, TILES - 1)[0] = 'J';
    art_edit(b, 0)[0] = 'P';
    assert(b->used == TILES && !b->first_free && !art_equal(a, b));
    assert(!art_read(b, TILES - 1)[1] && art_read(b, 0)[1] == LOADING_INK);
    art_copy(b, 0, a, 0);
    art_copy(b, TILES - 1, a, TILES - 1);
    assert(art_equal(a, b));
    art_reset(a);
    assert(!a->first_free && !a->used && !art_read(a, 1)[0]);
    free(b);
    free(a);
    return 0;
}
