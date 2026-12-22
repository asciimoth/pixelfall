#include "sim.h"
#include "map.h"
#include "player.h"
#include "rigid.h"
#include "texture.h"

#include <stdlib.h>
#include <string.h>

enum {
    FLOW_RATE = 5,
    PRESSURE_RATE = 12,
    BLAST_RADIUS = 4,
    WOOD_IGNITION_ODDS = 24,
    FIRE_RISE_ODDS = 6,
    FIRE_LINGER_TICKS = 30,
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

uint64_t sim_fingerprint(void) {
    // Bump the rules revision for changes to traversal, generation or interactions.
    uint64_t hash = 74;
    const unsigned config[] = {ROOM_W,         ROOM_H,
                               TILE,           HZ,
                               PLAYERS,        MAX_RADIUS,
                               EMBER,          SMOKE,
                               NEW_SMOKE,      FIRE,
                               NEW_FIRE,       FLOW_RATE,
                               PRESSURE_RATE,  BLAST_RADIUS,
                               SUBCELL,        PLAYER_W,
                               PLAYER_H,       MIX_INTERVAL,
                               MIX_TILES,      VIEW_W,
                               VIEW_H,         GUARD,
                               GRACE,          WOOD_IGNITION_ODDS,
                               FIRE_RISE_ODDS, FIRE_LINGER_TICKS,
                               TMP_PROP_LIMIT, TMP_PROP_EVICTION_CHOICES};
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

static uint64_t hash_activity(const World *w) {
    uint64_t hash = sim_mix(sim_mix(sim_fingerprint(), w->seeds.game), w->tick);
    if (w->endless)
        hash = map_hash_pending(w, hash);
    if (w->activity.limited) {
        hash = sim_mix(hash, w->activity.mode);
        for (int i = 0; i < TILES; ++i)
            hash = sim_mix(hash, w->activity.remaining[i] | (unsigned)w->activity.wait[i] << 8);
    }
    return hash;
}

void sim_commit(World *w, bool full) {
    bool hash_state = w->hash_state;
    uint64_t hash = hash_state ? hash_activity(w) : 0;
    w->active = 0;
    for (int i = 0; i < TILES; ++i) {
        TileInfo *tile = &w->tiles[i];
        if (tile->dirty || full) {
            if (hash_state) {
                uint64_t h = UINT64_C(14695981039346656037);
                for (int j = 0; j < TILE * TILE; j += 8) {
                    uint64_t word;
                    memcpy(&word, &w->cells[i][j], 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
                    word = __builtin_bswap64(word);
#endif
                    h = sim_mix(h, word);
                }
                w->tile_hashes[i] = h;
            }
            sim_mark(&w->redraw, i);
            tile->dirty = false;
        }
        if (hash_state)
            hash = sim_mix(hash, w->tile_hashes[i]);
        if (!w->activity.limited || w->activity.remaining[i])
            w->active += tile->mobile + tile->hot + tile->fuses;
    }
    if (!hash_state)
        return;
    for (int i = 0; i < PLAYERS; ++i)
        hash = player_hash(hash, &w->players[i]);
    if (w->rigid) {
        uint64_t rigid = rigid_digest(w);
        hash = hash_transfers(sim_mix(hash, rigid), w->transfers);
    }
    w->digest = hash;
}

// Each material belongs to one plane. Toggle once on removal and once
// on insertion, including replacements within the same physical class.
static void count(World *w, int t, int row, int col, uint8_t cell, int delta) {
    TileInfo *tile = &w->tiles[t];
    WorkSet bit = UINT64_C(1) << col;
    if (cell == AIR)
        return;
    if (sim_is_solid(cell)) {
        w->rows.solid[t][row] ^= bit;
        if (cell == WOOD)
            tile->wood += delta;
    } else if (cell == GRAIN) {
        w->rows.grain[t][row] ^= bit;
        tile->mobile += delta;
    } else if (sim_is_liquid(cell)) {
        if (sim_is_water(cell))
            w->rows.water[t][row] ^= bit;
        else
            w->rows.oil[t][row] ^= bit;
        tile->liquids[cell - WATER] += delta;
        tile->mobile += delta;
    } else {
        w->rows.timed[t][row] ^= bit;
        if (cell == FUSE)
            tile->fuses += delta;
        else if (cell >= SMOKE && cell <= NEW_SMOKE) {
            tile->smoke += delta;
            tile->mobile += delta;
        } else
            tile->hot += delta;
    }
}

// Rebuild into cleared planes. Most rows in a generated or saved tile
// contain only air or only rock. Reduce a contiguous row before handling
// individual cells, including the validation required on checkpoint input.
static bool index_tile(World *w, int t, bool stain_blood) {
    for (int y = 0; y < TILE; ++y) {
        const uint8_t *row = &w->cells[t][y * TILE];
        uint8_t diff = 0;
        for (int x = 0; x < TILE; ++x)
            diff |= row[x] ^ row[0];
        if (!diff && (row[0] == AIR || row[0] == ROCK)) {
            if (row[0] == ROCK)
                w->rows.solid[t][y] = UINT64_MAX;
            continue;
        }
        for (int x = 0; x < TILE; ++x) {
            if (row[x] > NEW_FIRE)
                return false;
            count(w, t, y, x, row[x], 1);
            if (stain_blood && row[x] == BLOOD)
                work_add(&w->stain_rows[t], y);
        }
    }
    return true;
}

bool sim_restore(World *w, uint64_t seed, uint64_t tick) {
    return sim_resume(w, seed, tick, (Activity){0});
}

bool sim_resume(World *w, uint64_t seed, uint64_t tick, Activity activity) {
    return sim_resume_assets(w, seed, tick, activity, NULL);
}

bool sim_resume_assets(World *w, uint64_t seed, uint64_t tick, Activity activity,
                       const TextureCatalog *textures) {
    if (activity.mode > SLOW_CHUNKS || (!activity.limited && activity.mode != RESIDENT))
        return false;
    for (int i = 0; i < TILES; ++i)
        if (activity.remaining[i] > (activity.limited ? GRACE + 1 : 0) ||
            (activity.wait[i] && activity.mode == RESIDENT))
            return false;
    w->textures = textures;
    w->events = NULL;
    w->edits_started = false;
    w->hash_state = true;
    w->endless = false;
    w->map = NULL;
    w->map_tick = 0;
    memset(w->incoming, 0, sizeof w->incoming);
    memset(w->pending_props, 0, sizeof w->pending_props);
    w->origin = (Origin){0};
    w->excluded = (TileSet){0};
    w->activity = activity;
    w->redraw = (TileSet){0};
    w->visits = (ScratchBlocks){0};
    memset(w->visited, 0, sizeof w->visited);
    w->blocked = (TileSet){0};
    w->rigid = NULL;
    w->prop_tiles = w->last_props = (TileSet){0};
    memset(w->last_players, 0, sizeof w->last_players);
    memset(&w->work, 0, sizeof w->work);
    for (int y = 0; y < ROOM_H; ++y)
        w->dirty[y] = (DirtySpan){0, ROOM_W};
    memset(w->next, 0, sizeof w->next);
    art_reset(&w->wall);
    memset(w->previous, 0, sizeof w->previous);
    w->transfers = (Transfers){0};
    w->stains = 0;
    memset(w->stain_rows, 0, sizeof w->stain_rows);
    w->seeds = seed_systems(seed);
    w->tick = tick;
    memset(w->tiles, 0, sizeof w->tiles);
    memset(&w->rows, 0, sizeof w->rows);
    for (int t = 0; t < TILES; ++t)
        if (!index_tile(w, t, !tick))
            return false;
    sim_commit(w, true);
    return map_resume(w);
}

void sim_rebuild(World *w) {
    memset(w->tiles, 0, sizeof w->tiles);
    memset(&w->rows, 0, sizeof w->rows);
    memset(w->stain_rows, 0, sizeof w->stain_rows);
    w->last_props = w->prop_tiles = (TileSet){0};
    memset(w->last_players, 0, sizeof w->last_players);
    sim_clear_visits(w);
    for (int y = 0; y < ROOM_H; ++y)
        w->dirty[y] = (DirtySpan){0, ROOM_W};
    for (int t = 0; t < TILES; ++t) {
        w->tiles[t].dirty = true;
        // Relocation only copies previously validated cells.
        if (!w->activity.wait[t])
            index_tile(w, t, false);
    }
}

static bool inside(int x, int y) {
    return (unsigned)x < ROOM_W && (unsigned)y < ROOM_H;
}

uint8_t sim_at_for(const World *w, int x, int y, uint8_t material) {
    if (!inside(x, y) || sim_blocked(w, x, y))
        return ROCK;
    int t = sim_tile(x, y);
    if (w->activity.wait[t])
        return ROCK;
    if (sim_marked(&w->prop_tiles, t) && rigid_at_for(w, x, y, material))
        return ROCK;
    if (material == GRAIN && player_occupies(w->players, x, y))
        return ROCK;
    return w->cells[t][sim_index(x, y)];
}

uint8_t sim_at(const World *w, int x, int y) {
    return sim_at_for(w, x, y, AIR);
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
    if (w->rigid && (*old == GRAIN || c == GRAIN || sim_is_solid(*old) || sim_is_solid(c)))
        rigid_update_cell(w, x, y, c);
    if (sim_is_solid(*old) && w->wall.slot[t])
        art_edit(&w->wall, t)[sim_index(x, y)] = 0;
    if (*old)
        count(w, t, y % TILE, x % TILE, *old, -1);
    if (c)
        count(w, t, y % TILE, x % TILE, c, 1);
    w->tiles[t].dirty = true;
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

void sim_ignite_fuel(World *w, int x, int y) {
    uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
    if (c == WOOD || c == OIL)
        change(w, x, y, c == WOOD ? NEW_FIRE : FUSE);
}

void sim_close(World *w) {
    map_close(w);
    rigid_close(w);
}

static bool init(World *w, uint64_t seed, LoadMode mode, bool station, bool hash_state,
                 const TextureCatalog *textures) {
    memset(w, 0, offsetof(World, wall));
    art_reset(&w->wall);
    w->seeds = seed_systems(seed);
    w->hash_state = hash_state;
    w->activity.limited = !station;
    w->activity.mode = mode;
    w->textures = textures;
    if (!map_start(w, station))
        return false;
    for (int t = 0; t < TILES; ++t) {
        if (!w->activity.wait[t] && !index_tile(w, t, false))
            return false;
    }
    for (int y = 0; y < ROOM_H; ++y)
        w->dirty[y] = (DirtySpan){0, ROOM_W};
    sim_commit(w, true);
    return true;
}

bool sim_init_station(World *w, uint64_t seed, const TextureCatalog *textures) {
    return init(w, seed, RESIDENT, true, true, textures);
}

bool sim_init_room(World *w, uint64_t seed, LoadMode mode, bool hash_state) {
    return sim_init_assets(w, seed, mode, hash_state, NULL);
}

bool sim_init_assets(World *w, uint64_t seed, LoadMode mode, bool hash_state,
                     const TextureCatalog *textures) {
    return init(w, seed, mode, false, hash_state, textures);
}

void sim_init(World *w, uint64_t seed) {
    sim_init_room(w, seed, RESIDENT, true);
}

// A clipped brush span crosses one or more tiles. Resolve each wall page
// once, allocating a private page only when the stroke actually changes it.
static bool paint_span(World *w, int first, int last, int y, uint8_t ink) {
    while (first <= last) {
        int t = sim_tile(first, y);
        int end = first + TILE - first % TILE;
        if (end > last + 1)
            end = last + 1;
        if (!w->activity.wait[t]) {
            const Texel *wall = art_read(&w->wall, t);
            bool props = sim_marked(&w->prop_tiles, t);
            int k = sim_index(first, y);
            for (int x = first; x < end; ++x, ++k) {
                if (sim_is_solid(w->cells[t][k])) {
                    if (wall[k] != ink) {
                        Texel *pixels = art_edit(&w->wall, t);
                        pixels[k] = ink;
                        wall = pixels;
                        sim_mark(&w->redraw, t);
                    }
                } else if (props && !rigid_paint(w, x, y, ink))
                    return false;
            }
        }
        first = end;
    }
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
    if (art_read(&w->wall, t)[k] == BLOOD_INK)
        return;
    ++w->stains;
    art_edit(&w->wall, t)[k] = BLOOD_INK;
    sim_mark(&w->redraw, t);
    StainPixel pixels[STAIN_PIXELS];
    int count = texture_splatter(w->seeds.splatter, w->origin, x, y, ROOM_W, ROOM_H, pixels);
    for (int i = 0; i < count; ++i) {
        int a = pixels[i].x, b = pixels[i].y;
        int tile = sim_tile(a, b), index = sim_index(a, b);
        if (!sim_blocked(w, a, b) && sim_is_solid(w->cells[tile][index]) &&
            art_read(&w->wall, tile)[index] != BLOOD_INK) {
            art_edit(&w->wall, tile)[index] = BLOOD_EDGE;
            sim_mark(&w->redraw, tile);
        }
    }
}

static bool spray(World *w, int cx, int cy) {
    const Texture *stencil = texture_get(w->textures, texture_binding(w->textures, TEXTURE_SPRAY));
    if (!stencil)
        return true;
    Presentation style = texture_presentation(w->textures);
    for (int j = 0; j < style.spray_h; ++j)
        for (int i = 0; i < style.spray_w; ++i) {
            uint8_t ink = texture_sample(stencil, i, j, style.spray_w, style.spray_h);
            int x = cx + i - style.spray_w / 2, y = cy + j - style.spray_h / 2;
            if (ink && inside(x, y) && !paint_span(w, x, x, y, ink))
                return false;
        }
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
    if (previous.op != PAINT || (in.op == PAINT && in.action))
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
        if (!paint_span(w, first, last, y, BRUSH_INK))
            return false;
    }
    return true;
}

Origin sim_spawn_center(const TextureCatalog *textures, int slot) {
    const WorldLayout *layout = texture_layout(textures);
    return layout ? layout->centers[slot] : (Origin){VIEW_W / 2, SURFACE_Y + VIEW_H / 2};
}

void sim_spawn(World *w, int slot, bool station) {
    Player *player = &w->players[slot];
    Origin center = sim_spawn_center(w->textures, slot);
    player->x = (center.x - PLAYER_W / 2 - w->origin.x) * SUBCELL;
    player->y = (center.y - PLAYER_H / 2 - (station ? SURFACE_Y : 0) - w->origin.y) * SUBCELL;
    player->vx = player->vy = 0;
    player->grounded = false;
    player->spawned = true;
}

void sim_despawn(World *w, int slot) {
    rigid_remove_player(w, slot);
    w->players[slot] = (Player){0};
    w->previous[slot] = (Input){0};
}

void sim_material(World *w, int x, int y, int radius, uint8_t material, bool cut_props) {
    for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx) {
            int a = x + dx, b = y + dy;
            if (dx * dx + dy * dy > radius * radius || !inside(a, b) ||
                w->activity.wait[sim_tile(a, b)] || sim_marked(&w->excluded, sim_tile(a, b)))
                continue;
            if (material && (w->cells[sim_tile(a, b)][sim_index(a, b)] ||
                             (w->rigid && (sim_is_liquid(material) ? rigid_foreground_at(w, a, b)
                                                                   : rigid_at(w, a, b))) ||
                             ((sim_is_solid(material) || material == GRAIN) &&
                              player_occupies(w->players, a, b))))
                continue;
            if (cut_props && w->rigid)
                rigid_edit(w, a, b, ERASE);
            change(w, a, b, material);
        }
    if (cut_props && w->rigid)
        rigid_cut(w, x, y, radius);
}

static void stamp(World *w, Input in, bool station) {
    int r = in.op == CUT ? MAX_RADIUS : in.radius;
    bool erase = in.op == CUT || in.op == ERASE;
    uint8_t material = paint[in.op];
    // Keep edits inside a scripted page, including cuts through its drain.
    int height = station ? STATION_H : ROOM_H;
    for (int y = in.y - r; y <= in.y + r && y < height; ++y)
        for (int x = in.x - r; x <= in.x + r; ++x) {
            int a = x - in.x, b = y - in.y;
            if (!inside(x, y) || sim_blocked(w, x, y) || a * a + b * b > r * r)
                continue;
            uint8_t old = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if (w->rigid && rigid_at(w, x, y)) {
                // Erase both layers. Liquid brushes pass through background wood,
                // and an ignition in oil targets the oil in front of the prop.
                if (erase) {
                    rigid_edit(w, x, y, in.op);
                } else if ((old == AIR && !sim_is_liquid(material)) ||
                           rigid_foreground_at(w, x, y)) {
                    if (in.op == IGNITE)
                        rigid_edit(w, x, y, in.op);
                    continue;
                }
            }
            if ((sim_is_solid(material) || material == GRAIN) && player_occupies(w->players, x, y))
                continue;
            if (old == OIL && in.op == IGNITE)
                change(w, x, y, FUSE);
            else if (old == AIR || erase || (in.op == IGNITE && old == WOOD))
                change(w, x, y, material);
        }
    if (w->rigid && erase)
        rigid_cut(w, in.x, in.y, r);
}

// Sample without replacement so even a small patch of fuel gets a spark.
// Finish choosing targets before turning oil into next tick's fuses.
void sim_crater(World *w, int cx, int cy, int radius) {
    stamp(w, (Input){.op = ERASE, .x = cx, .y = cy, .radius = radius}, false);
    enum { SPARKS = 8 };
    int rim = radius + BLAST_RIM;
    Origin targets[SPARKS];
    int count = 0;
    uint64_t seed = seed_event(w->seeds.crater, w->tick, sim_cell_key(w, cx, cy));
    for (int dy = -rim; dy <= rim; ++dy)
        for (int dx = -rim; dx <= rim; ++dx) {
            int x = cx + dx, y = cy + dy, d2 = dx * dx + dy * dy;
            if (d2 <= radius * radius || d2 > rim * rim || !inside(x, y) || sim_blocked(w, x, y))
                continue;
            uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if (c != WOOD && c != OIL && rigid_at(w, x, y) != WOOD)
                continue;
            ++count;
            int slot =
                count <= SPARKS ? count - 1 : (int)(seed_word(seed, sim_cell_key(w, x, y)) % count);
            if (slot < SPARKS)
                targets[slot] = (Origin){x, y};
        }
    for (int i = 0; i < count && i < SPARKS; ++i) {
        int x = targets[i].x, y = targets[i].y;
        uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
        if (c == WOOD || c == OIL)
            change(w, x, y, c == WOOD ? NEW_FIRE : FUSE);
        else
            rigid_edit(w, x, y, IGNITE);
    }
}

static bool edit(World *w, Input in, int slot, bool external, bool station) {
    Player *player = &w->players[slot];
    if (!in.radius)
        return true;
    if (!player->spawned && !external)
        sim_spawn(w, slot, station);
    if (in.op == PAINT || in.op == PAINT_END)
        return brush(w, w->previous[slot], in);
    if (in.op == SPRAY)
        return spray(w, in.x, in.y);
    if (in.op == IDLE || (in.op >= JUMP && in.op != POUR_BLOOD))
        return true;
    if (in.op == DIG) {
        if (external)
            return true;
        in.x = player->x / SUBCELL + PLAYER_W / 2;
        in.y = player->y / SUBCELL + PLAYER_H + DIG_DEPTH;
        in.op = ERASE;
        in.radius = DIG_RADIUS;
    }
    stamp(w, in, station);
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

static void move(World *w, int x, int y, uint8_t c, int side, bool diagonal) {
    bool rising = c >= SMOKE;
    if (rising && c <= NEW_SMOKE) {
        c = c == SMOKE ? AIR : c - 1;
        sim_write(w, x, y, c);
        if (!c) {
            ++w->transfers.removed;
            return;
        }
    }
    int offsets[] = {diagonal ? side : 0, diagonal ? 0 : side, -side, side, -side};
    for (int i = 0; i < (rising ? 5 : 3); ++i) {
        int a = x + offsets[i], b = y + (i >= 3 ? 0 : rising ? -1 : 1);
        uint8_t dest = sim_at_for(w, a, b, c);
        bool displace = (!rising && dest >= SMOKE && dest <= NEW_SMOKE) || displaces(c, dest);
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
            uint64_t sample = seed_event(w->seeds.drag, w->tick, sim_cell_key(w, a, b));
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

bool sim_wood_ignites(const World *w, uint64_t source, int direction) {
    uint64_t sample = seed_event(w->seeds.ignition, w->tick, direction);
    return seed_word(sample, source) % WOOD_IGNITION_ODDS == 0;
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
    bool touching_wood = false;
    uint64_t source = sim_cell_key(w, x, y);
    uint64_t column = w->origin.x + x, row = w->origin.y + y;
    for (int d = 0; d < 4; ++d) {
        int a = x + dx[d], b = y + dy[d];
        if (w->rigid && inside(a, b) && !sim_blocked(w, a, b) && rigid_at(w, a, b) == WOOD) {
            touching_wood = true;
            if (sim_wood_ignites(w, source, d))
                rigid_edit(w, a, b, IGNITE);
        }
        uint8_t next = sim_at(w, a, b);
        if (next == OIL) {
            change(w, a, b, FUSE);
        } else if (wood_nearby && next == WOOD) {
            touching_wood = true;
            if (!sim_wood_ignites(w, source, d))
                continue;
            change(w, a, b, NEW_FIRE);
            // Fresh flames cannot propagate until the next tick.
            sim_visit(w, b * ROOM_W + a, 1);
        } else if (c == EMBER && d == 0 && next == AIR &&
                   (w->tick + w->seeds.hearth + column + 3 * row) % 6 == 0) {
            // Stagger the hearth's flames by world column across grid shifts.
            change(w, a, b, NEW_FIRE - (column * 13 + w->tick / 6) % 25);
            sim_visit(w, b * ROOM_W + a, 1);
        }
    }
    if (c == EMBER)
        return;
    change(w, x, y, c == FIRE ? NEW_SMOKE : c - 1);
    // Give fresh flames time to ignite adjacent fuel before they lift off.
    // A destination visit prevents a second heat reaction this tick.
    if (c == FIRE || c == NEW_FIRE || (touching_wood && NEW_FIRE - c < FIRE_LINGER_TICKS))
        return;
    uint64_t sample = seed_event(w->seeds.rise, w->tick, source);
    if (sample % FIRE_RISE_ODDS == 0) {
        // Half of the steps in open air drift left or right as they rise.
        int side = sample >> 63 ? 1 : -1;
        move(w, x, y, c - 1, side, (sample >> 62) & 1);
    }
}

enum Pass { FALL, SPREAD, PRESSURE, RISE, HEAT };

// A neighboring opening can be a diagonal fall or a horizontal outlet.
// Test seams against the actual adjacent tile, including closed world edges.
static bool outlet(uint8_t material, uint8_t dest) {
    return dest == AIR || displaces(material, dest) || (dest >= SMOKE && dest <= NEW_SMOKE);
}

static WorkSet near_opening(const World *w, int left, int y, WorkSet sources, WorkSet open,
                            uint8_t material) {
    WorkSet result = open | (open << 1) | (open >> 1);
    if ((sources & 1) && outlet(material, sim_at(w, left - 1, y)))
        result |= 1;
    if ((sources >> (TILE - 1)) && outlet(material, sim_at(w, left + TILE, y)))
        work_add(&result, TILE - 1);
    return sources & result;
}

// Take a snapshot just before this span. A move may consume a candidate,
// but both ends of a swap or lateral shift are reserved. No earlier source
// can create a fresh, unvisited outlet in the same pass.
static WorkSet candidates(const World *w, int t, int y, enum Pass pass) {
    const CellRows *rows = &w->rows;
    int row = y % TILE;
    if (pass == HEAT || pass == RISE)
        return rows->timed[t][row];
    WorkSet water = rows->water[t][row], oil = rows->oil[t][row];
    int left = t % COLS * TILE;
    if (pass == PRESSURE) {
        int above = sim_tile(left, y - 1);
        WorkSet ceiling = sim_marked(&w->blocked, above) || sim_marked(&w->prop_tiles, above)
                              ? UINT64_MAX
                              : rows->solid[above][(y - 1) % TILE];
        return (water | oil) & ceiling;
    }
    WorkSet sand = pass == FALL ? rows->grain[t][row] : 0;
    if (!(sand | water | oil))
        return 0;
    if (pass == FALL) {
        ++y;
        if (y == ROOM_H)
            return 0;
    }
    int target = sim_tile(left, y);
    row = y % TILE;
    // Exclude denser destinations in stages. The scalar rule still checks
    // coverage, corner seals, timers and reservations for each candidate.
    WorkSet open = ~(rows->solid[target][row] | rows->grain[target][row]);
    WorkSet result = 0;
    if (sand)
        result = near_opening(w, left, y, sand, open, GRAIN);
    open &= ~rows->water[target][row];
    if (water)
        result |= near_opening(w, left, y, water, open, WATER);
    open &= ~rows->oil[target][row];
    if (oil)
        result |= near_opening(w, left, y, oil, open, OIL);
    return result;
}

static int pop_column(WorkSet *jobs, int direction) {
    if (direction > 0)
        return work_pop(jobs);
    int col = TILE - 1 - __builtin_clzll(*jobs);
    *jobs ^= UINT64_C(1) << col;
    return col;
}

static inline void scan_cell(World *w, int x, int y, uint8_t c, enum Pass pass, int direction,
                             int side, bool wood_nearby) {
    int p = y * ROOM_W + x;
    if (w->visited[p])
        return;
    if ((pass == FALL && (c == GRAIN || sim_is_liquid(c))) ||
        (pass == RISE && c >= SMOKE && c <= NEW_SMOKE))
        move(w, x, y, c, side, false);
    else if (pass == SPREAD && sim_is_liquid(c)) {
        flow(w, x, y, -direction, c);
        flow(w, x, y, direction, c);
    } else if (pass == PRESSURE && sim_is_liquid(c) && sim_is_solid(sim_at(w, x, y - 1)))
        equalize(w, p, sim_physics(c));
    else if (pass == HEAT && (c == EMBER || c >= FIRE))
        react(w, x, y, c, wood_nearby);
}

// Traverse each world row continuously. Skipping empty tile spans must never
// change which neighbor gets first claim on a newly vacated cell.
static void scan_row(World *w, int y, enum Pass pass, const int *columns, int count, bool full,
                     const TileSet *wood_sources) {
    int direction = (w->tick & 1) ? 1 : -1;
    int side = ((seed_word(w->seeds.scan, w->tick) ^ y) & 1) ? -1 : 1;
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
    for (int k = 0; k < count; ++k) {
        int tx = columns[k];
        if (tx < first || tx > last)
            continue;
        int t = y / TILE * COLS + tx;
        int begin = left > tx * TILE ? left - tx * TILE : 0;
        int end = right < (tx + 1) * TILE ? right - tx * TILE : TILE;
        WorkSet jobs = full ? UINT64_MAX : candidates(w, t, y, pass);
        jobs &= (UINT64_MAX << begin) & (UINT64_MAX >> (TILE - end));
        if (!jobs)
            continue;
        sim_mark(&w->work.scanned, t);
        bool wood_nearby = full || (wood_sources && sim_marked(wood_sources, t));
        const uint8_t *row = &w->cells[t][y % TILE * TILE];
        // Dense spans and the reference sweep can walk the bytes directly.
        if (jobs == UINT64_MAX) {
            w->work.tested += TILE;
            for (int i = 0; i < TILE; ++i) {
                int col = direction > 0 ? i : TILE - 1 - i;
                if (row[col] >= GRAIN)
                    scan_cell(w, tx * TILE + col, y, row[col], pass, direction, side, wood_nearby);
            }
            continue;
        }
        while (jobs) {
            int col = pop_column(&jobs, direction);
            ++w->work.tested;
            if (row[col] >= GRAIN)
                scan_cell(w, tx * TILE + col, y, row[col], pass, direction, side, wood_nearby);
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

// Capture eligible columns once per band. Transfers into an empty tile
// mark the new units visited. A fresh flame also waits until the next tick.
static int source_columns(const World *w, int band, enum Pass pass, bool full, int columns[COLS]) {
    int n = 0;
    for (int i = 0; i < COLS; ++i) {
        int col = w->tick & 1 ? i : COLS - 1 - i;
        int t = band * COLS + col;
        const TileInfo *tile = &w->tiles[t];
        int count = pass == HEAT   ? tile->hot
                    : pass == RISE ? tile->smoke
                                   : tile->mobile - tile->smoke;
        if ((full || count) && !sim_marked(&w->blocked, t))
            columns[n++] = col;
    }
    return n;
}

static void sweep(World *w, enum Pass pass, bool full) {
    // Pressure shares the fall marks. Only submerged ceilings can start a search.
    if (pass != PRESSURE)
        sim_clear_visits(w);
    TileSet sources = pass == HEAT && !full ? wood_spread_sources(w) : (TileSet){0};
    for (int band = 0; band < ROWS; ++band) {
        int row = pass == RISE ? band : ROWS - 1 - band;
        int columns[COLS];
        int count = source_columns(w, row, pass, full, columns);
        if (!count)
            continue;
        for (int line = 0; line < TILE; ++line) {
            int y = row * TILE + (pass == RISE ? line : TILE - 1 - line);
            if (pass == PRESSURE && !y)
                break;
            scan_row(w, y, pass, columns, count, full, pass == HEAT ? &sources : NULL);
            if (pass == FALL)
                scan_row(w, y, SPREAD, columns, count, full, NULL);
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
    uint64_t sample = seed_word(w->seeds.stains, w->tick);
    TileSet jobs = tile_slice(ready, sim_count(&ready), sample, STAIN_TILES);
    for (int remaining = sim_count(&jobs); remaining && w->stains < STAIN_LIMIT; --remaining) {
        int limit = w->stains + (STAIN_LIMIT - w->stains + remaining - 1) / remaining;
        int t = pop_tile(&jobs);
        uint64_t key = sim_tile_key(w, t);
        WorkSet rows = work_slice(w->stain_rows[t], seed_word(sample, key), STAIN_ROWS);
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
    uint64_t first = w->endless ? sim_tile_key(w, t) : (uint64_t)t * TILE;
    for (int line = 0; line < TILE; ++line) {
        // Matching set bits in both halves select each pair with probability 1/4.
        uint64_t bits = seed_word(random, first + line);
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
    int phase = (pass ^ seed_word(w->seeds.diffusion, round)) & 3;
    uint64_t random = seed_word(w->seeds.pairs, w->tick);
    jobs = tile_slice(jobs, count, round, MIX_TILES);
    for (unsigned i = sim_count(&jobs); i; --i)
        diffuse_tile(w, pop_tile(&jobs), phase, random);
}

static int view_left(int center) {
    // Keep all five demo spawn points in the original framing.
    int x = center - (VIEW_W / 2 + 32);
    return x < 0 ? 0 : x > ROOM_W - VIEW_W ? ROOM_W - VIEW_W : x;
}

int sim_view_left(const Player *p) {
    return view_left(p->x / SUBCELL + PLAYER_W / 2);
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

void sim_include_view(Footprint *area, const Player *p, uint8_t controls, int left, int top) {
    const int margin = GUARD * TILE;
    int right = left + VIEW_W - 1 + margin, bottom = top + VIEW_H - 1 + margin;
    left -= margin;
    top -= margin;
    sim_include(&area->active, sim_rect(left, top, right, bottom));
    if (!p->spawned)
        return;

    // Projection only requests data. Activation uses the committed pose.
    int vx = controls & WALK_LEFT ? -PLAYER_SPEED : controls & WALK_RIGHT ? PLAYER_SPEED : 0;
    int vy = p->vy;
    if (p->flying)
        vy = controls & MOVE_UP ? -PLAYER_SPEED : controls & MOVE_DOWN ? PLAYER_SPEED : 0;
    int dx = vx * HZ / SUBCELL, dy = vy * HZ / SUBCELL;
    sim_include(&area->forecast, sim_rect(left + dx, top + dy, right + dx, bottom + dy));
}

// Use committed positions and sealed inputs. A queued stamp
// can outlive its original view. Include its target before any interaction.
static bool activate(World *w, const Frame *frame, const Footprint *neighbors, TileSet *prop_area) {
    // Capture the old open edges before installation so even an arrival
    // containing only air wakes the settled rows on its loaded side.
    TileSet previous = {0};
    for (int t = 0; t < TILES; ++t)
        if (w->activity.remaining[t] && !w->activity.wait[t])
            sim_mark(&previous, t);
    if (w->activity.mode != RESIDENT && !map_complete(w))
        return false;

    Footprint area = neighbors ? *neighbors : (Footprint){0};
    TileSet cuts = {0};
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!in.radius)
            continue;
        const Player *p = &w->players[i];
        // New bounded players have no committed pose until the edit pass.
        Origin center = p->spawned
                            ? (Origin){p->x / SUBCELL + PLAYER_W / 2, p->y / SUBCELL + PLAYER_H / 2}
                            : sim_spawn_center(w->textures, i);
        int left = w->endless ? center.x - VIEW_W / 2 : view_left(center.x);
        int top = center.y - VIEW_H / 2;
        if (!w->endless || p->spawned)
            sim_include_view(&area, p, in.controls, left, top);
        // Local actions use the player's position. Cosmetic brushes can
        // change a paused surface without advancing any timers or bodies.
        if (in.op == DIG) {
            if (w->endless && !p->spawned)
                continue;
            int x = center.x, y = center.y + PLAYER_H / 2 + DIG_DEPTH;
            sim_include(&cuts,
                        sim_rect(x - DIG_RADIUS, y - DIG_RADIUS, x + DIG_RADIUS, y + DIG_RADIUS));
        } else if (frame_places_prop(in.op)) {
            sim_include(&area.active, sim_rect(in.x - 2 * TILE, in.y - 2 * TILE, in.x + 2 * TILE,
                                               in.y + 2 * TILE));
        } else if ((in.op >= POUR_SAND && in.op <= CUT) || in.op == POUR_BLOOD || in.op == GRAB ||
                   in.op == DRAG || in.op == TOSS) {
            TileRect target = sim_rect(in.x - MAX_RADIUS, in.y - MAX_RADIUS, in.x + MAX_RADIUS,
                                       in.y + MAX_RADIUS);
            sim_include(&area.active, target);
            if (in.op == ERASE || in.op == CUT)
                sim_include(&cuts, target);
        }
    }
    TileSet active = {0};
    for (int t = 0; t < TILES; ++t) {
        uint8_t *remaining = &w->activity.remaining[t];
        if (sim_marked(&area.active, t))
            *remaining = GRACE + 1;
        else if (*remaining)
            --*remaining;
        if (*remaining)
            sim_mark(&active, t);
    }
    // Temporary props can reserve space to move, but their sweeps do not
    // count toward the area that keeps them alive.
    *prop_area = active;
    if (!rigid_expire_tmp(w, prop_area))
        return false;
    if (w->rigid)
        rigid_activate(w, &active, &cuts);
    if (w->activity.mode != RESIDENT)
        map_request(w, &active, area.forecast);
    for (int t = 0; t < TILES; ++t) {
        bool open = sim_marked(&active, t) && !w->activity.wait[t];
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
    return true;
}

bool sim_brush_reaches(Operation op, int64_t x, int64_t y) {
    bool stroke = op == PAINT || op == PAINT_END;
    if (!stroke && !(op >= POUR_SAND && op <= CUT) && op != POUR_BLOOD && op != SPRAY)
        return false;
    int dx = MAX_RADIUS + (stroke ? VIEW_MAX_W : 0);
    int dy = MAX_RADIUS + (stroke ? VIEW_MAX_H : 0);
    return x >= -dx && x < ROOM_W + dx && y >= -dy && y < ROOM_H + dy;
}

void sim_begin_edits(World *w) {
    if (w->edits_started)
        return;
    w->edits_started = true;
    w->transfers = (Transfers){0};
    if (w->rigid)
        rigid_begin(w);
}

static bool step(World *w, const Frame *frame, bool full_scan, unsigned external, bool station,
                 const Footprint *neighbors) {
    if (w->tick == UINT64_MAX || frame->tick != w->tick + 1)
        return false;
    // Tests and local controllers can supply frames directly. Reject the whole frame
    // before any player changes the grid.
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!frame_local_slot(in) &&
            !(w->endless && (external & (1u << i)) && frame_valid_slot(in) &&
              sim_brush_reaches(in.op, in.x, in.y)))
            return false;
    }
    if (!w->endless && w->activity.mode != RESIDENT &&
        (!map_submit(&w, 1, NULL, 0) || !map_receive(&w, 1, frame->tick, false, NULL, NULL)))
        return false;
    uint16_t damage[PLAYERS];
    for (int i = 0; i < PLAYERS; ++i) {
        if (frame->slots[i].op == DESPAWN)
            sim_despawn(w, i);
        damage[i] = w->players[i].damage;
    }
    ++w->tick;
    memset(&w->work, 0, sizeof w->work);
    sim_begin_edits(w);
    w->edits_started = false;
    w->stains = 0;
    // A station's right wall needs a collider in the adjacent tile.
    if (station)
        sim_include(&w->blocked, sim_rect(STATION_W + TILE, 0, ROOM_W - 1, ROOM_H - 1));
    // Frontier windows already placed returning players during partitioning.
    if (!w->endless)
        for (int i = 0; i < PLAYERS; ++i)
            if (frame->slots[i].op == RETURN_TO_SPAWN && !(external & (1u << i)))
                sim_spawn(w, i, station);
    TileSet prop_area = {0};
    if (w->activity.limited && !activate(w, frame, neighbors, &prop_area))
        return false;
    detonate(w, full_scan);
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!edit(w, in, i, (external >> i) & 1, station))
            return false;
        if (frame_places_prop(in.op) && !rigid_spawn(w, in))
            return false;
    }
    if (!rigid_prepare(w, frame))
        return false;
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (in.op == KICK && !(external & (1u << i)) &&
            !rigid_kick(w, i, player_faces_left(&w->players[i], in.controls)))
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
    // Wake grains only when their support moves or leaves this window.
    // A subcell shift can uncover a cell at a rounded corner.
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &w->players[i], *old = &w->last_players[i];
        if (!old->spawned || (p->spawned && p->x == old->x && p->y == old->y))
            continue;
        int right = (old->x + SUBCELL - 1) / SUBCELL + PLAYER_W;
        int bottom = (old->y + SUBCELL - 1) / SUBCELL + PLAYER_H;
        for (int y = old->y / SUBCELL; y < bottom; ++y)
            include(&w->dirty[y], old->x / SUBCELL, right);
    }
    memcpy(w->last_players, w->players, sizeof w->last_players);
    memset(w->next, 0, sizeof w->next);
    sweep(w, FALL, full_scan);
    memcpy(w->dirty, w->next, sizeof w->dirty);
    sweep(w, PRESSURE, full_scan);
    sweep(w, RISE, full_scan);
    sweep(w, HEAT, full_scan);
    if (w->rigid && !rigid_step(w, frame, external, station))
        return false;
    diffuse_liquids(w, full_scan);
    stain_contacts(w);
    int ignitions[PLAYERS], count = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        Player *player = &w->players[i];
        if (!player->spawned || sim_blocked(w, player->x / SUBCELL, player->y / SUBCELL))
            continue;
        // Only physical hits draw blood, even if the player is also burning.
        for (int point = damage[i]; point < player->damage; ++point)
            if (!rigid_bleed(w, i))
                return false;
        int pos = player_heat(w, i);
        if (pos >= 0)
            ignitions[count++] = pos;
    }
    // A shared contact must not light another player earlier in slot order.
    for (int i = 0; i < count; ++i) {
        int x = ignitions[i] % ROOM_W, y = ignitions[i] / ROOM_W;
        uint8_t c = sim_at(w, x, y);
        if (c == WOOD || c == OIL)
            sim_ignite_fuel(w, x, y);
        else if (rigid_foreground_at(w, x, y) == WOOD)
            rigid_edit(w, x, y, IGNITE);
    }
    if (w->rigid && !rigid_impacts(w))
        return false;
    if (w->activity.limited && !rigid_expire_tmp(w, &prop_area))
        return false;
    w->blocked = (TileSet){0};
    for (int i = 0; i < PLAYERS; ++i)
        w->previous[i] = frame->slots[i].op == DESPAWN ? (Input){0} : frame->slots[i];
    sim_commit(w, full_scan);
    return true;
}

bool sim_step(World *w, const Frame *frame, bool full_scan) {
    return step(w, frame, full_scan, 0, false, NULL) &&
           rigid_limit_tmp(&w, 1, seed_word(w->seeds.eviction, w->tick));
}

bool sim_step_window(World *w, const Frame *frame, unsigned slots, const Footprint *neighbors) {
    return step(w, frame, false, ~slots, false, neighbors);
}

bool sim_step_station(World *w, const Frame *frame, bool full_scan, unsigned external) {
    return step(w, frame, full_scan, external, true, NULL);
}
