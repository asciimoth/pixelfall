#include "../tests/demo.h"
#include "session.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zstd.h>

enum { STEPS = 600 };

static int compare(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

// Impact bursts exercise displacement and retries that a steady pour misses.
static bool pool(Session *s, uint8_t liquid, int width, int depth, int rows) {
    enum { LEFT = 200, SURFACE = 300, SIZE = 16, TICKS = 180 };
    demo_room(s, ROOM_SEED, false, RESIDENT, true);
    World *w = &s->world;
    memset(w->cells, AIR, CELLS);
    for (int y = 1; y <= SURFACE + depth; ++y)
        for (int x = LEFT - 1; x <= LEFT + width; ++x) {
            bool wall = x == LEFT - 1 || x == LEFT + width || y == SURFACE + depth;
            w->cells[sim_tile(x, y)][sim_index(x, y)] = wall ? ROCK : y >= SURFACE ? liquid : AIR;
        }
    if (!demo_restore(w, ROOM_SEED, 0) || !rigid_open(w))
        return false;
    int boxes = 0;
    for (int row = 0; row < rows; ++row) {
        int y = SURFACE - 35 - row * (SIZE + 6);
        for (int x = LEFT + 2; x + SIZE < LEFT + width; x += SIZE + 4) {
            if (!rigid_add(w, x, y, SIZE, SIZE, 15 + row, (boxes % 7 - 3) * 0.4f))
                return false;
            ++boxes;
        }
    }
    session_start(s);
    double times[TICKS];
    int slow = 0;
    for (int i = 0; i < TICKS; ++i) {
        clock_t start = clock();
        if (!session_seal(s))
            return false;
        times[i] = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
        slow += times[i] > 1000.0 / HZ;
    }
    qsort(times, TICKS, sizeof *times, compare);
    printf("%d boxes in %s CPU ms p95 %.3f max %.3f over budget %d/%d digest %016" PRIx64 "\n",
           boxes, liquid == WATER ? "water" : "oil", times[TICKS * 95 / 100 - 1], times[TICKS - 1],
           slow, TICKS, w->digest);
    return true;
}

static size_t compressed(const uint8_t *cells) {
    size_t capacity = ZSTD_compressBound(CELLS);
    uint8_t *out = malloc(capacity), *check = malloc(CELLS);
    if (!out || !check)
        exit(EXIT_FAILURE);
    size_t n = ZSTD_compress(out, capacity, cells, CELLS, 1);
    if (ZSTD_isError(n) || ZSTD_decompress(check, CELLS, out, n) != CELLS ||
        memcmp(cells, check, CELLS))
        exit(EXIT_FAILURE);
    free(out);
    free(check);
    return n;
}

int main(void) {
    World *worlds = calloc(2, sizeof *worlds);
    uint8_t *baseline = malloc(CELLS), *delta = malloc(CELLS);
    if (!worlds || !baseline || !delta)
        return EXIT_FAILURE;
    for (int i = 0; i < 2; ++i) {
        demo_world(&worlds[i], ROOM_SEED);
        for (int slot = 0; slot < PLAYERS; ++slot)
            demo_place(&worlds[i], slot);
    }
    memcpy(baseline, worlds->cells, CELLS);
    size_t state = 0;
    double times[2][STEPS];
    for (int t = 0; t < STEPS; ++t) {
        Frame frame = {.tick = t + 1};
        for (int i = 0; i < PLAYERS; ++i)
            frame.slots[i] =
                (Input){(t * 3 + i * 127) % ROOM_W,
                        SURFACE_Y + 40 + (i * 41 + t / 4) % 250,
                        (uint16_t[]){POUR_SAND, POUR_WATER, ERASE, BUILD_WOOD, IGNITE}[i],
                        6,
                        0,
                        0};
        uint8_t bytes[FRAME_BYTES + 1];
        bytes[0] = frame_encode(bytes + 1, FRAME_BYTES, &frame);
        if (!frame_decode(&frame, bytes + 1, bytes[0]))
            return EXIT_FAILURE;
        for (int j = 0; j < 2; ++j) {
            int i = (t + j) % 2;
            clock_t start = clock();
            if (!sim_step(&worlds[i], &frame, i == 1))
                return EXIT_FAILURE;
            times[i][t] = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
        }
        if (worlds[0].digest != worlds[1].digest ||
            memcmp(worlds[0].cells, worlds[1].cells, CELLS) ||
            memcmp(worlds[0].ages, worlds[1].ages, CELLS)) {
            fprintf(stderr, "Diverged at tick %d\n", t + 1);
            return EXIT_FAILURE;
        }
        if (t % 2) {
            const uint8_t *cells = (const uint8_t *)&worlds[0].cells;
            for (int i = 0; i < CELLS; ++i)
                delta[i] = cells[i] ^ baseline[i];
            size_t full = compressed(cells), diff = compressed(delta);
            state += full < diff ? full : diff;
            memcpy(baseline, cells, CELLS);
        }
    }
    for (int i = 0; i < 2; ++i) {
        qsort(times[i], STEPS, sizeof(double), compare);
        printf("%s CPU ms p50 %.3f p95 %.3f p99 %.3f\n", i ? "full" : "tile", times[i][299],
               times[i][569], times[i][593]);
    }
    double scale = 4.0 * 8 * HZ / STEPS / 1e6;
    printf("Four peers full-map state Mbit/s: %.3f\n", state * scale);
    free(delta);
    free(baseline);
    free(worlds);
    Session *s = malloc(sizeof *s);
    if (!s)
        return EXIT_FAILURE;
    bool ok = true;
    for (int i = 0; ok && i < 4; ++i) {
        uint8_t liquid = i < 2 ? WATER : OIL;
        ok = i % 2 ? pool(s, liquid, 640, 220, 6) : pool(s, liquid, 145, 400, 7);
        rigid_close(&s->world);
    }
    free(s);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
