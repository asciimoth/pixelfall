#include "seed.h"
#include "map_worker.h"

#include <assert.h>
#include <string.h>

static void samples(void) {
    assert(seed_word(0, 0) == UINT64_C(0xe220a8397b1dcdaf));
    assert(seed_word(UINT64_MAX, UINT64_MAX) == UINT64_C(0xb4d055fcf2cbbd7b));
    assert(seed_xy(123, -1, INT32_MIN) == seed_word(123, UINT64_C(0x80000000ffffffff)));

    GameSeeds seeds = seed_systems(57017);
    assert(seeds.map == UINT64_C(0x1a808757dc6553ac));
    assert(seeds.map != seed_systems(57017 + (UINT64_C(1) << 32)).map);
    assert(seeds.map != seeds.view && seeds.drag != seeds.splash);
    assert(seed_event(seeds.drag, 1, 2) != seed_event(seeds.drag, 2, 1));
    assert(seed_event(seeds.drag, 1, 2) != seed_event(seeds.splash, 1, 2));
}

// The two neighboring firs are generated on demand. Reverse their request
// order and compare the placement and size of each one at its own anchor.
static void reorder(void) {
    MapWorker *worker = map_worker_open(seed_systems(57017).map, ON_DEMAND, NULL);
    assert(worker);
    MapRequest a = {.origin = {-5 * TILE, 9 * TILE}, .age = LOAD_TICKS};
    MapRequest b = {.origin = {-6 * TILE, 9 * TILE}, .age = LOAD_TICKS};
    assert(map_worker_submit(worker, 1, (MapRequest[]){a, b}, 2));
    assert(map_worker_submit(worker, 2, (MapRequest[]){b, a}, 2));
    MapBatch first, second;
    assert(map_worker_receive(worker, true, &first) && first.count == 2);
    assert(map_worker_receive(worker, true, &second) && second.count == 2);
    for (int i = 0; i < 2; ++i) {
        const MapChunk *x = first.chunks[i], *y = second.chunks[1 - i];
        assert(x->origin.x == y->origin.x && x->origin.y == y->origin.y);
        assert(x->props && x->props->count == 1 && y->props && y->props->count == 1);
        PropRect p = x->props->items[0].bounds, q = y->props->items[0].bounds;
        assert(p.x == q.x && p.y == q.y && p.width == q.width && p.height == q.height);
    }
    map_worker_dispose(&first);
    map_worker_dispose(&second);
    map_worker_close(worker);
}

static MapBatch discover(uint64_t map_seed, Origin first) {
    MapWorker *worker = map_worker_open(map_seed, ON_DEMAND, NULL);
    assert(worker);
    MapRequest request = {.origin = first, .age = LOAD_TICKS};
    assert(map_worker_submit(worker, 1, &request, 1));
    MapBatch batch;
    assert(map_worker_receive(worker, true, &batch) && batch.count == CASTLE_TILES);
    map_worker_close(worker);
    return batch;
}

// Reuse one castle from a different game, without its original map or placement.
static void relocate(void) {
    Origin anchor = {-24 * TILE, 5 * TILE};
    uint64_t map = seed_systems(57017).map;
    uint64_t saved = map_worker_castle_seed(map, anchor);
    assert(saved == UINT64_C(0xaf76065fd2eb7dbd));
    assert(saved != map_worker_castle_seed(map, (Origin){anchor.x + TILE, anchor.y}));
    assert(saved != map_worker_castle_seed(map, (Origin){anchor.x, anchor.y + TILE}));

    MapBatch original = discover(map, (Origin){-15 * TILE, 9 * TILE});
    MapBatch other = discover(seed_systems(0).map, anchor);
    bool different_cells = false, different_wall = false;
    for (int i = 0; i < CASTLE_TILES; ++i) {
        MapChunk *a = original.chunks[i], *b = other.chunks[i];
        different_cells |= memcmp(a->cells, b->cells, sizeof a->cells) != 0;
        different_wall |= memcmp(a->wall, b->wall, sizeof a->wall) != 0;
        assert(!b->props);
        *b = (MapChunk){.origin = {i % CASTLE_COLS * TILE, i / CASTLE_COLS * TILE}};
    }
    assert(different_cells && different_wall);
    map_worker_castle(other.chunks, saved);
    for (int i = 0; i < CASTLE_TILES; ++i) {
        const MapChunk *a = original.chunks[i], *b = other.chunks[i];
        assert(a->origin.x == b->origin.x + anchor.x && a->origin.y == b->origin.y + anchor.y);
        assert(!memcmp(a->cells, b->cells, sizeof a->cells));
        assert(!memcmp(a->wall, b->wall, sizeof a->wall));
    }
    map_worker_dispose(&other);
    map_worker_dispose(&original);
}

int main(void) {
    samples();
    reorder();
    relocate();
    return 0;
}
