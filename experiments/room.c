#include "session.h"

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

static size_t compressed(const uint8_t *cells, size_t size) {
    uint8_t *out = malloc(ZSTD_compressBound(size)), *check = malloc(size);
    if (!out || !check)
        exit(EXIT_FAILURE);
    size_t n = ZSTD_compress(out, ZSTD_compressBound(size), cells, size, 1);
    if (ZSTD_isError(n) || ZSTD_decompress(check, size, out, n) != size ||
        memcmp(cells, check, size))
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
    for (int i = 0; i < 2; ++i)
        sim_init(&worlds[i], ROOM_SEED);
    memcpy(baseline, worlds->cells, CELLS);
    size_t state = 0, commands = 0;
    double times[2][STEPS];
    for (int t = 0; t < STEPS; ++t) {
        Frame frame = {.tick = t + 1};
        for (int i = 0; i < PLAYERS; ++i)
            frame.slots[i] =
                (Input){(t * 3 + i * 127) % ROOM_W,
                        SURFACE_Y + 40 + (i * 41 + t / 4) % 250,
                        (uint8_t[]){POUR_SAND, POUR_WATER, ERASE, BUILD_WOOD, IGNITE, 0}[i],
                        6,
                        0,
                        0};
        uint8_t bytes[FRAME_BYTES];
        size_t n = frame_encode(bytes, sizeof bytes, &frame);
        if (!frame_decode(&frame, bytes, n))
            return EXIT_FAILURE;
        commands += 1 + (n + 9) * (t < 2 ? t + 1 : 3);
        for (int j = 0; j < 2; ++j) {
            int i = (t + j) % 2;
            clock_t start = clock();
            if (!sim_step(&worlds[i], &frame, i == 1))
                return EXIT_FAILURE;
            times[i][t] = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
        }
        if (worlds[0].digest != worlds[1].digest ||
            memcmp(worlds[0].cells, worlds[1].cells, CELLS)) {
            fprintf(stderr, "Diverged at tick %d\n", t + 1);
            return EXIT_FAILURE;
        }
        if (t % 2) {
            const uint8_t *cells = (const uint8_t *)&worlds[0].cells;
            for (int i = 0; i < CELLS; ++i)
                delta[i] = cells[i] ^ baseline[i];
            size_t full = compressed(cells, CELLS), diff = compressed(delta, CELLS);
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
    printf("Four peers Mbit/s: state %.3f, commands %.3f\n", state * scale, commands * scale);
    free(delta);
    free(baseline);
    free(worlds);
}
