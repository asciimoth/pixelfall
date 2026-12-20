#include "map_worker.h"
#include "texture.h"

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t (*cells)[TILE * TILE];
    ArtGrid *wall;
} RoomMap;

enum { MAP_CASTLE = 1, MAP_ISLAND = 2, MAP_FIR = 3, MAP_PROP = 4, MAP_DELAY = 5 };

enum {
    BARREL_CENTER = 1952,
    BARREL_SHELF = SURFACE_Y + 182,
    SHAFT_LEFT = 3148,
    SHAFT_WIDTH = 24,
    WEST_GROUND = SURFACE_Y + 256,
    SEA_LEVEL = SURFACE_Y + 328,
    SEA_DEPTH = 56,
    SAND_DEPTH = 16
};

static uint8_t at(const RoomMap *w, int x, int y) {
    return w->cells[sim_tile(x, y)][sim_index(x, y)];
}

static void box(RoomMap *w, int x, int y, int width, int height, uint8_t c) {
    for (int j = y; j < y + height; ++j)
        for (int i = x; i < x + width; ++i)
            w->cells[sim_tile(i, j)][sim_index(i, j)] = c;
}

// The roof, chimney and walls are solid wood regardless of the painted details.
static void house(RoomMap *w, int x, int y) {
    for (int row = 0; row < 19; ++row)
        box(w, x + 19 - row, y + row, 18 + 2 * row, 1, WOOD);
    box(w, x + 40, y + 1, 7, 11, WOOD);
    box(w, x, y + 19, HOUSE_W, 3, WOOD);
    box(w, x + 4, y + 22, HOUSE_W - 8, HOUSE_H - 22, WOOD);
    for (int j = 0; j < HOUSE_H; ++j)
        for (int i = 0; i < HOUSE_W; ++i)
            if (at(w, x + i, y + j) == WOOD)
                art_edit(w->wall, sim_tile(x + i, y + j))[sim_index(x + i, y + j)] =
                    texture_ref(TEXTURE_HOUSE, j * HOUSE_W + i);
}

static void start_room(RoomMap *w, int top) {
    // A suspended sluice, two catch basins, and an open hopper.
    box(w, 0, top + 315, 134, 54, ROCK);
    box(w, 510, top + 315, 130, 54, ROCK);
    box(w, 32, top + 129, 157, 9, ROCK);
    box(w, 32, top + 76, 8, 53, ROCK);
    for (int x = 41; x < 185; ++x) {
        int h = 59 - abs(x - 108) * 4 / 5;
        if (h > 0)
            box(w, x, top + 129 - h, 1, h, GRAIN);
    }
    box(w, 156, top + 226, 100, 8, ROCK);
    box(w, 385, top + 226, 100, 8, ROCK);
    box(w, 251, top + 46, 9, 86, ROCK);
    box(w, 380, top + 46, 9, 86, ROCK);
    box(w, 260, top + 67, 120, 56, WATER);
    box(w, 260, top + 123, 120, 9, WOOD);
    box(w, 457, top + 112, 151, 9, ROCK);
    box(w, 457, top + 71, 8, 41, ROCK);
    box(w, 600, top + 71, 8, 41, ROCK);
    box(w, 465, top + 84, 135, 28, WATER);
    box(w, 134, top + 347, 376, 22, WATER);
    box(w, 279, top + 313, 82, 56, ROCK);
    box(w, 291, top + 310, 58, 3, EMBER);
    box(w, 492, top + 260, 8, 55, ROCK);
    box(w, 500, top + 306, 72, 9, ROCK);
    house(w, 578, top + 315 - HOUSE_H);
    for (int x = 0; x < 119; ++x)
        box(w, x, top + 315 - (119 - x) / 2, 1, (119 - x) / 2, GRAIN);
    // Start with grains spilling over the lip.
    box(w, 172, top + 98, 30, 31, GRAIN);
}

// Jump between the starting tanks, then walk down the ledges to the lake.
// The first eastern ledge also bounds the beam's waterline clearance.
static void lake(RoomMap *w) {
    box(w, 405, SURFACE_Y + 46, 40, 6, ROCK);
    box(w, 640, SURFACE_Y + 315, 170, 54, ROCK);
    // Leave a few walking ticks between uphill jumps. A jump climbs one
    // ledge in about 41 horizontal cells, a drop crosses the 12-cell gap.
    for (int i = 0; i < 7; ++i) {
        int x = 640 + 48 * i, y = 65 + 21 * i;
        box(w, x, SURFACE_Y + y, 36, 6, ROCK);
        box(w, x + 6, SURFACE_Y + y + 6, 24, 4, ROCK);
    }

    // Stone viaduct with three open spans and a flammable central deck.
    box(w, 810, SURFACE_Y + 211, 42, 158, ROCK);
    box(w, 1236, SURFACE_Y + 211, 64, 158, ROCK);
    for (int i = 0; i < 3; ++i) {
        int x = 852 + 128 * i;
        box(w, x, SURFACE_Y + 211, 128, 8, i == 1 ? WOOD : ROCK);
        for (int j = 0; j < 50; ++j) {
            int h = j * j / 50;
            box(w, x + 49 - j, SURFACE_Y + 219, 1, h, ROCK);
            box(w, x + 78 + j, SURFACE_Y + 219, 1, h, ROCK);
        }
        if (i < 2) {
            box(w, x + 119, SURFACE_Y + 219, 18, 150, ROCK);
            box(w, x + 114, SURFACE_Y + 264, 28, 7, ROCK);
            box(w, x + 111, SURFACE_Y + 357, 34, 12, ROCK);
        }
    }
    for (int x = 852; x < 1236; ++x)
        for (int y = 304; y < 369; ++y)
            if (at(w, x, SURFACE_Y + y) == AIR)
                box(w, x, SURFACE_Y + y, 1, 1, WATER);

    // Cut the floor of the high reservoir to flood the bridge.
    box(w, 966, SURFACE_Y + 66, 8, 62, ROCK);
    box(w, 1114, SURFACE_Y + 66, 8, 62, ROCK);
    box(w, 974, SURFACE_Y + 82, 140, 38, WATER);
    box(w, 974, SURFACE_Y + 120, 140, 8, WOOD);
    house(w, 699, SURFACE_Y + 315 - HOUSE_H);
}

// Follow the steps down into the quarry. The hanging hopper can be opened
// from below, filling the space between the two piles.
static void quarry(RoomMap *w) {
    for (int i = 0; i < 5; ++i) {
        int y = 230 + i * 19;
        box(w, 1300 + i * 38, SURFACE_Y + y, 38, 369 - y, ROCK);
    }
    box(w, 1490, SURFACE_Y + 345, 300, 24, ROCK);
    box(w, 1790, SURFACE_Y + 306, 200, 63, ROCK);
    for (int x = 1490; x < 1790; ++x) {
        int h = 55 - abs(x - 1550) * 4 / 5;
        int right = 76 - abs(x - 1744) * 4 / 5;
        if (right > h)
            h = right;
        if (h > 0)
            box(w, x, SURFACE_Y + 345 - h, 1, h, GRAIN);
    }
    for (int i = 0; i < 84; ++i) {
        int x = 1534 + i;
        box(w, x, SURFACE_Y + 84 + i, 8, 1, ROCK);
        box(w, 1738 - i, SURFACE_Y + 84 + i, 8, 1, ROCK);
        if (i >= 32)
            box(w, x + 8, SURFACE_Y + 84 + i, 196 - 2 * i, 1, GRAIN);
    }
    for (int i = 0; i < 32; ++i)
        box(w, 1640 - 2 * i, SURFACE_Y + 84 + i, 4 * i, 1, GRAIN);
    box(w, 1618, SURFACE_Y + 168, 44, 7, WOOD);
    box(w, 1816, SURFACE_Y + 281, 24, 5, WOOD);
    box(w, 1896, SURFACE_Y + 281, 24, 5, WOOD);
    house(w, 1840, SURFACE_Y + 306 - HOUSE_H);
    box(w, BARREL_CENTER - 28, BARREL_SHELF, 56, 6, WOOD);
}

// A timber causeway across the marsh. The two sluices above it hold
// different liquids, so cutting the gates can mix them or ignite the deck.
static void marsh(RoomMap *w) {
    box(w, 1990, SURFACE_Y + 306, 500, 7, WOOD);
    box(w, 1990, SURFACE_Y + 332, 500, 37, WATER);
    for (int i = 0; i < 5; ++i) {
        int x = 2036 + 100 * i;
        box(w, x, SURFACE_Y + 313, 8, 56, WOOD);
        for (int j = 0; j < 22; ++j) {
            box(w, x - 22 + j, SURFACE_Y + 313 + j, 4, 1, WOOD);
            box(w, x + 26 - j, SURFACE_Y + 313 + j, 4, 1, WOOD);
        }
    }
    box(w, 2490, SURFACE_Y + 306, 70, 63, ROCK);
    for (int i = 0; i < 2; ++i) {
        int x = 2040 + 250 * i, y = 80 + 48 * i;
        box(w, x, SURFACE_Y + y, 8, 64, ROCK);
        box(w, x + 142, SURFACE_Y + y, 8, 64, ROCK);
        box(w, x + 8, SURFACE_Y + y + 16, 134, 40, i ? OIL : WATER);
        box(w, x + 8, SURFACE_Y + y + 56, 134, 8, WOOD);
        for (int j = 0; j < 5; ++j)
            box(w, x + 45 - j * 12, SURFACE_Y + y + 100 + j * 8, 60 + 24 * j, 8, ROCK);
    }
}

// The last reservoir sits inside a stepped stone roof. Its wooden plug
// opens directly onto the dunes beneath the center of the arch.
static void cistern(RoomMap *w) {
    box(w, 2560, SURFACE_Y + 328, ROOM_W - 2560, 41, ROCK);
    for (int x = 2560; x < ROOM_W; ++x) {
        int h = 68 - abs((x - 2560) % 200 - 100) * 4 / 5;
        if (h > 0)
            box(w, x, SURFACE_Y + 328 - h, 1, h, GRAIN);
    }
    for (int i = 0; i < 7; ++i) {
        int inset = i * 22;
        box(w, 2640 + inset, SURFACE_Y + 190 - i * 17, 480 - 2 * inset, 17, ROCK);
    }
    box(w, 2808, SURFACE_Y + 88, 144, 20, AIR);
    box(w, 2808, SURFACE_Y + 108, 144, 82, WATER);
    box(w, 2856, SURFACE_Y + 190, 48, 17, WOOD);
    for (int i = 0; i < 2; ++i) {
        int x = 2700 + i * 360;
        box(w, x - 11, SURFACE_Y + 207, 22, 26, ROCK);
        box(w, x - 20, SURFACE_Y + 233, 40, 6, ROCK);
        house(w, x - 28, SURFACE_Y + 130 - HOUSE_H);
        box(w, x - 32, SURFACE_Y + 130, 64, 6, WOOD);
    }
}

// Continue the footprints of the catch basins, lake and marsh through the
// old floor. Rock below the piers and hearth keeps each pool independent.
static void underground(RoomMap *w) {
    enum { FLOOR = SURFACE_Y + 369, BED = ROOM_H - 16 };
    for (int x = 0; x < ROOM_W; ++x) {
        uint8_t fill = at(w, x, FLOOR - 1) == WATER ? WATER : ROCK;
        box(w, x, FLOOR, 1, BED - FLOOR, fill);
    }
    box(w, 0, BED, ROOM_W, ROOM_H - BED, ROCK);
    // Open the shaft in the bare gap between the last two dunes.
    int mouth = SURFACE_Y + 328;
    box(w, SHAFT_LEFT, mouth, SHAFT_WIDTH, ROOM_H - mouth, AIR);
}

// A grassy landing above a tapering, jagged outcrop.
static void island(RoomMap *w, int center, int top, int radius, uint64_t seed) {
    uint64_t rock = seed_word(seed, 1), grass = seed_word(seed, 2);
    for (int i = 0; i <= 2 * radius; ++i) {
        int x = center - radius + i;
        int inset = radius - abs(i - radius);
        int depth = 6 + inset / 2 + (int)(seed_word(rock, i / 6) % 12);
        box(w, x, top, 1, depth, ROCK);
        int turf = 2 + (int)(seed_word(grass, i) % 4);
        for (int y = top; y < top + turf; ++y)
            art_edit(w->wall, sim_tile(x, y))[sim_index(x, y)] = y == top ? 'g' : 'V';
    }
}

static void place_island(RoomMap *w, uint64_t islands, int center, int top, int radius) {
    island(w, center, top, radius, seed_xy(islands, center, top));
}

static void build(RoomMap *w, bool station, uint64_t map_seed) {
    start_room(w, station ? 0 : SURFACE_Y);
    if (station) {
        box(w, 0, 369, STATION_W, 15, ROCK);
        box(w, STATION_W, 0, 1, STATION_H, ROCK);
        box(w, 0, STATION_H, STATION_W, 1, ROCK);
        return;
    }
    lake(w);
    quarry(w);
    marsh(w);
    cistern(w);
    underground(w);
    uint64_t islands = seed_word(map_seed, MAP_ISLAND);
    place_island(w, islands, 500, 160, 92);
    house(w, 490, 160 - HOUSE_H);
    place_island(w, islands, 2190, 94, 68);
}

// New chunks start with air and no wall art.
static void terrain(const RoomMap *map, MapChunk *chunk) {
    Origin origin = chunk->origin;
    if ((unsigned)origin.x < ROOM_W && (unsigned)origin.y < ROOM_H) {
        int t = sim_tile(origin.x, origin.y);
        memcpy(chunk->cells, map->cells[t], TILE * TILE);
        if (map->wall->slot[t])
            memcpy(chunk->wall, art_read(map->wall, t), sizeof chunk->wall);
        return;
    }
    for (int row = 0; row < TILE; ++row) {
        int y = origin.y + row;
        uint8_t material = AIR;
        if (origin.x < 0)
            material = y < WEST_GROUND ? AIR : ROCK;
        else if (origin.x >= ROOM_W)
            material = y < SEA_LEVEL                            ? AIR
                       : y < SEA_LEVEL + SEA_DEPTH              ? WATER
                       : y < SEA_LEVEL + SEA_DEPTH + SAND_DEPTH ? GRAIN
                                                                : ROCK;
        else if (y >= ROOM_H)
            material = ROCK;
        if (material == AIR)
            continue;
        uint8_t *line = chunk->cells + row * TILE;
        memset(line, material, TILE);
        if (y >= ROOM_H && origin.x == SHAFT_LEFT / TILE * TILE)
            memset(line + SHAFT_LEFT % TILE, AIR, SHAFT_WIDTH);
    }
}

enum {
    CASTLE_LEFT = -24,
    CASTLE_H = CASTLE_ROWS * TILE,
    CASTLE_TOP = WEST_GROUND / TILE - CASTLE_ROWS
};

uint64_t map_worker_castle_seed(uint64_t map_seed, Origin anchor) {
    return seed_xy(seed_word(map_seed, MAP_CASTLE), anchor.x, anchor.y);
}

typedef struct {
    MapChunk **chunks;
    uint64_t stone, moss, battlements, ivy, leaves;
} Castle;

// Draw in castle-local cells so masonry courses and openings cross tile seams.
static void masonry(Castle *castle, int left, int top, int width, int height, uint8_t cell) {
    for (int y = top; y < top + height; ++y)
        for (int x = left; x < left + width; ++x) {
            MapChunk *chunk = castle->chunks[y / TILE * CASTLE_COLS + x / TILE];
            int k = sim_index(x, y);
            chunk->cells[k] = cell;
            uint8_t ink = 0;
            if (cell == ROCK) {
                int u = x + (y / 7 % 2) * 7;
                unsigned shade = seed_xy(castle->stone, u / 14, y / 7) % 5;
                ink = y % 7 == 6 || u % 14 == 13 ? 'd' : y % 7 == 0 ? 'l' : shade ? 'm' : 'D';
                if (y - top < 2 && seed_xy(castle->moss, x / 6, top) % 3)
                    ink = y == top ? 'g' : 'V';
            }
            chunk->wall[k] = ink;
        }
}

// Cut a pointed arch, leaving a clear path through the gate at ground level.
static void arch(Castle *castle, int center, int top, int radius, int bottom) {
    for (int dx = -radius; dx <= radius; ++dx) {
        int y = top + abs(dx) / 2 + dx * dx / radius;
        masonry(castle, center + dx, y, 1, bottom - y, AIR);
    }
}

static void battlements(Castle *castle, int left, int top, int count) {
    masonry(castle, left, top, count * 18 - 6, 10, ROCK);
    for (int i = 0; i < count; ++i) {
        int height = seed_xy(castle->battlements, left, i) % 5 ? 12 : 4;
        masonry(castle, left + i * 18, top - height, 12, height, ROCK);
    }
}

static void tower(Castle *castle, int center, int top) {
    masonry(castle, center - 42, top, 85, CASTLE_H - top, ROCK);
    battlements(castle, center - 51, top, 6);
    for (int y = top + 18; y + 43 < CASTLE_H - 80; y += 56) {
        for (int i = -1; i <= 1; ++i)
            arch(castle, center + i * 24, y, 7, y + 32);
        masonry(castle, center - 46, y + 35, 93, 6, ROCK);
    }
    masonry(castle, center - 49, CASTLE_H - 22, 99, 22, ROCK);
    arch(castle, center, CASTLE_H - 82, 26, CASTLE_H);
}

// Clumps of ivy trail down the surviving stone faces.
static void ivy(Castle *castle, int left, int top, int width) {
    for (int x = left; x < left + width; ++x) {
        int length = 3 + seed_xy(castle->ivy, x / 4, top) % 32;
        for (int y = top; y < top + length; ++y) {
            MapChunk *chunk = castle->chunks[y / TILE * CASTLE_COLS + x / TILE];
            int k = sim_index(x, y);
            if (chunk->cells[k] != ROCK)
                break;
            unsigned leaf = seed_xy(castle->leaves, x / 2, y / 3) % 5;
            chunk->wall[k] = !leaf ? 'g' : leaf < 3 ? 'V' : 'v';
        }
    }
}

void map_worker_castle(MapChunk *chunks[CASTLE_TILES], uint64_t seed) {
    Castle data = {.chunks = chunks,
                   .stone = seed_word(seed, 1),
                   .moss = seed_word(seed, 2),
                   .battlements = seed_word(seed, 3),
                   .ivy = seed_word(seed, 4),
                   .leaves = seed_word(seed, 5)};
    Castle *castle = &data;
    uint64_t rubble = seed_word(seed, 6), crown = seed_word(seed, 7), breach = seed_word(seed, 8);
    // A breached curtain wall. Only the stubs of the timber walk remain.
    masonry(castle, 94, 202, 108, 118, ROCK);
    battlements(castle, 94, 192, 6);
    arch(castle, 162, 224, 26, CASTLE_H);
    masonry(castle, 202, 202, 27, 6, WOOD);
    masonry(castle, 260, 202, 52, 6, WOOD);
    for (int i = 0; i < 9; ++i) {
        int h = 6 + seed_word(rubble, i) % 18;
        masonry(castle, 202 + i * 8, CASTLE_H - h, 8, h, ROCK);
    }

    // Two high spans lead into the keep. The eastern tower has lost its crown.
    masonry(castle, 308, 158, 226, 162, ROCK);
    battlements(castle, 308, 148, 13);
    for (int i = 0; i < 2; ++i) {
        int x = 393 + i * 84;
        arch(castle, x, 183, 34, CASTLE_H);
        masonry(castle, x - 18, 158, 36, 5, WOOD);
    }
    tower(castle, 84, 76);
    tower(castle, 308, 30);
    tower(castle, 554, 98);
    for (int i = 0; i < 10; ++i)
        masonry(castle, 526 + i * 8, 82, 8, 14 + i * 7 + seed_word(crown, i) % 12, AIR);
    // A broken parapet and a jagged breach down to the upper gallery.
    for (int i = 0; i < 8; ++i)
        masonry(castle, 106 + i * 4, 60, 4, 25 + i * 6 + seed_word(breach, i) % 10, AIR);
    ivy(castle, 42, 86, 20);
    ivy(castle, 266, 40, 13);
    ivy(castle, 324, 195, 24);
    ivy(castle, 429, 148, 26);
    ivy(castle, 516, 151, 14);

    // Descending remnants of the outer stairs and a fallen gate lintel.
    for (int i = 0; i < 4; ++i)
        masonry(castle, 597 + i * 10, 264 + i * 14, 10, 56 - i * 14, ROCK);
    masonry(castle, 12, 308, 31, 12, ROCK);
    masonry(castle, 22, 301, 18, 7, ROCK);
}

static bool in_castle(Origin o) {
    int x = o.x / TILE, y = o.y / TILE;
    return x >= CASTLE_LEFT && x < CASTLE_LEFT + CASTLE_COLS && y >= CASTLE_TOP &&
           y < CASTLE_TOP + CASTLE_ROWS;
}

// Each anchor belongs to exactly one tile, even when its mask crosses seams.
static const Input props[] = {
    {1040, SURFACE_Y + 300, SPAWN_BOAT, 8, 0, 0},
    {1190, SURFACE_Y + 210, SPAWN_FIR, 7, 0, 0},
    {1828, SURFACE_Y + 275, SPAWN_BARREL, 8, 0, BACKGROUND_PROP},
    {2190, 93, SPAWN_FIR, 10, 0, 0},
    {2240, SURFACE_Y + 301, SPAWN_BOX, 10, 0, BACKGROUND_PROP},
    {2716, SURFACE_Y + 227, SPAWN_BARREL, 8, 0, 0},
    {206, SURFACE_Y + 339, SPAWN_BOAT, MAX_RADIUS, 0, 0},
};

static bool append_prop(MapProps **list, size_t *capacity, Origin o, Input in, uint64_t seed) {
    size_t count = *list ? (*list)->count : 0;
    if (count == *capacity) {
        size_t limit = (SIZE_MAX - sizeof(MapProps)) / sizeof(MapProp);
        if (count == limit)
            return false;
        size_t next = count ? (count > limit / 2 ? limit : count * 2) : 1;
        MapProps *grown = realloc(*list, sizeof(MapProps) + next * sizeof(MapProp));
        if (!grown)
            return false;
        grown->count = count;
        *list = grown;
        *capacity = next;
    }
    // Sample contents by world position so arrival order and solver IDs don't matter.
    uint64_t prop = seed_xy(seed_word(seed, MAP_PROP), in.x, in.y);
    in.x -= o.x;
    in.y -= o.y;
    PropShape shape = rigid_shape(in);
    struct Piece *piece = rigid_make_piece(shape, seed_word(prop, 0));
    if (!piece)
        return false;
    (*list)->items[count] = (MapProp){shape.bounds, piece};
    ++(*list)->count;
    return true;
}

static bool generate_props(MapProps **list, uint64_t seed, Origin o) {
    size_t capacity = 0;
    if (o.x < 0) {
        if (o.y != WEST_GROUND - TILE)
            return true;
        uint64_t roll = seed_xy(seed_word(seed, MAP_FIR), o.x, o.y);
        if (roll % 4)
            return true;
        int x = o.x + 14 + (int)((roll >> 8) % 36);
        Input fir = {x, WEST_GROUND - 1, SPAWN_FIR, 4 + (roll >> 16) % 7, 0, 0};
        return append_prop(list, &capacity, o, fir, seed);
    }
    if (o.x >= ROOM_W || (unsigned)o.y >= ROOM_H)
        return true;
    for (size_t i = 0; i < sizeof props / sizeof *props; ++i) {
        Input in = props[i];
        if (in.x / TILE == o.x / TILE && in.y / TILE == o.y / TILE &&
            !append_prop(list, &capacity, o, in, seed))
            return false;
    }

    // Five rows on the shelf between the quarry house and the marsh.
    enum { PITCH = 10, ROWS_HIGH = 5 };
    if (o.x / TILE == BARREL_CENTER / TILE && o.y / TILE == (BARREL_SHELF - 1) / TILE)
        for (int width = ROWS_HIGH; width > 0; --width) {
            int y = BARREL_SHELF - PITCH / 2 - (ROWS_HIGH - width) * PITCH;
            for (int i = 0; i < width; ++i) {
                int x = BARREL_CENTER - (width - 1) * PITCH / 2 + i * PITCH;
                Input barrel = {x, y, SPAWN_BARREL, 4, 0, 0};
                if (!append_prop(list, &capacity, o, barrel, seed))
                    return false;
            }
        }
    return true;
}

// Only the number of published pointers is bounded. A packet changes hands
// twice, carrying requests on the way out and their completion on the way back.
enum { SLOTS = 64 };
typedef struct Packet {
    struct Packet *next;
    MapBatch result;
    bool delayed; // Further ticks are needed to deliver pending requests.
    size_t count;
    MapRequest requests[];
} Packet;

typedef struct {
    atomic_size_t read, write;
    Packet *slots[SLOTS];
    Packet *first, *last; // Private to the producer, including when the ring is full.
} Queue;

typedef struct {
    Origin origin;
    unsigned remaining;
} Pending;

struct MapWorker {
    pthread_t thread;
    MapStart *start; // Borrowed only until the startup semaphore is posted.
    sem_t wake, ready;
    atomic_bool stop, failed;
    Queue submissions, completions;
    // Simulation thread only. Empty ticks between bursts can be acknowledged
    // locally once the worker has finished every request in the previous burst.
    uint64_t last_submission, last_request, next_result;
    uint64_t idle_begin, idle_end;
    bool delayed;
    uint64_t seed, delay_seed;
    LoadMode mode;
    Grid cells;
    ArtGrid wall;
    Pending *pending;
    size_t count, capacity;
};

static void enqueue(Queue *queue, Packet *packet) {
    if (queue->last)
        queue->last->next = packet;
    else
        queue->first = packet;
    queue->last = packet;
}

// Release publishes the complete payload. The reverse release lets the
// producer reuse a slot as soon as the consumer owns its pointer.
static void flush(Queue *queue, sem_t *signal) {
    size_t write = atomic_load_explicit(&queue->write, memory_order_relaxed);
    while (queue->first &&
           write - atomic_load_explicit(&queue->read, memory_order_acquire) < SLOTS) {
        Packet *packet = queue->first;
        queue->first = packet->next;
        if (!queue->first)
            queue->last = NULL;
        packet->next = NULL;
        queue->slots[write % SLOTS] = packet;
        atomic_store_explicit(&queue->write, ++write, memory_order_release);
        sem_post(signal);
    }
}

static Packet *take(Queue *queue) {
    size_t read = atomic_load_explicit(&queue->read, memory_order_relaxed);
    if (read == atomic_load_explicit(&queue->write, memory_order_acquire))
        return NULL;
    Packet *packet = queue->slots[read % SLOTS];
    atomic_store_explicit(&queue->read, read + 1, memory_order_release);
    return packet;
}

void map_worker_dispose(MapBatch *batch) {
    for (size_t i = 0; i < batch->count; ++i)
        map_free_chunk(batch->chunks[i]);
    free(batch->chunks);
    *batch = (MapBatch){0};
}

static void discard(Queue *queue) {
    Packet *packet;
    while ((packet = take(queue))) {
        map_worker_dispose(&packet->result);
        free(packet);
    }
    while (queue->first) {
        packet = queue->first;
        queue->first = packet->next;
        map_worker_dispose(&packet->result);
        free(packet);
    }
}

static bool schedule(MapWorker *worker, const Packet *packet) {
    if (packet->count > SIZE_MAX / sizeof(Pending) - worker->count)
        return false;
    size_t needed = worker->count + packet->count;
    if (needed > worker->capacity) {
        Pending *items = realloc(worker->pending, needed * sizeof *items);
        if (!items)
            return false;
        worker->pending = items;
        worker->capacity = needed;
    }
    for (size_t i = 0; i < packet->count; ++i) {
        MapRequest request = packet->requests[i];
        unsigned delay = LOAD_TICKS;
        if (worker->mode == SLOW_CHUNKS)
            delay =
                SLOW_MIN + seed_word(worker->delay_seed, request.key) % (SLOW_MAX - SLOW_MIN + 1);
        unsigned remaining = request.age < delay ? delay - request.age : 0;
        worker->pending[worker->count++] = (Pending){request.origin, remaining};
    }
    return true;
}

static bool generate(MapWorker *worker, MapBatch *batch) {
    size_t singles = 0;
    bool ruins = false;
    for (size_t i = 0; i < worker->count; ++i) {
        Pending item = worker->pending[i];
        if (!item.remaining) {
            if (in_castle(item.origin))
                ruins = true;
            else
                ++singles;
        }
    }
    size_t extra = ruins ? CASTLE_TILES : 0;
    if (singles > SIZE_MAX / sizeof *batch->chunks - extra)
        return false;
    size_t count = singles + extra;
    if (count) {
        batch->chunks = malloc(count * sizeof *batch->chunks);
        if (!batch->chunks)
            return false;
        while (batch->count < count) {
            if (atomic_load_explicit(&worker->stop, memory_order_relaxed))
                return false;
            MapChunk *chunk = calloc(1, sizeof *chunk);
            if (!chunk)
                return false;
            batch->chunks[batch->count++] = chunk;
        }
    }
    size_t kept = 0, next = 0;
    RoomMap source = {worker->cells, &worker->wall};
    for (size_t i = 0; i < worker->count; ++i) {
        Pending item = worker->pending[i];
        // The earliest member supersedes every overlapping request.
        if (ruins && in_castle(item.origin))
            continue;
        if (item.remaining) {
            --item.remaining;
            worker->pending[kept++] = item;
            continue;
        }
        MapChunk *chunk = batch->chunks[next++];
        chunk->origin = item.origin;
        terrain(&source, chunk);
        if (!generate_props(&chunk->props, worker->seed, item.origin))
            return false;
    }
    worker->count = kept;
    if (ruins) {
        MapChunk **chunks = batch->chunks + next;
        for (int i = 0; i < CASTLE_TILES; ++i)
            chunks[i]->origin = (Origin){(CASTLE_LEFT + i % CASTLE_COLS) * TILE,
                                         (CASTLE_TOP + i / CASTLE_COLS) * TILE};
        map_worker_castle(chunks, map_worker_castle_seed(worker->seed, chunks[0]->origin));
    }
    return true;
}

static bool wait_for(sem_t *signal) {
    while (sem_wait(signal))
        if (errno != EINTR)
            return false;
    return true;
}

static void *run(void *context) {
    MapWorker *worker = context;
    RoomMap source = {worker->cells, &worker->wall};
    art_reset(source.wall);
    build(&source, false, worker->seed);
    MapStart *start = worker->start;
    if (start) {
        for (int t = 0; t < TILES; ++t) {
            Origin o = {t % COLS * TILE, t / COLS * TILE};
            if (sim_marked(&start->loaded, t) &&
                !generate_props(&start->props[t], worker->seed, o)) {
                atomic_store(&worker->failed, true);
                break;
            }
        }
        worker->start = NULL;
    }
    sem_post(&worker->ready);
    // A wake means either a submission or newly available completion space.
    while (wait_for(&worker->wake)) {
        if (atomic_load(&worker->stop))
            return NULL;
        flush(&worker->completions, &worker->ready);
        Packet *packet = take(&worker->submissions);
        if (!packet)
            continue;
        if (!schedule(worker, packet) || !generate(worker, &packet->result)) {
            map_worker_dispose(&packet->result);
            free(packet);
            break;
        }
        packet->delayed = worker->count != 0;
        enqueue(&worker->completions, packet);
        flush(&worker->completions, &worker->ready);
    }
    atomic_store(&worker->failed, true);
    sem_post(&worker->ready);
    return NULL;
}

MapWorker *map_worker_open(uint64_t seed, LoadMode mode, MapStart *start) {
    if (mode != ON_DEMAND && mode != SLOW_CHUNKS)
        return NULL;
    MapWorker *worker = calloc(1, sizeof *worker);
    if (!worker)
        return NULL;
    worker->seed = seed;
    worker->delay_seed = seed_word(seed, MAP_DELAY);
    worker->start = start;
    if (start)
        memset(start->props, 0, sizeof start->props);
    worker->mode = mode;
    atomic_init(&worker->stop, false);
    atomic_init(&worker->failed, false);
    atomic_init(&worker->submissions.read, 0);
    atomic_init(&worker->submissions.write, 0);
    atomic_init(&worker->completions.read, 0);
    atomic_init(&worker->completions.write, 0);
    if (sem_init(&worker->wake, 0, 0))
        goto fail;
    if (sem_init(&worker->ready, 0, 0))
        goto destroy_wake;
    if (pthread_create(&worker->thread, NULL, run, worker))
        goto destroy_ready;
    if (!wait_for(&worker->ready) || atomic_load(&worker->failed)) {
        map_worker_close(worker);
        if (start)
            for (int t = 0; t < TILES; ++t)
                map_free_props(start->props[t]);
        return NULL;
    }
    return worker;

destroy_ready:
    sem_destroy(&worker->ready);
destroy_wake:
    sem_destroy(&worker->wake);
fail:
    free(worker);
    return NULL;
}

void map_worker_close(MapWorker *worker) {
    if (!worker)
        return;
    atomic_store(&worker->stop, true);
    sem_post(&worker->wake);
    pthread_join(worker->thread, NULL);
    discard(&worker->completions);
    discard(&worker->submissions);
    free(worker->pending);
    sem_destroy(&worker->ready);
    sem_destroy(&worker->wake);
    free(worker);
}

bool map_worker_submit(MapWorker *worker, uint64_t tick, const MapRequest *requests, size_t count) {
    if (!tick || (worker->last_submission && tick != worker->last_submission + 1) ||
        (count && !requests) || count > (SIZE_MAX - sizeof(Packet)) / sizeof *requests ||
        atomic_load(&worker->failed))
        return false;
    for (size_t i = 0; i < count; ++i)
        if (requests[i].origin.x % TILE || requests[i].origin.y % TILE)
            return false;
    if (!worker->last_submission)
        worker->next_result = tick;
    // There can be only one unconsumed idle interval. A new request must
    // finish (in FIFO order, after that interval) before another can begin.
    if (!count && worker->next_result > worker->last_request && !worker->delayed) {
        if (!worker->last_submission || worker->idle_end != worker->last_submission)
            worker->idle_begin = tick;
        worker->idle_end = tick;
        worker->last_submission = tick;
        return true;
    }
    Packet *packet = malloc(sizeof *packet + count * sizeof *requests);
    if (!packet)
        return false;
    *packet = (Packet){.count = count, .result.tick = tick};
    if (count) {
        memcpy(packet->requests, requests, count * sizeof *requests);
        worker->last_request = tick;
    }
    worker->last_submission = tick;
    enqueue(&worker->submissions, packet);
    flush(&worker->submissions, &worker->wake);
    return true;
}

bool map_worker_receive(MapWorker *worker, bool wait, MapBatch *batch) {
    *batch = (MapBatch){0};
    flush(&worker->submissions, &worker->wake);
    if (atomic_load(&worker->failed))
        return false;
    if (!worker->next_result || worker->next_result > worker->last_submission)
        return true;
    if (worker->next_result >= worker->idle_begin && worker->next_result <= worker->idle_end) {
        batch->tick = worker->next_result++;
        return true;
    }
    if (wait) {
        if (!wait_for(&worker->ready))
            return false;
    } else if (sem_trywait(&worker->ready)) {
        return errno == EAGAIN || errno == EINTR;
    }
    Packet *packet = take(&worker->completions);
    if (!packet)
        return false;
    *batch = packet->result;
    worker->delayed = packet->delayed;
    worker->next_result = batch->tick + 1;
    free(packet);
    sem_post(&worker->wake);
    return true;
}

void map_worker_fill(World *w, bool station) {
    if (w->activity.mode == RESIDENT) {
        RoomMap room = {w->cells, &w->wall};
        build(&room, station, w->seeds.map);
        return;
    }
    for (int t = 0; t < TILES; ++t) {
        if (w->activity.wait[t])
            continue;
        memcpy(w->cells[t], w->map->cells[t], TILE * TILE);
        art_copy(&w->wall, t, &w->map->wall, t);
    }
}
