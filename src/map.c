#include "map.h"
#include "map_worker.h"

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
        _Static_assert(MAP_PROP_LIMIT <= (SIZE_MAX - sizeof(MapProps)) / sizeof(MapProp),
                       "a bounded spawn list fits in memory");
        MapProps *grown = capacity <= MAP_PROP_LIMIT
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

uint64_t map_hash_pending(const World *w, uint64_t hash) {
    for (int t = 0; t < TILES; ++t) {
        const MapProps *props = w->pending_props[t];
        if (!props)
            continue;
        hash = sim_mix(sim_mix(hash, t), props->count);
        for (size_t i = 0; i < props->count; ++i) {
            PropRect b = props->items[i].bounds;
            hash = sim_mix(sim_mix(hash, (uint32_t)b.x), (uint32_t)b.y);
            hash = sim_mix(sim_mix(hash, b.width), b.height);
            hash = rigid_hash_pending(props->items[i].piece, hash);
        }
    }
    return hash;
}

void map_close(World *w) {
    map_worker_close(w->map);
    w->map = NULL;
    for (int t = 0; t < TILES; ++t) {
        map_free_props(w->pending_props[t]);
        w->pending_props[t] = NULL;
        map_free_chunk(w->incoming[t]);
        w->incoming[t] = NULL;
    }
}

static bool start_worker(World *w, bool initial);

bool map_start(World *w, bool station) {
    if (w->activity.mode == RESIDENT)
        return map_worker_resident(w, station);
    const WorldLayout *layout = texture_layout(w->textures);
    StartArea area = {0, 0, VIEW_W + (GUARD + 1) * TILE, SURFACE_Y + VIEW_H + GUARD * TILE};
    if (layout)
        area = w->activity.mode == SLOW_CHUNKS ? layout->delayed : layout->initial;
    TileSet start = {0};
    sim_include(&start,
                sim_rect(area.x, area.y, area.x + area.width - 1, area.y + area.height - 1));
    for (int t = 0; t < TILES; ++t)
        if (!sim_marked(&start, t))
            w->activity.wait[t] = COLD;
    return start_worker(w, true);
}

// The checkpoint stores elapsed time only. The worker reconstructs the
// original schedule, including loads due on the very next tick. A new
// world starts with an empty first delivery, before its first forecast.
static bool start_worker(World *w, bool initial) {
    unsigned max_age = w->activity.mode == SLOW_CHUNKS ? SLOW_MAX : LOAD_TICKS;
    if (!w->tick)
        max_age = 1;
    MapStart start = {.source = map_source(w->textures), .restoring = !initial};
    MapRequest requests[TILES];
    size_t count = 0;
    for (int t = 0; t < TILES; ++t) {
        unsigned age = w->activity.wait[t];
        if (!age)
            sim_mark(&start.loaded, t);
        if (age <= 1 || age == COLD)
            continue;
        if (age > max_age)
            return false;
        requests[count++] = (MapRequest){tile_origin(w, t), sim_tile_key(w, t), age};
    }
    w->map = map_worker_open(w->seeds.map, w->activity.mode, &start);
    if (!w->map)
        return false;
    map_worker_install(w, &start, initial);
    w->map_tick = w->tick;
    if (w->tick == UINT64_MAX || map_worker_submit(w->map, w->tick + 1, requests, count))
        return true;
    map_close(w);
    return false;
}

bool map_resume(World *w) {
    return w->activity.mode == RESIDENT || start_worker(w, false);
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
    World *root = grids[0];
    if (root->tick >= UINT64_MAX - 1)
        return true;
    if (outside_count > SIZE_MAX / sizeof(MapRequest) ||
        (size_t)count > (SIZE_MAX / sizeof(MapRequest) - outside_count) / TILES)
        return false;
    size_t needed = outside_count;
    for (int i = 0; i < count; ++i)
        for (int t = 0; t < TILES; ++t)
            needed += grids[i]->activity.wait[t] == 1;
    // A request made on tick n is sent before stepping n+1 so the worker
    // can prepare the n+2 batch concurrently.
    MapRequest *requests = needed ? malloc(needed * sizeof *requests) : NULL;
    if (needed && !requests)
        return false;
    size_t n = 0;
    for (int i = 0; i < count; ++i) {
        World *w = grids[i];
        for (int t = 0; t < TILES; ++t) {
            uint8_t *age = &w->activity.wait[t];
            if (*age == 1)
                requests[n++] = (MapRequest){tile_origin(w, t), sim_tile_key(w, t), LOAD_TICKS};
            if (*age && *age < COLD - 1)
                ++*age;
        }
    }
    for (size_t i = 0; i < outside_count; ++i)
        requests[n++] = (MapRequest){outside[i], sim_world_key(outside[i]), LOAD_TICKS};
    bool ok = root->endless ? map_worker_stream(root->map, root->tick + 2, requests, n)
                            : map_worker_submit(root->map, root->tick + 2, requests, n);
    free(requests);
    return ok;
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

bool map_receive(World *const grids[], int count, uint64_t through, bool poll, MapSink outside,
                 void *context) {
    if (count < 1)
        return false;
    World *root = grids[0];
    if (!root->map || through < root->map_tick || through > root->tick + 1)
        return false;
    // Gameplay has finished reading the previous round, even if the game
    // has no listener. Leave space for a complete reply when catching up.
    MessageQueue *inbox = map_worker_inbox(root->map);
    inbox->size = inbox->count = 0;
    while (root->map_tick < through) {
        if (poll && (inbox->size > MESSAGE_BACKLOG_BYTES - MESSAGE_BYTES ||
                     inbox->count > MESSAGE_BACKLOG - MESSAGE_COUNT))
            break;
        MapBatch batch;
        if (!map_worker_receive(root->map, !poll, &batch))
            return false;
        if (!batch.tick)
            return poll;
        bool ok = batch.tick == root->map_tick + 1;
        for (size_t i = 0; ok && i < batch.count; ++i) {
            ok = route(grids, count, batch.chunks[i], outside, context);
            if (ok)
                batch.chunks[i] = NULL;
        }
        root->map_tick = batch.tick;
        map_worker_dispose(&batch);
        if (!ok)
            return false;
    }
    return true;
}

// A loaded footprint in a bounded checkpoint has already been resolved.
// A split world may reunite two installed halves without any new arrivals.
enum Placement { WAITING, RESOLVED, READY };

static enum Placement placement(const World *w, const TileSet *ready, PropRect b) {
    if (b.x < 0 || b.y < 0 || b.x > ROOM_W - b.width || b.y > ROOM_H - b.height)
        return WAITING;
    // At startup scripted anchors may already have their entire footprint.
    // On restore they have been consumed exactly once, including conflicts.
    bool changed = w->endless || w->tick == 1;
    TileRect r = sim_rect(b.x, b.y, b.x + b.width - 1, b.y + b.height - 1);
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            int t = y * COLS + x;
            if (w->activity.wait[t])
                return WAITING;
            changed |= sim_marked(ready, t);
        }
    return changed ? READY : RESOLVED;
}

// Import through the regular write path to update row masks, collider seams,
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
           sim_blocks_player(w->cells[sim_tile(x, y)][sim_index(x, y)]);
}

static bool fits(const World *w, int left, int top, bool allow_imported) {
    if (left < 0 || top < 0 || left > ROOM_W - PLAYER_W || top > ROOM_H - PLAYER_H)
        return false;
    for (int y = top; y < top + PLAYER_H; ++y)
        for (int x = left; x < left + PLAYER_W; ++x)
            if (sim_blocks_player(sim_at(w, x, y)) && !(allow_imported && imported(w, x, y)))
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
            else if (sim_blocks_player(sim_at(w, x, y)))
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
            switch (prop.endless && !w->endless ? RESOLVED : placement(w, &ready, b)) {
            case WAITING:
                props->items[kept++] = prop;
                break;
            case RESOLVED:
                rigid_free_piece(prop.piece);
                break;
            case READY:
                if (!rigid_install(w, prop.piece, b))
                    return false;
                attempted = true;
                break;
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
