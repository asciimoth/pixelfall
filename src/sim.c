#include "sim.h"
#include "player.h"
#include "rigid.h"
#include "texture.h"

#include <stdlib.h>
#include <string.h>

enum {
    FLOW_RATE = 5,
    PRESSURE_RATE = 12,
    BLAST_RADIUS = 4,
    MIX_INTERVAL = 2,
    STAIN_TILES = 4,
    STAIN_ROWS = 4
};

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
    uint64_t hash = 36;
    const unsigned config[] = {ROOM_W,     ROOM_H,    TILE,          HZ,           PLAYERS,
                               MAX_RADIUS, EMBER,     SMOKE,         NEW_SMOKE,    FIRE,
                               NEW_FIRE,   FLOW_RATE, PRESSURE_RATE, BLAST_RADIUS, SUBCELL,
                               PLAYER_W,   PLAYER_H,  MIX_INTERVAL,  MIX_TILES};
    for (size_t i = 0; i < sizeof config / sizeof *config; ++i)
        hash = sim_mix(hash, config[i]);
    for (size_t i = 0; i < sizeof paint; ++i)
        hash = sim_mix(hash, paint[i]);
    return hash;
}

void sim_commit(World *w, bool full) {
    uint64_t hash = sim_mix(sim_mix(sim_fingerprint(), w->seed), w->tick);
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
            tile->hash = h;
            tile->dirty = false;
        }
        hash = sim_mix(hash, tile->hash);
        w->active += tile->mobile + tile->wood + tile->hot + tile->fuses;
    }
    for (int i = 0; i < PLAYERS; ++i) {
        uint8_t bytes[PLAYER_BYTES];
        player_encode(bytes, sizeof bytes, &w->players[i]);
        hash = sim_mix(hash, frame_get(bytes, sizeof bytes));
    }
    if (w->rigid) {
        hash = sim_mix(hash, rigid_digest(w));
        Transfers a = w->transfers;
        hash = sim_mix(sim_mix(sim_mix(hash, a.added), a.converted), a.removed);
        hash = sim_mix(sim_mix(sim_mix(hash, a.ejected), a.landed), a.spills);
    }
    w->digest = hash;
}

static void count(TileInfo *tile, int row, uint8_t cell, int delta) {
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
        tile->liquids[cell - WATER] += delta;
        if (sim_is_water(cell))
            tile->water_count[row] += delta;
    }
    tile->dirty = true;
}

bool sim_restore(World *w, uint64_t seed, uint64_t tick) {
    w->rigid = NULL;
    w->prop_tiles = 0;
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
            count(&w->tiles[t], i / TILE, c, 1);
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
    if (!inside(x, y))
        return ROCK;
    int t = sim_tile(x, y);
    if ((w->prop_tiles & (UINT64_C(1) << t)) && rigid_at_for(w, x, y, material))
        return ROCK;
    return w->cells[t][sim_index(x, y)];
}

uint8_t sim_at(const World *w, int x, int y) {
    return collision_at(w, x, y, AIR);
}

uint8_t sim_at_for(const World *w, int x, int y, uint8_t material) {
    return collision_at(w, x, y, material);
}

static bool solid(uint8_t c) {
    return c == ROCK || c == WOOD;
}

void sim_write(World *w, int x, int y, uint8_t c) {
    int t = sim_tile(x, y);
    uint8_t *old = &w->cells[t][sim_index(x, y)];
    if (*old == c)
        return;
    if (w->rigid && (*old == GRAIN || c == GRAIN || solid(*old) != solid(c)))
        rigid_update_cell(w, x, y, c);
    if (*old == ROCK)
        w->wall[t][sim_index(x, y)] = 0;
    count(&w->tiles[t], y % TILE, *old, -1);
    count(&w->tiles[t], y % TILE, c, 1);
    *old = c;
    if (c == BLOOD)
        work_add(&w->stain_rows[t], y % TILE);
    if (c == ROCK) {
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

// The roof, chimney and walls are solid rock regardless of the painted details.
static void house(World *w, int x, int y) {
    for (int row = 0; row < 19; ++row)
        box(w, x + 19 - row, y + row, 18 + 2 * row, 1, ROCK);
    box(w, x + 40, y + 1, 7, 11, ROCK);
    box(w, x, y + 19, HOUSE_W, 3, ROCK);
    box(w, x + 4, y + 22, HOUSE_W - 8, HOUSE_H - 22, ROCK);
    for (int j = 0; j < HOUSE_H; ++j)
        for (int i = 0; i < HOUSE_W; ++i)
            if (sim_at(w, x + i, y + j) == ROCK)
                w->wall[sim_tile(x + i, y + j)][sim_index(x + i, y + j)] = texture_house(i, j);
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
    house(w, 578, 315 - HOUSE_H);
    for (int x = 0; x < 119; ++x)
        box(w, x, 315 - (119 - x) / 2, 1, (119 - x) / 2, GRAIN);
    // Start with grains spilling over the lip.
    box(w, 172, 98, 30, 31, GRAIN);
    sim_commit(w, true);
}

static bool paint_surface(World *w, int x, int y, uint8_t texel) {
    if (!texel || !inside(x, y))
        return true;
    int t = sim_tile(x, y), k = sim_index(x, y);
    if (w->cells[t][k] == ROCK)
        w->wall[t][k] = texel;
    else if (w->rigid)
        return rigid_paint(w, x, y, texel);
    return true;
}

// Restrict the small splash to the struck surface. Paint never changes mass.
void sim_stain(World *w, int x, int y) {
    if (w->stains >= STAIN_LIMIT || !inside(x, y))
        return;
    int t = sim_tile(x, y), k = sim_index(x, y);
    if (w->cells[t][k] != ROCK) {
        if (w->rigid)
            rigid_stain(w, x, y);
        return;
    }
    if (w->wall[t][k] == BLOOD_INK)
        return;
    ++w->stains;
    w->wall[t][k] = BLOOD_INK;
    StainPixel pixels[STAIN_PIXELS];
    int count = texture_splatter(x, y, ROOM_W, ROOM_H, pixels);
    for (int i = 0; i < count; ++i) {
        int a = pixels[i].x, b = pixels[i].y;
        int tile = sim_tile(a, b), index = sim_index(a, b);
        if (w->cells[tile][index] == ROCK && w->wall[tile][index] != BLOOD_INK)
            w->wall[tile][index] = BLOOD_EDGE;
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

static bool edit(World *w, Input in, int slot) {
    Player *player = &w->players[slot];
    if (!in.radius)
        return true;
    if (!player->spawned) {
        // Stagger the five starting positions across the gate.
        const int centers[PLAYERS] = {306, 334, 320, 292, 348};
        player->x = (centers[slot] - PLAYER_W / 2) * SUBCELL;
        player->y = (123 - PLAYER_H) * SUBCELL;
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
        in.y = player->y / SUBCELL + PLAYER_H + 4;
        in.tool = ERASE;
        in.radius = 6;
    }
    int r = in.tool == CUT ? MAX_RADIUS : in.radius;
    bool erase = in.tool == CUT || in.tool == ERASE;
    uint8_t material = paint[in.tool];
    for (int y = in.y - r; y <= in.y + r; ++y)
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
    for (int y = 0; y < ROOM_H; ++y)
        for (int x = 0; x < ROOM_W; x += TILE) {
            if (!full && !w->tiles[sim_tile(x, y)].fuses)
                continue;
            for (int i = x; i < x + TILE; ++i)
                if (sim_at(w, i, y) == FUSE)
                    w->component[n++] = y * ROOM_W + i;
        }
    for (int i = 0; i < n; ++i) {
        int cx = w->component[i] % ROOM_W, cy = w->component[i] / ROOM_W;
        for (int b = -BLAST_RADIUS; b <= BLAST_RADIUS; ++b)
            for (int a = -BLAST_RADIUS; a <= BLAST_RADIUS; ++a) {
                int x = cx + a, y = cy + b;
                if (!inside(x, y) || a * a + b * b > BLAST_RADIUS * BLAST_RADIUS)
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

// Shift each vertical run by one row. Return the displaced liquid to
// the trailing cell, even when a column contains several separate runs.
// Anchors exclude room edges. Only unshifted wood has mark 1, so filling
// a one-cell gap cannot join two runs during the move.
static void shift_plank(World *w, int count, int direction) {
    for (int i = 0; i < count; ++i) {
        int p = w->component[i], x = p % ROOM_W, y = p / ROOM_W;
        if (w->visited[p] == 2 || w->visited[p - direction * ROOM_W] == 1)
            continue;
        int end = y;
        do {
            w->visited[end * ROOM_W + x] = 2;
            end += direction;
        } while (w->visited[end * ROOM_W + x] == 1);
        uint8_t displaced = sim_at(w, x, end);
        if (displaced >= SMOKE && displaced <= NEW_SMOKE) {
            displaced = AIR;
            ++w->transfers.removed;
        }
        sim_write(w, x, y, displaced);
        sim_write(w, x, end, WOOD);
        w->visited[end * ROOM_W + x] = 2;
    }
}

static void plank(World *w, int start) {
    int n = 1;
    w->component[0] = start;
    w->visited[start] = 1;
    bool anchored = false, blocked_above = false, supported = false;
    int runs = 0, water_above = 0, water_below = 0;
    for (int i = 0; i < n; ++i) {
        int p = w->component[i];
        for (int d = 0; d < 4; ++d) {
            int x = p % ROOM_W + dx[d], y = p / ROOM_W + dy[d];
            uint8_t c = sim_at_for(w, x, y, WOOD);
            int q = y * ROOM_W + x;
            if (c == ROCK || (c == WOOD && w->visited[q] == 2))
                anchored = true;
            if (c == WOOD && !w->visited[q]) {
                w->visited[q] = 1;
                w->component[n++] = q;
            }
            bool gas = c >= SMOKE && c <= NEW_SMOKE;
            if (d == 0 && c != WOOD) {
                ++runs;
                water_above += sim_is_water(c);
                blocked_above |= c != AIR && !sim_is_liquid(c) && !gas;
            }
            if (d == 3 && c != WOOD) {
                water_below += sim_is_water(c);
                supported |= c != AIR && c != OIL && !gas;
            }
        }
    }
    if (anchored)
        return;
    // Water above a falling gate alone cannot lift it. Requiring a
    // mostly submerged top keeps single drips from lifting a whole raft.
    if (!blocked_above && water_below * 2 > runs && water_above * 2 > runs)
        shift_plank(w, n, -1);
    else if (!supported)
        shift_plank(w, n, 1);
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
        if (a != x && b != y && solid(sim_at_for(w, x, b, c)) && solid(sim_at_for(w, a, y, c)))
            continue;
        int q = b * ROOM_W + a;
        if (displace && w->visited[q])
            continue;
        if (sim_is_water(dest)) {
            // Water drag delays about one in four swaps. Stagger by cell and
            // tick to break up wide sheets of submerged sand.
            uint64_t sample =
                sim_mix(sim_mix(w->seed, w->tick), q) * UINT64_C(11400714819323198485);
            if ((sample >> 62) == 0)
                return;
        }
        sim_write(w, x, y, dest);
        sim_write(w, a, b, c);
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
            if (!solid(sim_at(w, edge, y + 1)) || sim_at(w, drop, y) != AIR ||
                sim_at(w, drop, y + 1) != AIR)
                return;
        }
        int from = dest == AIR ? y : y - 1;
        sim_write(w, source, from, dest);
        sim_write(w, edge, y, supply);
        w->visited[from * ROOM_W + source] = 1;
        w->visited[y * ROOM_W + edge] = 1;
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
    w->visited[start] = 1;
    for (int i = 0; i < n; ++i) {
        int p = w->component[i];
        int x = p % ROOM_W, y = p / ROOM_W;
        if (sim_physics(sim_at(w, x, y - 1)) != liquid)
            measure(w, x, y, liquid, &high, &low);
        for (int d = 0; d < 4; ++d) {
            int a = x + dx[d], b = y + dy[d], q = b * ROOM_W + a;
            if (sim_physics(sim_at(w, a, b)) == liquid && !w->visited[q]) {
                w->visited[q] = 1;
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
            w->visited[(to.top - 1) * ROOM_W + to.x] = 1;
        }
        sim_write(w, to.x, to.y - 1, unit);
        w->visited[(to.y - 1) * ROOM_W + to.x] = 1;
    }
}

static WorkSet wood_spread_sources(const World *w) {
    WorkSet sources = 0;
    // Heat can consume grid wood but cannot add any. A source can only
    // reach wood in its own tile or across one of the four edges.
    for (int t = 0; t < TILES; ++t) {
        if (!w->tiles[t].hot)
            continue;
        if (w->tiles[t].wood || (t % COLS && w->tiles[t - 1].wood) ||
            (t % COLS < COLS - 1 && w->tiles[t + 1].wood) ||
            (t >= COLS && w->tiles[t - COLS].wood) || (t < TILES - COLS && w->tiles[t + COLS].wood))
            work_add(&sources, t);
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
        if (w->rigid && inside(a, b))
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
                w->visited[b * ROOM_W + a] = 1;
            }
        }
    if (c != EMBER)
        change(w, x, y, c == FIRE ? NEW_SMOKE : c - 1);
}

enum Pass { SUPPORT, FALL, SPREAD, PRESSURE, RISE, HEAT };

static bool skip_row(const World *w, int t, int y, enum Pass pass) {
    const TileInfo *tile = &w->tiles[t];
    if (pass == SUPPORT)
        return !tile->wood;
    if (pass == HEAT)
        return !tile->hot;
    if (pass == RISE)
        return !tile->smoke;
    if (!tile->mobile_count[y % TILE])
        return true;
    // A row full of water-density liquid has no interior horizontal outlet.
    // Check the cells beyond the span too, including diagonal fall paths.
    if (tile->water_count[y % TILE] != TILE)
        return false;
    int left = t % COLS * TILE;
    if (pass == PRESSURE) {
        int above = sim_tile(left, y - 1);
        return !(w->prop_tiles & (UINT64_C(1) << above)) &&
               w->tiles[above].water_count[(y - 1) % TILE] == TILE;
    }
    if (pass == FALL) {
        ++y;
        if (y == ROOM_H)
            return true;
        if (w->tiles[sim_tile(left, y)].water_count[y % TILE] != TILE)
            return false;
    }
    return (left == 0 || sim_is_water(sim_at(w, left - 1, y))) &&
           (left + TILE == ROOM_W || sim_is_water(sim_at(w, left + TILE, y)));
}

// Traverse each world row continuously. Skipping empty tile spans must never
// change which neighbor gets first claim on a newly vacated cell.
static void scan_row(World *w, int y, enum Pass pass, bool full, WorkSet wood_sources) {
    int direction = (w->tick & 1) ? 1 : -1;
    int side = ((sim_mix(w->seed, w->tick) ^ y) & 1) ? -1 : 1;
    for (int k = 0; k < COLS; ++k) {
        int tx = direction > 0 ? k : COLS - 1 - k;
        int t = y / TILE * COLS + tx;
        if (!full && skip_row(w, t, y, pass))
            continue;
        bool wood_nearby = (wood_sources >> t) & 1;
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
            else if ((pass == FALL && (c == GRAIN || sim_is_liquid(c))) ||
                     (pass == RISE && c >= SMOKE && c <= NEW_SMOKE))
                move(w, x, y, c, side);
            else if (pass == SPREAD && sim_is_liquid(c)) {
                flow(w, x, y, -direction, c);
                flow(w, x, y, direction, c);
            } else if (pass == PRESSURE && sim_is_liquid(c) && solid(sim_at(w, x, y - 1)))
                equalize(w, p, sim_physics(c));
            else if (pass == HEAT && (c == EMBER || c >= FIRE))
                react(w, x, y, c, wood_nearby);
        }
    }
}

static void sweep(World *w, enum Pass pass, bool full) {
    memset(w->visited, 0, sizeof w->visited);
    WorkSet wood_sources = pass == HEAT ? (full ? UINT64_MAX : wood_spread_sources(w)) : 0;
    for (int line = 0; line < ROOM_H; ++line) {
        int y = pass == RISE ? line : ROOM_H - 1 - line;
        scan_row(w, y, pass, full, wood_sources);
        if (pass == FALL)
            scan_row(w, y, SPREAD, full, 0);
    }
}

_Static_assert(TILES <= 64 && TILE == 64, "work sets require up to 64 tiles and 32 pairs per line");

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
            if (sim_at(w, a, b) == ROCK)
                sim_stain(w, a, b);
        }
    }
}

// Droplets and sweeping props stamp their actual impacts first. Spend the
// remaining cosmetic budget on changed grid rows and discard stale requests.
static void stain_contacts(World *w) {
    WorkSet ready = 0;
    for (int t = 0; t < TILES; ++t)
        if (w->stain_rows[t] && w->tiles[t].liquids[BLOOD - WATER])
            work_add(&ready, t);
    // Changes can recur only on even ticks. Vary the starting rank
    // independently of that cadence and share the budget across tiles.
    uint64_t sample = sim_random_word(w->seed, w->tick);
    WorkSet jobs = work_slice(ready, sample, STAIN_TILES);
    while (jobs && w->stains < STAIN_LIMIT) {
        int remaining = work_count(jobs);
        int limit = w->stains + (STAIN_LIMIT - w->stains + remaining - 1) / remaining;
        int t = work_pop(&jobs);
        WorkSet rows = work_slice(w->stain_rows[t], sim_random_word(sample, t), STAIN_ROWS);
        while (rows && w->stains < limit)
            stain_row(w, t, work_pop(&rows), limit);
    }
    memset(w->stain_rows, 0, sizeof w->stain_rows);
}

static bool has_liquid(const World *w, int t, uint8_t liquid, bool full) {
    if (full)
        return memchr(w->cells[t], liquid, TILE * TILE) != NULL;
    return w->tiles[t].liquids[liquid - WATER] != 0;
}

// A pair belongs to the tile containing its left or top cell. Either
// liquid can own the first cell, including at a tile seam.
static WorkSet mixing_tiles(const World *w, uint8_t a, uint8_t b, bool full) {
    WorkSet jobs = 0;
    for (int t = 0; t < TILES; ++t) {
        bool first = has_liquid(w, t, a, full);
        bool second = has_liquid(w, t, b, full);
        if (!first && !second)
            continue;
        uint8_t other = first ? b : a;
        if ((first && second) || (t % COLS < COLS - 1 && has_liquid(w, t + 1, other, full)) ||
            (t < TILES - COLS && has_liquid(w, t + COLS, other, full)))
            work_add(&jobs, t);
    }
    return jobs;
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
    WorkSet jobs = 0;
    for (int a = WATER + 1; a <= OIL; ++a)
        for (int b = WATER; b < a; ++b)
            if (density(a) == density(b))
                jobs |= mixing_tiles(w, a, b, full);
    if (!jobs)
        return;
    uint64_t pass = w->tick / MIX_INTERVAL - 1;
    uint64_t round = pass / 4;
    int phase = (pass ^ sim_random_word(w->seed, round)) & 3;
    uint64_t random = sim_mix(w->seed, w->tick);
    jobs = work_slice(jobs, round, MIX_TILES);
    while (jobs)
        diffuse_tile(w, work_pop(&jobs), phase, random);
}

bool sim_step(World *w, const Frame *frame, bool full_scan) {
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
    w->transfers = (Transfers){0};
    w->stains = 0;
    if (w->rigid)
        rigid_begin(w);
    detonate(w, full_scan);
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!edit(w, in, i))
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
    sweep(w, SUPPORT, full_scan);
    sweep(w, FALL, full_scan);
    // Pressure shares the fall marks. Only submerged ceilings can start a search.
    for (int y = ROOM_H - 1; y > 0; --y)
        scan_row(w, y, PRESSURE, full_scan, 0);
    sweep(w, RISE, full_scan);
    sweep(w, HEAT, full_scan);
    if (w->rigid && !rigid_step(w))
        return false;
    diffuse_liquids(w, full_scan);
    stain_contacts(w);
    unsigned landings = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        Player *player = &w->players[i];
        if (!player->spawned)
            continue;
        if (player_step(player, w, frame->slots[i]))
            landings |= 1u << i;
        for (int point = damage[i]; point < player->damage; ++point)
            if (!rigid_bleed(w, i))
                return false;
    }
    if (w->rigid && !rigid_impacts(w, landings))
        return false;
    memcpy(w->previous, frame->slots, sizeof w->previous);
    sim_commit(w, full_scan);
    return true;
}
