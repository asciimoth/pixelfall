#include "map_loader.h"
#include "demo.h"
#include "frontier.h"

#include <assert.h>
#include <stdlib.h>

// One tick can request more than a whole grid, including two corners of one structure.
static void large_batch(MapLoader *loader) {
    enum { SINGLES = TILES + 17, COUNT = SINGLES + 2 };
    MapRequest *requests = calloc(COUNT, sizeof *requests);
    assert(requests);
    for (int i = 0; i < SINGLES; ++i)
        requests[i] = (MapRequest){.origin = {ROOM_W + i * TILE, 768}, .age = LOAD_TICKS};
    requests[SINGLES] = (MapRequest){.origin = {-24 * TILE, 5 * TILE}, .age = LOAD_TICKS};
    requests[SINGLES + 1] = (MapRequest){.origin = {-15 * TILE, 9 * TILE}, .age = LOAD_TICKS};
    MapBatch batch;
    assert(map_loader_step(loader, requests, COUNT, &batch));
    free(requests);
    assert(batch.count == SINGLES + 50);
    for (int i = 0; i < SINGLES; ++i) {
        const MapChunk *chunk = batch.chunks[i];
        assert(chunk->origin.x == ROOM_W + i * TILE && chunk->origin.y == 768);
        assert(chunk->cells[0] == GRAIN && chunk->cells[16 * TILE] == ROCK);
    }
    assert(batch.chunks[SINGLES]->origin.x == -24 * TILE);
    assert(batch.chunks[SINGLES + 49]->origin.x == -15 * TILE);
    map_loader_dispose(&batch);
}

// A batch larger than 128 MiB still arrives in full at its delivery tick.
static void oversized_batch(void) {
    MapLoader *loader = map_loader_open(17, ON_DEMAND, NULL);
    assert(loader);
    size_t count = (128 * 1024 * 1024) / sizeof(MapChunk) + 1;
    MapRequest *requests = calloc(count, sizeof *requests);
    assert(requests);
    for (size_t i = 0; i < count; ++i)
        requests[i] = (MapRequest){.origin = {(int)i * TILE, 0}, .age = LOAD_TICKS};
    MapBatch batch;
    assert(map_loader_step(loader, requests, count, &batch) && batch.count == count);
    free(requests);
    for (size_t i = 0; i < count; ++i)
        assert(batch.chunks[i]->origin.x == (int)i * TILE);
    map_loader_dispose(&batch);
    map_loader_close(loader);
}

// A group crossing both the starting area and the local grid is generated
// just once. All of its tiles must survive a later change to the generator.
typedef struct {
    MapSource source;
    unsigned runs;
    uint8_t material;
} Fixture;

static bool generate(const MapSource *source, uint64_t seed, bool station, MapChunk **chunks,
                     int group) {
    Fixture *fixture = (Fixture *)source;
    assert(seed == seed_systems(17).map && !station);
    if (group) {
        ++fixture->runs;
        for (int i = 0; i < source->groups[group - 1].columns; ++i)
            chunks[i]->cells[0] = fixture->material;
    } else {
        chunks[0]->cells[0] = fixture->material;
    }
    return true;
}

static void startup_group(void) {
    TextureCatalog *catalog = texture_create();
    Session *session = calloc(1, sizeof *session);
    assert(catalog && session);
    material_install(catalog, demo_materials());
    texture_set_layout(catalog, &(WorldLayout){.initial = {0, 0, TILE, TILE}});
    MapGroup group = {{-TILE, 0}, 3, 1};
    Fixture fixture = {.source = {.groups = &group, .count = 1, .generate = generate},
                       .material = ROCK};
    texture_set_map(catalog, &fixture.source);
    assert(session_init_assets(session, 17, true, ON_DEMAND, true, catalog));
    assert(fixture.runs == 1 && frontier_open(session));
    World *w = &session->world;
    assert(!w->activity.wait[1] && sim_at(w, TILE, 0) == ROCK);
    const uint8_t *cells = NULL;
    uint8_t uniform;
    assert(frontier_chunk(session, group.origin, &cells, &uniform) == CHUNK_READY);
    assert(cells && cells[0] == ROCK);
    assert(frontier_request_chunk(session, group.origin));
    assert(map_request_chunk(&w, 1, (Origin){2 * TILE, 0}));
    assert(session_seal(session));
    fixture.material = WOOD;
    assert(session_seal(session));
    assert(fixture.runs == 1 && sim_at(w, TILE, 0) == ROCK && sim_at(w, 2 * TILE, 0) == WOOD);
    session_close(session);
    free(session);
    texture_destroy(catalog);
}

// The response owns independent masks even for repeated requests. Exercise
// more than 32 generated props, empty neighbors, and disposal after loader shutdown.
static void prop_batches(void) {
    MapStart start = {.source = map_source(demo_textures())};
    sim_mark(&start.loaded, sim_tile(206, SURFACE_Y + 339));
    MapLoader *loader = map_loader_open(17, ON_DEMAND, &start);
    assert(loader);
    assert(start.initial.count == 1);
    MapProps *boat = start.initial.chunks[0]->props;
    assert(boat && boat->count == 1 && boat->items[0].bounds.x < 0);
    map_loader_dispose(&start.initial);
    MapRequest requests[4] = {
        {.origin = {1920, 512}, .age = LOAD_TICKS},
        {.origin = {1920, 448}, .age = LOAD_TICKS},
        {.origin = {1920, 512}, .age = LOAD_TICKS},
        {.origin = {1920, 512}, .age = LOAD_TICKS},
    };
    MapBatch batch;
    assert(map_loader_step(loader, requests, 4, &batch) && batch.count == 4);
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
    map_loader_close(loader);
    map_loader_dispose(&batch);
}

static void aged_requests(void) {
    MapLoader *loader = map_loader_open(17, SLOW_CHUNKS, NULL);
    assert(loader);
    // Requests with the same key have the same delay even at different origins.
    // The older request is due one tick earlier, and the overdue one is ready now.
    const MapRequest requests[] = {
        {.origin = {0, -TILE}, .key = 9, .age = 0},
        {.origin = {TILE, -TILE}, .key = 9, .age = 1},
        {.origin = {2 * TILE, -TILE}, .key = 9, .age = SLOW_MAX + 1},
    };
    MapBatch batch;
    assert(map_loader_step(loader, requests, sizeof requests / sizeof requests[0], &batch));
    assert(batch.count == 1);
    assert(batch.chunks[0]->origin.x == 2 * TILE && batch.chunks[0]->origin.y == -TILE);
    map_loader_dispose(&batch);

    unsigned older = 0, younger = 0;
    for (unsigned age = 1; age <= SLOW_MAX; ++age) {
        assert(map_loader_step(loader, NULL, 0, &batch));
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
        map_loader_dispose(&batch);
    }
    assert(older >= SLOW_MIN - 1 && younger == older + 1);
    assert(map_loader_step(loader, NULL, 0, &batch) && !batch.count);
    map_loader_close(loader);
}

int main(void) {
    oversized_batch();
    prop_batches();
    startup_group();
    aged_requests();
    MapStart start = {.source = map_source(demo_textures())};
    MapLoader *loader = map_loader_open(17, ON_DEMAND, &start);
    assert(loader);
    MapBatch batch;
    assert(map_loader_step(loader, NULL, 0, &batch) && !batch.count);
    MapRequest invalid = {.origin = {-1, 0}};
    assert(!map_loader_step(loader, &invalid, 1, &batch));
    assert(!map_loader_step(loader, &invalid, SIZE_MAX, &batch));
    assert(!map_loader_step(loader, NULL, 1, &batch));
    large_batch(loader);
    map_loader_close(loader);
    return 0;
}
