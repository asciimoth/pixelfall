#include "../tests/demo.h"
#include "session.h"

#include <box2d/box2d.h>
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

static void count_polygon(b2WorldTransform pose, const b2Vec2 *vertices, int count, float radius,
                          b2HexColor color, void *context) {
    (void)pose;
    (void)vertices;
    (void)count;
    (void)radius;
    (void)color;
    ++*(int *)context;
}

enum { RIDGES = 32, FLOOR = 384 };
typedef enum { DIAMONDS, DUNES, HILLS } Scene;

static bool diamonds(World *w) {
    enum { SIDE = 24 };
    uint8_t pixels[SIDE * SIDE];
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x)
            pixels[y * SIDE + x] = abs(2 * x + 1 - SIDE) + abs(2 * y + 1 - SIDE) <= SIDE ? 'w' : 0;
    Texture *mask = texture_image(SIDE, SIDE, pixels, sizeof pixels);
    if (!mask)
        return false;
    PropDef prop = {.mask = mask, .width = SIDE, .height = SIDE, .materials = w->mat};
    bool ok = true;
    for (int row = 0; row < 3; ++row)
        for (int i = 0; ok && i < RIDGES; ++i)
            ok = rigid_spawn_prop(w, &prop, (i + 1) * TILE + 24 + row * 7, 300 - 60 * row, 0);
    texture_release(mask);
    return ok;
}

// Edit a buried cell in each tile to force a refit without cutting through
// the surface. Each dune has a falling box to keep the sand in reach.
static bool slopes(World *w, Scene scene) {
    enum { TICKS = 120 };
    if (!demo_restore(w, ROOM_SEED, 0) || !rigid_open(w))
        return false;
    w->hash_state = false;
    for (int i = 1; i <= RIDGES; ++i) {
        for (int x = 0; x < TILE; ++x) {
            int dx = abs(x - TILE / 2);
            int top = dx;
            if (scene == DUNES)
                top += 16;
            if (scene == HILLS)
                top = 20 + (dx * dx + 40) / 80;
            for (int y = top; y < TILE; ++y) {
                bool sand = scene == DUNES && y < TILE - 8;
                sim_write(w, i * TILE + x, FLOOR + y, sand ? GRAIN : ROCK);
            }
        }
        if (scene == DUNES && !rigid_add(w, i * TILE + 15, FLOOR - 20, 8, 8, 0, 0))
            return false;
    }
    if ((scene == DIAMONDS && !diamonds(w)) || !sim_step(w, &(Frame){.tick = 1}, false))
        return false;
    int polygons = 0;
    b2DebugDraw draw = b2DefaultDebugDraw();
    draw.context = &polygons;
    draw.drawShapes = true;
    draw.DrawSolidPolygonFcn = count_polygon;
    draw.drawingBounds = (b2AABB){
        {1, 1},
        {(RIDGES + 2) * TILE / RIGID_CELLS_PER_METER, (FLOOR + TILE * 2) / RIGID_CELLS_PER_METER}};
    rigid_debug_draw(w, &draw);
    RigidProfile profile = {0};
    clock_t start = clock();
    for (int t = 0; t < TICKS; ++t) {
        for (int i = 0; i < RIDGES; ++i)
            sim_write(w, (i + 1) * TILE + TILE / 2, FLOOR + TILE - 4, t % 2 ? ROCK : AIR);
        if (!sim_step(w, &(Frame){.tick = w->tick + 1}, false))
            return false;
        rigid_accumulate(w, &profile);
    }
    double total = (clock() - start) * 1000.0 / CLOCKS_PER_SEC;
    const char *names[] = {"Slopes", "Dunes", "Hills"};
    printf("%s: %d polygons, %d ticks CPU %.2f ms, colliders %.2f ms, solver %.2f ms\n",
           names[scene], polygons, TICKS, total, profile.build_ms, profile.step_ms);
    return true;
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
    if (!worlds)
        return EXIT_FAILURE;
    for (Scene scene = DIAMONDS; scene <= HILLS; ++scene) {
        bool complete = slopes(worlds, scene);
        sim_close(worlds);
        if (!complete) {
            free(worlds);
            return EXIT_FAILURE;
        }
        memset(worlds, 0, sizeof *worlds);
    }
    uint8_t *baseline = malloc(CELLS), *delta = malloc(CELLS);
    if (!baseline || !delta) {
        free(baseline);
        free(delta);
        free(worlds);
        return EXIT_FAILURE;
    }
    for (int i = 0; i < 2; ++i) {
        demo_world(&worlds[i], ROOM_SEED);
        for (int slot = 0; slot < PLAYERS; ++slot)
            demo_place(&worlds[i], slot);
    }
    memcpy(baseline, worlds->cells, CELLS);
    size_t state = 0;
    unsigned searches = 0, peak_visits = 0;
    uint64_t visits = 0;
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
        unsigned checked = worlds[0].work.support_visits;
        searches += checked != 0;
        visits += checked;
        if (checked > peak_visits)
            peak_visits = checked;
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
    printf("Terrain support checks on %u/%d ticks, %" PRIu64 " cells visited, peak %u per tick\n",
           searches, STEPS, visits, peak_visits);
    double scale = 4.0 * 8 * HZ / STEPS / 1e6;
    printf("Four peers full-map state Mbit/s: %.3f\n", state * scale);
    free(delta);
    free(baseline);
    for (int i = 0; i < 2; ++i)
        sim_close(&worlds[i]);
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
