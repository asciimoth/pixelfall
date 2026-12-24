#define _XOPEN_SOURCE 700
#include "checkpoint.h"
#include "game_map.h"
#include "map_worker.h"
#include "session.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { DIRECTORY = 32 };

static void write_file(const char *path, const char *source) {
    FILE *out = fopen(path, "w");
    assert(out);
    int wrote = fputs(source, out);
    int closed = fclose(out);
    assert(wrote >= 0 && !closed);
}

static void start(Game *game, char directory[DIRECTORY], const char *source) {
    strcpy(directory, "build/generator-XXXXXX");
    char *dir = mkdtemp(directory);
    assert(dir);
    char host[64], entry[64];
    snprintf(host, sizeof host, "%s/init.lua", dir);
    snprintf(entry, sizeof entry, "%s/terrain.lua", dir);
    write_file(host, "game.name = 'Generator'\ngame.map_generator('terrain')\n");
    assert(game_load(directory, GAME_HOST, game));
    assert(game_start_world(game, ROOM_SEED));
    // The worker loads the module when it starts.
    if (source)
        write_file(entry, source);
}

static void finish(Game *game, const char *directory) {
    game_close(game);
    char path[64];
    snprintf(path, sizeof path, "%s/init.lua", directory);
    assert(!unlink(path));
    snprintf(path, sizeof path, "%s/terrain.lua", directory);
    assert(!unlink(path) || errno == ENOENT);
    assert(!rmdir(directory));
}

static uint64_t rules(const char *directory, const char *host, const char *script) {
    write_file(host, script);
    Game game = {0};
    assert(game_load(directory, GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    uint64_t hash = game_map_hash(&game);
    game_close(&game);
    return hash;
}

static void config_rules(void) {
    char directory[] = "build/config-XXXXXX", host[64];
    assert(mkdtemp(directory));
    snprintf(host, sizeof host, "%s/init.lua", directory);
    uint64_t first = rules(directory, host,
                           "game.name='test' local a={true, 'seed'} "
                           "game.map_generator('terrain', {config={a=a,b=a,x={y=3}}})");
    assert(first == rules(directory, host,
                          "game.name='test' local a={true, 'seed'} "
                          "game.map_generator('terrain', {config={x={y=3},b=a,a=a}})"));
    assert(first != rules(directory, host,
                          "game.name='test' local a={true, 'seed'} "
                          "game.map_generator('terrain', {config={a=a,b=a,x={y='3'}}})"));
    assert(first != rules(directory, host,
                          "game.name='test' local a={true, 'seed'} "
                          "game.map_generator('other', {config={a=a,b=a,x={y=3}}})"));
    assert(!unlink(host));
    assert(!rmdir(directory));
}

static void check_group(MapChunk **chunks, int x, int y) {
    static const int indices[] = {TILE * TILE - 1, (TILE - 1) * TILE, TILE - 1, 0};
    for (int i = 0; i < 4; ++i) {
        const MapChunk *chunk = chunks[i];
        assert(chunk->origin.x == x + i % 2 * TILE && chunk->origin.y == y + i / 2 * TILE);
        assert(chunk->cells[indices[i]] == WOOD && chunk->wall[indices[i]] == (Texel) "wJCV"[i]);
        if (i != 3)
            assert(!chunk->props);
    }
    const MapProps *props = chunks[3]->props;
    assert(props && props->count == 1);
    PropRect b = props->items[0].bounds;
    assert(b.x == -1 && b.y == 21 && b.width == 4 && b.height == 6);
}

static void grouped(void) {
    Game game = {0};
    assert(game_load("tests/generator/groups", GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    MapStart init = {.source = map_source(game.textures)};
    sim_mark(&init.loaded, sim_tile(960, 64));
    MapWorker *worker = map_worker_open(ROOM_SEED, ON_DEMAND, &init);
    assert(worker && init.initial.count == 4);
    check_group(init.initial.chunks, 896, 0);
    map_worker_dispose(&init.initial);

    // The first due request completes every pending member of a group.
    // Ordinary jobs come first and groups follow registration order.
    MapRequest requests[] = {
        {.origin = {-64, 0}, .age = LOAD_TICKS},
        {.origin = {960, 64}, .age = 0},
        {.origin = {896, 0}, .age = LOAD_TICKS},
        {.origin = {0, 0}, .age = LOAD_TICKS},
    };
    assert(map_worker_submit(worker, 1, requests, 4));
    MapBatch batch;
    assert(map_worker_receive(worker, true, &batch) && batch.count == 9);
    assert(batch.chunks[0]->origin.x == 0);
    check_group(batch.chunks + 1, 896, 0);
    check_group(batch.chunks + 5, -128, -64);
    map_worker_dispose(&batch);
    MapRequest large = {.origin = {1280, 0}, .age = LOAD_TICKS};
    assert(map_worker_submit(worker, 2, &large, 1));
    assert(map_worker_receive(worker, true, &batch) && batch.count == 1025);
    assert(batch.chunks[1024]->cells[(TILE - 1) * TILE] == ROCK);
    map_worker_dispose(&batch);
    for (int i = 0; i < LOAD_TICKS; ++i) {
        assert(map_worker_submit(worker, i + 3, NULL, 0));
        assert(map_worker_receive(worker, true, &batch) && !batch.count);
    }
    map_worker_close(worker);
    game_close(&game);
}

static void step(World *w) {
    bool ok = sim_step(w, &(Frame){.tick = w->tick + 1}, false);
    assert(ok);
}

static void request(World *w, int x) {
    TileSet forecast = {0};
    sim_mark(&forecast, sim_tile(x, 0));
    map_request(w, &(TileSet){0}, forecast);
}

static void pending(World *w, const Game *game) {
    request(w, 896);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(w);
    assert(w->pending_props[14] && !w->activity.wait[14] && w->activity.wait[15]);
    // A saved edit wins over the worker's pristine terrain on startup.
    sim_write(w, 2, 40, AIR);
    sim_commit(w, false);
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *restored = checkpoint_decode(data, size, ROOM_SEED, w->tick, true, game->textures);
    free(data);
    assert(restored && !sim_at(restored, 2, 40));
    request(w, 960);
    request(restored, 960);
    for (int i = 0; i < LOAD_TICKS; ++i) {
        step(w);
        step(restored);
        assert(w->digest == restored->digest);
    }
    assert(!restored->pending_props[14] && rigid_at(restored, 960, 16) == WOOD);
    assert(rigid_stats(restored).bodies == 3);
    assert(art_equal(&w->wall, &restored->wall));
    sim_close(restored);
    free(restored);
}

static void signed_chunks(const Game *game) {
    MapStart init = {.source = map_source(game->textures)};
    MapWorker *worker = map_worker_open(ROOM_SEED, ON_DEMAND, &init);
    assert(worker);
    // A custom map owns the old castle footprint and extreme signed coordinates.
    MapRequest requests[] = {
        {.origin = {-24 * TILE, 5 * TILE}, .age = LOAD_TICKS},
        {.origin = {INT32_MIN, INT32_MAX - TILE + 1}, .age = LOAD_TICKS},
    };
    bool ok = map_worker_submit(worker, 42, requests, 2);
    assert(ok);
    MapBatch batch;
    ok = map_worker_receive(worker, true, &batch);
    assert(ok && batch.count == 2);
    assert(batch.chunks[0]->props && batch.chunks[0]->props->count == 257);
    assert(batch.chunks[0]->wall[41 * TILE] == 'C');
    map_worker_close(worker);
    for (int i = 0; i < 2; ++i) {
        assert(batch.chunks[i]->origin.x == requests[i].origin.x);
        assert(batch.chunks[i]->wall[40 * TILE] == 'J');
    }
    map_worker_dispose(&batch);
}

// The private worker drops both earlier completed chunks and the partially
// built chunk if a callback fails during a later batch.
static void delayed_error(void) {
    Game game = {0};
    char directory[DIRECTORY];
    start(&game, directory,
          "return function() return function(c,x,y) "
          "c:image('im','gggg',2,2) c:prop{name='b',image='im'} c:spawn('b',2,2) "
          "if x < 0 then error('job failed') end end end");
    MapStart init = {.source = map_source(game.textures)};
    MapWorker *worker = map_worker_open(ROOM_SEED, ON_DEMAND, &init);
    assert(worker);
    MapRequest requests[] = {
        {.origin = {TILE, 0}, .age = LOAD_TICKS},
        {.origin = {-TILE, 0}, .age = LOAD_TICKS},
    };
    bool ok = map_worker_submit(worker, 1, requests, 2);
    assert(ok);
    MapBatch batch;
    ok = map_worker_receive(worker, true, &batch);
    assert(!ok && !batch.count && !batch.chunks);
    map_worker_close(worker);
    finish(&game, directory);
}

static void generated_ink(const World *w) {
    RigidOverlay *overlay = malloc(sizeof *overlay);
    Grid *grid = malloc(sizeof *grid);
    assert(grid && overlay);
    memcpy(*grid, w->cells, sizeof *grid);
    rigid_draw(w, *grid, overlay);
    const Texel *paint = art_read(&overlay->texel, 0);
    assert(paint[20 * TILE + 32] == 'C' && paint[20 * TILE + 8] == 'C');
    free(grid);
    free(overlay);
}

static void invalid(World *w, const char *script) {
    Game game = {0};
    char directory[DIRECTORY];
    start(&game, directory, script);
    bool ok = sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, game.textures);
    assert(!ok && !w->map);
    sim_close(w);
    finish(&game, directory);
}

int main(void) {
    World *w = calloc(1, sizeof *w);
    Game game = {0};
    assert(w);
    invalid(w, NULL);
    invalid(w, "syntax error");
    invalid(w, "return nil");
    invalid(w, "require('map.missing')");
    invalid(w, "return function() return false end");
    invalid(w, "return function() game.on_main_message = true; return function() end end");
    invalid(w, "return function() error('factory failed') end");
    config_rules();
    delayed_error();
    grouped();

    assert(game_load("tests/generator/assets", GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    assert(game_map_hash(&game));
    bool ok = sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, game.textures);
    assert(ok && w->pending_props[0] && w->pending_props[0]->count == 3);
    assert(sim_at(w, 0, 40) == WOOD && art_read(&w->wall, 0)[40 * TILE] == 'J');
    assert(!sim_at(w, 320, SURFACE_Y + 123));
    step(w);
    assert(!w->pending_props[0] && rigid_stats(w).bodies == 2);
    assert(rigid_at(w, 32, 20) == WOOD && rigid_at(w, 8, 20) == WOOD);
    generated_ink(w);
    assert(game_bind_window(&game, NULL, NULL));
    signed_chunks(&game);
    pending(w, &game);
    sim_close(w);
    free(w);
    game_close(&game);
}
