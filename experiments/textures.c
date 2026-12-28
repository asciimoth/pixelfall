#include "../tests/demo.h"
#include "session.h"
#include "game.h"

#include <inttypes.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zstd.h>

enum { STEPS = 240, COLUMNS = 32, ROWS_OF_PROPS = 10, PROPS = COLUMNS * ROWS_OF_PROPS };
typedef enum { IDLE_WALL, SHORT, DIAGONAL, BARRELS, STAMPS, LEAKS, CLEARED, CYCLES, BLASTS } Scene;

static int compare(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static Input barrel(int i, Operation op) {
    return (Input){10 + 20 * (i % COLUMNS), 20 + 36 * (i / COLUMNS), op, 8, 0, 0};
}

// Shelves keep every barrel within reach of the same deterministic edits.
static void setup(Session *s, Scene scene, const TextureCatalog *textures) {
    if (!session_init_room(s, ROOM_SEED, false, RESIDENT, true))
        exit(EXIT_FAILURE);
    World *w = &s->world;
    memset(w->cells, scene < BARRELS ? ROCK : AIR, CELLS);
    if (!demo_restore(w, ROOM_SEED, 0))
        exit(EXIT_FAILURE);
    w->textures = textures;
    if (scene >= BARRELS && scene <= CLEARED) {
        for (int y = 26; y < ROOM_H; y += 36)
            for (int x = 0; x < ROOM_W; ++x)
                sim_write(w, x, y, ROCK);
        for (int i = 0; i < PROPS; ++i)
            if (!rigid_spawn(w, barrel(i, SPAWN_BARREL(8))))
                exit(EXIT_FAILURE);
        if (scene == LEAKS || scene == CLEARED)
            for (int i = 0; i < PROPS; ++i) {
                Input in = barrel(i, ERASE);
                if (scene == LEAKS)
                    rigid_edit(w, in.x + 4, in.y, ERASE);
                else
                    rigid_cut(w, in.x, in.y, 10);
            }
    }
    session_start(s);
    for (int i = 0; i < 60; ++i)
        if (!session_seal(s))
            exit(EXIT_FAILURE);
    int expected = scene >= BARRELS && scene <= LEAKS ? PROPS : 0;
    if ((w->rigid ? rigid_stats(w).bodies : 0) != expected)
        exit(EXIT_FAILURE);
}

static void sample(Session *s, Scene scene, int tick) {
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = {.radius = DEFAULT_RADIUS};
        if (scene == SHORT) {
            int x = tick % 120;
            in = (Input){20 + 10 * (x < 60 ? x : 120 - x), 30 + i * 70, PAINT, 6, 0, 0};
        } else if (scene == DIAGONAL) {
            in = (Input){tick % 2 ? 639 : 0, tick % 2 ? 383 - i * 15 : i * 15, PAINT, 6, 0, 0};
        } else if (scene == STAMPS) {
            in = barrel((tick * PLAYERS + i) % PROPS, SPRAY);
            in.action = tick + 1;
        } else if (scene == CYCLES) {
            // Five new props per cycle. Stamp them in free fall, then cut them away.
            int size = 1 + tick / 3 % MAX_RADIUS;
            Operation ops[] = {SPAWN_BARREL(size), SPRAY, CUT};
            in = barrel(2 * i + 1, ops[tick % 3]);
            in.radius = size;
            in.action = tick + 1;
        }
        if (!session_input(s, i, in))
            exit(EXIT_FAILURE);
    }
}

static void run(Session *s, Session *peer, const TextureCatalog *textures, Scene scene,
                const char *name) {
    setup(s, scene, textures);
    double times[STEPS];
    for (int t = 0; t < STEPS; ++t) {
        sample(s, scene, t);
        clock_t start = clock();
        if (!session_seal(s))
            exit(EXIT_FAILURE);
        times[t] = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
        if (scene == CYCLES) {
            const size_t images[] = {0, PLAYERS, 0};
            Input spawn = session_view(s, UINT64_MAX)->frame.slots[0];
            spawn.op = SPAWN_BARREL(spawn.radius);
            PropRect bounds = rigid_prop_shape(spawn, prop_placement(textures, spawn.op)).bounds;
            if (rigid_texture_bytes(&s->world) != images[t % 3] * bounds.width * bounds.height)
                exit(EXIT_FAILURE);
        }
    }
    qsort(times, STEPS, sizeof *times, compare);
    size_t size;
    clock_t start = clock();
    uint8_t *data = session_checkpoint(s, &size);
    double save_ms = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
    if (!data || !session_init(peer, ROOM_SEED))
        exit(EXIT_FAILURE);
    peer->world.textures = textures;
    if (!session_join(peer, data, size))
        exit(EXIT_FAILURE);
    const Snapshot *host_view = session_view(s, UINT64_MAX);
    const Snapshot *peer_view = session_view(peer, UINT64_MAX);
    if (rigid_texture_bytes(&peer->world) != rigid_texture_bytes(&s->world) ||
        memcmp(host_view->cells, peer_view->cells, CELLS) ||
        !rigid_overlay_equal(&host_view->overlay, &peer_view->overlay) ||
        !art_equal(&s->world.wall, &peer->world.wall)) {
        fprintf(stderr, "Restored textures differ in %s at tick %" PRIu64 "\n", name,
                s->world.tick);
        exit(EXIT_FAILURE);
    }
    size_t bound = ZSTD_compressBound(size);
    void *compressed = malloc(bound);
    if (!compressed)
        exit(EXIT_FAILURE);
    size_t wire = ZSTD_compress(compressed, bound, data, size, 1);
    if (ZSTD_isError(wire))
        exit(EXIT_FAILURE);
    printf("%-12s tick ms p50 %.3f p95 %.3f prop art %zu bytes checkpoint %.3f ms %zu bytes zstd "
           "%zu digest %016" PRIx64 "\n",
           name, times[STEPS / 2], times[STEPS * 95 / 100], rigid_texture_bytes(&s->world), save_ms,
           size, wire, s->world.digest);
    free(compressed);
    free(data);
    rigid_close(&peer->world);
    rigid_close(&s->world);
}

// Time the 30 visible ticks with all five blasts sharing the catalog frames.
static void flashes(Session *s, const TextureCatalog *textures) {
    setup(s, BLASTS, textures);
    for (int x = 0; x < VIEW_W; ++x)
        sim_write(&s->world, x, 128, ROCK);
    for (int i = 0; i < PLAYERS; ++i)
        if (!rigid_spawn(&s->world, (Input){64 + 128 * i, 122, SPAWN_BOMB, 1, 1, 0}))
            exit(EXIT_FAILURE);
    for (int i = 1; i < prop_placement(textures, SPAWN_BOMB)->fuse; ++i)
        if (!session_seal(s))
            exit(EXIT_FAILURE);
    PieceInfo last_bomb;
    if (rigid_stats(&s->world).bodies != PLAYERS ||
        !rigid_piece(&s->world, PLAYERS - 1, &last_bomb))
        exit(EXIT_FAILURE);
    double times[FLASH_TICKS], total = 0;
    uint64_t hash = 0;
    for (int i = 0; i < FLASH_TICKS; ++i) {
        clock_t start = clock();
        if (!session_seal(s))
            exit(EXIT_FAILURE);
        times[i] = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
        total += times[i];
        const Snapshot *view = session_view(s, UINT64_MAX);
        if (!i)
            for (int j = 0; j < PLAYERS; ++j)
                if (!(session_texel(view, 64 + 128 * j, 122) & OVERLAY_INK))
                    exit(EXIT_FAILURE);
        for (int y = 0; y < VIEW_H; ++y)
            for (int x = 0; x < VIEW_W; ++x)
                hash = sim_mix(hash, session_texel(view, x, y));
    }
    // Blasts can cut the floor into new bodies. IDs are in ascending order,
    // so even the oldest survivor must be newer than all five bombs.
    PieceInfo first;
    if (rigid_piece(&s->world, 0, &first) && first.id <= last_bomb.id)
        exit(EXIT_FAILURE);
    qsort(times, FLASH_TICKS, sizeof *times, compare);
    printf("five flashes tick ms mean %.3f p95 %.3f art %016" PRIx64 "\n", total / FLASH_TICKS,
           times[FLASH_TICKS * 95 / 100], hash);
    session_close(s);
}

// Exercise both free-list reuse and payload ownership past the 16-bit range.
// Reuse the Lua input string so timing excludes procedural pixel generation.
static bool churn(Game *game) {
    enum { PAIRS = 100000 };
    const char code[] = "local count = ...\n"
                        "local pixels = rng.random_grid('42', 0, 0, 32, 32, 'gJ\\0\\0')\n"
                        "for i=1,count do\n"
                        "  local image = asset.image(pixels,32,32)\n"
                        "  local prop = asset.prop{image=image,mask=image}\n"
                        "  image:release() prop:release()\n"
                        "end";
    size_t before = texture_count(game->textures);
    lua_State *L = game->lua;
    if (luaL_loadstring(L, code))
        return false;
    lua_pushinteger(L, PAIRS);
    clock_t start = clock();
    if (lua_pcall(L, 1, 0, 0)) {
        fprintf(stderr, "Asset benchmark failed: %s\n", lua_tostring(L, -1));
        return false;
    }
    double elapsed = (clock() - start) * 1e6 / CLOCKS_PER_SEC;
    printf("%d anonymous 32x32 image and prop pairs, %.3f CPU us/pair, %zu shared images\n", PAIRS,
           elapsed / PAIRS, texture_count(game->textures));
    return texture_count(game->textures) == before;
}

int main(void) {
    Game game = {0};
    if (!game_load("demos/default", GAME_HOST, &game))
        return EXIT_FAILURE;
    if (!game_start_world(&game, ROOM_SEED)) {
        game_close(&game);
        return EXIT_FAILURE;
    }
    Session *s = malloc(sizeof *s), *peer = malloc(sizeof *peer);
    if (!s || !peer)
        return EXIT_FAILURE;
    printf("Session %zu bytes, %d players, %d ticks, %d props\n", sizeof *s, PLAYERS, STEPS, PROPS);
    run(s, peer, game.textures, IDLE_WALL, "plain wall");
    run(s, peer, game.textures, SHORT, "short brush");
    run(s, peer, game.textures, DIAGONAL, "diagonals");
    run(s, peer, game.textures, BARRELS, "barrels");
    run(s, peer, game.textures, STAMPS, "spray");
    run(s, peer, game.textures, LEAKS, "leaking");
    run(s, peer, game.textures, CLEARED, "after cuts");
    run(s, peer, game.textures, CYCLES, "spawn cycles");
    flashes(s, game.textures);
    bool ok = churn(&game);
    game_close(&game);
    free(peer);
    free(s);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
