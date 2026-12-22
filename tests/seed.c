#define _XOPEN_SOURCE 700
#include "seed.h"
#include "map_worker.h"
#include "demo.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <string.h>

enum { CASTLE_COLS = 10, CASTLE_TILES = CASTLE_COLS * 5 };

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
    MapStart start = {.source = map_source(demo_textures())};
    MapWorker *worker = map_worker_open(seed_systems(57017).map, ON_DEMAND, &start);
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

static MapBatch discover(const TextureCatalog *catalog, uint64_t map_seed, Origin first) {
    MapStart start = {.source = map_source(catalog)};
    MapWorker *worker = map_worker_open(map_seed, ON_DEMAND, &start);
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
    uint64_t castles = seed_word(map, 1);
    uint64_t saved = seed_xy(castles, anchor.x, anchor.y);
    assert(saved == UINT64_C(0xaf76065fd2eb7dbd));
    assert(saved != seed_xy(castles, anchor.x + TILE, anchor.y));
    assert(saved != seed_xy(castles, anchor.x, anchor.y + TILE));

    MapBatch original = discover(demo_textures(), map, (Origin){-15 * TILE, 9 * TILE});
    MapBatch other = discover(demo_textures(), seed_systems(0).map, anchor);
    bool different_cells = false, different_wall = false;
    for (int i = 0; i < CASTLE_TILES; ++i) {
        MapChunk *a = original.chunks[i], *b = other.chunks[i];
        different_cells |= memcmp(a->cells, b->cells, sizeof a->cells) != 0;
        different_wall |= memcmp(a->wall, b->wall, sizeof a->wall) != 0;
        assert(!b->props);
    }
    assert(different_cells && different_wall);
    map_worker_dispose(&other);

    Game relocated = {0};
    char dir[] = "build/relocate-XXXXXX";
    assert(mkdtemp(dir));
    char host[64], map_dir[64], entry[64], castle[64];
    snprintf(host, sizeof host, "%s/init.lua", dir);
    snprintf(map_dir, sizeof map_dir, "%s/map", dir);
    snprintf(entry, sizeof entry, "%s/map/init.lua", dir);
    snprintf(castle, sizeof castle, "%s/map/castle.lua", dir);
    assert(!mkdir(map_dir, 0700));
    assert(!link("tests/generator/relocate/host.lua", host));
    assert(!link("tests/generator/relocate/init.lua", entry));
    assert(!link("demos/default/map/castle.lua", castle));
    assert(game_load(dir, GAME_HOST, &relocated));
    // Pass the saved seed through host configuration. The worker still gets
    // its own independent map seed for the new world.
    assert(game_start_world(&relocated, saved));
    other = discover(relocated.textures, seed_systems(saved).map, (Origin){0, 0});
    assert(!unlink(castle));
    assert(!unlink(entry));
    assert(!unlink(host));
    assert(!rmdir(map_dir));
    game_close(&relocated);
    assert(!rmdir(dir));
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
