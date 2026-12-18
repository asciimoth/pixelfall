#include "sim.h"
#include "player.h"
#include "rigid.h"
#include "texture.h"

#include <stdlib.h>
#include <string.h>

enum {
    SPAWN_FLOOR = 123,
    DIG_DEPTH = 4,
    DIG_RADIUS = 6,
    FLOW_RATE = 5,
    PRESSURE_RATE = 12,
    BLAST_RADIUS = 4,
    MIX_INTERVAL = 2,
    STAIN_TILES = 4,
    STAIN_ROWS = 4
};

static const int spawn_centers[PLAYERS] = {306, 334, 320, 292, 348};
static const uint8_t paint[] = {
    [POUR_SAND] = GRAIN, [POUR_WATER] = WATER, [BUILD_ROCK] = ROCK,
    [BUILD_WOOD] = WOOD, [IGNITE] = NEW_FIRE,  [POUR_OIL] = OIL,
    [ERASE] = AIR,       [CUT] = AIR,          [POUR_BLOOD] = BLOOD,
};
static const int dx[] = {0, -1, 1, 0}, dy[] = {-1, 0, 0, 1};

uint64_t sim_mix(uint64_t hash, uint64_t word) {
    hash = (hash ^ word) * UINT64_C(1099511628211);
    return hash ^ (hash >> 31);
}

uint64_t sim_fingerprint(void) {
    // Bump the rules revision for changes to traversal, generation or interactions.
    uint64_t hash = 44;
    const unsigned config[] = {ROOM_W,     ROOM_H,    TILE,          HZ,           PLAYERS,
                               MAX_RADIUS, EMBER,     SMOKE,         NEW_SMOKE,    FIRE,
                               NEW_FIRE,   FLOW_RATE, PRESSURE_RATE, BLAST_RADIUS, SUBCELL,
                               PLAYER_W,   PLAYER_H,  MIX_INTERVAL,  MIX_TILES,    VIEW_W,
                               VIEW_H,     GUARD,     GRACE};
    for (size_t i = 0; i < sizeof config / sizeof *config; ++i)
        hash = sim_mix(hash, config[i]);
    for (size_t i = 0; i < sizeof paint; ++i)
        hash = sim_mix(hash, paint[i]);
    return hash;
}

static uint64_t hash_transfers(uint64_t hash, Transfers a) {
    hash = sim_mix(sim_mix(sim_mix(hash, a.added), a.converted), a.removed);
    return sim_mix(sim_mix(sim_mix(hash, a.ejected), a.landed), a.spills);
}

void sim_commit(World *w, bool full) {
    uint64_t hash = sim_mix(sim_mix(sim_fingerprint(), w->seed), w->tick);
    if (w->activity.limited)
        for (int i = 0; i < TILES; ++i)
            hash = sim_mix(hash, w->activity.remaining[i]);
    w->hashes = (SimHashes){.activity = hash};
    w->active = 0;
    for (int i = 0; i < TILES; ++i) {
        TileInfo *tile = &w->tiles[i];
        if (tile->dirty || full) {
            uint64_t h = UINT64_C(14695981039346656037);
            for (int j = 0; j < TILE * TILE; j += 8) {
                uint64_t word;
                memcpy(&word, &w->cells[i][j], 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                word = frame_get(&w->cells[i][j], 8);
#endif
                h = sim_mix(h, word);
            }
            sim_mark(&w->redraw, i);
            tile->hash = h;
            tile->dirty = false;
        }
        hash = sim_mix(hash, tile->hash);
        if (!w->activity.limited || w->activity.remaining[i])
            w->active += tile->mobile + tile->hot + tile->fuses;
    }
    for (int i = 0; i < PLAYERS; ++i) {
        uint8_t bytes[PLAYER_BYTES];
        player_encode(bytes, sizeof bytes, &w->players[i]);
        uint64_t player = frame_get(bytes, sizeof bytes);
        w->hashes.players = sim_mix(w->hashes.players, player);
        hash = sim_mix(hash, player);
    }
    if (w->rigid) {
        uint64_t rigid = rigid_digest(w);
        w->hashes.rigid = hash_transfers(rigid, w->transfers);
        hash = hash_transfers(sim_mix(hash, rigid), w->transfers);
    }
    w->digest = hash;
}

static void count(TileInfo *tile, int row, int col, uint8_t cell, int delta) {
    if (sim_is_solid(cell))
        tile->solids[row] ^= UINT64_C(1) << col;
    if (cell == WOOD)
        tile->wood += delta;
    if (cell == FUSE)
        tile->fuses += delta;
    bool smoke = cell >= SMOKE && cell <= NEW_SMOKE;
    if (smoke)
        tile->smoke += delta;
    if (cell == GRAIN || sim_is_liquid(cell) || smoke) {
        tile->mobile += delta;
        tile->mobile_count[row] += delta;
    }
    if (cell == EMBER || cell >= FIRE)
        tile->hot += delta;
    if (sim_is_liquid(cell)) {
        tile->fluid[row] ^= UINT64_C(1) << col;
        tile->liquids[cell - WATER] += delta;
        if (sim_is_water(cell))
            tile->water_count[row] += delta;
    }
    tile->dirty = true;
}

bool sim_restore(World *w, uint64_t seed, uint64_t tick) {
    return sim_resume(w, seed, tick, (Activity){0});
}

bool sim_resume(World *w, uint64_t seed, uint64_t tick, Activity activity) {
    for (int i = 0; i < TILES; ++i)
        if (activity.remaining[i] > (activity.limited ? GRACE + 1 : 0))
            return false;
    w->activity = activity;
    w->redraw = (TileSet){0};
    w->visits = (ScratchBlocks){0};
    memset(w->visited, 0, sizeof w->visited);
    w->blocked = (TileSet){0};
    w->rigid = NULL;
    w->prop_tiles = w->last_props = (TileSet){0};
    memset(&w->work, 0, sizeof w->work);
    for (int y = 0; y < ROOM_H; ++y)
        w->dirty[y] = (DirtySpan){0, ROOM_W};
    memset(w->next, 0, sizeof w->next);
    memset(w->wall, 0, sizeof w->wall);
    memset(w->previous, 0, sizeof w->previous);
    w->transfers = (Transfers){0};
    w->stains = 0;
    memset(w->stain_rows, 0, sizeof w->stain_rows);
    w->seed = seed;
    w->tick = tick;
    memset(w->tiles, 0, sizeof w->tiles);
    for (int t = 0; t < TILES; ++t)
        for (int i = 0; i < TILE * TILE; ++i) {
            uint8_t c = w->cells[t][i];
            if (c > NEW_FIRE)
                return false;
            count(&w->tiles[t], i / TILE, i % TILE, c, 1);
            if (!tick && c == BLOOD)
                work_add(&w->stain_rows[t], i / TILE);
        }
    sim_commit(w, true);
    return true;
}

static bool inside(int x, int y) {
    return (unsigned)x < ROOM_W && (unsigned)y < ROOM_H;
}

static inline uint8_t collision_at(const World *w, int x, int y, uint8_t material) {
    if (!inside(x, y) || sim_blocked(w, x, y))
        return ROCK;
    int t = sim_tile(x, y);
    if (sim_marked(&w->prop_tiles, t) && rigid_at_for(w, x, y, material))
        return ROCK;
    return w->cells[t][sim_index(x, y)];
}

uint8_t sim_at(const World *w, int x, int y) {
    return collision_at(w, x, y, AIR);
}

uint8_t sim_at_for(const World *w, int x, int y, uint8_t material) {
    return collision_at(w, x, y, material);
}

static void include(DirtySpan *span, int left, int right) {
    if (!span->right || left < span->left)
        span->left = left;
    if (right > span->right)
        span->right = right;
}

// Keep changes visible to later rows in this sweep and to the next tick.
// A blocked swap or a newly vacated outlet may need another attempt.
static void wake(World *w, int x, int y) {
    include(&w->dirty[y], x, x + 1);
    include(&w->next[y], x, x + 1);
}

void sim_write(World *w, int x, int y, uint8_t c) {
    int t = sim_tile(x, y);
    uint8_t *old = &w->cells[t][sim_index(x, y)];
    if (*old == c)
        return;
    wake(w, x, y);
    WorkSet *row = &w->work.written[y * COLS + x / TILE];
    if (!((*row >> (x % TILE)) & 1)) {
        work_add(row, x % TILE);
        ++w->work.changed;
    }
    if (w->rigid && (*old == GRAIN || c == GRAIN || sim_is_solid(*old) != sim_is_solid(c)))
        rigid_update_cell(w, x, y, c);
    if (sim_is_solid(*old))
        w->wall[t][sim_index(x, y)] = 0;
    count(&w->tiles[t], y % TILE, x % TILE, *old, -1);
    count(&w->tiles[t], y % TILE, x % TILE, c, 1);
    *old = c;
    if (c == BLOOD)
        work_add(&w->stain_rows[t], y % TILE);
    if (sim_is_solid(c)) {
        // Building a wall can create a contact in a stationary pool.
        for (int d = 0; d < 4; ++d) {
            int a = x + dx[d], b = y + dy[d];
            if (inside(a, b) && w->cells[sim_tile(a, b)][sim_index(a, b)] == BLOOD)
                work_add(&w->stain_rows[sim_tile(a, b)], b % TILE);
        }
    }
}

// Count changes of owner or material once. Movement and timer updates use
// raw writes because they neither create nor consume a unit.
static void change(World *w, int x, int y, uint8_t c) {
    uint8_t old = w->cells[sim_tile(x, y)][sim_index(x, y)];
    if (old == c)
        return;
    if (!old)
        ++w->transfers.added;
    else if (!c)
        ++w->transfers.removed;
    else if (!(old >= FIRE && c >= FIRE))
        ++w->transfers.converted;
    sim_write(w, x, y, c);
}

static void box(World *w, int x, int y, int width, int height, uint8_t c) {
    for (int j = y; j < y + height; ++j)
        for (int i = x; i < x + width; ++i)
            sim_write(w, i, j, c);
}

// The roof, chimney and walls are solid wood regardless of the painted details.
static void house(World *w, int x, int y) {
    for (int row = 0; row < 19; ++row)
        box(w, x + 19 - row, y + row, 18 + 2 * row, 1, WOOD);
    box(w, x + 40, y + 1, 7, 11, WOOD);
    box(w, x, y + 19, HOUSE_W, 3, WOOD);
    box(w, x + 4, y + 22, HOUSE_W - 8, HOUSE_H - 22, WOOD);
    for (int j = 0; j < HOUSE_H; ++j)
        for (int i = 0; i < HOUSE_W; ++i)
            if (sim_at(w, x + i, y + j) == WOOD)
                w->wall[sim_tile(x + i, y + j)][sim_index(x + i, y + j)] = texture_house(i, j);
}

static void start_room(World *w, uint64_t seed, int top) {
    memset(w, 0, offsetof(World, component));
    w->seed = seed;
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

void sim_init_station(World *w, uint64_t seed) {
    start_room(w, seed, 0);
    box(w, 0, 369, STATION_W, 15, ROCK);
    box(w, STATION_W, 0, 1, STATION_H, ROCK);
    box(w, 0, STATION_H, STATION_W, 1, ROCK);
    sim_commit(w, true);
}

// Jump between the starting tanks, then walk down the ledges to the lake.
// The first eastern ledge also bounds the beam's waterline clearance.
static void lake(World *w) {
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
            if (sim_at(w, x, SURFACE_Y + y) == AIR)
                sim_write(w, x, SURFACE_Y + y, WATER);

    // Cut the floor of the high reservoir to flood the bridge.
    box(w, 966, SURFACE_Y + 66, 8, 62, ROCK);
    box(w, 1114, SURFACE_Y + 66, 8, 62, ROCK);
    box(w, 974, SURFACE_Y + 82, 140, 38, WATER);
    box(w, 974, SURFACE_Y + 120, 140, 8, WOOD);
    house(w, 699, SURFACE_Y + 315 - HOUSE_H);
}

// Follow the steps down into the quarry. The hanging hopper can be opened
// from below, filling the space between the two piles.
static void quarry(World *w) {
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
static void marsh(World *w) {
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
static void cistern(World *w) {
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
static void underground(World *w) {
    enum { FLOOR = SURFACE_Y + 369, BED = ROOM_H - 16 };
    for (int x = 0; x < ROOM_W; ++x) {
        uint8_t fill = sim_at(w, x, FLOOR - 1) == WATER ? WATER : ROCK;
        box(w, x, FLOOR, 1, BED - FLOOR, fill);
    }
    box(w, 0, BED, ROOM_W, ROOM_H - BED, ROCK);
    // Open the shaft in the bare gap between the last two dunes.
    int mouth = SURFACE_Y + 328;
    box(w, 3148, mouth, 24, BED - mouth, AIR);
}

// A grassy landing above a tapering, jagged outcrop.
static void island(World *w, int center, int top, int radius) {
    for (int x = center - radius; x <= center + radius; ++x) {
        int inset = radius - abs(x - center);
        int depth = 6 + inset / 2 + (int)(texture_noise(x / 6, center) % 12);
        box(w, x, top, 1, depth, ROCK);
        int turf = 2 + (int)(texture_noise(x, center) % 4);
        for (int y = top; y < top + turf; ++y)
            w->wall[sim_tile(x, y)][sim_index(x, y)] = y == top ? 'g' : 'V';
    }
}

void sim_init(World *w, uint64_t seed) {
    start_room(w, seed, SURFACE_Y);
    lake(w);
    quarry(w);
    marsh(w);
    cistern(w);
    underground(w);
    island(w, 500, 160, 92);
    house(w, 490, 160 - HOUSE_H);
    island(w, 2190, 94, 68);
    w->activity.limited = true;
    sim_commit(w, true);
}

static bool paint_surface(World *w, int x, int y, uint8_t texel) {
    if (!texel || !inside(x, y))
        return true;
    int t = sim_tile(x, y), k = sim_index(x, y);
    if (sim_is_solid(w->cells[t][k])) {
        if (w->wall[t][k] != texel) {
            w->wall[t][k] = texel;
            sim_mark(&w->redraw, t);
        }
    } else if (sim_marked(&w->prop_tiles, t))
        return rigid_paint(w, x, y, texel);
    return true;
}

// Restrict the small splash to the struck surface. Paint never changes mass.
void sim_stain(World *w, int x, int y) {
    if (w->stains >= STAIN_LIMIT || !inside(x, y) || sim_blocked(w, x, y))
        return;
    int t = sim_tile(x, y), k = sim_index(x, y);
    if (!sim_is_solid(w->cells[t][k])) {
        if (w->rigid)
            rigid_stain(w, x, y);
        return;
    }
    if (w->wall[t][k] == BLOOD_INK)
        return;
    ++w->stains;
    w->wall[t][k] = BLOOD_INK;
    sim_mark(&w->redraw, t);
    StainPixel pixels[STAIN_PIXELS];
    int count = texture_splatter(x, y, ROOM_W, ROOM_H, pixels);
    for (int i = 0; i < count; ++i) {
        int a = pixels[i].x, b = pixels[i].y;
        int tile = sim_tile(a, b), index = sim_index(a, b);
        if (!sim_blocked(w, a, b) && sim_is_solid(w->cells[tile][index]) &&
            w->wall[tile][index] != BLOOD_INK) {
            w->wall[tile][index] = BLOOD_EDGE;
            sim_mark(&w->redraw, tile);
        }
    }
}

static bool spray(World *w, int cx, int cy) {
    for (int j = 0; j < SPRAY_H; ++j)
        for (int i = 0; i < SPRAY_W; ++i)
            if (!paint_surface(w, cx + i - SPRAY_W / 2, cy + j - SPRAY_H / 2, texture_spray(i, j)))
                return false;
    return true;
}

// Squared distance to the segment, including its round caps.
static bool in_stroke(int a, int b, int dx, int dy, int length2, int radius2) {
    int along = a * dx + b * dy;
    if (along > 0 && along < length2) {
        int64_t cross = a * dy - b * dx;
        return cross * cross <= (int64_t)radius2 * length2;
    }
    if (along > 0) {
        a -= dx;
        b -= dy;
    }
    return a * a + b * b <= radius2;
}

static bool brush(World *w, Input previous, Input in) {
    // A numbered press starts a new stroke even if two clicks arrive on adjacent ticks.
    if (previous.tool != PAINT || (in.tool == PAINT && in.action))
        previous = in;
    int dx = in.x - previous.x, dy = in.y - previous.y, r = in.radius;
    int length2 = dx * dx + dy * dy;
    int left = (dx < 0 ? in.x : previous.x) - r, right = (dx < 0 ? previous.x : in.x) + r;
    int top = (dy < 0 ? in.y : previous.y) - r, bottom = (dy < 0 ? previous.y : in.y) + r;
    if (left < 0)
        left = 0;
    if (right >= ROOM_W)
        right = ROOM_W - 1;

    // |cross| <= radius * length. Use an integer upper bound for length to
    // narrow each row, then trim the two edges of the convex stroke exactly.
    int margin = dy ? r * (abs(dx) + abs(dy)) / abs(dy) + 1 : ROOM_W;
    for (int y = top < 0 ? 0 : top; y <= bottom && y < ROOM_H; ++y) {
        int first = left, last = right, b = y - previous.y;
        if (margin < right - left) {
            int center = previous.x + b * dx / dy;
            if (first < center - margin)
                first = center - margin;
            if (last > center + margin)
                last = center + margin;
        }
        while (first <= last && !in_stroke(first - previous.x, b, dx, dy, length2, r * r))
            ++first;
        while (last > first && !in_stroke(last - previous.x, b, dx, dy, length2, r * r))
            --last;
        for (int x = first; x <= last; ++x)
            if (!paint_surface(w, x, y, BRUSH_INK))
                return false;
    }
    return true;
}

static bool edit(World *w, Input in, int slot, bool external, bool station) {
    Player *player = &w->players[slot];
    if (!in.radius)
        return true;
    if (!player->spawned && !external) {
        // Stagger the five starting positions across the gate.
        player->x = (spawn_centers[slot] - PLAYER_W / 2) * SUBCELL;
        player->y = ((station ? 0 : SURFACE_Y) + SPAWN_FLOOR - PLAYER_H) * SUBCELL;
        player->spawned = true;
    }
    if (in.tool == PAINT || in.tool == PAINT_END)
        return brush(w, w->previous[slot], in);
    if (in.tool == SPRAY)
        return spray(w, in.x, in.y);
    if (in.tool == IDLE || (in.tool >= JUMP && in.tool != POUR_BLOOD))
        return true;
    if (in.tool == DIG) {
        in.x = player->x / SUBCELL + PLAYER_W / 2;
        in.y = player->y / SUBCELL + PLAYER_H + DIG_DEPTH;
        in.tool = ERASE;
        in.radius = DIG_RADIUS;
    }
    int r = in.tool == CUT ? MAX_RADIUS : in.radius;
    bool erase = in.tool == CUT || in.tool == ERASE;
    uint8_t material = paint[in.tool];
    // Keep edits inside a scripted page, including cuts through its drain.
    int height = station ? STATION_H : ROOM_H;
    for (int y = in.y - r; y <= in.y + r && y < height; ++y)
        for (int x = in.x - r; x <= in.x + r; ++x) {
            int a = x - in.x, b = y - in.y;
            if (!inside(x, y) || a * a + b * b > r * r)
                continue;
            uint8_t old = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if (w->rigid && rigid_at(w, x, y)) {
                // Erase both layers. Liquid brushes pass through background wood,
                // and an ignition in oil targets the oil in front of the prop.
                if (erase) {
                    rigid_edit(w, x, y, in.tool);
                } else if ((old == AIR && !sim_is_liquid(material)) ||
                           rigid_foreground_at(w, x, y)) {
                    if (in.tool == IGNITE)
                        rigid_edit(w, x, y, in.tool);
                    continue;
                }
            }
            if (old == OIL && in.tool == IGNITE)
                change(w, x, y, FUSE);
            else if (old == AIR || erase || (in.tool == IGNITE && old == WOOD))
                change(w, x, y, material);
        }
    if (w->rigid && erase)
        rigid_cut(w, in.x, in.y, r);
    return true;
}

// FUSE cells are the persistent next-tick queue. Freeze its membership before
// blasting in row-major order. Each cell can be queued at most once, so even
// a room full of fuel fits in the component scratch array.
static void detonate(World *w, bool full) {
    int n = 0;
    for (int row = 0; row < ROWS; ++row) {
        int pending[COLS], count = 0;
        for (int col = 0; col < COLS; ++col) {
            int t = row * COLS + col;
            if (!sim_marked(&w->blocked, t) && (full || w->tiles[t].fuses))
                pending[count++] = col;
        }
        if (!count)
            continue;
        for (int y = row * TILE; y < (row + 1) * TILE; ++y) {
            for (int k = 0; k < count; ++k) {
                int x = pending[k] * TILE;
                for (int i = x; i < x + TILE; ++i)
                    if (sim_at(w, i, y) == FUSE)
                        w->component[n++] = y * ROOM_W + i;
            }
        }
    }
    for (int i = 0; i < n; ++i) {
        int cx = w->component[i] % ROOM_W, cy = w->component[i] / ROOM_W;
        for (int b = -BLAST_RADIUS; b <= BLAST_RADIUS; ++b)
            for (int a = -BLAST_RADIUS; a <= BLAST_RADIUS; ++a) {
                int x = cx + a, y = cy + b;
                if (!inside(x, y) || sim_blocked(w, x, y) ||
                    a * a + b * b > BLAST_RADIUS * BLAST_RADIUS)
                    continue;
                if (w->rigid && rigid_foreground_at(w, x, y)) {
                    rigid_edit(w, x, y, IGNITE);
                    continue;
                }
                uint8_t c = sim_at(w, x, y);
                if (c == OIL)
                    change(w, x, y, FUSE);
                else if (c == ROCK || c == GRAIN)
                    change(w, x, y, AIR);
                else if (c == WOOD || c == AIR)
                    change(w, x, y, NEW_FIRE);
            }
        change(w, cx, cy, NEW_FIRE);
    }
}

// Relative weights in integer units, shared by settling and pressure.
static int density(uint8_t c) {
    return sim_is_water(c) ? 5 : c == OIL ? 4 : 0;
}

static bool displaces(uint8_t c, uint8_t dest) {
    return sim_is_liquid(dest) && (c == GRAIN || density(c) > density(dest));
}

static void move(World *w, int x, int y, uint8_t c, int side) {
    bool smoke = c >= SMOKE && c <= NEW_SMOKE;
    if (smoke) {
        c = c == SMOKE ? AIR : c - 1;
        sim_write(w, x, y, c);
        if (!c) {
            ++w->transfers.removed;
            return;
        }
    }
    int offsets[] = {0, side, -side, side, -side};
    for (int i = 0; i < (smoke ? 5 : 3); ++i) {
        int a = x + offsets[i], b = y + (i >= 3 ? 0 : smoke ? -1 : 1);
        uint8_t dest = sim_at_for(w, a, b, c);
        bool displace = (!smoke && dest >= SMOKE && dest <= NEW_SMOKE) || displaces(c, dest);
        if (dest != AIR && !displace)
            continue;
        // A diagonal gap between two touching solid corners is sealed.
        if (a != x && b != y && sim_is_solid(sim_at_for(w, x, b, c)) &&
            sim_is_solid(sim_at_for(w, a, y, c)))
            continue;
        int q = b * ROOM_W + a;
        if (displace && w->visited[q])
            continue;
        if (sim_is_water(dest)) {
            // Water drag delays about one in four swaps. Stagger by cell and
            // tick to break up wide sheets of submerged sand.
            uint64_t sample = sim_mix(sim_mix(w->seed, w->tick), sim_cell_key(w, a, b)) *
                              UINT64_C(11400714819323198485);
            if ((sample >> 62) == 0) {
                wake(w, x, y);
                return;
            }
        }
        sim_write(w, x, y, dest);
        sim_write(w, a, b, c);
        sim_visit(w, q, 1);
        if (displace)
            sim_visit(w, y * ROOM_W + x, 1);
        return;
    }
}

// Shift a row into air or a lighter liquid. Return displaced liquid to the
// source and reserve both endpoints so the same unit cannot shift twice.
static void flow(World *w, int x, int y, int direction, uint8_t liquid) {
    int edge = x + direction;
    for (int source = x; abs(edge - x) <= FLOW_RATE; source -= direction) {
        uint8_t dest = sim_at(w, edge, y);
        if ((dest != AIR && !displaces(liquid, dest)) || w->visited[y * ROOM_W + edge])
            return;
        uint8_t supply = sim_at(w, source, y);
        if (!sim_is_liquid(supply) || w->visited[y * ROOM_W + source])
            return;
        uint8_t above = sim_at(w, source, y - 1);
        if (dest != AIR) {
            // Exchange with the layer above, so every submerged shift lifts
            // lighter liquid. Same-height swaps can churn indefinitely.
            if (sim_physics(supply) != sim_physics(liquid))
                return;
            if (sim_physics(above) != sim_physics(liquid) || w->visited[(y - 1) * ROOM_W + source])
                continue;
            supply = above;
        } else if (sim_physics(above) != sim_physics(supply) && !displaces(supply, above)) {
            // Keep the last shallow layer feeding a drain. Pull from the tail
            // only when a one-cell shift puts the front back on the lip.
            if (sim_is_liquid(sim_at(w, source - direction, y)) || edge != x + direction)
                continue;
            int drop = edge + direction;
            if (!sim_is_solid(sim_at(w, edge, y + 1)) || sim_at(w, drop, y) != AIR ||
                sim_at(w, drop, y + 1) != AIR)
                return;
        }
        int from = dest == AIR ? y : y - 1;
        sim_write(w, source, from, dest);
        sim_write(w, edge, y, supply);
        sim_visit(w, from * ROOM_W + source, 1);
        sim_visit(w, y * ROOM_W + edge, 1);
        uint8_t below = sim_at(w, edge, y + 1);
        if (below == AIR || displaces(supply, below))
            return;
        edge += direction;
    }
}

typedef struct {
    int x, y, top;
} Column;

typedef struct {
    int pressure, count;
    Column columns[PRESSURE_RATE];
} Surface;

// The weight of an oil layer contributes to the pressure in the water below.
// Only a column open to air can rise, and an oil cap must stay on its own
// side of the divider when the water underneath flows through a pipe.
static void measure(const World *w, int x, int y, uint8_t liquid, Surface *high, Surface *low) {
    int top = y;
    int pressure = (ROOM_H - y) * density(liquid);
    while (top > 0 && displaces(liquid, sim_at(w, x, top - 1))) {
        --top;
        if (w->visited[top * ROOM_W + x])
            return;
        pressure += density(sim_at(w, x, top));
    }
    if (top && sim_at(w, x, top - 1) != AIR)
        return;
    if (pressure > high->pressure)
        *high = (Surface){.pressure = pressure};
    if (pressure == high->pressure && high->count < PRESSURE_RATE)
        high->columns[high->count++] = (Column){x, y, top};
    if (!top)
        return;
    if (!low->count || pressure < low->pressure)
        *low = (Surface){.pressure = pressure};
    if (pressure == low->pressure && low->count < PRESSURE_RATE)
        low->columns[low->count++] = (Column){x, y, top};
}

// A submerged divider can leave two free surfaces at different heights.
// Trace a single resting liquid, excluding cells that just moved or swapped.
static void equalize(World *w, int start, uint8_t liquid) {
    Surface high = {0}, low = {0};
    int n = 1;
    w->component[0] = start;
    sim_visit(w, start, 1);
    for (int i = 0; i < n; ++i) {
        int p = w->component[i];
        int x = p % ROOM_W, y = p / ROOM_W;
        uint8_t above = sim_physics(sim_at(w, x, y - 1));
        if (above != liquid)
            measure(w, x, y, liquid, &high, &low);
        else if (!w->visited[p - ROOM_W]) {
            sim_visit(w, p - ROOM_W, 1);
            w->component[n++] = p - ROOM_W;
        }
        // A submerged prop can start a search across the entire pool.
        // Reject previously queued cells before querying the collision map.
        for (int d = 1; d < 4; ++d) {
            int a = x + dx[d], b = y + dy[d], q = b * ROOM_W + a;
            if (inside(a, b) && !w->visited[q] && sim_physics(sim_at(w, a, b)) == liquid) {
                sim_visit(w, q, 1);
                w->component[n++] = q;
            }
        }
    }
    if (high.pressure - low.pressure <= density(liquid))
        return;
    for (int i = 0; i < high.count && i < low.count; ++i) {
        Column from = high.columns[i], to = low.columns[i];
        uint8_t unit = sim_at(w, from.x, from.y);
        if (from.top < from.y)
            sim_write(w, from.x, from.y, sim_at(w, from.x, from.top));
        sim_write(w, from.x, from.top, AIR);
        if (to.top < to.y) {
            sim_write(w, to.x, to.top - 1, sim_at(w, to.x, to.y - 1));
            sim_visit(w, (to.top - 1) * ROOM_W + to.x, 1);
        }
        sim_write(w, to.x, to.y - 1, unit);
        sim_visit(w, (to.y - 1) * ROOM_W + to.x, 1);
    }
}

static TileSet wood_spread_sources(const World *w) {
    TileSet sources = {0};
    // Heat can consume grid wood but cannot add any. A source can only
    // reach wood in its own tile or across one of the four edges.
    for (int t = 0; t < TILES; ++t) {
        if (!w->tiles[t].hot)
            continue;
        if (w->tiles[t].wood || (t % COLS && w->tiles[t - 1].wood) ||
            (t % COLS < COLS - 1 && w->tiles[t + 1].wood) ||
            (t >= COLS && w->tiles[t - COLS].wood) || (t < TILES - COLS && w->tiles[t + COLS].wood))
            sim_mark(&sources, t);
    }
    return sources;
}

static void react(World *w, int x, int y, uint8_t c, bool wood_nearby) {
    for (int d = 0; d < 4; ++d) {
        int a = x + dx[d], b = y + dy[d];
        if (sim_is_water(sim_at(w, a, b))) {
            change(w, x, y, AIR);
            change(w, a, b, NEW_SMOKE);
            return;
        }
    }
    for (int d = 0; d < 4; ++d) {
        int a = x + dx[d], b = y + dy[d];
        // A moving prop may touch the flame for only this tick.
        if (w->rigid && inside(a, b) && !sim_blocked(w, a, b))
            rigid_edit(w, a, b, IGNITE);
        if (sim_at(w, a, b) == OIL)
            change(w, a, b, FUSE);
    }
    // Stagger ignition. Embers can also relight the air above them.
    if ((wood_nearby || c == EMBER) && (w->tick + w->seed + x + 3 * y) % 6 == 0)
        for (int d = 0; d < (wood_nearby ? 4 : 1); ++d) {
            int a = x + dx[d], b = y + dy[d];
            uint8_t next = sim_at(w, a, b);
            if ((wood_nearby && next == WOOD) || (c == EMBER && d == 0 && next == AIR)) {
                // Vary the hearth's flame cycle by column so the entire fire
                // doesn't expire together.
                uint8_t life = c == EMBER ? NEW_FIRE - (x * 13 + w->tick / 6) % 25 : NEW_FIRE;
                change(w, a, b, life);
                // Fresh flames cannot propagate until the next tick.
                sim_visit(w, b * ROOM_W + a, 1);
            }
        }
    if (c != EMBER)
        change(w, x, y, c == FIRE ? NEW_SMOKE : c - 1);
}

enum Pass { FALL, SPREAD, PRESSURE, RISE, HEAT };

static bool skip_row(const World *w, int t, int y, enum Pass pass) {
    const TileInfo *tile = &w->tiles[t];
    if (pass == HEAT)
        return !tile->hot;
    if (pass == RISE)
        return !tile->smoke;
    if (!tile->mobile_count[y % TILE])
        return true;
    // Only a solid ceiling can start a pressure search. A remote outlet
    // can affect the whole connected pool, even outside the dirty span.
    if (pass == PRESSURE) {
        // A sleeping tile above the fluid acts as a sealed ceiling.
        int above = sim_tile(t % COLS * TILE, y - 1);
        return !sim_marked(&w->blocked, above) && !sim_marked(&w->prop_tiles, above) &&
               !(w->tiles[above].solids[(y - 1) % TILE] & tile->fluid[y % TILE]);
    }
    // A homogeneous row has no interior horizontal outlet. Water and blood
    // can displace oil, so mixed rows still need the ordinary traversal.
    // Check the cells beyond the span too, including diagonal fall paths.
    int water = tile->water_count[y % TILE];
    if (water != TILE && (water || tile->fluid[y % TILE] != UINT64_MAX))
        return false;
    int left = t % COLS * TILE;
    if (pass == FALL) {
        ++y;
        if (y == ROOM_H)
            return true;
        const TileInfo *below = &w->tiles[sim_tile(left, y)];
        if (water ? below->water_count[y % TILE] != TILE : below->fluid[y % TILE] != UINT64_MAX)
            return false;
    }
    uint8_t a = sim_at(w, left - 1, y), b = sim_at(w, left + TILE, y);
    return (sim_is_water(a) || sim_is_solid(a) || (!water && a == OIL)) &&
           (sim_is_water(b) || sim_is_solid(b) || (!water && b == OIL));
}

// Traverse each world row continuously. Skipping empty tile spans must never
// change which neighbor gets first claim on a newly vacated cell.
static void scan_row(World *w, int y, enum Pass pass, bool full, const TileSet *wood_sources) {
    int direction = (w->tick & 1) ? 1 : -1;
    int side = ((sim_mix(w->seed, w->tick) ^ y) & 1) ? -1 : 1;
    int left = 0, right = ROOM_W;
    if (!full && (pass == FALL || pass == SPREAD)) {
        DirtySpan bounds = {0};
        for (int j = y - 1; j <= y + 1; ++j)
            if ((unsigned)j < ROOM_H && w->dirty[j].right)
                include(&bounds, w->dirty[j].left, w->dirty[j].right);
        if (!bounds.right)
            return;
        // Gravity reads a one-cell halo. A lateral shift can draw supply
        // from an arbitrarily long connected row, so keep that row intact.
        if (pass == FALL) {
            if (bounds.left)
                left = bounds.left - 1;
            if (bounds.right < ROOM_W)
                right = bounds.right + 1;
        }
    }
    int first = left / TILE, last = (right - 1) / TILE;
    for (int tx = direction > 0 ? first : last; tx >= first && tx <= last; tx += direction) {
        int t = y / TILE * COLS + tx;
        if (sim_marked(&w->blocked, t) || (!full && skip_row(w, t, y, pass)))
            continue;
        int begin = left > tx * TILE ? left - tx * TILE : 0;
        int end = right < (tx + 1) * TILE ? right - tx * TILE : TILE;
        if (begin >= end)
            continue;
        w->work.tested += end - begin;
        sim_mark(&w->work.scanned, t);
        bool wood_nearby = full || (wood_sources && sim_marked(wood_sources, t));
        const uint8_t *row = &w->cells[t][y % TILE * TILE];
        for (int i = 0; i < end - begin; ++i) {
            int col = direction > 0 ? begin + i : end - 1 - i;
            uint8_t c = row[col];
            if (c < GRAIN)
                continue;
            int x = tx * TILE + col, p = y * ROOM_W + x;
            if (w->visited[p])
                continue;
            if ((pass == FALL && (c == GRAIN || sim_is_liquid(c))) ||
                (pass == RISE && c >= SMOKE && c <= NEW_SMOKE))
                move(w, x, y, c, side);
            else if (pass == SPREAD && sim_is_liquid(c)) {
                flow(w, x, y, -direction, c);
                flow(w, x, y, direction, c);
            } else if (pass == PRESSURE && sim_is_liquid(c) && sim_is_solid(sim_at(w, x, y - 1)))
                equalize(w, p, sim_physics(c));
            else if (pass == HEAT && (c == EMBER || c >= FIRE))
                react(w, x, y, c, wood_nearby);
        }
    }
}

void sim_clear_blocks(ScratchBlocks *blocks, void *entries, size_t stride) {
    size_t bytes = BLOCK_CELLS * stride;
    for (int i = 0; i < BLOCK_WORDS; ++i) {
        WorkSet dirty = blocks->words[i];
        while (dirty) {
            int block = i * 64 + work_pop(&dirty);
            memset((uint8_t *)entries + block * bytes, 0, bytes);
        }
        blocks->words[i] = 0;
    }
}

// Test each band on entry, after any writes from earlier rows. Without
// a source anywhere in the band, no scan within it can produce one.
static bool has_source(const World *w, int band, enum Pass pass) {
    for (int i = band * COLS; i < (band + 1) * COLS; ++i) {
        const TileInfo *tile = &w->tiles[i];
        int count = pass == HEAT ? tile->hot : pass == RISE ? tile->smoke : tile->mobile;
        if (count && !sim_marked(&w->blocked, i))
            return true;
    }
    return false;
}

static void sweep(World *w, enum Pass pass, bool full) {
    // Pressure shares the fall marks. Only submerged ceilings can start a search.
    if (pass != PRESSURE)
        sim_clear_visits(w);
    TileSet sources = pass == HEAT && !full ? wood_spread_sources(w) : (TileSet){0};
    for (int band = 0; band < ROWS; ++band) {
        int row = pass == RISE ? band : ROWS - 1 - band;
        if (!full && !has_source(w, row, pass))
            continue;
        for (int line = 0; line < TILE; ++line) {
            int y = row * TILE + (pass == RISE ? line : TILE - 1 - line);
            if (pass == PRESSURE && !y)
                break;
            scan_row(w, y, pass, full, pass == HEAT ? &sources : NULL);
            if (pass == FALL)
                scan_row(w, y, SPREAD, full, NULL);
        }
    }
}

_Static_assert(TILE == 64, "one 64-bit mask per tile row");

// Pop the lowest tile ID. The caller tracks the remaining count.
static int pop_tile(TileSet *set) {
    for (int i = 0; i < TILE_WORDS; ++i)
        if (set->words[i])
            return i * 64 + work_pop(&set->words[i]);
    return TILES;
}

static TileSet tile_slice(TileSet ready, unsigned count, uint64_t round, unsigned limit) {
    if (count <= limit)
        return ready;
    unsigned skip = work_start(count, round, limit);
    TileSet tail = ready, selected = {0};
    for (unsigned i = 0; i < skip; ++i)
        pop_tile(&tail);
    for (unsigned i = 0; i < limit; ++i) {
        if (skip + i == count)
            tail = ready;
        sim_mark(&selected, pop_tile(&tail));
    }
    return selected;
}

// SplitMix64 keyed by a stable index. Each job can draw independently
// even when the work budget skips its neighbors.
uint64_t sim_random_word(uint64_t seed, uint64_t index) {
    uint64_t v = seed + (index + 1) * UINT64_C(0x9e3779b97f4a7c15);
    v = (v ^ (v >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    v = (v ^ (v >> 27)) * UINT64_C(0x94d049bb133111eb);
    return v ^ (v >> 31);
}

static void stain_row(World *w, int t, int row, int limit) {
    int y = t / COLS * TILE + row;
    // An odd stride visits all 64 columns and spaces out the early
    // stamps when a long wall exhausts the budget.
    for (int i = 0; i < TILE && w->stains < limit; ++i) {
        int col = i * 25 % TILE;
        if (w->cells[t][row * TILE + col] != BLOOD)
            continue;
        int x = t % COLS * TILE + col;
        for (int d = 0; d < 4 && w->stains < limit; ++d) {
            int a = x + dx[d], b = y + dy[d];
            if (sim_is_solid(sim_at(w, a, b)))
                sim_stain(w, a, b);
        }
    }
}

// Droplets and sweeping props stamp their actual impacts first. Spend the
// remaining cosmetic budget on changed grid rows and discard stale requests.
static void stain_contacts(World *w) {
    TileSet ready = {0};
    for (int t = 0; t < TILES; ++t)
        if (!sim_marked(&w->blocked, t) && w->stain_rows[t] && w->tiles[t].liquids[BLOOD - WATER])
            sim_mark(&ready, t);
    // Changes can recur only on even ticks. Vary the starting rank
    // independently of that cadence and share the budget across tiles.
    uint64_t sample = sim_random_word(w->seed, w->tick);
    TileSet jobs = tile_slice(ready, sim_count(&ready), sample, STAIN_TILES);
    for (int remaining = sim_count(&jobs); remaining && w->stains < STAIN_LIMIT; --remaining) {
        int limit = w->stains + (STAIN_LIMIT - w->stains + remaining - 1) / remaining;
        int t = pop_tile(&jobs);
        WorkSet rows = work_slice(w->stain_rows[t], sim_random_word(sample, t), STAIN_ROWS);
        while (rows && w->stains < limit)
            stain_row(w, t, work_pop(&rows), limit);
    }
    memset(w->stain_rows, 0, sizeof w->stain_rows);
}

static bool has_liquid(const World *w, int t, uint8_t liquid, bool full) {
    if (sim_marked(&w->blocked, t))
        return false;
    if (full)
        return memchr(w->cells[t], liquid, TILE * TILE) != NULL;
    return w->tiles[t].liquids[liquid - WATER] != 0;
}

// A pair belongs to the tile containing its left or top cell. Either
// liquid can own the first cell, including at a tile seam.
static void mixing_tiles(const World *w, uint8_t a, uint8_t b, bool full, TileSet *jobs) {
    for (int t = 0; t < TILES; ++t) {
        bool first = has_liquid(w, t, a, full);
        bool second = has_liquid(w, t, b, full);
        if (!first && !second)
            continue;
        uint8_t other = first ? b : a;
        if ((first && second) || (t % COLS < COLS - 1 && has_liquid(w, t + 1, other, full)) ||
            (t < TILES - COLS && has_liquid(w, t + COLS, other, full)))
            sim_mark(jobs, t);
    }
}

static void diffuse_tile(World *w, int t, int phase, uint64_t random) {
    bool vertical = phase >= 2;
    int parity = phase % 2;
    for (int line = 0; line < TILE; ++line) {
        // Matching set bits in both halves select each pair with probability 1/4.
        uint64_t bits = sim_random_word(random, t * TILE + line);
        WorkSet pairs = bits & (bits >> 32);
        while (pairs) {
            int start = 2 * work_pop(&pairs) + parity;
            int x = t % COLS * TILE + (vertical ? line : start);
            int y = t / COLS * TILE + (vertical ? start : line);
            uint8_t c = sim_at(w, x, y);
            if (!sim_is_liquid(c))
                continue;
            int a = x + !vertical, b = y + vertical;
            uint8_t dest = sim_at(w, a, b);
            if (dest == c || density(dest) != density(c))
                continue;
            sim_write(w, x, y, dest);
            sim_write(w, a, b, c);
        }
    }
}

// Pair adjacent cells along one axis with even or odd starting positions.
// The four phases cover each edge once per round. Disjoint pairs avoid
// scan-order bias and prevent a unit from moving twice during a pass.
static void diffuse_liquids(World *w, bool full) {
    if (w->tick % MIX_INTERVAL)
        return;
    TileSet jobs = {0};
    for (int a = WATER + 1; a <= OIL; ++a)
        for (int b = WATER; b < a; ++b)
            if (density(a) == density(b))
                mixing_tiles(w, a, b, full, &jobs);
    unsigned count = sim_count(&jobs);
    if (!count)
        return;
    uint64_t pass = w->tick / MIX_INTERVAL - 1;
    uint64_t round = pass / 4;
    int phase = (pass ^ sim_random_word(w->seed, round)) & 3;
    uint64_t random = sim_mix(w->seed, w->tick);
    jobs = tile_slice(jobs, count, round, MIX_TILES);
    for (unsigned i = sim_count(&jobs); i; --i)
        diffuse_tile(w, pop_tile(&jobs), phase, random);
}

int sim_view_left(const Player *p) {
    // Keep all five spawn points in the original framing.
    int x = p->x / SUBCELL + PLAYER_W / 2 - (VIEW_W / 2 + 32);
    return x < 0 ? 0 : x > ROOM_W - VIEW_W ? ROOM_W - VIEW_W : x;
}

TileRect sim_rect(int left, int top, int right, int bottom) {
    if (left > right || top > bottom || right < 0 || bottom < 0 || left >= ROOM_W || top >= ROOM_H)
        return (TileRect){0};
    return (TileRect){left < 0 ? 0 : left / TILE, top < 0 ? 0 : top / TILE,
                      right >= ROOM_W ? COLS : right / TILE + 1,
                      bottom >= ROOM_H ? ROWS : bottom / TILE + 1};
}

bool sim_include(TileSet *tiles, TileRect rect) {
    bool grew = false;
    for (int row = rect.top; row < rect.bottom; ++row)
        for (int col = rect.left; col < rect.right; ++col) {
            int t = row * COLS + col;
            grew |= !sim_marked(tiles, t);
            sim_mark(tiles, t);
        }
    return grew;
}

TileSet sim_active_tiles(const World *w) {
    TileSet active = {0};
    for (int t = 0; t < TILES; ++t)
        if (!w->activity.limited || w->activity.remaining[t])
            sim_mark(&active, t);
    return active;
}

// Use committed positions and sealed inputs on every replica. A queued stamp
// can outlive its original view. Include its target before any interaction.
static void activate(World *w, const Frame *frame) {
    TileSet near = {0}, cuts = {0};
    const int margin = GUARD * TILE;
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!in.radius)
            continue;
        const Player *p = &w->players[i];
        int left = sim_view_left(p);
        int feet = p->spawned ? p->y / SUBCELL + PLAYER_H : SURFACE_Y + SPAWN_FLOOR;
        int top = feet - PLAYER_H / 2 - VIEW_H / 2;
        sim_include(&near, sim_rect(left - margin, top - margin, left + VIEW_W - 1 + margin,
                                    top + VIEW_H - 1 + margin));
        // Local actions use the player's position. Cosmetic brushes can
        // change a paused surface without advancing any timers or bodies.
        if (in.tool == DIG) {
            int x = p->spawned ? p->x / SUBCELL + PLAYER_W / 2 : spawn_centers[i];
            int y = feet + DIG_DEPTH;
            sim_include(&cuts,
                        sim_rect(x - DIG_RADIUS, y - DIG_RADIUS, x + DIG_RADIUS, y + DIG_RADIUS));
        } else if (frame_places_prop(in.tool)) {
            sim_include(&near, sim_rect(in.x - 2 * TILE, in.y - 2 * TILE, in.x + 2 * TILE,
                                        in.y + 2 * TILE));
        } else if ((in.tool >= POUR_SAND && in.tool <= CUT) || in.tool == POUR_BLOOD ||
                   in.tool == GRAB || in.tool == DRAG || in.tool == TOSS) {
            TileRect target = sim_rect(in.x - MAX_RADIUS, in.y - MAX_RADIUS, in.x + MAX_RADIUS,
                                       in.y + MAX_RADIUS);
            sim_include(&near, target);
            if (in.tool == ERASE || in.tool == CUT)
                sim_include(&cuts, target);
        }
    }
    TileSet previous = {0}, active = {0};
    for (int t = 0; t < TILES; ++t) {
        uint8_t *remaining = &w->activity.remaining[t];
        if (*remaining)
            sim_mark(&previous, t);
        if (sim_marked(&near, t))
            *remaining = GRACE + 1;
        else if (*remaining)
            --*remaining;
        if (*remaining)
            sim_mark(&active, t);
    }
    if (w->rigid)
        rigid_activate(w, &active, &cuts);
    for (int t = 0; t < TILES; ++t) {
        bool open = sim_marked(&active, t);
        if (!open)
            sim_mark(&w->blocked, t);
        else if (!w->activity.remaining[t])
            w->activity.remaining[t] = 1; // Reevaluate swept prop bounds next tick.
        if (open == sim_marked(&previous, t))
            continue;
        // Fall and spread inspect the neighboring rows of each dirty span.
        int left = t % COLS * TILE, top = t / COLS * TILE;
        for (int y = top; y < top + TILE; ++y)
            include(&w->dirty[y], left, left + TILE);
    }
}

static bool step(World *w, const Frame *frame, bool full_scan, unsigned external, bool station) {
    if (w->tick == UINT64_MAX || frame->tick != w->tick + 1)
        return false;
    // Tests and local tools can supply frames directly. Reject the whole frame
    // before any player changes the grid.
    for (int i = 0; i < PLAYERS; ++i)
        if (!frame_valid_slot(frame->slots[i]))
            return false;
    uint16_t damage[PLAYERS];
    for (int i = 0; i < PLAYERS; ++i)
        damage[i] = w->players[i].damage;
    ++w->tick;
    memset(&w->work, 0, sizeof w->work);
    w->transfers = (Transfers){0};
    w->stains = 0;
    if (w->rigid)
        rigid_begin(w);
    // A station's right wall needs a collider in the adjacent tile.
    if (station)
        sim_include(&w->blocked, sim_rect(STATION_W + TILE, 0, ROOM_W - 1, ROOM_H - 1));
    if (w->activity.limited)
        activate(w, frame);
    detonate(w, full_scan);
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!edit(w, in, i, (external >> i) & 1, station))
            return false;
        if (frame_places_prop(in.tool) && !rigid_spawn(w, in))
            return false;
    }
    if (w->rigid && !rigid_prepare(w, frame))
        return false;
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (in.tool == KICK && !rigid_kick(w, i, player_faces_left(&w->players[i], in.controls)))
            return false;
    }
    // Coverage is separate from the grid. Removing a prop can open a
    // drain without changing a single material byte.
    for (int t = 0; t < TILES; ++t) {
        if (!sim_marked(&w->last_props, t) && !sim_marked(&w->prop_tiles, t))
            continue;
        int x = t % COLS * TILE, top = t / COLS * TILE;
        for (int y = top; y < top + TILE; ++y)
            include(&w->dirty[y], x, x + TILE);
    }
    w->last_props = w->prop_tiles;
    memset(w->next, 0, sizeof w->next);
    sweep(w, FALL, full_scan);
    memcpy(w->dirty, w->next, sizeof w->dirty);
    sweep(w, PRESSURE, full_scan);
    sweep(w, RISE, full_scan);
    sweep(w, HEAT, full_scan);
    if (w->rigid && !rigid_step(w))
        return false;
    diffuse_liquids(w, full_scan);
    stain_contacts(w);
    unsigned landings = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        Player *player = &w->players[i];
        if (!player->spawned || sim_blocked(w, player->x / SUBCELL, player->y / SUBCELL))
            continue;
        if (player_step(player, w, frame->slots[i]))
            landings |= 1u << i;
        for (int point = damage[i]; point < player->damage; ++point)
            if (!rigid_bleed(w, i))
                return false;
    }
    if (w->rigid && !rigid_impacts(w, landings))
        return false;
    w->blocked = (TileSet){0};
    memcpy(w->previous, frame->slots, sizeof w->previous);
    sim_commit(w, full_scan);
    return true;
}

bool sim_step(World *w, const Frame *frame, bool full_scan) {
    return step(w, frame, full_scan, 0, false);
}

bool sim_step_station(World *w, const Frame *frame, bool full_scan, unsigned external) {
    return step(w, frame, full_scan, external, true);
}
