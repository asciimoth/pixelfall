#include "map.h"
#include "rigid.h"

#include <stdlib.h>
#include <string.h>

enum {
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
                w->wall[sim_tile(x + i, y + j)][sim_index(x + i, y + j)] = texture_house(i, j);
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
    box(w, 2808, SURFACE_Y + 88, 144, 102, AIR);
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
static void island(RoomMap *w, int center, int top, int radius) {
    for (int x = center - radius; x <= center + radius; ++x) {
        int inset = radius - abs(x - center);
        int depth = 6 + inset / 2 + (int)(texture_noise(x / 6, center) % 12);
        box(w, x, top, 1, depth, ROCK);
        int turf = 2 + (int)(texture_noise(x, center) % 4);
        for (int y = top; y < top + turf; ++y)
            w->wall[sim_tile(x, y)][sim_index(x, y)] = y == top ? 'g' : 'V';
    }
}

void map_build(RoomMap *w, bool station) {
    memset(w, 0, sizeof *w);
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
    island(w, 500, 160, 92);
    house(w, 490, 160 - HOUSE_H);
    island(w, 2190, 94, 68);
}

static void terrain(const RoomMap *map, Origin origin, uint8_t *cells, uint8_t *wall) {
    if ((unsigned)origin.x < ROOM_W && (unsigned)origin.y < ROOM_H) {
        int t = sim_tile(origin.x, origin.y);
        memcpy(cells, map->cells[t], TILE * TILE);
        memcpy(wall, map->wall[t], TILE * TILE);
        return;
    }
    memset(wall, 0, TILE * TILE);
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
        uint8_t *line = cells + row * TILE;
        memset(line, material, TILE);
        if (y >= ROOM_H && origin.x == SHAFT_LEFT / TILE * TILE)
            memset(line + SHAFT_LEFT % TILE, AIR, SHAFT_WIDTH);
    }
}

enum {
    CASTLE_LEFT = -24,
    CASTLE_COLS = 10,
    CASTLE_ROWS = 5,
    CASTLE_H = CASTLE_ROWS * TILE,
    CASTLE_TOP = WEST_GROUND / TILE - CASTLE_ROWS,
    CASTLE_TILES = CASTLE_COLS * CASTLE_ROWS
};
_Static_assert(CASTLE_TILES <= (int)MAP_BATCH_LIMIT, "castle must fit in one batch");

TileRect map_batch_bounds(Origin origin) {
    int x = origin.x / TILE, y = origin.y / TILE;
    if (x >= CASTLE_LEFT && x < CASTLE_LEFT + CASTLE_COLS && y >= CASTLE_TOP &&
        y < CASTLE_TOP + CASTLE_ROWS)
        return (TileRect){CASTLE_LEFT, CASTLE_TOP, CASTLE_LEFT + CASTLE_COLS,
                          CASTLE_TOP + CASTLE_ROWS};
    return (TileRect){x, y, x + 1, y + 1};
}

const MapChunk *map_chunk(MapBatch batch, Origin origin) {
    TileRect b = batch.bounds;
    int x = origin.x / TILE - b.left, y = origin.y / TILE - b.top;
    return &batch.chunks[y * (b.right - b.left) + x];
}

// Draw in castle-local cells so masonry courses and openings cross tile seams.
static void masonry(MapChunk *chunks, int left, int top, int width, int height, uint8_t cell) {
    for (int y = top; y < top + height; ++y)
        for (int x = left; x < left + width; ++x) {
            MapChunk *chunk = &chunks[y / TILE * CASTLE_COLS + x / TILE];
            int k = sim_index(x, y);
            chunk->cells[k] = cell;
            uint8_t ink = 0;
            if (cell == ROCK) {
                int u = x + (y / 7 % 2) * 7;
                unsigned shade = texture_noise(u / 14, y / 7) % 5;
                ink = y % 7 == 6 || u % 14 == 13 ? 'd' : y % 7 == 0 ? 'l' : shade ? 'm' : 'D';
                if (y - top < 2 && texture_noise(x / 6, top) % 3)
                    ink = y == top ? 'g' : 'V';
            }
            chunk->wall[k] = ink;
        }
}

// Cut a pointed arch, leaving a clear path through the gate at ground level.
static void arch(MapChunk *chunks, int center, int top, int radius, int bottom) {
    for (int dx = -radius; dx <= radius; ++dx) {
        int y = top + abs(dx) / 2 + dx * dx / radius;
        masonry(chunks, center + dx, y, 1, bottom - y, AIR);
    }
}

static void battlements(MapChunk *chunks, int left, int top, int count) {
    masonry(chunks, left, top, count * 18 - 6, 10, ROCK);
    for (int i = 0; i < count; ++i) {
        int height = texture_noise(left, i) % 5 ? 12 : 4;
        masonry(chunks, left + i * 18, top - height, 12, height, ROCK);
    }
}

static void tower(MapChunk *chunks, int center, int top) {
    masonry(chunks, center - 42, top, 85, CASTLE_H - top, ROCK);
    battlements(chunks, center - 51, top, 6);
    for (int y = top + 18; y + 43 < CASTLE_H - 80; y += 56) {
        for (int i = -1; i <= 1; ++i)
            arch(chunks, center + i * 24, y, 7, y + 32);
        masonry(chunks, center - 46, y + 35, 93, 6, ROCK);
    }
    masonry(chunks, center - 49, CASTLE_H - 22, 99, 22, ROCK);
    arch(chunks, center, CASTLE_H - 82, 26, CASTLE_H);
}

// Clumps of ivy trail down the surviving stone faces.
static void ivy(MapChunk *chunks, int left, int top, int width) {
    for (int x = left; x < left + width; ++x) {
        int length = 3 + texture_noise(x / 4, top) % 32;
        for (int y = top; y < top + length; ++y) {
            MapChunk *chunk = &chunks[y / TILE * CASTLE_COLS + x / TILE];
            int k = sim_index(x, y);
            if (chunk->cells[k] != ROCK)
                break;
            unsigned leaf = texture_noise(x / 2, y / 3) % 5;
            chunk->wall[k] = !leaf ? 'g' : leaf < 3 ? 'V' : 'v';
        }
    }
}

static void castle(MapChunk *chunks) {
    memset(chunks, 0, CASTLE_TILES * sizeof *chunks);

    // A breached curtain wall. Only the stubs of the timber walk remain.
    masonry(chunks, 94, 202, 108, 118, ROCK);
    battlements(chunks, 94, 192, 6);
    arch(chunks, 162, 224, 26, CASTLE_H);
    masonry(chunks, 202, 202, 27, 6, WOOD);
    masonry(chunks, 260, 202, 52, 6, WOOD);
    for (int i = 0; i < 9; ++i) {
        int h = 6 + texture_noise(i, 2) % 18;
        masonry(chunks, 202 + i * 8, CASTLE_H - h, 8, h, ROCK);
    }

    // Two high spans lead into the keep. The eastern tower has lost its crown.
    masonry(chunks, 308, 158, 226, 162, ROCK);
    battlements(chunks, 308, 148, 13);
    for (int i = 0; i < 2; ++i) {
        int x = 393 + i * 84;
        arch(chunks, x, 183, 34, CASTLE_H);
        masonry(chunks, x - 18, 158, 36, 5, WOOD);
    }
    tower(chunks, 84, 76);
    tower(chunks, 308, 30);
    tower(chunks, 554, 98);
    for (int i = 0; i < 10; ++i)
        masonry(chunks, 526 + i * 8, 82, 8, 14 + i * 7 + texture_noise(i, 7) % 12, AIR);
    // A broken parapet and a jagged breach down to the upper gallery.
    for (int i = 0; i < 8; ++i)
        masonry(chunks, 106 + i * 4, 60, 4, 25 + i * 6 + texture_noise(i, 12) % 10, AIR);
    ivy(chunks, 42, 86, 20);
    ivy(chunks, 266, 40, 13);
    ivy(chunks, 324, 195, 24);
    ivy(chunks, 429, 148, 26);
    ivy(chunks, 516, 151, 14);

    // Descending remnants of the outer stairs and a fallen gate lintel.
    for (int i = 0; i < 4; ++i)
        masonry(chunks, 597 + i * 10, 264 + i * 14, 10, 56 - i * 14, ROCK);
    masonry(chunks, 12, 308, 31, 12, ROCK);
    masonry(chunks, 22, 301, 18, 7, ROCK);
}

MapBatch map_generate(RoomMap *map, Origin origin) {
    TileRect b = map_batch_bounds(origin);
    if (map_spans_tiles(b)) {
        if (map->cached.left != b.left || map->cached.top != b.top ||
            map->cached.right != b.right || map->cached.bottom != b.bottom) {
            castle(map->batch);
            map->cached = b;
        }
        return (MapBatch){b, map->batch};
    }
    terrain(map, origin, map->single.cells, map->single.wall);
    return (MapBatch){b, &map->single};
}

int map_local_tile(const World *w, int col, int row) {
    int x = col - w->origin.x / TILE, y = row - w->origin.y / TILE;
    if ((unsigned)x >= COLS || (unsigned)y >= ROWS)
        return -1;
    int t = y * COLS + x;
    return sim_marked(&w->excluded, t) ? -1 : t;
}

static Origin tile_origin(const World *w, int t) {
    return (Origin){w->origin.x + t % COLS * TILE, w->origin.y + t / COLS * TILE};
}

// Prop positions use the same anchors and sizes as the placement tools.
// Several props span tile seams. Try each placement when one grid
// first owns all the installed tiles under it, even if they are asleep.
static const Input props[] = {
    {1040, SURFACE_Y + 300, SPAWN_BOAT, 8, 0, 0},
    {1190, SURFACE_Y + 210, SPAWN_FIR, 7, 0, 0},
    {1828, SURFACE_Y + 275, SPAWN_BARREL, 8, 0, BACKGROUND_PROP},
    {2190, 93, SPAWN_FIR, 10, 0, 0},
    {2240, SURFACE_Y + 301, SPAWN_BOX, 10, 0, BACKGROUND_PROP},
    {2716, SURFACE_Y + 227, SPAWN_BARREL, 8, 0, 0},
    {206, SURFACE_Y + 339, SPAWN_BOAT, MAX_RADIUS, 0, 0},
};
_Static_assert(sizeof props / sizeof *props <= 32, "placement flags must fit in resolved_props");

static bool occupied(const World *w, PropShape shape) {
    PropRect b = shape.bounds;
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &w->players[i];
        if (p->spawned && p->x < (b.x + b.width) * SUBCELL && p->y < (b.y + b.height) * SUBCELL &&
            p->x + PLAYER_W * SUBCELL > b.x * SUBCELL && p->y + PLAYER_H * SUBCELL > b.y * SUBCELL)
            return true;
    }
    if (w->rigid)
        for (int y = 0; y < b.height; ++y)
            for (int x = 0; x < b.width; ++x)
                if (rigid_filled(shape, x, y) && rigid_at(w, b.x + x, b.y + y))
                    return true;
    return false;
}

static bool arrived(const World *w, const TileSet *ready, PropRect b) {
    if (b.x < 0 || b.y < 0 || b.x > ROOM_W - b.width || b.y > ROOM_H - b.height)
        return false;
    // Separate grids can load both halves of a prop before a reunion.
    // Bounded checkpoints instead infer placement from the last tile arrival.
    bool changed = w->endless;
    TileRect r = sim_rect(b.x, b.y, b.x + b.width - 1, b.y + b.height - 1);
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            int t = y * COLS + x;
            if (w->activity.wait[t])
                return false;
            changed |= sim_marked(ready, t);
        }
    return changed;
}

// Import through the regular write path to update row counts, collider seams,
// and material hashes. Live edits and both layers of a prop take precedence
// over pristine terrain, including when a load finishes after a teleport.
static void install(World *w, int t, const MapChunk *chunk) {
    if (w->rigid)
        rigid_load_tile(w, t);
    int left = t % COLS * TILE, top = t / COLS * TILE;
    for (int k = 0; k < TILE * TILE; ++k) {
        uint8_t cell = chunk->cells[k];
        if (!cell || w->cells[t][k])
            continue;
        int x = left + k % TILE, y = top + k / TILE;
        if (sim_marked(&w->prop_tiles, t) && rigid_at(w, x, y))
            continue;
        sim_write(w, x, y, cell);
        w->wall[t][k] = chunk->wall[k];
        ++w->transfers.added;
    }
    // Even an empty tile replaces a visible, solid placeholder.
    sim_mark(&w->redraw, t);
}

static bool obstructed(uint8_t cell) {
    return sim_is_solid(cell) || cell == GRAIN;
}

// Installation is the first writer of the tick. The write mask distinguishes
// newly imported terrain from live pixels, even when both are the same material.
static bool imported(const World *w, int x, int y) {
    WorkSet row = w->work.written[y * COLS + x / TILE];
    return ((row >> (x % TILE)) & 1) && obstructed(w->cells[sim_tile(x, y)][sim_index(x, y)]);
}

static bool fits(const World *w, int left, int top, bool allow_imported) {
    if (left < 0 || top < 0 || left > ROOM_W - PLAYER_W || top > ROOM_H - PLAYER_H)
        return false;
    for (int y = top; y < top + PLAYER_H; ++y)
        for (int x = left; x < left + PLAYER_W; ++x)
            if (obstructed(sim_at(w, x, y)) && !(allow_imported && imported(w, x, y)))
                return false;
    return true;
}

// Try whole-cell poses by Manhattan distance, breaking ties by row then column.
static bool relocate(const World *w, Player *p, bool allow_imported) {
    int left = p->x / SUBCELL, top = p->y / SUBCELL;
    for (int d = 0; d <= TILE; ++d)
        for (int dy = -d; dy <= d; ++dy) {
            int dx = d - abs(dy);
            int x = left - dx;
            if (!fits(w, x, top + dy, allow_imported)) {
                x = left + dx;
                if (!dx || !fits(w, x, top + dy, allow_imported))
                    continue;
            }
            p->x = x * SUBCELL;
            p->y = (top + dy) * SUBCELL;
            return true;
        }
    return false;
}

// A closed boundary normally prevents entry. For a player already inside,
// prefer a clear pose. In solid terrain carve only the new pixels, moving
// the pocket if the original pose would require erasing a live edit.
static void rescue(World *w, Player *p) {
    int left = p->x / SUBCELL, top = p->y / SUBCELL;
    int right = (p->x + SUBCELL - 1) / SUBCELL + PLAYER_W;
    int bottom = (p->y + SUBCELL - 1) / SUBCELL + PLAYER_H;
    bool trapped = false, live = false;
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x) {
            if (imported(w, x, y))
                trapped = true;
            else if (obstructed(sim_at(w, x, y)))
                live = true;
        }
    if (!trapped)
        return;
    p->vx = p->vy = 0;
    p->grounded = false;
    if (relocate(w, p, false))
        return;
    if (live && relocate(w, p, true)) {
        left = p->x / SUBCELL;
        top = p->y / SUBCELL;
        right = left + PLAYER_W;
        bottom = top + PLAYER_H;
    }
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
            if (imported(w, x, y)) {
                sim_write(w, x, y, AIR);
                ++w->transfers.removed;
            }
}

bool map_complete(World *w) {
    TileSet ready = {0};
    for (int t = 0; t < TILES; ++t) {
        uint8_t *wait = &w->activity.wait[t];
        if (!*wait || *wait == COLD)
            continue;
        if (*wait > 1) {
            --*wait;
            continue;
        }
        RoomMap *source = w->shared_source ? w->shared_source : &w->source;
        MapBatch batch = map_generate(source, tile_origin(w, t));
        TileRect b = batch.bounds;
        for (int row = b.top; row < b.bottom; ++row)
            for (int col = b.left; col < b.right; ++col) {
                int tile = map_local_tile(w, col, row);
                if (tile < 0 || !w->activity.wait[tile])
                    continue;
                w->activity.wait[tile] = 0;
                sim_mark(&ready, tile);
                install(w, tile, map_chunk(batch, (Origin){col * TILE, row * TILE}));
            }
    }
    bool installed = sim_count(&ready) != 0;
    if (!installed && !w->endless)
        return true;
    if (installed)
        for (int i = 0; i < PLAYERS; ++i)
            if (w->players[i].spawned)
                rescue(w, &w->players[i]);
    for (size_t i = 0; i < sizeof props / sizeof *props; ++i) {
        if (w->resolved_props & (1u << i))
            continue;
        Input in = props[i];
        int64_t x = (int64_t)in.x - w->origin.x, y = (int64_t)in.y - w->origin.y;
        if (x < 0 || x >= ROOM_W || y < 0 || y >= ROOM_H)
            continue;
        in.x = x;
        in.y = y;
        PropShape shape = rigid_shape(in);
        if (!arrived(w, &ready, shape.bounds))
            continue;
        if (w->endless)
            w->resolved_props |= 1u << i;
        if (!occupied(w, shape) && !rigid_spawn(w, in))
            return false;
    }
    if (!installed)
        return true;
    // A western fir fits wholly in the air tile above the ground. The tile
    // owns its one placement even when the foreground has since been cleared.
    for (int t = 0; t < TILES; ++t) {
        if (!sim_marked(&ready, t))
            continue;
        Origin origin = tile_origin(w, t);
        if (origin.x >= 0 || origin.y != WEST_GROUND - TILE ||
            (origin.x >= CASTLE_LEFT * TILE && origin.x < (CASTLE_LEFT + CASTLE_COLS) * TILE))
            continue;
        uint64_t roll = sim_random_word(w->seed, (uint32_t)(origin.x / TILE));
        if (roll % 4)
            continue;
        Input tree = {t % COLS * TILE + 14 + (roll >> 8) % 36,
                      (t / COLS + 1) * TILE - 1,
                      SPAWN_FIR,
                      4 + (roll >> 16) % 7,
                      0,
                      0};
        if (!occupied(w, rigid_shape(tree)) && !rigid_spawn(w, tree))
            return false;
    }
    return true;
}

void map_request(World *w, const TileSet *active, TileSet forecast) {
    // Sweep the union in every direction. A tile covers over ten player ticks
    // even when stepping down and falling, or two ticks at the prop speed cap.
    for (int t = 0; t < TILES; ++t)
        if (sim_marked(active, t)) {
            int x = t % COLS * TILE, y = t / COLS * TILE;
            sim_include(&forecast,
                        sim_rect(x - TILE, y - TILE, x + 2 * TILE - 1, y + 2 * TILE - 1));
        }
    for (int t = 0; t < TILES; ++t)
        if (w->activity.wait[t] == COLD && sim_marked(&forecast, t) &&
            !sim_marked(&w->excluded, t)) {
            uint64_t key = sim_tile_key(w, t);
            w->activity.wait[t] =
                w->activity.mode == SLOW_CHUNKS
                    ? SLOW_MIN + sim_random_word(w->seed, key) % (SLOW_MAX - SLOW_MIN + 1)
                    : LOAD_TICKS;
        }
}
