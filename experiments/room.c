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
    session_init(s, ROOM_SEED);
    World *w = &s->world;
    memset(w->cells, AIR, CELLS);
    for (int y = 1; y <= SURFACE + depth; ++y)
        for (int x = LEFT - 1; x <= LEFT + width; ++x) {
            bool wall = x == LEFT - 1 || x == LEFT + width || y == SURFACE + depth;
            w->cells[sim_tile(x, y)][sim_index(x, y)] = wall ? ROCK : y >= SURFACE ? liquid : AIR;
        }
    if (!sim_restore(w, ROOM_SEED, 0) || !rigid_open(w))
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
    Record recent[3];
    uint8_t batch[BATCH_BYTES];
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
        Record *record = &recent[t % 3];
        record->tick = frame.tick;
        uint8_t *bytes = record->bytes;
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
            memcmp(worlds[0].cells, worlds[1].cells, CELLS)) {
            fprintf(stderr, "Diverged at tick %d\n", t + 1);
            return EXIT_FAILURE;
        }
        frame_put(bytes + 1 + bytes[0], worlds->digest, 8);
        const Record *records[3];
        int count = t < 2 ? t + 1 : 3;
        for (int i = 0; i < count; ++i)
            records[i] = &recent[(t + 1 - count + i) % 3];
        size_t packed = session_pack(batch, records, count);
        if (!packed)
            return EXIT_FAILURE;
        commands += 1 + packed;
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
