#include "map_worker.h"
#include "demo.h"

#include <assert.h>
#include <stdlib.h>

// One slot can request more than a whole grid, including two corners of one
// structure. The sender can reuse its input as soon as submission returns.
static void large_batch(MapWorker *worker) {
    enum { SINGLES = TILES + 17, COUNT = SINGLES + 2 };
    MapRequest *requests = calloc(COUNT, sizeof *requests);
    assert(requests);
    for (int i = 0; i < SINGLES; ++i)
        requests[i] = (MapRequest){.origin = {ROOM_W + i * TILE, 768}, .age = LOAD_TICKS};
    requests[SINGLES] = (MapRequest){.origin = {-24 * TILE, 5 * TILE}, .age = LOAD_TICKS};
    requests[SINGLES + 1] = (MapRequest){.origin = {-15 * TILE, 9 * TILE}, .age = LOAD_TICKS};
    assert(map_worker_submit(worker, 1, requests, COUNT));
    free(requests);
    MapBatch batch;
    assert(map_worker_receive(worker, true, &batch));
    assert(batch.tick == 1 && batch.count == SINGLES + 50);
    for (int i = 0; i < SINGLES; ++i) {
        const MapChunk *chunk = batch.chunks[i];
        assert(chunk->origin.x == ROOM_W + i * TILE && chunk->origin.y == 768);
        assert(chunk->cells[0] == GRAIN && chunk->cells[16 * TILE] == ROCK);
    }
    assert(batch.chunks[SINGLES]->origin.x == -24 * TILE);
    assert(batch.chunks[SINGLES + 49]->origin.x == -15 * TILE);
    map_worker_dispose(&batch);
}

static void burst(MapWorker *worker, uint64_t first, int count) {
    for (int i = 0; i < count; ++i) {
        MapRequest request = {.origin = {i * TILE, -TILE}, .age = LOAD_TICKS};
        assert(map_worker_submit(worker, first + i, &request, 1));
    }
}

// An oversized fixed-room batch fails before materializing all the chunks.
// A signed world drains the same requests in order across empty ticks.
static void oversized_batch(void) {
    MapWorker *worker = map_worker_open(17, ON_DEMAND, NULL);
    assert(worker);
    size_t count = MAP_RESULT_BYTES / sizeof(MapChunk) + 1;
    MapRequest *requests = calloc(count, sizeof *requests);
    assert(requests);
    for (size_t i = 0; i < count; ++i)
        requests[i] = (MapRequest){.origin = {(int)i * TILE, 0}, .age = LOAD_TICKS};
    assert(map_worker_submit(worker, 1, requests, count));
    MapBatch rejected;
    assert(!map_worker_receive(worker, true, &rejected) && !rejected.count && !rejected.chunks);
    map_worker_close(worker);

    worker = map_worker_open(17, ON_DEMAND, NULL);
    assert(worker);
    assert(map_worker_stream(worker, 1, requests, count));
    free(requests);
    size_t received = 0;
    for (int tick = 1; received < count; ++tick) {
        if (tick > 1)
            assert(map_worker_stream(worker, tick, NULL, 0));
        MapBatch batch;
        assert(map_worker_receive(worker, true, &batch) && batch.tick == (uint64_t)tick);
        assert(batch.count && batch.count <= MAP_RESULT_BYTES / sizeof(MapChunk));
        for (size_t i = 0; i < batch.count; ++i)
            assert(batch.chunks[i]->origin.x == (int)(received + i) * TILE);
        received += batch.count;
        map_worker_dispose(&batch);
    }
    assert(received == count);
    map_worker_close(worker);
}

// Leave just one space before a whole structure. A later single tile must
// wait too, and two requests for the structure must generate it only once.
static void deferred_group(void) {
    MapStart start = {.source = map_source(demo_textures())};
    MapWorker *worker = map_worker_open(17, ON_DEMAND, &start);
    enum { SINGLES = MAP_BATCH_TILES - 1, COUNT = SINGLES + 3 };
    MapRequest *requests = calloc(COUNT, sizeof *requests);
    assert(worker && requests);
    for (int i = 0; i < SINGLES; ++i)
        requests[i] = (MapRequest){.origin = {i * TILE, -TILE}, .age = LOAD_TICKS};
    requests[SINGLES] = (MapRequest){.origin = {-24 * TILE, 5 * TILE}, .age = LOAD_TICKS};
    requests[SINGLES + 1] = (MapRequest){.origin = {-15 * TILE, 9 * TILE}};
    requests[SINGLES + 2] = (MapRequest){.origin = {-TILE, -TILE}, .age = LOAD_TICKS};
    // Fixed-room checkpoints reconstruct deadlines from request ages.
    // Even an expanded group must finish on its original delivery tick.
    MapBatch batch;
    assert(map_worker_submit(worker, 1, requests, COUNT));
    assert(map_worker_receive(worker, true, &batch) && batch.count == SINGLES + 51);
    map_worker_dispose(&batch);
    assert(map_worker_stream(worker, 2, requests, COUNT));
    free(requests);
    assert(map_worker_receive(worker, true, &batch) && batch.count == SINGLES);
    map_worker_dispose(&batch);
    assert(map_worker_stream(worker, 3, NULL, 0));
    assert(map_worker_receive(worker, true, &batch) && batch.count == 51);
    assert(batch.chunks[0]->origin.x == -TILE && batch.chunks[1]->origin.x == -24 * TILE &&
           batch.chunks[50]->origin.x == -15 * TILE);
    map_worker_dispose(&batch);
    assert(map_worker_stream(worker, 4, NULL, 0));
    assert(map_worker_receive(worker, true, &batch) && !batch.count);
    map_worker_dispose(&batch);
    map_worker_close(worker);
}

// Interleave local idle acknowledgments with queued replies, including an
// empty reply already in flight at the start of the idle interval.
static void idle_intervals(void) {
    MapWorker *worker = map_worker_open(17, ON_DEMAND, NULL);
    assert(worker);
    // An unconfigured world generates empty tiles, even at the demo ruins.
    MapRequest request = {.origin = {-24 * TILE, 5 * TILE}, .age = LOAD_TICKS};
    MapBatch batch;
    assert(map_worker_receive(worker, true, &batch) && !batch.tick);
    assert(map_worker_submit(worker, 40, NULL, 0));
    assert(map_worker_submit(worker, 41, &request, 1));
    assert(map_worker_submit(worker, 42, NULL, 0));
    for (int tick = 40; tick <= 41; ++tick) {
        assert(map_worker_receive(worker, true, &batch));
        assert(batch.tick == (uint64_t)tick && batch.count == (size_t)(tick == 41));
        map_worker_dispose(&batch);
    }
    for (int tick = 43; tick <= 300; ++tick)
        assert(map_worker_submit(worker, tick, NULL, 0));
    assert(map_worker_submit(worker, 301, &request, 1));
    for (int tick = 42; tick <= 301; ++tick) {
        assert(map_worker_receive(worker, true, &batch));
        assert(batch.tick == (uint64_t)tick && batch.count == (size_t)(tick == 301));
        map_worker_dispose(&batch);
    }
    assert(map_worker_submit(worker, 302, NULL, 0));
    assert(map_worker_receive(worker, false, &batch) && batch.tick == 302 && !batch.count);
    assert(map_worker_receive(worker, true, &batch) && !batch.tick);
    map_worker_close(worker);
}

// The response owns independent masks even for repeated requests. Exercise
// more than 32 generated props, empty neighbors, and disposal with work queued.
static void prop_batches(void) {
    MapStart start = {.source = map_source(demo_textures())};
    sim_mark(&start.loaded, sim_tile(206, SURFACE_Y + 339));
    MapWorker *worker = map_worker_open(17, ON_DEMAND, &start);
    assert(worker);
    assert(start.initial.count == 1);
    MapProps *boat = start.initial.chunks[0]->props;
    assert(boat && boat->count == 1 && boat->items[0].bounds.x < 0);
    map_worker_dispose(&start.initial);
    MapRequest requests[4] = {
        {.origin = {1920, 512}, .age = LOAD_TICKS},
        {.origin = {1920, 448}, .age = LOAD_TICKS},
        {.origin = {1920, 512}, .age = LOAD_TICKS},
        {.origin = {1920, 512}, .age = LOAD_TICKS},
    };
    for (int i = 1; i <= 3; ++i)
        assert(map_worker_submit(worker, i, requests, 4));
    MapBatch batch;
    assert(map_worker_receive(worker, true, &batch) && batch.count == 4);
    assert(!batch.chunks[1]->props);
    for (int i = 0; i < 4; ++i) {
        if (i == 1)
            continue;
        const MapProps *props = batch.chunks[i]->props;
        assert(props && props->count == 15);
        size_t next = 0;
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 5 - row; ++col) {
                const MapProp *prop = &props->items[next++];
                PropRect b = prop->bounds;
                assert(prop->piece && b.width == 8 && b.height == 10);
                assert(b.x == 8 + row * 5 + col * 10 && b.y == 44 - row * 10);
            }
    }
    assert(batch.chunks[0]->props->items[0].piece != batch.chunks[2]->props->items[0].piece);
    map_worker_close(worker);
    map_worker_dispose(&batch);
}

static void aged_requests(void) {
    MapWorker *worker = map_worker_open(17, SLOW_CHUNKS, NULL);
    assert(worker);
    enum { FIRST = 40 };
    // Requests with the same key have the same delay even at different origins.
    // The older request is due one tick earlier, and the overdue one is ready now.
    const MapRequest requests[] = {
        {.origin = {0, -TILE}, .key = 9, .age = 0},
        {.origin = {TILE, -TILE}, .key = 9, .age = 1},
        {.origin = {2 * TILE, -TILE}, .key = 9, .age = SLOW_MAX + 1},
    };
    assert(!map_worker_submit(worker, 0, NULL, 0));
    assert(map_worker_submit(worker, FIRST, requests, sizeof requests / sizeof requests[0]));
    assert(!map_worker_submit(worker, FIRST, NULL, 0));
    assert(!map_worker_submit(worker, FIRST + 2, NULL, 0));

    MapBatch batch;
    assert(map_worker_receive(worker, true, &batch) && batch.tick == FIRST && batch.count == 1);
    assert(batch.chunks[0]->origin.x == 2 * TILE && batch.chunks[0]->origin.y == -TILE);
    map_worker_dispose(&batch);

    unsigned older = 0, younger = 0;
    for (unsigned age = 1; age <= SLOW_MAX; ++age) {
        assert(map_worker_submit(worker, FIRST + age, NULL, 0));
        assert(map_worker_receive(worker, true, &batch) && batch.tick == FIRST + age);
        if (batch.count) {
            assert(batch.count == 1 && batch.chunks[0]->origin.y == -TILE);
            if (!older) {
                assert(batch.chunks[0]->origin.x == TILE);
                older = age;
            } else {
                assert(!younger && batch.chunks[0]->origin.x == 0);
                younger = age;
            }
        }
        map_worker_dispose(&batch);
    }
    assert(older >= SLOW_MIN - 1 && younger == older + 1);
    assert(map_worker_receive(worker, false, &batch) && !batch.tick && !batch.count);
    map_worker_close(worker);
}

int main(void) {
    oversized_batch();
    deferred_group();
    prop_batches();
    idle_intervals();
    aged_requests();
    MapStart start = {.source = map_source(demo_textures())};
    MapWorker *worker = map_worker_open(17, ON_DEMAND, &start);
    assert(worker);
    MapBatch batch;
    assert(map_worker_receive(worker, false, &batch) && !batch.tick);
    MapRequest invalid = {.origin = {-1, 0}};
    assert(!map_worker_submit(worker, 1, &invalid, 1));
    assert(!map_worker_submit(worker, 1, &invalid, SIZE_MAX));
    assert(!map_worker_submit(worker, 1, NULL, 1));
    large_batch(worker);

    // Stop draining completions for several ring turns, then consume every
    // result without another submission. Either producer can have a backlog.
    enum { COUNT = 1025 };
    burst(worker, 2, COUNT);
    for (int i = 0; i < COUNT; ++i) {
        assert(map_worker_receive(worker, true, &batch));
        assert(batch.tick == (uint64_t)i + 2 && batch.count == 1);
        assert(batch.chunks[0]->origin.x == i * TILE);
        map_worker_dispose(&batch);
    }
    assert(map_worker_receive(worker, false, &batch) && !batch.tick);
    burst(worker, COUNT + 2, COUNT);
    map_worker_close(worker);

    // Closing with work in flight must leave a fresh worker independent.
    worker = map_worker_open(17, SLOW_CHUNKS, NULL);
    assert(worker);
    MapRequest request = {.origin = {-TILE, 640}, .age = LOAD_TICKS};
    assert(map_worker_submit(worker, 1, &request, 1));
    assert(map_worker_receive(worker, true, &batch));
    assert(batch.tick == 1 && !batch.count);
    map_worker_dispose(&batch);
    map_worker_close(worker);
    return 0;
}
