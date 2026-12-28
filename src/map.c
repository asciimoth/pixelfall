#include "map.h"
#include "checkpoint.h"
#include "map_loader.h"

#include <stdlib.h>
#include <string.h>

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

bool map_append_prop(MapProps **list, MapProp prop) {
    if (!prop.piece)
        return false;
    if (!*list || (*list)->count == (*list)->capacity) {
        size_t capacity = *list ? 2 * (*list)->capacity : 1;
        MapProps *grown = capacity <= (SIZE_MAX - sizeof(MapProps)) / sizeof(MapProp)
                              ? realloc(*list, sizeof(MapProps) + capacity * sizeof(MapProp))
                              : NULL;
        if (!grown) {
            rigid_free_piece(prop.piece);
            return false;
        }
        if (capacity == 1)
            grown->count = 0;
        grown->capacity = capacity;
        *list = grown;
    }
    (*list)->items[(*list)->count++] = prop;
    return true;
}

void map_free_props(MapProps *props) {
    if (props)
        for (size_t i = 0; i < props->count; ++i)
            rigid_free_piece(props->items[i].piece);
    free(props);
}

void map_free_chunk(MapChunk *chunk) {
    if (chunk)
        map_free_props(chunk->props);
    free(chunk);
}

static uint64_t hash_props(const MapProps *props, uint64_t hash) {
    size_t count = props ? props->count : 0;
    hash = sim_mix(hash, count);
    for (size_t i = 0; i < count; ++i) {
        const MapProp *prop = &props->items[i];
        PropRect b = prop->bounds;
        hash = sim_mix(sim_mix(hash, (uint32_t)b.x), (uint32_t)b.y);
        hash = sim_mix(sim_mix(hash, b.width), b.height);
        hash = rigid_hash_pending(prop->piece, sim_mix(hash, prop->endless));
    }
    return hash;
}

uint64_t map_hash_chunk(const MapChunk *chunk, uint64_t hash) {
    hash = sim_mix(hash, sim_world_key(chunk->origin));
    hash = sim_mix(hash, checkpoint_checksum(chunk->cells, sizeof chunk->cells));
    return hash_props(chunk->props, hash);
}

uint64_t map_hash_pending(const World *w, uint64_t hash) {
    for (int t = 0; t < TILES; ++t)
        if (w->pending_props[t])
            hash = hash_props(w->pending_props[t], sim_mix(hash, t));
    return hash;
}

void map_close(World *w) {
    map_loader_close(w->map);
    w->map = NULL;
    for (int t = 0; t < TILES; ++t) {
        map_free_props(w->pending_props[t]);
        w->pending_props[t] = NULL;
        map_free_chunk(w->incoming[t]);
        w->incoming[t] = NULL;
    }
}

bool map_start(World *w, bool station) {
    LoadMode mode = w->activity.mode;
    MapStart start = {.source = map_source(w->textures), .station = station};
    if (mode == RESIDENT) {
        if (!start.source)
            return true;
        sim_include(&start.loaded,
                    station ? sim_rect(0, 0, STATION_W, STATION_H) : (TileRect){0, 0, COLS, ROWS});
    } else {
        const WorldLayout *layout = texture_layout(w->textures);
        StartArea area = {0, 0, VIEW_W + (GUARD + 1) * TILE, SURFACE_Y + VIEW_H + GUARD * TILE};
        if (layout)
            area = mode == SLOW_CHUNKS ? layout->delayed : layout->initial;
        sim_include(&start.loaded,
                    sim_rect(area.x, area.y, area.x + area.width - 1, area.y + area.height - 1));
        for (int t = 0; t < TILES; ++t)
            if (!sim_marked(&start.loaded, t))
                w->activity.wait[t] = COLD;
    }
    w->map = map_loader_open(w->seeds.map, mode == RESIDENT ? ON_DEMAND : mode, &start);
    if (!w->map)
        return false;
    map_loader_install(w, &start);
    if (mode == RESIDENT) {
        map_loader_close(w->map);
        w->map = NULL;
    }
    return true;
}

// Restore deadlines without invoking generation for previously loaded tiles.
// Age one will be captured at the next tick, just like a new request.
bool map_resume(World *w) {
    if (w->activity.mode == RESIDENT)
        return true;
    MapStart start = {.source = map_source(w->textures)};
    w->map = map_loader_open(w->seeds.map, w->activity.mode, &start);
    if (!w->map)
        return false;
    unsigned max_age = w->activity.mode == SLOW_CHUNKS ? SLOW_MAX : LOAD_TICKS;
    // Preserve the callback order when different delays expire together.
    // Live requests enter the queue by tick, then by row-major tile index.
    unsigned oldest = 0;
    for (int t = 0; t < TILES; ++t) {
        unsigned age = w->activity.wait[t];
        if (age != COLD && age > oldest)
            oldest = age;
    }
    if (oldest > max_age || (!w->tick && oldest > 1))
        goto fail;
    for (unsigned age = oldest; age > 1; --age)
        for (int t = 0; t < TILES; ++t) {
            if (w->activity.wait[t] != age)
                continue;
            MapRequest request = {tile_origin(w, t), sim_tile_key(w, t), age};
            if (!map_loader_queue(w->map, request))
                goto fail;
        }
    return true;
fail:
    map_close(w);
    return false;
}

bool map_request_chunk(World *const grids[], int count, Origin origin) {
    for (int i = 0; i < count; ++i) {
        World *w = grids[i];
        int t = map_local_tile(w, origin.x / TILE, origin.y / TILE);
        if (t >= 0) {
            if (w->activity.wait[t] == COLD)
                w->activity.wait[t] = 1;
            return true;
        }
    }
    return false;
}

bool map_submit(World *const grids[], int count, const Origin *outside, size_t outside_count) {
    if (count < 1)
        return false;
    MapLoader *loader = grids[0]->map;
    if (!loader || (outside_count && !outside))
        return false;
    // Capture signed coordinates before any grid changes owner. Use the age
    // at this tick's start so the second tick delivers a normal request.
    for (int i = 0; i < count; ++i) {
        World *w = grids[i];
        for (int t = 0; t < TILES; ++t) {
            uint8_t *age = &w->activity.wait[t];
            if (*age == 1) {
                MapRequest request = {tile_origin(w, t), sim_tile_key(w, t), *age};
                if (!map_loader_queue(loader, request))
                    return false;
            }
            if (*age && *age < COLD - 1)
                ++*age;
        }
    }
    for (size_t i = 0; i < outside_count; ++i) {
        MapRequest request = {outside[i], sim_world_key(outside[i]), 1};
        if (!map_loader_queue(loader, request))
            return false;
    }
    return true;
}

static bool route(World *const grids[], int count, MapChunk *chunk, MapSink outside,
                  void *context) {
    for (int i = 0; i < count; ++i) {
        World *w = grids[i];
        int t = map_local_tile(w, chunk->origin.x / TILE, chunk->origin.y / TILE);
        if (t < 0)
            continue;
        if (w->activity.wait[t] && !w->incoming[t])
            w->incoming[t] = chunk;
        else
            map_free_chunk(chunk);
        return true;
    }
    if (outside)
        return outside(context, chunk);
    map_free_chunk(chunk);
    return true;
}

bool map_receive(World *const grids[], int count, MapSink outside, void *context) {
    MapBatch batch;
    if (count < 1 || !grids[0]->map || !map_loader_step(grids[0]->map, NULL, 0, &batch))
        return false;
    bool ok = true;
    for (size_t i = 0; ok && i < batch.count; ++i) {
        ok = route(grids, count, batch.chunks[i], outside, context);
        if (ok)
            batch.chunks[i] = NULL;
    }
    map_loader_dispose(&batch);
    return ok;
}

// A split world can reunite the two halves without any new arrivals.
static bool loaded(const World *w, PropRect b) {
    if (b.x < 0 || b.y < 0 || b.x > ROOM_W - b.width || b.y > ROOM_H - b.height)
        return false;
    TileRect r = sim_rect(b.x, b.y, b.x + b.width - 1, b.y + b.height - 1);
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x)
            if (w->activity.wait[y * COLS + x])
                return false;
    return true;
}

// Import through the regular write path to update row masks, collider seams,
// and material hashes. Live edits and colliding prop masks take precedence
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
        if (sim_marked(&w->prop_tiles, t) && rigid_blocking_at(w, x, y))
            continue;
        sim_put(w, x, y, (CellUnit){cell, sim_initial_age(w, x, y, cell, 0)});
        if (chunk->wall[k])
            art_edit(&w->wall, t)[k] = chunk->wall[k];
        ++w->transfers.added;
    }
    // Even an empty tile replaces a visible, solid placeholder.
    sim_mark(&w->redraw, t);
}

// Installation is the first writer of the tick. The write mask distinguishes
// newly imported terrain from live pixels, even when both are the same material.
static bool imported(const World *w, int x, int y) {
    WorkSet row = w->work.written[y * COLS + x / TILE];
    return ((row >> (x % TILE)) & 1) &&
           material_blocks(w->mat, w->cells[sim_tile(x, y)][sim_index(x, y)]);
}

static bool fits(const World *w, int left, int top, bool allow_imported) {
    if (left < 0 || top < 0 || left > ROOM_W - PLAYER_W || top > ROOM_H - PLAYER_H)
        return false;
    for (int y = top; y < top + PLAYER_H; ++y)
        for (int x = left; x < left + PLAYER_W; ++x)
            if (material_blocks(w->mat, sim_at(w, x, y)) && !(allow_imported && imported(w, x, y)))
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
            else if (material_blocks(w->mat, sim_at(w, x, y)))
                live = true;
        }
    if (!trapped)
        return;
    p->vx = p->vy = 0;
    p->grounded = p->slippery_support = false;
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
    bool pending = false;
    for (int t = 0; t < TILES; ++t) {
        MapChunk *chunk = w->incoming[t];
        if (chunk) {
            w->activity.wait[t] = 0;
            sim_mark(&ready, t);
            install(w, t, chunk);
            w->pending_props[t] = chunk->props;
            free(chunk);
            w->incoming[t] = NULL;
        }
        pending |= w->pending_props[t] != NULL;
    }
    if (sim_count(&ready))
        for (int i = 0; i < PLAYERS; ++i)
            if (w->players[i].spawned)
                rescue(w, &w->players[i]);

    if (!pending)
        return true;
    bool attempted = false;
    for (int t = 0; t < TILES; ++t) {
        MapProps *props = w->pending_props[t];
        if (!props)
            continue;
        size_t kept = 0;
        for (size_t i = 0; i < props->count; ++i) {
            MapProp prop = props->items[i];
            PropRect b = prop.bounds;
            b.x += t % COLS * TILE;
            b.y += t / COLS * TILE;
            // Clear the source before transferring ownership, including on failure.
            props->items[i].piece = NULL;
            if (prop.endless && !w->endless) {
                rigid_free_piece(prop.piece);
            } else if (!loaded(w, b)) {
                props->items[kept++] = prop;
            } else {
                if (!rigid_install(w, prop.piece, b))
                    return false;
                attempted = true;
            }
        }
        props->count = kept;
        if (!kept) {
            free(props);
            w->pending_props[t] = NULL;
        }
    }
    if (attempted)
        rigid_finish_install(w);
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
        if (w->activity.wait[t] == COLD && sim_marked(&forecast, t) && !sim_marked(&w->excluded, t))
            w->activity.wait[t] = 1;
}
