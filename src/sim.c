#include "sim.h"
#include "player.h"

#include <stdlib.h>
#include <string.h>

enum { FLOW_RATE = 5, PRESSURE_RATE = 12, BLAST_RADIUS = 4 };

static const uint8_t paint[TOGGLE_FLIGHT + 1] = {
    [POUR_SAND] = GRAIN, [POUR_WATER] = WATER, [BUILD_ROCK] = ROCK, [BUILD_WOOD] = WOOD,
    [IGNITE] = NEW_FIRE, [POUR_OIL] = OIL,     [ERASE] = AIR,       [CUT] = AIR,
};
static const int dx[] = {0, -1, 1, 0}, dy[] = {-1, 0, 0, 1};

static uint64_t mix(uint64_t hash, uint64_t word) {
    hash = (hash ^ word) * UINT64_C(1099511628211);
    return hash ^ (hash >> 31);
}

uint64_t sim_fingerprint(void) {
    // Bump the rules revision for changes to traversal, generation or interactions.
    uint64_t hash = 8;
    const unsigned config[] = {ROOM_W,     ROOM_H,    TILE,          HZ,           PLAYERS,
                               MAX_RADIUS, EMBER,     SMOKE,         NEW_SMOKE,    FIRE,
                               NEW_FIRE,   FLOW_RATE, PRESSURE_RATE, BLAST_RADIUS, SUBCELL,
                               PLAYER_W,   PLAYER_H};
    for (size_t i = 0; i < sizeof config / sizeof *config; ++i)
        hash = mix(hash, config[i]);
    for (size_t i = 0; i < sizeof paint; ++i)
        hash = mix(hash, paint[i]);
    return hash;
}

static void commit(World *w, bool full) {
    uint64_t hash = mix(mix(sim_fingerprint(), w->seed), w->tick);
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
                h = mix(h, word);
            }
            tile->hash = h;
            tile->dirty = false;
        }
        hash = mix(hash, tile->hash);
        w->active += tile->mobile + tile->wood + tile->hot + tile->fuses;
    }
    for (int i = 0; i < PLAYERS; ++i) {
        uint8_t bytes[PLAYER_BYTES];
        player_encode(bytes, sizeof bytes, &w->players[i]);
        hash = mix(hash, frame_get(bytes, sizeof bytes));
    }
    w->digest = hash;
}

static void count(TileInfo *tile, uint8_t cell, int delta) {
    if (cell == WOOD)
        tile->wood += delta;
    if (cell == FUSE)
        tile->fuses += delta;
    if (cell == GRAIN || cell == WATER || cell == OIL || (cell >= SMOKE && cell <= NEW_SMOKE))
        tile->mobile += delta;
    if (cell == EMBER || cell >= FIRE)
        tile->hot += delta;
    tile->dirty = true;
}

bool sim_restore(World *w, uint64_t seed, uint64_t tick) {
    w->seed = seed;
    w->tick = tick;
    memset(w->tiles, 0, sizeof w->tiles);
    for (int t = 0; t < TILES; ++t)
        for (int i = 0; i < TILE * TILE; ++i) {
            uint8_t c = w->cells[t][i];
            if (c > NEW_FIRE)
                return false;
            count(&w->tiles[t], c, 1);
        }
    commit(w, true);
    return true;
}

static bool inside(int x, int y) {
    return (unsigned)x < ROOM_W && (unsigned)y < ROOM_H;
}

static uint8_t at(const World *w, int x, int y) {
    return inside(x, y) ? w->cells[sim_tile(x, y)][sim_index(x, y)] : ROCK;
}

static void set(World *w, int x, int y, uint8_t c) {
    int t = sim_tile(x, y);
    uint8_t *old = &w->cells[t][sim_index(x, y)];
    if (*old == c)
        return;
    count(&w->tiles[t], *old, -1);
    count(&w->tiles[t], c, 1);
    *old = c;
}

static void box(World *w, int x, int y, int width, int height, uint8_t c) {
    for (int j = y; j < y + height; ++j)
        for (int i = x; i < x + width; ++i)
            set(w, i, j, c);
}

void sim_init(World *w, uint64_t seed) {
    memset(w, 0, sizeof *w);
    w->seed = seed;
    // A suspended sluice, two catch basins, and an open hopper.
    box(w, 0, 369, 640, 15, ROCK);
    box(w, 0, 315, 134, 54, ROCK);
    box(w, 510, 315, 130, 54, ROCK);
    box(w, 32, 129, 157, 9, ROCK);
    box(w, 32, 76, 8, 53, ROCK);
    for (int x = 41; x < 185; ++x) {
        int h = 59 - abs(x - 108) * 4 / 5;
        if (h > 0)
            box(w, x, 129 - h, 1, h, GRAIN);
    }
    box(w, 156, 226, 100, 8, ROCK);
    box(w, 385, 226, 100, 8, ROCK);
    box(w, 251, 46, 9, 86, ROCK);
    box(w, 380, 46, 9, 86, ROCK);
    box(w, 260, 67, 120, 56, WATER);
    box(w, 260, 123, 120, 9, WOOD);
    box(w, 457, 112, 151, 9, ROCK);
    box(w, 457, 71, 8, 41, ROCK);
    box(w, 600, 71, 8, 41, ROCK);
    box(w, 465, 84, 135, 28, WATER);
    box(w, 134, 347, 376, 22, WATER);
    box(w, 279, 313, 82, 56, ROCK);
    box(w, 291, 310, 58, 3, EMBER);
    box(w, 492, 260, 8, 55, ROCK);
    box(w, 500, 306, 72, 9, ROCK);
    for (int x = 0; x < 119; ++x)
        box(w, x, 315 - (119 - x) / 2, 1, (119 - x) / 2, GRAIN);
    // Start with grains spilling over the lip.
    box(w, 172, 98, 30, 31, GRAIN);
    commit(w, true);
}

static void edit(World *w, Input in, int slot) {
    Player *player = &w->players[slot];
    if (!in.radius)
        return;
    if (!player->spawned) {
        // Stagger the five starting positions across the gate.
        const int centers[PLAYERS] = {306, 334, 320, 292, 348};
        player->x = (centers[slot] - PLAYER_W / 2) * SUBCELL;
        player->y = (123 - PLAYER_H) * SUBCELL;
        player->spawned = true;
    }
    if (in.tool == IDLE || in.tool == JUMP || in.tool == TOGGLE_FLIGHT)
        return;
    if (in.tool == DIG) {
        in.x = player->x / SUBCELL + PLAYER_W / 2;
        in.y = player->y / SUBCELL + PLAYER_H + 4;
        in.tool = ERASE;
        in.radius = 6;
    }
    int r = in.tool == CUT ? MAX_RADIUS : in.radius;
    for (int y = in.y - r; y <= in.y + r; ++y)
        for (int x = in.x - r; x <= in.x + r; ++x) {
            int a = x - in.x, b = y - in.y;
            if (!inside(x, y) || a * a + b * b > r * r)
                continue;
            uint8_t old = at(w, x, y);
            if (old == OIL && in.tool == IGNITE)
                set(w, x, y, FUSE);
            else if (old == AIR || in.tool == ERASE || in.tool == CUT ||
                     (in.tool == IGNITE && old == WOOD))
                set(w, x, y, paint[in.tool]);
        }
}

// FUSE cells are the persistent next-tick queue. Freeze its membership before
// blasting in row-major order. Each cell can be queued at most once, so even
// a room full of fuel fits in the component scratch array.
static void detonate(World *w, bool full) {
    int n = 0;
    for (int y = 0; y < ROOM_H; ++y)
        for (int x = 0; x < ROOM_W; x += TILE) {
            if (!full && !w->tiles[sim_tile(x, y)].fuses)
                continue;
            for (int i = x; i < x + TILE; ++i)
                if (at(w, i, y) == FUSE)
                    w->component[n++] = y * ROOM_W + i;
        }
    for (int i = 0; i < n; ++i) {
        int cx = w->component[i] % ROOM_W, cy = w->component[i] / ROOM_W;
        for (int b = -BLAST_RADIUS; b <= BLAST_RADIUS; ++b)
            for (int a = -BLAST_RADIUS; a <= BLAST_RADIUS; ++a) {
                int x = cx + a, y = cy + b;
                if (!inside(x, y) || a * a + b * b > BLAST_RADIUS * BLAST_RADIUS)
                    continue;
                uint8_t c = at(w, x, y);
                if (c == OIL)
                    set(w, x, y, FUSE);
                else if (c == ROCK || c == GRAIN)
                    set(w, x, y, AIR);
                else if (c == WOOD || c == AIR)
                    set(w, x, y, NEW_FIRE);
            }
        set(w, cx, cy, NEW_FIRE);
    }
}

// A connected plank can drop one row as a unit. Any stone anchor or non-gaseous
// landing cell supports it. Clear the whole source before claiming destinations.
static void plank(World *w, int start) {
    int n = 1;
    w->component[0] = start;
    w->visited[start] = 1;
    bool supported = false;
    for (int i = 0; i < n; ++i) {
        int p = w->component[i];
        for (int d = 0; d < 4; ++d) {
            int x = p % ROOM_W + dx[d], y = p / ROOM_W + dy[d];
            uint8_t c = at(w, x, y);
            int q = y * ROOM_W + x;
            if (c == WOOD && w->visited[q] == 2)
                supported = true;
            if (c == WOOD && !w->visited[q]) {
                w->visited[q] = 1;
                w->component[n++] = q;
            }
            // Smoke dissipates on impact and cannot support a falling plank.
            bool gas = c >= SMOKE && c <= NEW_SMOKE;
            if (c == ROCK || (d == 3 && c != AIR && c != WOOD && !gas))
                supported = true;
        }
    }
    if (supported)
        return;
    for (int i = 0; i < n; ++i) {
        int p = w->component[i];
        set(w, p % ROOM_W, p / ROOM_W, AIR);
    }
    for (int i = 0; i < n; ++i) {
        int p = w->component[i] + ROOM_W;
        set(w, p % ROOM_W, p / ROOM_W, WOOD);
        w->visited[p] = 2;
    }
}

static bool solid(uint8_t c) {
    return c == ROCK || c == WOOD;
}

static bool is_liquid(uint8_t c) {
    return c == WATER || c == OIL;
}

// Relative weights in integer units, shared by settling and pressure.
static int density(uint8_t c) {
    return c == WATER ? 5 : c == OIL ? 4 : 0;
}

static bool displaces(uint8_t c, uint8_t dest) {
    return is_liquid(dest) && (c == GRAIN || density(c) > density(dest));
}

static void move(World *w, int x, int y, uint8_t c, int side) {
    bool smoke = c >= SMOKE;
    if (smoke) {
        c = c == SMOKE ? AIR : c - 1;
        set(w, x, y, c);
        if (!c)
            return;
    }
    int offsets[] = {0, side, -side, side, -side};
    for (int i = 0; i < (smoke ? 5 : 3); ++i) {
        int a = x + offsets[i], b = y + (i >= 3 ? 0 : smoke ? -1 : 1);
        uint8_t dest = at(w, a, b);
        bool displace = (!smoke && dest >= SMOKE && dest <= NEW_SMOKE) || displaces(c, dest);
        if (dest != AIR && !displace)
            continue;
        // A diagonal gap between two touching solid corners is sealed.
        if (a != x && b != y && solid(at(w, x, b)) && solid(at(w, a, y)))
            continue;
        int q = b * ROOM_W + a;
        if (displace && w->visited[q])
            continue;
        if (dest == WATER) {
            // Water drag delays about one in four swaps. Stagger by cell and
            // tick to break up wide sheets of submerged sand.
            uint64_t sample = mix(mix(w->seed, w->tick), q) * UINT64_C(11400714819323198485);
            if ((sample >> 62) == 0)
                return;
        }
        set(w, x, y, dest);
        set(w, a, b, c);
        w->visited[q] = 1;
        if (displace)
            w->visited[y * ROOM_W + x] = 1;
        return;
    }
}

// Shift a row into air or a lighter liquid. Return displaced liquid to the
// source and reserve both endpoints so the same unit cannot shift twice.
static void flow(World *w, int x, int y, int direction, uint8_t liquid) {
    int edge = x + direction;
    for (int source = x; abs(edge - x) <= FLOW_RATE; source -= direction) {
        uint8_t dest = at(w, edge, y);
        if ((dest != AIR && !displaces(liquid, dest)) || w->visited[y * ROOM_W + edge])
            return;
        uint8_t supply = at(w, source, y);
        if (!is_liquid(supply) || w->visited[y * ROOM_W + source])
            return;
        uint8_t above = at(w, source, y - 1);
        if (dest != AIR) {
            // Exchange with the layer above, so every submerged shift lifts
            // lighter liquid. Same-height swaps can churn indefinitely.
            if (supply != liquid)
                return;
            if (above != liquid || w->visited[(y - 1) * ROOM_W + source])
                continue;
        } else if (above != supply && !displaces(supply, above)) {
            // Keep the last shallow layer feeding a drain. Pull from the tail
            // only when a one-cell shift puts the front back on the lip.
            if (is_liquid(at(w, source - direction, y)) || edge != x + direction)
                continue;
            int drop = edge + direction;
            if (!solid(at(w, edge, y + 1)) || at(w, drop, y) != AIR || at(w, drop, y + 1) != AIR)
                return;
        }
        int from = dest == AIR ? y : y - 1;
        set(w, source, from, dest);
        set(w, edge, y, supply);
        w->visited[from * ROOM_W + source] = 1;
        w->visited[y * ROOM_W + edge] = 1;
        uint8_t below = at(w, edge, y + 1);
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
    while (top > 0 && displaces(liquid, at(w, x, top - 1))) {
        --top;
        if (w->visited[top * ROOM_W + x])
            return;
        pressure += density(at(w, x, top));
    }
    if (top && at(w, x, top - 1) != AIR)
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
    w->visited[start] = 1;
    for (int i = 0; i < n; ++i) {
        int p = w->component[i];
        int x = p % ROOM_W, y = p / ROOM_W;
        if (at(w, x, y - 1) != liquid)
            measure(w, x, y, liquid, &high, &low);
        for (int d = 0; d < 4; ++d) {
            int a = x + dx[d], b = y + dy[d], q = b * ROOM_W + a;
            if (at(w, a, b) == liquid && !w->visited[q]) {
                w->visited[q] = 1;
                w->component[n++] = q;
            }
        }
    }
    if (high.pressure - low.pressure <= density(liquid))
        return;
    for (int i = 0; i < high.count && i < low.count; ++i) {
        Column from = high.columns[i], to = low.columns[i];
        if (from.top < from.y)
            set(w, from.x, from.y, at(w, from.x, from.top));
        set(w, from.x, from.top, AIR);
        if (to.top < to.y) {
            set(w, to.x, to.top - 1, at(w, to.x, to.y - 1));
            w->visited[(to.top - 1) * ROOM_W + to.x] = 1;
        }
        set(w, to.x, to.y - 1, liquid);
        w->visited[(to.y - 1) * ROOM_W + to.x] = 1;
    }
}

static void react(World *w, int x, int y, uint8_t c) {
    for (int d = 0; d < 4; ++d) {
        int a = x + dx[d], b = y + dy[d];
        if (at(w, a, b) == WATER) {
            set(w, x, y, AIR);
            set(w, a, b, NEW_SMOKE);
            return;
        }
    }
    for (int d = 0; d < 4; ++d) {
        int a = x + dx[d], b = y + dy[d];
        if (at(w, a, b) == OIL)
            set(w, a, b, FUSE);
    }
    // Stagger ignition. Fresh flames cannot propagate until the next tick.
    if ((w->tick + w->seed + x + 3 * y) % 6 == 0)
        for (int d = 0; d < 4; ++d) {
            int a = x + dx[d], b = y + dy[d];
            uint8_t next = at(w, a, b);
            if (next == WOOD || (c == EMBER && d == 0 && next == AIR)) {
                // Vary the hearth's flame cycle by column so the entire fire
                // doesn't expire together.
                uint8_t life = c == EMBER ? NEW_FIRE - (x * 13 + w->tick / 6) % 25 : NEW_FIRE;
                set(w, a, b, life);
                w->visited[b * ROOM_W + a] = 1;
            }
        }
    if (c != EMBER)
        set(w, x, y, c == FIRE ? NEW_SMOKE : c - 1);
}

enum Pass { SUPPORT, FALL, SPREAD, PRESSURE, RISE, HEAT };

// Traverse each world row continuously. Skipping empty tile spans must never
// change which neighbor gets first claim on a newly vacated cell.
static void scan_row(World *w, int y, enum Pass pass, bool full) {
    int direction = (w->tick & 1) ? 1 : -1;
    int side = ((mix(w->seed, w->tick) ^ y) & 1) ? -1 : 1;
    for (int k = 0; k < COLS; ++k) {
        int tx = direction > 0 ? k : COLS - 1 - k;
        int t = y / TILE * COLS + tx;
        const TileInfo *tile = &w->tiles[t];
        if (!full && !(pass == SUPPORT ? tile->wood : pass == HEAT ? tile->hot : tile->mobile))
            continue;
        const uint8_t *row = &w->cells[t][y % TILE * TILE];
        for (int i = 0; i < TILE; ++i) {
            int col = direction > 0 ? i : TILE - 1 - i;
            uint8_t c = row[col];
            if (c < WOOD)
                continue;
            int x = tx * TILE + col, p = y * ROOM_W + x;
            if (w->visited[p])
                continue;
            if (pass == SUPPORT && c == WOOD)
                plank(w, p);
            else if ((pass == FALL && (c == GRAIN || is_liquid(c))) ||
                     (pass == RISE && c >= SMOKE && c <= NEW_SMOKE))
                move(w, x, y, c, side);
            else if (pass == SPREAD && is_liquid(c)) {
                flow(w, x, y, -direction, c);
                flow(w, x, y, direction, c);
            } else if (pass == PRESSURE && is_liquid(c) && solid(at(w, x, y - 1)))
                equalize(w, p, c);
            else if (pass == HEAT && (c == EMBER || c >= FIRE))
                react(w, x, y, c);
        }
    }
}

static void sweep(World *w, enum Pass pass, bool full) {
    memset(w->visited, 0, sizeof w->visited);
    for (int line = 0; line < ROOM_H; ++line) {
        int y = pass == RISE ? line : ROOM_H - 1 - line;
        scan_row(w, y, pass, full);
        if (pass == FALL)
            scan_row(w, y, SPREAD, full);
    }
}

bool sim_step(World *w, const Frame *frame, bool full_scan) {
    if (w->tick == UINT64_MAX || frame->tick != w->tick + 1)
        return false;
    // Tests and local tools can supply frames directly. Reject the whole frame
    // before any player changes the grid.
    for (int i = 0; i < PLAYERS; ++i)
        if (!frame_valid_slot(frame->slots[i]))
            return false;
    ++w->tick;
    detonate(w, full_scan);
    for (int i = 0; i < PLAYERS; ++i)
        edit(w, frame->slots[i], i);
    sweep(w, SUPPORT, full_scan);
    sweep(w, FALL, full_scan);
    // Pressure shares the fall marks. Only submerged ceilings can start a search.
    for (int y = ROOM_H - 1; y > 0; --y)
        scan_row(w, y, PRESSURE, full_scan);
    sweep(w, RISE, full_scan);
    sweep(w, HEAT, full_scan);
    for (int i = 0; i < PLAYERS; ++i)
        if (w->players[i].spawned)
            player_step(&w->players[i], w, frame->slots[i]);
    commit(w, full_scan);
    return true;
}
