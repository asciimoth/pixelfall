#define _POSIX_C_SOURCE 200809L
#include "game.h"
#include "map_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { RUNS = 101, COLUMNS = 13, ROW_COUNT = 14 };

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return 1000.0 * t.tv_sec + t.tv_nsec / 1e6;
}

static int compare(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

// Repeat the same cold strip. Include allocation and disposal but exclude
// setup, grid installation, simulation and rendering. The demos use pure generators.
static bool measure(MapLoader *loader, const char *label, int x, int y, int columns, int rows) {
    MapRequest requests[COLUMNS * ROW_COUNT];
    int count = 0;
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < columns; ++i)
            requests[count++] =
                (MapRequest){.origin = {x + i * TILE, y + j * TILE}, .age = LOAD_TICKS};
    double samples[RUNS];
    size_t chunks = 0;
    for (int run = 0; run < RUNS; ++run) {
        MapBatch batch;
        double start = now();
        if (!map_loader_step(loader, requests, count, &batch))
            return false;
        chunks = batch.count;
        map_loader_dispose(&batch);
        samples[run] = now() - start;
    }
    qsort(samples, RUNS, sizeof *samples, compare);
    printf("%-20s %3zu chunks   p50 %.3f   p95 %.3f   p99 %.3f   max %.3f ms\n", label, chunks,
           samples[50], samples[95], samples[99], samples[100]);
    return true;
}

static bool run(const char *path, bool depths) {
    Game game = {0};
    if (!game_load(path, GAME_HOST, &game))
        return false;
    bool ok = game_start_world(&game, game.seed);
    MapStart start = {.source = map_source(game.textures)};
    MapLoader *loader = ok ? map_loader_open(seed_systems(game.seed).map, ON_DEMAND, &start) : NULL;
    ok = loader && measure(loader, path, 0, 0, COLUMNS, ROW_COUNT);
    if (ok && depths)
        ok = measure(loader, "deep caves", -640, 1344, 1, ROW_COUNT) &&
             measure(loader, "dungeon and lift", 192, 896, 4, 3);
    else if (ok)
        ok = measure(loader, "ocean", 3840, 0, 1, ROW_COUNT) &&
             measure(loader, "castle", -1536, 320, 1, 1);
    map_loader_close(loader);
    game_close(&game);
    return ok;
}

int main(void) {
    return run("demos/default", false) && run("demos/depths", true) ? EXIT_SUCCESS : EXIT_FAILURE;
}
