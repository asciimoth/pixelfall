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
    FIRE_RISE_ODDS = 6,
    FIRE_LINGER_TICKS = 30,
    IGNITION_HEAT = 96,
    QUENCHED_HEAT = 192
};

static const int dx[] = {0, -1, 1, 0}, dy[] = {-1, 0, 0, 1};

uint64_t sim_fingerprint(void) {
    // Bump the rules revision for changes to traversal, generation or interactions.
    uint64_t hash = 103;
    const unsigned config[] = {
        ROOM_W,           ROOM_H,    TILE,          HZ,           PLAYERS, CUT_RADIUS,
        MATERIAL_LIMIT,   FLOW_RATE, PRESSURE_RATE, BLAST_RADIUS, SUBCELL, PLAYER_W,
        PLAYER_H,         VIEW_W,    VIEW_H,        GUARD,        GRACE,   FIRE_RISE_ODDS,
        FIRE_LINGER_TICKS};
    for (size_t i = 0; i < sizeof config / sizeof *config; ++i)
        hash = sim_mix(hash, config[i]);
    return hash;
}

static uint64_t hash_transfers(uint64_t hash, Transfers a) {
    hash = sim_mix(sim_mix(sim_mix(hash, a.added), a.converted), a.removed);
    return sim_mix(sim_mix(sim_mix(hash, a.ejected), a.landed), a.spills);
}

static uint64_t hash_activity(const World *w) {
    uint64_t hash = sim_mix(sim_mix(sim_fingerprint() ^ w->mat->hash, w->seeds.game), w->tick);
    if (w->activity.mode != RESIDENT)
        hash = map_hash_pending(w, hash);
    if (w->activity.limited) {
        hash = sim_mix(hash, w->activity.mode);
        for (int i = 0; i < TILES; ++i)
            hash = sim_mix(hash, w->activity.remaining[i] | (unsigned)w->activity.wait[i] << 8);
    }
    return hash;
}

static uint64_t hash_plane(uint64_t h, const uint8_t *bytes) {
    for (int j = 0; j < TILE * TILE; j += 8) {
        uint64_t word;
        memcpy(&word, bytes + j, 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        word = __builtin_bswap64(word);
#endif
        h = sim_mix(h, word);
    }
    return h;
}

void sim_commit(World *w, bool full) {
    bool hash_state = w->hash_state;
    uint64_t hash = hash_state ? hash_activity(w) : 0;
    w->active = 0;
    for (int i = 0; i < TILES; ++i) {
        TileInfo *tile = &w->tiles[i];
        if (hash_state && (tile->dirty || tile->age_dirty || full)) {
            uint64_t h = hash_plane(UINT64_C(14695981039346656037), w->cells[i]);
            w->tile_hashes[i] = (tile->timed || tile->conductors) ? hash_plane(h, w->ages[i]) : h;
        }
        if (tile->dirty || full)
            sim_mark(&w->redraw, i);
        tile->dirty = tile->age_dirty = false;
        if (hash_state)
            hash = sim_mix(hash, w->tile_hashes[i]);
        if (!w->activity.limited || w->activity.remaining[i])
            w->active += tile->mobile + tile->gas + tile->stationary + tile->fuses;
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

// Timers and reactions overlap movement classes. Only update a row mask
// on insertion and removal. Liquid presence is indexed by definition, not age.
static void count(World *w, int t, int row, int col, uint8_t cell, int delta) {
    TileInfo *tile = &w->tiles[t];
    const Material *a = &w->mat->cells[cell];
    WorkSet bit = UINT64_C(1) << col;
    tile->occupied += delta;
    if (a->reactive) {
        w->rows.reactive[t][row] ^= bit;
        tile->reactive += delta;
    }
    if (a->conduct)
        tile->conductors += delta;
    if (a->lifetime)
        tile->timed += delta;
    if (a->hot)
        tile->hot += delta;
    if (a->prop_source)
        tile->prop_sources += delta;
    if (a->reactive && (a->kind == SOLID || a->kind == SOURCE))
        tile->stationary += delta;
    if (a->kind == SOLID)
        w->rows.solid[t][row] ^= bit;
    else if (a->kind == POWDER) {
        w->rows.grain[t][row] ^= bit;
        tile->mobile += delta;
    } else if (a->kind == LIQUID) {
        w->rows.liquid[t][row] ^= bit;
        if (a->pool == w->mat->lighter)
            w->rows.lighter[t][row] ^= bit;
        if (a->pool != w->mat->liquid && a->pool != w->mat->secondary)
            w->rows.extra[t][row] ^= bit;
        uint16_t *n = &w->liquids[t][cell];
        *n += delta;
        if (*n == (delta > 0 ? 1 : 0)) {
            tile->kinds += delta;
            tile->present.words[cell / 64] ^= UINT64_C(1) << (cell % 64);
        }
        tile->mobile += delta;
    } else if (a->kind == GAS) {
        w->rows.gas[t][row] ^= bit;
        tile->gas += delta;
    } else if (a->kind == EXPLOSIVE)
        tile->fuses += delta;
}

// Rebuild into cleared planes. Most rows in a generated or saved tile
// contain only air or one inert solid. Reduce a contiguous row before handling
// individual cells, including the validation required on checkpoint input.
static bool index_tile(World *w, int t, bool stain, bool fresh) {
    for (int y = 0; y < TILE; ++y) {
        const uint8_t *row = &w->cells[t][y * TILE];
        uint8_t diff = 0;
        for (int x = 0; x < TILE; ++x)
            diff |= row[x] ^ row[0];
        const Material *first = &w->mat->cells[row[0]];
        if (!diff && row[0] <= w->mat->count &&
            (!row[0] || (first->kind == SOLID && !first->reactive && !first->prop_source))) {
            if (row[0]) {
                w->rows.solid[t][y] = UINT64_MAX;
                w->tiles[t].occupied += TILE;
            }
            continue;
        }
        for (int x = 0; x < TILE; ++x) {
            if (!row[x])
                continue;
            if (row[x] > w->mat->count)
                return false;
            count(w, t, y, x, row[x], 1);
            if (fresh && (w->mat->cells[row[x]].lifetime || w->mat->cells[row[x]].conduct))
                w->ages[t][y * TILE + x] =
                    sim_initial_age(w, t % COLS * TILE + x, t / COLS * TILE + y, row[x], 0);
            if (stain && w->mat->cells[row[x]].stain)
                work_add(&w->stain_rows[t], y);
        }
    }
    return true;
}

bool sim_resume_assets(World *w, uint64_t seed, uint64_t tick, Activity activity,
                       const TextureCatalog *textures) {
    memset(w->ages, 0, sizeof w->ages);
    return sim_restore_assets(w, seed, tick, activity, textures);
}

bool sim_restore_assets(World *w, uint64_t seed, uint64_t tick, Activity activity,
                        const TextureCatalog *textures) {
    if (activity.mode > SLOW_CHUNKS || (!activity.limited && activity.mode != RESIDENT))
        return false;
    for (int i = 0; i < TILES; ++i)
        if (activity.remaining[i] > (activity.limited ? GRACE + 1 : 0) ||
            (activity.wait[i] && activity.mode == RESIDENT))
            return false;
    w->textures = textures;
    w->mat = material_catalog(textures);
    w->events = NULL;
    w->workers = NULL;
    w->job = NULL;
    w->damage = (DamageSink){0};
    w->placed = 0;
    w->edits_started = false;
    w->hash_state = true;
    w->endless = false;
    w->map = NULL;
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
    memset(w->liquids, 0, sizeof w->liquids);
    memset(&w->rows, 0, sizeof w->rows);
    memset(&w->support, 0, sizeof w->support);
    static const uint8_t zero[TILE * TILE] = {0};
    for (int t = 0; t < TILES; ++t) {
        if (!index_tile(w, t, !tick, false))
            return false;
        if (memcmp(w->ages[t], zero, sizeof zero))
            for (int k = 0; k < TILE * TILE; ++k) {
                uint8_t age = w->ages[t][k];
                const Material *a = &w->mat->cells[w->cells[t][k]];
                if (!material_valid_age(a, age))
                    return false;
            }
    }
    sim_commit(w, true);
    return map_resume(w);
}

void sim_rebuild(World *w) {
    // Empty tiles have no set bits or liquid counts. Clear the old index
    // before replacing the metadata, leaving cold pages of new grids alone.
    for (int t = 0; t < TILES; ++t) {
        if (!w->tiles[t].occupied)
            continue;
        memset(w->liquids[t], 0, sizeof w->liquids[t]);
        memset(w->rows.solid[t], 0, sizeof w->rows.solid[t]);
        memset(w->rows.grain[t], 0, sizeof w->rows.grain[t]);
        memset(w->rows.lighter[t], 0, sizeof w->rows.lighter[t]);
        memset(w->rows.extra[t], 0, sizeof w->rows.extra[t]);
        memset(w->rows.liquid[t], 0, sizeof w->rows.liquid[t]);
        memset(w->rows.gas[t], 0, sizeof w->rows.gas[t]);
        memset(w->rows.reactive[t], 0, sizeof w->rows.reactive[t]);
    }
    memset(w->tiles, 0, sizeof w->tiles);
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
            index_tile(w, t, false, false);
    }
}

static bool inside(int x, int y) {
    return (unsigned)x < ROOM_W && (unsigned)y < ROOM_H;
}

static inline uint8_t sample_cell(const World *w, int x, int y, bool powder) {
    if (!inside(x, y))
        return BARRIER;
    int t = sim_tile(x, y);
    if (sim_marked(&w->blocked, t) || w->activity.wait[t])
        return BARRIER;
    if (sim_marked(&w->prop_tiles, t) &&
        (powder ? rigid_blocking_at(w, x, y) : rigid_foreground_at(w, x, y)))
        return BARRIER;
    if (powder && player_occupies(w->players, x, y))
        return BARRIER;
    return w->cells[t][sim_index(x, y)];
}

uint8_t sim_at_for(const World *w, int x, int y, uint8_t material) {
    return sample_cell(w, x, y, material_powder(w->mat, material));
}

uint8_t sim_at(const World *w, int x, int y) {
    return sample_cell(w, x, y, false);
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

static inline void set_heat(World *w, int t, int k, uint8_t heat) {
    uint8_t old = w->ages[t][k];
    if (old == heat)
        return;
    w->ages[t][k] = heat;
    w->tiles[t].age_dirty = true;
    if (heat / HEAT_PER_SHADE != old / HEAT_PER_SHADE)
        sim_mark(&w->redraw, t);
}

// Only losing a solid contact can disconnect existing terrain. Coalesce brush
// strokes, reactions and cuts, including host edits before the frame starts.
static void queue_support_checks(World *w, int x, int y) {
    for (int d = 0; d < 4; ++d) {
        int a = x + dx[d], b = y + dy[d];
        if (!inside(a, b))
            continue;
        int t = sim_tile(a, b);
        uint8_t c = w->cells[t][sim_index(a, b)];
        if (w->mat->props[c].detach_min_pixels) {
            work_add(&w->support.seeds[t][b % TILE], a % TILE);
            sim_mark(&w->support.tiles, t);
            w->support.pending = true;
        }
    }
}

static inline void write_unit(World *w, int x, int y, uint8_t c, uint8_t age) {
    int t = sim_tile(x, y), k = sim_index(x, y);
    uint8_t *old = &w->cells[t][k];
    if (*old == c) {
        if (w->mat->cells[c].conduct)
            set_heat(w, t, k, age);
        else if (w->mat->cells[c].lifetime && w->ages[t][k] != age) {
            w->ages[t][k] = age;
            w->tiles[t].age_dirty = true;
        }
        return;
    }
    if (age || w->mat->cells[*old].lifetime || w->mat->cells[*old].conduct)
        w->ages[t][k] = age;
    wake(w, x, y);
    WorkSet *row = &w->work.written[y * COLS + x / TILE];
    if (!((*row >> (x % TILE)) & 1)) {
        work_add(row, x % TILE);
        ++w->work.changed;
    }
    w->tiles[t].dirty = true;
    if (w->rigid && (material_powder(w->mat, *old) || material_powder(w->mat, c) ||
                     material_solid(w->mat, *old) || material_solid(w->mat, c)))
        rigid_update_cell(w, x, y, c);
    if (material_solid(w->mat, *old)) {
        if (w->wall.slot[t])
            art_edit(&w->wall, t)[k] = 0;
        if (w->mat->detachable && !w->support.detaching &&
            (!material_solid(w->mat, c) ||
             (!w->mat->props[*old].detach_min_pixels && w->mat->props[c].detach_min_pixels)))
            queue_support_checks(w, x, y);
    }
    if (*old)
        count(w, t, y % TILE, x % TILE, *old, -1);
    if (c)
        count(w, t, y % TILE, x % TILE, c, 1);
    *old = c;
    if (w->mat->cells[c].stain)
        work_add(&w->stain_rows[t], y % TILE);
    if (material_solid(w->mat, c)) {
        // Building a wall can create a contact in a stationary pool.
        for (int d = 0; d < 4; ++d) {
            int a = x + dx[d], b = y + dy[d];
            if (inside(a, b) && w->mat->cells[w->cells[sim_tile(a, b)][sim_index(a, b)]].stain)
                work_add(&w->stain_rows[sim_tile(a, b)], b % TILE);
        }
    }
}

void sim_write(World *w, int x, int y, uint8_t c) {
    write_unit(w, x, y, c, sim_initial_age(w, x, y, c, w->tick));
}

void sim_put(World *w, int x, int y, CellUnit unit) {
    write_unit(w, x, y, unit.material, unit.age);
}

void sim_install_tile(World *w, int t, const MapChunk *chunk) {
    bool clear = !w->rigid || rigid_load_tile(w, t);
    bool props = sim_marked(&w->prop_tiles, t);
    bool bulk = clear && !w->tiles[t].occupied && !props;
    int left = t % COLS * TILE, top = t / COLS * TILE;
    // Interior cells of pristine tiles cannot touch an existing stain,
    // anchor or collider seam. Use ordinary writes at the edges and
    // wherever live state can overlap.
    for (int row = 0; row < TILE; ++row) {
        int y = top + row;
        WorkSet added = 0;
        for (int col = 0; col < TILE; ++col) {
            int k = row * TILE + col, x = left + col;
            uint8_t cell = chunk->cells[k];
            if (!cell || w->cells[t][k] || (props && rigid_blocking_at(w, x, y)))
                continue;
            uint8_t age = sim_initial_age(w, x, y, cell, 0);
            if (bulk && row && row < TILE - 1 && col && col < TILE - 1) {
                w->cells[t][k] = cell;
                if (age)
                    w->ages[t][k] = age;
                count(w, t, row, col, cell, 1);
                if (w->mat->cells[cell].stain)
                    work_add(&w->stain_rows[t], row);
                work_add(&added, col);
            } else
                write_unit(w, x, y, cell, age);
            if (chunk->wall[k])
                art_edit(&w->wall, t)[k] = chunk->wall[k];
            ++w->transfers.added;
        }
        if (added) {
            int first = left + __builtin_ctzll(added), end = left + TILE - __builtin_clzll(added);
            include(&w->dirty[y], first, end);
            include(&w->next[y], first, end);
            WorkSet *written = &w->work.written[y * COLS + t % COLS];
            w->work.changed += work_count(added & ~*written);
            *written |= added;
            w->tiles[t].dirty = true;
        }
    }
    // Even an empty tile replaces a visible, solid placeholder.
    sim_mark(&w->redraw, t);
}

// Most motion needs only IDs. Timers and temperatures travel with the material.
static inline uint8_t moving_age(const World *w, int x, int y, uint8_t c) {
    const Material *a = &w->mat->cells[c];
    return a->lifetime || a->conduct ? w->ages[sim_tile(x, y)][sim_index(x, y)] : 0;
}

static void exchange(World *w, int x, int y, uint8_t c, int u, int v, uint8_t dest) {
    uint8_t age = moving_age(w, x, y, c);
    uint8_t other = moving_age(w, u, v, dest);
    write_unit(w, x, y, dest, other);
    write_unit(w, u, v, c, age);
}

// Count changes of owner or material once. Movement and timer updates use
// raw writes because they neither create nor consume a unit.
static void change(World *w, int x, int y, uint8_t c) {
    uint8_t old = w->cells[sim_tile(x, y)][sim_index(x, y)];
    if (old == c) {
        sim_write(w, x, y, c);
        return;
    }
    if (!old)
        ++w->transfers.added;
    else if (!c)
        ++w->transfers.removed;
    else
        ++w->transfers.converted;
    sim_write(w, x, y, c);
}

static inline int temperature(const Material *a, uint8_t age) {
    return a->kind == LIQUID ? LIQUID_BASE + age : age;
}

// Keep the heat left over from crossing either phase boundary.
static bool store_heat(World *w, int x, int y, const Material *a, int heat) {
    bool melted = a->kind == SOLID && heat >= MELT_HEAT;
    if (melted || (a->kind == LIQUID && heat < LIQUID_BASE)) {
        uint8_t product = melted ? a->melt : a->cool;
        change(w, x, y, product);
        a = &w->mat->cells[product];
        if (!a->conduct)
            return melted;
    }
    int age = heat - temperature(a, 0);
    set_heat(w, sim_tile(x, y), sim_index(x, y), age > UINT8_MAX ? UINT8_MAX : age);
    return melted;
}

bool sim_heat(World *w, int x, int y, uint8_t amount) {
    CellUnit unit = sim_unit(w, x, y);
    const Material *a = &w->mat->cells[unit.material];
    return store_heat(w, x, y, a, temperature(a, unit.age) + amount);
}

// A powder ignition can nudge the new grain sideways into empty space.
// Return its final column so heat can reserve the actual product cell.
static int ignite(World *w, int x, int y, uint8_t fuel) {
    uint8_t product = w->mat->cells[fuel].burn;
    if (product != fuel && material_powder(w->mat, fuel) && material_powder(w->mat, product)) {
        unsigned roll = seed_event(w->seeds.ignition_scatter, w->tick, sim_cell_key(w, x, y)) & 3;
        if (roll < 2) {
            int u = x + (roll ? 1 : -1);
            if (sim_at_for(w, u, y, product) == AIR) {
                sim_write(w, x, y, AIR);
                sim_write(w, u, y, product);
                ++w->transfers.converted;
                return u;
            }
        }
    }
    change(w, x, y, product);
    return x;
}

void sim_ignite_fuel(World *w, int x, int y) {
    uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
    if (w->mat->cells[c].burn)
        ignite(w, x, y, c);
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
    w->mat = material_catalog(textures);
    if (!map_start(w, station))
        return false;
    for (int t = 0; t < TILES; ++t) {
        if (!w->activity.wait[t] && !index_tile(w, t, false, true))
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

bool sim_init_assets(World *w, uint64_t seed, LoadMode mode, bool hash_state,
                     const TextureCatalog *textures) {
    return init(w, seed, mode, false, hash_state, textures);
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
                if (material_solid(w->mat, w->cells[t][k])) {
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
void sim_stain(World *w, int x, int y, uint8_t material) {
    const Material *a = &w->mat->cells[material];
    if (!a->stain || (a->stain_odds > 1 && seed_xy(w->seeds.splatter, (uint32_t)w->origin.x + x,
                                                   (uint32_t)w->origin.y + y) %
                                               a->stain_odds))
        return;
    uint8_t ink = a->stain, edge = a->edge;
    if (!inside(x, y) || sim_blocked(w, x, y))
        return;
    int t = sim_tile(x, y), k = sim_index(x, y);
    if (!material_solid(w->mat, w->cells[t][k])) {
        if (w->rigid)
            rigid_stain(w, x, y, material);
        return;
    }
    if (art_read(&w->wall, t)[k] == ink)
        return;
    ++w->stains;
    art_edit(&w->wall, t)[k] = ink;
    sim_mark(&w->redraw, t);
    StainPixel pixels[STAIN_PIXELS];
    int count = texture_splatter(w->seeds.splatter, w->origin, x, y, ROOM_W, ROOM_H, pixels);
    for (int i = 0; i < count; ++i) {
        int a = pixels[i].x, b = pixels[i].y;
        int tile = sim_tile(a, b), index = sim_index(a, b);
        if (!sim_blocked(w, a, b) && material_solid(w->mat, w->cells[tile][index]) &&
            art_read(&w->wall, tile)[index] != ink) {
            art_edit(&w->wall, tile)[index] = edge;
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

void sim_place_player(World *w, int slot, Player player, Origin position) {
    player.x = (position.x - w->origin.x) * SUBCELL;
    player.y = (position.y - w->origin.y) * SUBCELL;
    player.vx = player.vy = 0;
    player.grounded = player.swimming = player.slippery_support = false;
    player.spawned = true;
    w->players[slot] = player;
    w->placed |= 1u << slot;
}

void sim_despawn(World *w, int slot) {
    rigid_remove_player(w, slot);
    w->placed &= ~(1u << slot);
    w->players[slot] = (Player){0};
    w->previous[slot] = (Input){0};
}

void sim_material(World *w, int64_t x, int64_t y, int radius, uint8_t material, bool cut_props) {
    // Clip before narrowing or squaring. Even when the center is outside
    // the grid, both distances are now at most INT32_MAX.
    if (x + radius < 0 || y + radius < 0 || x - radius >= ROOM_W || y - radius >= ROOM_H)
        return;
    int left = x < radius ? 0 : x - radius;
    int top = y < radius ? 0 : y - radius;
    int right = x + radius >= ROOM_W ? ROOM_W - 1 : x + radius;
    int bottom = y + radius >= ROOM_H ? ROOM_H - 1 : y + radius;
    for (int b = top; b <= bottom; ++b) {
        int64_t dy = b - y, span = (int64_t)radius * radius - dy * dy;
        for (int a = left; a <= right; ++a) {
            int64_t dx = a - x;
            if (dx * dx > span || w->activity.wait[sim_tile(a, b)] ||
                sim_marked(&w->excluded, sim_tile(a, b)))
                continue;
            if (material &&
                (w->cells[sim_tile(a, b)][sim_index(a, b)] ||
                 (w->rigid && (material_liquid(w->mat, material) ? rigid_foreground_at(w, a, b)
                                                                 : rigid_blocking_at(w, a, b))) ||
                 (material_blocks(w->mat, material) && player_occupies(w->players, a, b))))
                continue;
            if (cut_props && w->rigid)
                rigid_edit(w, a, b, ERASE);
            uint8_t old = w->cells[sim_tile(a, b)][sim_index(a, b)];
            change(w, a, b, cut_props ? w->mat->cells[old].hit : material);
        }
    }
    if (cut_props && w->rigid)
        rigid_cut(w, x, y, radius);
}

static void stamp(World *w, Input in, bool station, bool edit_props) {
    int r = in.op == CUT ? CUT_RADIUS : in.radius;
    bool erase = in.op == CUT || in.op == ERASE;
    uint8_t material = frame_fills(in.op) ? frame_material(in.op)
                       : in.op == IGNITE  ? w->mat->flame
                                          : AIR;
    // Keep edits inside a scripted page, including cuts through its drain.
    int height = station ? STATION_H : ROOM_H;
    for (int y = in.y - r; y <= in.y + r && y < height; ++y)
        for (int x = in.x - r; x <= in.x + r; ++x) {
            int a = x - in.x, b = y - in.y;
            if (!inside(x, y) || sim_blocked(w, x, y) || a * a + b * b > r * r)
                continue;
            uint8_t old = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if (edit_props && w->rigid && rigid_at(w, x, y)) {
                // Erase both layers. Liquid brushes pass through background wood,
                // and an ignition in oil targets the oil in front of the prop.
                if (erase) {
                    rigid_edit(w, x, y, in.op);
                } else if ((old == AIR && !material_liquid(w->mat, material) &&
                            (!frame_fills(in.op) || rigid_blocking_at(w, x, y))) ||
                           rigid_foreground_at(w, x, y)) {
                    if (in.op == IGNITE || in.op == HEAT_TOOL || in.op == COOL_TOOL)
                        rigid_edit(w, x, y, in.op);
                    continue;
                }
            }
            if (material_blocks(w->mat, material) && player_occupies(w->players, x, y))
                continue;
            const Material *def = &w->mat->cells[old];
            if (in.op == HEAT_TOOL) {
                if (def->conduct)
                    sim_heat(w, x, y, 16);
                else if (def->melt)
                    change(w, x, y, def->melt);
                else if (def->burn)
                    ignite(w, x, y, old);
            } else if (in.op == COOL_TOOL) {
                if (def->conduct) {
                    int heat = temperature(def, sim_unit(w, x, y).age);
                    store_heat(w, x, y, def, def->kind == LIQUID ? heat - 16 : 0);
                } else if (def->cool || material_flame(w->mat, old))
                    change(w, x, y, def->cool);
            } else if (in.op == IGNITE && def->burn)
                ignite(w, x, y, old);
            else if (old == AIR || erase)
                change(w, x, y, erase && in.op == CUT ? def->hit : material);
        }
    if (edit_props && w->rigid && erase)
        rigid_cut(w, in.x, in.y, r);
}

static void mix_exchange(World *w, int pos, int other) {
    int x = pos % ROOM_W, y = pos / ROOM_W, u = other % ROOM_W, v = other / ROOM_W;
    int tile = sim_tile(x, y), index = sim_index(x, y);
    int dest = sim_tile(u, v), dest_index = sim_index(u, v);
    uint8_t a = w->cells[tile][index], b = w->cells[dest][dest_index];
    Texel ink = art_read(&w->wall, tile)[index], dest_ink = art_read(&w->wall, dest)[dest_index];
    exchange(w, x, y, a, u, v, b);
    // A material change clears its old paint. Keep the original paint with each unit.
    if (art_read(&w->wall, tile)[index] != dest_ink) {
        art_edit(&w->wall, tile)[index] = dest_ink;
        sim_mark(&w->redraw, tile);
    }
    if (art_read(&w->wall, dest)[dest_index] != ink) {
        art_edit(&w->wall, dest)[dest_index] = ink;
        sim_mark(&w->redraw, dest);
    }
}

static void mix_stamp(World *w, Input in, int slot, bool station) {
    int r = in.radius, height = station ? STATION_H : ROOM_H;
    int count = 0;
    // The flood queue is idle during brush edits. Every target occurs once in row order.
    for (int y = in.y - r; y <= in.y + r && y < height; ++y)
        for (int x = in.x - r; x <= in.x + r; ++x) {
            int dx = x - in.x, dy = y - in.y;
            if (!inside(x, y) || dx * dx + dy * dy > r * r || sim_blocked(w, x, y))
                continue;
            int t = sim_tile(x, y);
            if (!w->cells[t][sim_index(x, y)] || w->activity.wait[t] ||
                (w->rigid && sim_marked(&w->prop_tiles, t) && rigid_blocking_at(w, x, y)) ||
                player_occupies(w->players, x, y))
                continue;
            w->component[count++] = y * ROOM_W + x;
        }

    uint64_t seed = seed_event(w->seeds.mix, w->tick, slot);
    seed = seed_xy(seed, (uint32_t)w->origin.x + in.x, (uint32_t)w->origin.y + in.y);
    // Fisher–Yates gives each eligible cell one destination and conserves material.
    for (int n = count; n > 1; --n) {
        int j = seed_word(seed, n) % n;
        if (j != n - 1)
            mix_exchange(w, w->component[n - 1], w->component[j]);
    }
}

// Sample without replacement so even a small patch of fuel gets a spark.
// Finish choosing targets before turning oil into next tick's fuses.
void sim_crater(World *w, int cx, int cy, int radius) {
    stamp(w, (Input){.op = ERASE, .x = cx, .y = cy, .radius = radius}, false, false);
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
            if (!w->mat->cells[c].burn && !w->mat->cells[rigid_at(w, x, y)].burn)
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
        if (w->mat->cells[c].burn)
            ignite(w, x, y, c);
        else
            rigid_edit(w, x, y, IGNITE);
    }
}

static bool edit(World *w, Input in, int slot, bool external, bool station) {
    Player *player = &w->players[slot];
    if (!in.radius)
        return true;
    if (in.op == MIX_TOOL) {
        mix_stamp(w, in, slot, station);
        return true;
    }
    if (in.op == PAINT || in.op == PAINT_END)
        return brush(w, w->previous[slot], in);
    if (in.op == SPRAY)
        return spray(w, in.x, in.y);
    if (in.op == IDLE || (in.op >= JUMP && !frame_fills(in.op)))
        return true;
    if (in.op == DIG) {
        if (external || !player->spawned)
            return true;
        in.x = player->x / SUBCELL + PLAYER_W / 2;
        in.y = player->y / SUBCELL + PLAYER_H + DIG_DEPTH;
        in.op = ERASE;
        in.radius = DIG_RADIUS;
    }
    stamp(w, in, station, true);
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
                const uint8_t *cells = w->cells[sim_tile(x, y)] + y % TILE * TILE;
                for (int i = 0; i < TILE; ++i)
                    if (cells[i] && w->mat->cells[cells[i]].kind == EXPLOSIVE)
                        w->component[n++] = y * ROOM_W + x + i;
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
                const Material *a = &w->mat->cells[c];
                if (a->burn)
                    ignite(w, x, y, c);
                else if (material_blocks(w->mat, c))
                    change(w, x, y, a->hit);
                else if (!c)
                    change(w, x, y, w->mat->flame);
            }
        change(w, cx, cy, w->mat->flame);
    }
}

// Relative weights in integer units, shared by settling and pressure.
static inline bool displaces(const World *w, uint8_t c, uint8_t dest) {
    return material_liquid(w->mat, dest) && w->mat->cells[c].density > w->mat->cells[dest].density;
}

static inline bool fall_displaces(const World *w, uint8_t c, uint8_t dest) {
    const Material *a = &w->mat->cells[dest];
    if (a->kind == GAS)
        return !a->hot || (dest == w->mat->flame && material_powder(w->mat, c));
    return displaces(w, c, dest);
}

enum MoveFirst { VERTICAL, DIAGONAL, SIDEWAYS };

static bool gas_outlet(const World *w, int x, int y) {
    int col = x / TILE;
    if (y < 0 || !col || col == COLS - 1)
        return false;
    int above = sim_tile(x, y);
    // Use the loaded halo: one chunk of clearance upward and room to drift
    // one chunk to either side. A split or an ungenerated tile cannot certify air.
    for (int t = above - 1; t <= above + 1; ++t)
        if (!sim_marked(&w->blocked, t) || sim_marked(&w->excluded, t) || w->activity.wait[t] ||
            w->tiles[t].occupied)
            return false;
    // Props do not count toward terrain clearance, but the exit cell must be open.
    return !sim_marked(&w->prop_tiles, above) || !rigid_foreground_at(w, x, y);
}

static void move(World *w, int x, int y, uint8_t c, int side, enum MoveFirst first) {
    bool rising = w->mat->cells[c].kind == GAS;
    bool diagonal = first == DIAGONAL;
    int offsets[] = {diagonal ? side : 0, diagonal ? 0 : side, -side, side, -side};
    int start = first == SIDEWAYS ? 3 : 0;
    for (int attempt = 0; attempt < (rising ? 5 : 3); ++attempt) {
        int i = (start + attempt) % 5;
        int a = x + offsets[i], b = y + (i >= 3 ? 0 : rising ? -1 : 1);
        uint8_t dest = sim_at_for(w, a, b, c);
        if (dest == BARRIER && rising && a == x && y % TILE == 0 && gas_outlet(w, a, b)) {
            change(w, x, y, AIR);
            return;
        }
        if (dest != AIR && (rising || !fall_displaces(w, c, dest)))
            continue;
        // A diagonal gap between two touching solid corners is sealed.
        if (a != x && b != y && material_solid(w->mat, sim_at_for(w, x, b, c)) &&
            material_solid(w->mat, sim_at_for(w, a, y, c)))
            continue;
        int q = b * ROOM_W + a;
        if (dest != AIR && w->visited[q])
            continue;
        if (material_liquid(w->mat, dest) && w->mat->cells[dest].density >= 100) {
            // Water drag delays about one in four swaps. Stagger by cell and
            // tick to break up wide sheets of submerged sand.
            uint64_t sample = seed_event(w->seeds.drag, w->tick, sim_cell_key(w, a, b));
            if ((sample >> 62) == 0) {
                wake(w, x, y);
                return;
            }
        }
        exchange(w, x, y, c, a, b, dest);
        sim_visit(w, q, 1);
        if (dest != AIR)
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
        if ((dest != AIR && !displaces(w, liquid, dest)) || w->visited[y * ROOM_W + edge])
            return;
        uint8_t supply = sim_at(w, source, y);
        if (!material_liquid(w->mat, supply) || w->visited[y * ROOM_W + source])
            return;
        uint8_t above = sim_at(w, source, y - 1);
        if (dest != AIR) {
            // Exchange with the layer above, so every submerged shift lifts
            // lighter liquid. Same-height swaps can churn indefinitely.
            if (material_pool(w->mat, supply) != material_pool(w->mat, liquid))
                return;
            if (material_pool(w->mat, above) != material_pool(w->mat, liquid) ||
                w->visited[(y - 1) * ROOM_W + source])
                continue;
            supply = above;
        } else if (material_pool(w->mat, above) != material_pool(w->mat, supply) &&
                   !displaces(w, supply, above)) {
            // Keep the last shallow layer feeding a drain. Pull from the tail
            // only when a one-cell shift puts the front back on the lip.
            if (material_liquid(w->mat, sim_at(w, source - direction, y)) || edge != x + direction)
                continue;
            int drop = edge + direction;
            if (!material_solid(w->mat, sim_at(w, edge, y + 1)) || sim_at(w, drop, y) != AIR ||
                sim_at(w, drop, y + 1) != AIR)
                return;
        }
        int from = dest == AIR ? y : y - 1;
        exchange(w, source, from, supply, edge, y, dest);
        sim_visit(w, from * ROOM_W + source, 1);
        sim_visit(w, y * ROOM_W + edge, 1);
        uint8_t below = sim_at(w, edge, y + 1);
        if (below == AIR || displaces(w, supply, below))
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
    int pressure = (ROOM_H - y) * w->mat->cells[liquid].density;
    while (top > 0 && displaces(w, liquid, sim_at(w, x, top - 1))) {
        --top;
        if (w->visited[top * ROOM_W + x])
            return;
        pressure += w->mat->cells[sim_at(w, x, top)].density;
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
        uint8_t above = material_pool(w->mat, sim_at(w, x, y - 1));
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
            if (inside(a, b) && !w->visited[q] &&
                material_pool(w->mat, sim_at(w, a, b)) == liquid) {
                sim_visit(w, q, 1);
                w->component[n++] = q;
            }
        }
    }
    if (high.pressure - low.pressure <= w->mat->cells[liquid].density)
        return;
    for (int i = 0; i < high.count && i < low.count; ++i) {
        Column from = high.columns[i], to = low.columns[i];
        CellUnit unit = sim_unit(w, from.x, from.y);
        if (from.top < from.y)
            sim_put(w, from.x, from.y, sim_unit(w, from.x, from.top));
        sim_write(w, from.x, from.top, AIR);
        if (to.top < to.y) {
            sim_put(w, to.x, to.top - 1, sim_unit(w, to.x, to.y - 1));
            sim_visit(w, (to.top - 1) * ROOM_W + to.x, 1);
        }
        sim_put(w, to.x, to.y - 1, unit);
        sim_visit(w, (to.y - 1) * ROOM_W + to.x, 1);
    }
}

ContactEffect sim_contact(const World *w, uint8_t c, uint64_t tags, bool player, uint64_t key) {
    if (!tags || !c || c > w->mat->count)
        return CONTACT_NONE;
    uint64_t rules = w->mat->contact_rules[c];
    while (rules) {
        const Contact *r = &w->mat->contacts[work_pop(&rules)];
        if (r->player == player && (r->targets & tags))
            return r->odds == 1 || seed_event(w->seeds.ignition, w->tick, key) % r->odds == 0
                       ? r->effect
                       : CONTACT_NONE;
    }
    return CONTACT_NONE;
}

bool sim_ignites(const World *w, uint64_t source, int direction, uint8_t fuel) {
    const Material *a = &w->mat->cells[fuel];
    if (!a->burn)
        return false;
    if (a->ignition == 1)
        return true;
    uint64_t sample = seed_event(w->seeds.ignition, w->tick, direction);
    return seed_word(sample, source) % a->ignition == 0;
}

// Stagger the pairing by world column or row so a flat heat source
// doesn't warm a whole layer in lockstep. Refresh only between complete
// four-tick cycles. Both ends agree, even across a tile seam.
static int heat_partner(const World *w, int x, int y) {
    bool vertical = w->tick & 1;
    uint32_t lane = vertical ? (uint32_t)w->origin.x + x : (uint32_t)w->origin.y + y;
    uint32_t epoch = (uint32_t)(w->tick / 64);
    uint64_t phase = seed_xy(w->seeds.conduction, lane, epoch * 2 + vertical) ^ (w->tick >> 1);
    if (vertical)
        return ((y ^ phase) & 1) ? 0 : 3;
    return ((x ^ phase) & 1) ? 1 : 2;
}

static int share_heat(World *w, int x, int y, int heat, bool prop) {
    int t = sim_tile(x, y), k = sim_index(x, y);
    const Material *b = &w->mat->cells[w->cells[t][k]];
    int other = prop ? rigid_temperature(w, x, y) : temperature(b, w->ages[t][k]);
    if (heat <= other + 1)
        return heat;
    int transfer = (heat - other) / 2;
    if (prop ? rigid_heat(w, x, y, transfer) : store_heat(w, x, y, b, other + transfer))
        sim_visit(w, y * ROOM_W + x, 1);
    return heat - transfer;
}

// The grid owns any liquid or gas in front of a background prop.
// An exposed shell occupies an otherwise empty reaction site.
typedef struct {
    uint8_t grid, shell;
} ContactCell;

static inline ContactCell contact_cell(const World *w, int x, int y, const uint8_t *source_age) {
    if (!inside(x, y) || sim_blocked(w, x, y))
        return (ContactCell){BARRIER, AIR};
    int t = sim_tile(x, y);
    if (w->activity.wait[t])
        return (ContactCell){BARRIER, AIR};
    uint8_t shell = sim_marked(&w->prop_tiles, t) ? rigid_neighbor(w, x, y, source_age) : AIR;
    return (ContactCell){w->cells[t][sim_index(x, y)], shell};
}

// Apply one directed rule per contact. Products cannot start another
// reaction later in the same sweep. A consumed source stops immediately.
static void react(World *w, int x, int y, uint8_t c, uint8_t *prop_age) {
    const Materials *m = w->mat;
    const Material *a = &m->cells[c];
    int t = sim_tile(x, y), k = sim_index(x, y);
    if (!a->neighbors) {
        if (w->ages[t][k] + 1 == a->lifetime)
            change(w, x, y, a->expire);
        else {
            ++w->ages[t][k];
            w->tiles[t].age_dirty = true;
        }
        return;
    }
    bool flame = material_flame(m, c), touching = false;
    if (flame || a->kind == SOURCE) {
        for (int d = 0; d < 4; ++d) {
            int u = x + dx[d], v = y + dy[d];
            ContactCell cell = contact_cell(w, u, v, NULL);
            if (m->cells[cell.grid ? cell.grid : cell.shell].quench) {
                change(w, x, y, AIR);
                if (cell.grid)
                    change(w, u, v, m->vapor);
                else
                    rigid_convert(w, u, v, m->vapor);
                sim_visit(w, v * ROOM_W + u, 1);
                return;
            }
        }
    }
    bool molten = a->conduct && a->kind == LIQUID;
    int heat = prop_age ? *prop_age : a->conduct ? temperature(a, w->ages[t][k]) : 0;
    int partner = heat ? heat_partner(w, x, y) : -1;
    uint64_t source = sim_cell_key(w, x, y);
    for (int d = 0; d < 4; ++d) {
        int u = x + dx[d], v = y + dy[d];
        ContactCell cell = contact_cell(w, u, v, prop_age);
        bool prop = !cell.grid && cell.shell;
        uint8_t next = prop ? cell.shell : cell.grid;
        // Flames on props have their own burn and quench pass.
        if (next == BARRIER || (prop && material_flame(m, next)))
            continue;
        bool hot = a->hot || heat >= IGNITION_HEAT;
        if (hot && cell.shell && cell.grid) {
            // Fire can still catch wood behind an overlapping liquid.
            touching |= m->cells[cell.shell].burn != 0;
            if (sim_ignites(w, source, d, cell.shell))
                rigid_edit(w, u, v, IGNITE);
        }
        if (!next && heat && !(w->tick % 8))
            --heat;
        const Material *b = &m->cells[next];
        if (heat && b->conduct) {
            if (d == partner)
                heat = share_heat(w, u, v, heat, prop);
            if (molten && heat < LIQUID_BASE)
                break;
            continue;
        }
        // Cool even below boiling. Limit boiling against molten metal to
        // one contact per eight ticks so immersion draws heat gradually.
        if (heat && b->quench &&
            (!b->melt || heat < b->heat_cost + HEAT_RESERVE || (molten && w->tick % 8))) {
            if (molten || w->tick % 4 == 1)
                --heat;
            continue;
        }
        // A conductor's ordinary pair rules (such as rust) apply only when cold.
        Reaction r = m->pairs[c][next];
        if (!r.odds && !heat && !a->hot && a->kind != SOURCE)
            continue;
        uint8_t product = BARRIER;
        bool ignited = false, consumed = false;
        if (!heat && r.odds &&
            (r.odds == 1 ||
             seed_word(seed_event(w->seeds.ignition, w->tick, d), source) % r.odds == 0)) {
            product = r.other;
            if (r.self != BARRIER) {
                consumed = r.self != c;
                if (prop_age)
                    rigid_convert(w, x, y, r.self);
                else
                    change(w, x, y, r.self);
                if (a->hot && material_solid(m, r.self) && m->cells[r.self].conduct)
                    set_heat(w, t, k, QUENCHED_HEAT);
            }
        } else if (a->hot && b->conduct) {
            uint8_t amount = a->kind == LIQUID ? 4 : FLAME_HEAT;
            if (prop ? rigid_heat(w, u, v, amount) : sim_heat(w, u, v, amount))
                sim_visit(w, v * ROOM_W + u, 1);
        } else if (a->hot && b->melt)
            product = b->melt;
        else if (heat && b->melt && b->melt != next && heat >= b->heat_cost + HEAT_RESERVE) {
            product = b->melt;
            heat -= b->heat_cost;
        } else if (hot && b->burn) {
            touching = true;
            if (sim_ignites(w, source, d, next)) {
                product = b->burn;
                ignited = true;
            }
        } else if (a->kind == SOURCE && !d && !next) {
            uint64_t column = (int64_t)w->origin.x + x, row = (int64_t)w->origin.y + y;
            if ((w->tick + w->seeds.hearth + column + 3 * row) % 6 == 0)
                product = m->flame;
        }
        if (product != BARRIER && (product != next || (b->lifetime && sim_unit(w, u, v).age))) {
            if (prop && ignited)
                rigid_edit(w, u, v, IGNITE);
            else if (prop)
                rigid_convert(w, u, v, product);
            else if (ignited)
                u = ignite(w, u, v, next);
            else
                change(w, u, v, product);
            sim_visit(w, v * ROOM_W + u, 1);
            if (molten)
                break;
        }
        if (consumed)
            return;
    }
    if (prop_age) {
        *prop_age = heat;
        return;
    }
    if (a->conduct)
        store_heat(w, x, y, a, heat);
    if (a->expire == BARRIER)
        return;
    uint8_t age = w->ages[t][k];
    if (age + 1 == a->lifetime) {
        change(w, x, y, a->expire);
        return;
    }
    ++w->ages[t][k];
    w->tiles[t].age_dirty = true;
    if (!flame || !age || (touching && age < FIRE_LINGER_TICKS))
        return;
    uint64_t sample = seed_event(w->seeds.rise, w->tick, source);
    if (sample % FIRE_RISE_ODDS == 0)
        move(w, x, y, c, sample >> 63 ? 1 : -1, (sample >> 62) & 1 ? DIAGONAL : VERTICAL);
}

void sim_react_prop(World *w, int x, int y, uint8_t material, uint8_t *age) {
    react(w, x, y, material, age);
}

enum Pass { FALL, SPREAD, PRESSURE, RISE, HEAT };

// Check seam outlets against the real destination. The scalar pass
// still checks reservations and the two sealed corners of a diagonal.
static bool outlet(const World *w, uint8_t c, int x, int y) {
    uint8_t dest = sim_at(w, x, y);
    return !dest || fall_displaces(w, c, dest);
}

static WorkSet adjacent(WorkSet bits) {
    return bits | bits << 1 | bits >> 1;
}

static WorkSet candidates(const World *w, int t, int y, enum Pass pass) {
    const CellRows *rows = &w->rows;
    int row = y % TILE;
    if (pass == HEAT)
        return rows->reactive[t][row];
    if (pass == RISE)
        return rows->gas[t][row];
    WorkSet liquids = rows->liquid[t][row];
    if (pass == PRESSURE) {
        int above = sim_tile(t % COLS * TILE, y - 1);
        return sim_marked(&w->blocked, above) || sim_marked(&w->prop_tiles, above)
                   ? liquids
                   : liquids & rows->solid[above][(y - 1) % TILE];
    }
    WorkSet grains = pass == FALL ? rows->grain[t][row] : 0;
    if (!(grains | liquids))
        return 0;
    if (pass == FALL && ++y == ROOM_H)
        return 0;
    int target = y / TILE * COLS + t % COLS;
    row = y % TILE;
    WorkSet open = ~(rows->solid[target][row] | rows->grain[target][row]);
    WorkSet jobs = grains & adjacent(open);
    WorkSet pools = rows->liquid[target][row];
    jobs |= liquids & adjacent(open & ~pools);
    // Compare the first two densities in parallel. Only pairs touching
    // another density need the scalar check, even in a deeply mixed pool.
    if (liquids && pools) {
        int src = (y - (pass == FALL)) % TILE;
        jobs |= (liquids & ~rows->lighter[t][src]) & adjacent(rows->lighter[target][row]);
        jobs |= rows->extra[t][src] & adjacent(pools);
        jobs |= liquids & adjacent(rows->extra[target][row]);
    }
    WorkSet edges = (liquids | grains) & ~jobs;
    int left = t % COLS * TILE;
    const uint8_t *source = w->cells[t] + ((y - (pass == FALL)) % TILE) * TILE;
    if ((edges & 1) && outlet(w, source[0], left - 1, y))
        jobs |= 1;
    if ((edges >> 63) && outlet(w, source[63], left + TILE, y))
        work_add(&jobs, 63);
    return jobs;
}

static int pop_column(WorkSet *jobs, int direction) {
    if (direction > 0)
        return work_pop(jobs);
    int col = TILE - 1 - __builtin_clzll(*jobs);
    *jobs ^= UINT64_C(1) << col;
    return col;
}

static inline void scan_cell(World *w, int x, int y, uint8_t c, enum Pass pass, int direction,
                             int side) {
    int p = y * ROOM_W + x;
    if (w->visited[p])
        return;
    if (pass == FALL && (material_powder(w->mat, c) || material_liquid(w->mat, c)))
        move(w, x, y, c, side, VERTICAL);
    else if (pass == RISE && w->mat->cells[c].kind == GAS && !material_flame(w->mat, c)) {
        // Sample each cell independently so neighboring gas can drift in opposite directions.
        uint64_t sample = seed_event(w->seeds.rise, w->tick, sim_cell_key(w, x, y));
        move(w, x, y, c, sample >> 63 ? 1 : -1, (sample & 3) == 0 ? SIDEWAYS : VERTICAL);
    } else if (pass == SPREAD && material_liquid(w->mat, c)) {
        flow(w, x, y, -direction, c);
        flow(w, x, y, direction, c);
    } else if (pass == PRESSURE && material_liquid(w->mat, c) &&
               material_solid(w->mat, sim_at(w, x, y - 1)))
        equalize(w, p, material_pool(w->mat, c));
    else if (pass == HEAT && w->mat->cells[c].reactive)
        react(w, x, y, c, NULL);
}

// Traverse each world row continuously. Skipping empty tile spans must never
// change which neighbor gets first claim on a newly vacated cell.
static void scan_row(World *w, int y, enum Pass pass, const int *columns, int count, bool full) {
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

        const uint8_t *row = &w->cells[t][y % TILE * TILE];
        // Dense spans and the reference sweep can walk the bytes directly.
        if (jobs == UINT64_MAX) {
            w->work.tested += TILE;
            // Even the reference scan can reject a uniform inert row by
            // comparing its bytes directly, independent of the row masks.
            if (full &&
                (!row[0] || (material_solid(w->mat, row[0]) &&
                             (pass != HEAT || !w->mat->cells[row[0]].reactive))) &&
                !memcmp(row, row + 1, TILE - 1))
                continue;
            for (int i = 0; i < TILE; ++i) {
                int col = direction > 0 ? i : TILE - 1 - i;
                uint8_t c = row[col];
                if (c && (pass == HEAT || !material_solid(w->mat, c)))
                    scan_cell(w, tx * TILE + col, y, c, pass, direction, side);
            }
            continue;
        }
        while (jobs) {
            int col = pop_column(&jobs, direction);
            ++w->work.tested;
            if (row[col])
                scan_cell(w, tx * TILE + col, y, row[col], pass, direction, side);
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
        int count = pass == HEAT ? tile->reactive : pass == RISE ? tile->gas : tile->mobile;
        if ((full || count) && !sim_marked(&w->blocked, t))
            columns[n++] = col;
    }
    return n;
}

static void sweep(World *w, enum Pass pass, bool full) {
    // Pressure shares the fall marks. Only submerged ceilings can start a search.
    if (pass != PRESSURE)
        sim_clear_visits(w);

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
            scan_row(w, y, pass, columns, count, full);
            if (pass == FALL)
                scan_row(w, y, SPREAD, columns, count, full);
        }
    }
}

_Static_assert(TILE == 64, "one 64-bit mask per tile row");

static WorkSet stain_targets(const World *w, int t, int row) {
    // A prop tile can also expose a paintable surface. Keep the exact
    // coverage and activity checks in sim_at and sim_stain.
    return sim_marked(&w->prop_tiles, t) ? UINT64_MAX : w->rows.solid[t][row];
}

static void stain_row(World *w, int t, int row) {
    int y = t / COLS * TILE + row;
    WorkSet solid = stain_targets(w, t, row);
    WorkSet contacts = (solid << 1) | (solid >> 1);
    if (t % COLS)
        contacts |= stain_targets(w, t - 1, row) >> (TILE - 1);
    if (t % COLS < COLS - 1)
        contacts |= (stain_targets(w, t + 1, row) & 1) << (TILE - 1);
    if (y > 0)
        contacts |= stain_targets(w, row ? t : t - COLS, (row + TILE - 1) % TILE);
    if (y + 1 < ROOM_H)
        contacts |= stain_targets(w, row + 1 < TILE ? t : t + COLS, (row + 1) % TILE);
    contacts &= w->rows.liquid[t][row];
    while (contacts) {
        int col = work_pop(&contacts);
        uint8_t c = w->cells[t][row * TILE + col];
        if (!w->mat->cells[c].stain)
            continue;
        int x = t % COLS * TILE + col;
        for (int d = 0; d < 4; ++d) {
            int a = x + dx[d], b = y + dy[d];
            if (material_solid(w->mat, sim_at(w, a, b)))
                sim_stain(w, a, b, c);
        }
    }
}

// Droplets and sweeping props stamp their impacts first. Check every
// changed row once, leaving settled pools idle.
static void stain_contacts(World *w) {
    for (int t = 0; t < TILES; ++t) {
        WorkSet rows = w->stain_rows[t];
        if (!rows || sim_marked(&w->blocked, t))
            continue;
        while (rows)
            stain_row(w, t, work_pop(&rows));
    }
    memset(w->stain_rows, 0, sizeof w->stain_rows);
}

// Odd phases can also pair the tile's right or bottom edge with its neighbor.
static bool can_mix(const World *w, int t, int seam) {
    MaterialSet near = w->tiles[t].present;
    if (seam >= 0)
        for (int i = 0; i < MATERIAL_WORDS; ++i)
            near.words[i] |= w->tiles[seam].present.words[i];
    for (int i = 0; i < MATERIAL_WORDS; ++i) {
        uint64_t local = w->tiles[t].present.words[i];
        while (local) {
            const MaterialSet *partners = &w->mat->mixes[64 * i + work_pop(&local)];
            for (int j = 0; j < MATERIAL_WORDS; ++j)
                if (partners->words[j] & near.words[j])
                    return true;
        }
    }
    return false;
}

static void diffuse_tile(World *w, int t, int seam, int phase, uint64_t random) {
    bool vertical = phase >= 2;
    int parity = phase % 2;
    bool uniform = w->tiles[t].kinds == 1;
    int first = vertical ? (uniform ? TILE - 1 : parity) : 0;
    int end = vertical && seam < 0 ? TILE - 1 : TILE;
    int left = t % COLS * TILE, top = t / COLS * TILE;
    uint64_t sample = seed_word(random, sim_tile_key(w, t));
    for (int row = first; row < end; row += 1 + vertical) {
        int next_tile = vertical && row == TILE - 1 ? seam : t;
        int next_row = (row + vertical) % TILE;
        WorkSet neighbors = w->rows.liquid[next_tile][next_row];
        if (!vertical) {
            neighbors >>= 1;
            if (seam >= 0)
                neighbors |= (w->rows.liquid[seam][row] & 1) << (TILE - 1);
            neighbors &= UINT64_C(0x5555555555555555) << parity;
            if (uniform)
                neighbors &= UINT64_C(1) << (TILE - 1);
        }
        WorkSet pairs = w->rows.liquid[t][row] & neighbors;
        if (!pairs)
            continue;
        pairs &= seed_word(sample, row);
        const uint8_t *source = &w->cells[t][row * TILE];
        while (pairs) {
            int col = work_pop(&pairs);
            int next_col = (col + !vertical) % TILE;
            int other = !vertical && col == TILE - 1 ? seam : next_tile;
            uint8_t a = source[col], b = w->cells[other][next_row * TILE + next_col];
            if (a == b || w->mat->cells[a].density != w->mat->cells[b].density)
                continue;
            int x = left + col, y = top + row;
            int u = x + !vertical, v = y + vertical;
            if ((sim_marked(&w->prop_tiles, t) && sim_at(w, x, y) != a) ||
                (sim_marked(&w->prop_tiles, other) && sim_at(w, u, v) != b))
                continue;
            exchange(w, x, y, a, u, v, b);
        }
    }
}

// Pair adjacent cells along one axis with even or odd starting positions.
// The four tick phases cover each edge once per round. Disjoint pairs avoid
// scan-order bias and prevent a unit from moving twice during diffusion.
static void diffuse_liquids(World *w) {
    uint64_t pass = w->tick - 1;
    int phase = (pass ^ seed_word(w->seeds.diffusion, pass / 4)) & 3;
    uint64_t random = seed_word(w->seeds.pairs, w->tick);
    for (int t = 0; t < TILES; ++t) {
        if (!w->tiles[t].kinds || sim_marked(&w->blocked, t) || w->activity.wait[t])
            continue;
        int seam = -1;
        if (phase == 1 && t % COLS < COLS - 1)
            seam = t + 1;
        if (phase == 3 && t < TILES - COLS)
            seam = t + COLS;
        if (seam >= 0 &&
            (!w->tiles[seam].kinds || sim_marked(&w->blocked, seam) || w->activity.wait[seam]))
            seam = -1;
        if (seam < 0 && w->tiles[t].kinds == 1)
            continue;
        if (can_mix(w, t, seam))
            diffuse_tile(w, t, seam, phase, random);
    }
}

static int view_left(int center) {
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
    if (rect.left < 0)
        rect.left = 0;
    if (rect.top < 0)
        rect.top = 0;
    if (rect.right > COLS)
        rect.right = COLS;
    if (rect.bottom > ROWS)
        rect.bottom = ROWS;
    if (rect.left >= rect.right)
        return false;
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
        if (!in.radius && !(w->placed & (1u << i)))
            continue;
        const Player *p = &w->players[i];
        Origin center = {p->x / SUBCELL + PLAYER_W / 2, p->y / SUBCELL + PLAYER_H / 2};
        if (p->spawned) {
            int left = w->endless ? center.x - VIEW_W / 2 : view_left(center.x);
            sim_include_view(&area, p, in.controls, left, center.y - VIEW_H / 2);
        }
        if (in.op == DIG) {
            if (!p->spawned)
                continue;
            int x = center.x, y = center.y + PLAYER_H / 2 + DIG_DEPTH;
            sim_include(&cuts,
                        sim_rect(x - DIG_RADIUS, y - DIG_RADIUS, x + DIG_RADIUS, y + DIG_RADIUS));
        } else if (frame_places_prop(in.op)) {
            sim_include(&area.active, sim_rect(in.x - 2 * TILE, in.y - 2 * TILE, in.x + 2 * TILE,
                                               in.y + 2 * TILE));
        } else if ((in.op >= IGNITE && in.op <= CUT) || frame_fills(in.op) || in.op == MIX_TOOL ||
                   in.op == GRAB || in.op == DRAG || in.op == TOSS) {
            int reach =
                in.op <= ERASE || frame_fills(in.op) || in.op == MIX_TOOL ? in.radius : CUT_RADIUS;
            if (reach < CUT_RADIUS)
                reach = CUT_RADIUS;
            TileRect target = sim_rect(in.x - reach, in.y - reach, in.x + reach, in.y + reach);
            sim_include(&area.active, target);
            if (in.op == ERASE || in.op == CUT || in.op == HEAT_TOOL || in.op == COOL_TOOL)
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
    if (!stroke && !(op >= IGNITE && op <= CUT) && !frame_fills(op) && op != SPRAY &&
        op != MIX_TOOL)
        return false;
    int dx = UINT8_MAX + (stroke ? VIEW_MAX_W : 0);
    int dy = UINT8_MAX + (stroke ? VIEW_MAX_H : 0);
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

typedef struct {
    World *world;
    const DamageEvent *event;
    bool *carve;
} DamageCall;

static bool emit_damage(void *context) {
    DamageCall *call = context;
    World *w = call->world;
    // A handler may itself call the engine. It already owns this grid.
    WorkerJob *job = w->job;
    w->job = NULL;
    bool ok = w->damage.emit(w->damage.context, w, call->event, call->carve);
    w->job = job;
    return ok;
}

bool sim_damage(World *w, const DamageEvent *event, bool *carve) {
    DamageCall call = {.world = w, .event = event, .carve = carve};
    return workers_call(w->job, emit_damage, &call);
}

static bool step(World *w, const Frame *frame, bool full_scan, unsigned external, bool station,
                 const Footprint *neighbors) {
    if (w->tick == UINT64_MAX || frame->tick != w->tick + 1)
        return false;
    // Tests and local controllers can supply frames directly. Reject the whole frame
    // before any player changes the grid.
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (frame_fills(in.op) && frame_material(in.op) > w->mat->count)
            return false;
        if (!frame_local_slot(in) &&
            !(w->endless && (external & (1u << i)) && frame_valid_slot(in) &&
              sim_brush_reaches(in.op, in.x, in.y)))
            return false;
    }
    if (!w->endless && w->activity.mode != RESIDENT &&
        (!map_submit(&w, 1, NULL, 0) || !map_receive(&w, 1, NULL, NULL)))
        return false;
    for (int i = 0; i < PLAYERS; ++i) {
        if (frame->slots[i].op == DESPAWN)
            sim_despawn(w, i);
    }
    ++w->tick;
    memset(&w->work, 0, sizeof w->work);
    sim_begin_edits(w);
    w->edits_started = false;
    w->stains = 0;
    // A station's right wall needs a collider in the adjacent tile.
    if (station)
        sim_include(&w->blocked, sim_rect(STATION_W + TILE, 0, ROOM_W - 1, ROOM_H - 1));
    TileSet prop_area = {0};
    if (w->activity.limited && !activate(w, frame, neighbors, &prop_area))
        return false;
    w->placed = 0;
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
        if (in.op == KICK && w->players[i].spawned && !(external & (1u << i)) &&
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
    diffuse_liquids(w);
    stain_contacts(w);
    int ignitions[PLAYERS], count = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        Player *player = &w->players[i];
        if (!player->spawned || sim_blocked(w, player->x / SUBCELL, player->y / SUBCELL))
            continue;
        int pos = player_heat(w, i);
        if (player->burning && (w->damage.players & (1u << DAMAGE_BURN))) {
            DamageEvent event = {.kind = DAMAGE_BURN,
                                 .tick = w->tick,
                                 .amount = 1,
                                 .slot = i,
                                 .source_slot = -1,
                                 .x = player->x / SUBCELL + PLAYER_W / 2,
                                 .y = player->y / SUBCELL + PLAYER_H / 2};
            bool carve = false;
            if (!sim_damage(w, &event, &carve))
                return false;
        }
        if (pos >= 0)
            ignitions[count++] = pos;
    }
    // A shared contact must not light another player earlier in slot order.
    for (int i = 0; i < count; ++i) {
        int x = ignitions[i] % ROOM_W, y = ignitions[i] / ROOM_W;
        uint8_t c = sim_at(w, x, y);
        if (w->mat->cells[c].burn)
            sim_ignite_fuel(w, x, y);
        else if (w->mat->cells[rigid_foreground_at(w, x, y)].burn)
            rigid_edit(w, x, y, IGNITE);
    }
    if (w->rigid && !rigid_impacts(w))
        return false;
    if (w->activity.limited && !rigid_expire_tmp(w, &prop_area))
        return false;
    if (w->support.pending && !rigid_detach(w))
        return false;
    w->blocked = (TileSet){0};
    for (int i = 0; i < PLAYERS; ++i)
        w->previous[i] = frame->slots[i].op == DESPAWN ? (Input){0} : frame->slots[i];
    sim_commit(w, full_scan);
    return true;
}

bool sim_step(World *w, const Frame *frame, bool full_scan) {
    return sim_step_room(w, frame, full_scan, NULL);
}

bool sim_step_room(World *w, const Frame *frame, bool full_scan, const Footprint *area) {
    return step(w, frame, full_scan, 0, false, area);
}

bool sim_step_window(World *w, const Frame *frame, unsigned slots, const Footprint *neighbors) {
    return step(w, frame, false, ~slots, false, neighbors);
}

bool sim_step_station(World *w, const Frame *frame, bool full_scan, unsigned external) {
    return step(w, frame, full_scan, external, true, NULL);
}
