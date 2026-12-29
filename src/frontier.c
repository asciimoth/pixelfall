#include "frontier.h"
#include "map.h"
#include "map_loader.h"
#include "regions.h"

#include <stdlib.h>
#include <string.h>

// A sleeping uniform tile needs just one material byte. Retain other images
// so moving a grid never needs a synchronous call to the generator.
enum { BUCKETS = 4096, TILE_BYTES = TILE * TILE };
typedef struct Chunk {
    struct Chunk *next;
    int col, row;
    uint8_t wait, remaining, uniform;
    MapProps *pending_props; // Waiting for the rest of a spanning mask.
    MapChunk *arrival;       // Awaiting first installation.
    bool has_cells, has_ages, has_wall, has_seeds;
    uint8_t data[]; // Optional IDs, ages, wall texels and support checks, in order.
} Chunk;

typedef struct {
    unsigned slots;
    TileRect bounds; // Exclusive ownership in signed world tiles.
    Origin origin;
} Layout;

typedef struct {
    Layout layout, next;
    TileSet excluded;
    Footprint neighbors;
    Frame local;
    WorkerJob job;
    bool ok;
    bool move;
    World *world;
    Snapshot *view; // Only additional player grids need a streamed image.
    TileSet pending;
} GridWindow;

typedef struct Frontier {
    GridWindow *windows;
    Snapshot *views[PLAYERS]; // Reuse the additional player views across splits.
    World **worlds;           // Scratch for calls that borrow all live grids.
    size_t capacity;
    int count;
    Chunk *chunks[BUCKETS];
    Origin requests[WORLD_COMMANDS];
    size_t request_count;
    RigidStore store;
    uint64_t history;
} Frontier;

static Chunk **lookup(Frontier *f, int col, int row) {
    unsigned bucket = seed_xy(0, col, row) % BUCKETS;
    Chunk **link = &f->chunks[bucket];
    while (*link && ((*link)->col != col || (*link)->row != row))
        link = &(*link)->next;
    return link;
}

bool frontier_request_chunk(Session *s, Origin origin) {
    Frontier *f = s->frontier;
    Chunk **link = lookup(f, origin.x / TILE, origin.y / TILE);
    if (*link)
        return true;
    if (f->request_count == WORLD_COMMANDS)
        return false;
    Chunk *c = malloc(sizeof *c);
    if (!c)
        return false;
    // Already queued by the time arrange() can assign it to a moving grid.
    *c = (Chunk){.col = origin.x / TILE, .row = origin.y / TILE, .wait = 2};
    *link = c;
    f->requests[f->request_count++] = origin;
    if (s->world.hash_state)
        f->history = sim_mix(f->history, sim_world_key(origin));
    return true;
}

void frontier_chunks(const Session *s, FrontierVisit visit, void *context) {
    if (!s->frontier)
        return;
    for (int i = 0; i < BUCKETS; ++i)
        for (const Chunk *c = s->frontier->chunks[i]; c; c = c->next)
            if (!c->wait || c->arrival)
                visit(context, (Origin){c->col * TILE, c->row * TILE});
}

ChunkStatus frontier_chunk(const Session *s, Origin origin, const uint8_t **cells,
                           uint8_t *uniform) {
    if (!s->frontier)
        return CHUNK_MISSING;
    const Chunk *c = *lookup(s->frontier, origin.x / TILE, origin.y / TILE);
    if (!c)
        return CHUNK_MISSING;
    if (c->wait && !c->arrival)
        return CHUNK_PENDING;
    *cells = c->arrival ? c->arrival->cells : c->has_cells ? c->data : NULL;
    *uniform = c->uniform;
    return CHUNK_READY;
}

const MapProps *frontier_pending_props(const Session *s, int col, int row) {
    if (!s->frontier)
        return NULL;
    const Chunk *c = *lookup(s->frontier, col, row);
    if (!c)
        return NULL;
    return c->arrival ? c->arrival->props : c->pending_props;
}

static bool sleep_arrival(void *context, MapChunk *chunk) {
    Session *s = context;
    Frontier *f = s->frontier;
    int col = chunk->origin.x / TILE, row = chunk->origin.y / TILE;
    Chunk **link = lookup(f, col, row);
    if (!*link) {
        *link = calloc(1, sizeof **link);
        if (!*link)
            return false;
        (*link)->col = col;
        (*link)->row = row;
        (*link)->wait = COLD;
    }
    Chunk *c = *link;
    if (c->wait && !c->arrival) {
        // Lua can already read this tile. Hash it once, in delivery order,
        // without traversing the entire sleeping table on subsequent ticks.
        if (s->world.hash_state)
            f->history = map_hash_chunk(chunk, f->history);
        c->arrival = chunk;
    } else {
        map_free_chunk(chunk);
    }
    return true;
}

static bool freeze(Frontier *f, World *w) {
    if (!rigid_unload(w, &f->store))
        return false;
    for (int t = 0; t < TILES; ++t) {
        if (w->activity.wait[t] == COLD)
            continue;
        int col = w->origin.x / TILE + t % COLS, row = w->origin.y / TILE + t / COLS;
        Chunk **link = lookup(f, col, row);
        uint8_t wait = w->activity.wait[t];
        bool cells = !wait && memcmp(w->cells[t], w->cells[t] + 1, TILE_BYTES - 1);
        const Texel *wall = art_read(&w->wall, t);
        bool painted = !wait && w->wall.slot[t] && memcmp(wall, w->wall.pages[0], sizeof(ArtTile));
        size_t bytes = cells ? TILE_BYTES : 0;
        bool ages = !wait && (w->tiles[t].timed || w->tiles[t].conductors);
        bool seeds = !wait && sim_marked(&w->support.tiles, t);
        Chunk *c =
            malloc(sizeof *c + bytes + (ages ? TILE_BYTES : 0) + (painted ? sizeof(ArtTile) : 0) +
                   (seeds ? sizeof w->support.seeds[t] : 0));
        if (!c)
            return false;
        *c = (Chunk){.col = col,
                     .row = row,
                     .wait = wait,
                     .pending_props = w->pending_props[t],
                     .uniform = w->cells[t][0],
                     .has_cells = cells,
                     .has_ages = ages,
                     .has_wall = painted,
                     .has_seeds = seeds,
                     .remaining = w->activity.remaining[t]};
        w->pending_props[t] = NULL;
        *link = c;
        if (cells)
            memcpy(c->data, w->cells[t], bytes);
        if (ages) {
            memcpy(c->data + bytes, w->ages[t], TILE_BYTES);
            bytes += TILE_BYTES;
        }
        if (painted) {
            memcpy(c->data + bytes, wall, sizeof(ArtTile));
            bytes += sizeof(ArtTile);
        }
        if (seeds)
            memcpy(c->data + bytes, w->support.seeds[t], sizeof w->support.seeds[t]);
    }
    return true;
}

static void restore(Frontier *f, World *w, Origin origin, TileSet excluded) {
    w->endless = true;
    w->origin = origin;
    w->excluded = excluded;
    // Empty tiles already contain zero cells and ages. In particular, a
    // newly allocated grid need not fault in pages outside the loaded area.
    for (int t = 0; t < TILES; ++t) {
        if (w->tiles[t].occupied)
            memset(w->cells[t], 0, TILE_BYTES);
        if (w->tiles[t].timed || w->tiles[t].conductors)
            memset(w->ages[t], 0, TILE_BYTES);
    }
    art_reset(&w->wall);
    memset(w->activity.wait, COLD, TILES);
    memset(w->activity.remaining, 0, TILES);
    memset(&w->support, 0, sizeof w->support);
    for (int t = 0; t < TILES; ++t) {
        if (sim_marked(&excluded, t))
            continue;
        int col = w->origin.x / TILE + t % COLS, row = w->origin.y / TILE + t / COLS;
        Chunk **link = lookup(f, col, row);
        Chunk *c = *link;
        if (!c)
            continue;
        *link = c->next;
        w->pending_props[t] = c->pending_props;
        w->activity.wait[t] = c->wait;
        w->activity.remaining[t] = c->remaining;
        if (c->wait) {
            w->incoming[t] = c->arrival;
        } else if (c->has_cells) {
            memcpy(w->cells[t], c->data, TILE_BYTES);
        } else {
            memset(w->cells[t], c->uniform, TILE_BYTES);
        }
        size_t offset = c->has_cells ? TILE_BYTES : 0;
        if (c->has_ages) {
            memcpy(w->ages[t], c->data + offset, TILE_BYTES);
            offset += TILE_BYTES;
        }
        if (c->has_wall) {
            memcpy(art_edit(&w->wall, t), c->data + offset, sizeof(ArtTile));
            offset += sizeof(ArtTile);
        }
        if (c->has_seeds) {
            memcpy(w->support.seeds[t], c->data + offset, sizeof w->support.seeds[t]);
            sim_mark(&w->support.tiles, t);
            w->support.pending = true;
        }
        free(c);
    }
    sim_rebuild(w);
}

static bool contains(TileRect b, int col, int row) {
    return col >= b.left && col < b.right && row >= b.top && row < b.bottom;
}

// A rectangular cut can extend past the end of the other grid. Only
// exclude a chunk if another solver actually covers it. In corners beyond
// all the cut rectangles the first covering grid breaks the tie.
static TileSet exclusions(const Layout layout[], int count, int index) {
    TileSet excluded = {0};
    if (count == 1)
        return excluded;
    int x = layout[index].origin.x / TILE, y = layout[index].origin.y / TILE;
    for (int t = 0; t < TILES; ++t) {
        int col = x + t % COLS, row = y + t / COLS;
        if (contains(layout[index].bounds, col, row))
            continue;
        for (int j = 0; j < count; ++j) {
            int dx = col - layout[j].origin.x / TILE, dy = row - layout[j].origin.y / TILE;
            if (contains(layout[j].bounds, col, row) ||
                (j < index && (unsigned)dx < COLS && (unsigned)dy < ROWS)) {
                sim_mark(&excluded, t);
                break;
            }
        }
    }
    return excluded;
}

static int axis_origin(int first, int last, int extent, int margin, int old) {
    int low = INT32_MIN / TILE, high = INT32_MAX / TILE + 1 - extent;
    int start = old / TILE;
    if ((first >= start + margin || start == low) &&
        (last < start + extent - margin || start == high))
        return old;
    start = first + (last - first + 1) / 2 - extent / 2;
    if (start < low)
        start = low;
    if (start > high)
        start = high;
    return start * TILE;
}

// Split on the widest gap when the group outgrows one grid. The cut is
// between tile columns or rows, so a chunk can never be stepped twice.
static void partition(const Frontier *f, const Position positions[], unsigned slots,
                      TileRect bounds, Layout out[], int *count) {
    int left = INT32_MAX, right = INT32_MIN, top = INT32_MAX, bottom = INT32_MIN;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(slots & (1u << i)))
            continue;
        Position p = positions[i];
        if (p.x < left)
            left = p.x;
        if (p.x > right)
            right = p.x;
        if (p.y < top)
            top = p.y;
        if (p.y > bottom)
            bottom = p.y;
    }
    enum { MARGIN_X = VIEW_W / (2 * TILE) + GUARD + 2, MARGIN_Y = VIEW_H / (2 * TILE) + GUARD };
    bool horizontal = right - left >= COLS - 2 * MARGIN_X;
    if (!horizontal && bottom - top < ROWS - 2 * MARGIN_Y) {
        Origin old = f->windows[*count].layout.origin;
        Origin origin = {axis_origin(left, right, COLS, MARGIN_X, old.x),
                         axis_origin(top, bottom, ROWS, MARGIN_Y, old.y)};
        // A moving cut far beyond this grid cannot affect its solver.
        int x = origin.x / TILE, y = origin.y / TILE;
        if (bounds.left < x)
            bounds.left = x;
        if (bounds.right > x + COLS)
            bounds.right = x + COLS;
        if (bounds.top < y)
            bounds.top = y;
        if (bounds.bottom > y + ROWS)
            bounds.bottom = y + ROWS;
        out[(*count)++] = (Layout){slots, bounds, origin};
        return;
    }
    int gap = 0, cut = 0;
    unsigned before = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(slots & (1u << i)))
            continue;
        int a = horizontal ? positions[i].x : positions[i].y;
        int b = INT32_MAX;
        unsigned lower = 0;
        for (int j = 0; j < PLAYERS; ++j) {
            if (!(slots & (1u << j)))
                continue;
            int v = horizontal ? positions[j].x : positions[j].y;
            if (v <= a)
                lower |= 1u << j;
            else if (v < b)
                b = v;
        }
        if (b != INT32_MAX && b - a > gap) {
            gap = b - a;
            cut = a + (gap + 1) / 2;
            before = lower;
        }
    }
    TileRect lo = bounds, hi = bounds;
    if (horizontal)
        lo.right = hi.left = cut;
    else
        lo.bottom = hi.top = cut;
    // Keep the lowest participating slot in the primary (delayed) view.
    unsigned first = 1u << __builtin_ctz(slots);
    if (before & first) {
        partition(f, positions, before, lo, out, count);
        partition(f, positions, slots ^ before, hi, out, count);
    } else {
        partition(f, positions, slots ^ before, hi, out, count);
        partition(f, positions, before, lo, out, count);
    }
}

// Grid descriptors can move, but solvers and snapshots have stable addresses.
static bool reserve(Frontier *f, size_t needed) {
    if (needed <= f->capacity)
        return true;
    if (f->capacity > SIZE_MAX / 2)
        return false;
    size_t capacity = f->capacity ? 2 * f->capacity : PLAYERS;
    if (capacity < needed)
        capacity = needed;
    if (capacity > SIZE_MAX / sizeof *f->windows || capacity > SIZE_MAX / sizeof *f->worlds)
        return false;
    GridWindow *windows = calloc(capacity, sizeof *windows);
    World **worlds = malloc(capacity * sizeof *worlds);
    if (!windows || !worlds) {
        free(worlds);
        free(windows);
        return false;
    }
    if (f->capacity)
        memcpy(windows, f->windows, f->capacity * sizeof *windows);
    free(f->windows);
    free(f->worlds);
    f->windows = windows;
    f->worlds = worlds;
    f->capacity = capacity;
    return true;
}

// Player grids keep their existing cuts. Each extra grid yields every
// overlapping tile to earlier grids, including those added for other zones.
static TileSet zone_exclusions(const Frontier *f, int index) {
    TileSet excluded = {0};
    Origin origin = f->windows[index].next.origin;
    for (int i = 0; i < index; ++i) {
        Origin other = f->windows[i].next.origin;
        int x = other.x / TILE - origin.x / TILE, y = other.y / TILE - origin.y / TILE;
        sim_include(&excluded, (TileRect){x, y, x + COLS, y + ROWS});
    }
    return excluded;
}

// Sweep uncovered runs in world tile order. A run stays covered until
// the bottom of its grid, so skip rows up to the first such boundary.
static bool cover_zone(Frontier *f, TileRect b, int *count) {
    // Batch interfaces take an int grid count. Reject unrepresentable
    // layouts before starting a sweep of the entire signed coordinate range.
    int64_t tiles = (int64_t)(b.right - b.left) * (b.bottom - b.top);
    if (tiles > (int64_t)INT32_MAX * TILES)
        return false;
    for (int row = b.top; row < b.bottom;) {
        int bottom = b.bottom;
        for (int col = b.left; col < b.right;) {
            int i = 0;
            for (; i < *count; ++i) {
                Origin o = f->windows[i].next.origin;
                if ((unsigned)(col - o.x / TILE) < COLS && (unsigned)(row - o.y / TILE) < ROWS)
                    break;
            }
            if (i == *count) {
                if (i == INT32_MAX || !reserve(f, (size_t)i + 1))
                    return false;
                // Cover a full grid where possible. Center smaller remainders
                // unless the previous origin already covers the entire run.
                Origin old = f->windows[i].layout.origin;
                int right = b.right - col > COLS ? col + COLS : b.right;
                int end = b.bottom - row > ROWS ? row + ROWS : b.bottom;
                Origin origin = {axis_origin(col, right - 1, COLS, 0, old.x),
                                 axis_origin(row, end - 1, ROWS, 0, old.y)};
                f->windows[i].next = (Layout){.origin = origin};
                f->windows[i].excluded = zone_exclusions(f, i);
                ++*count;
            }
            Origin o = f->windows[i].next.origin;
            col = o.x / TILE + COLS;
            if (bottom > o.y / TILE + ROWS)
                bottom = o.y / TILE + ROWS;
        }
        row = bottom;
    }
    return true;
}

static GridWindow *window(const Session *s, int slot) {
    Frontier *f = s->frontier;
    for (int i = 0; i < f->count && f->windows[i].layout.slots; ++i)
        if (f->windows[i].layout.slots & (1u << slot))
            return &f->windows[i];
    return &f->windows[0];
}

World *frontier_world(const Session *s, int slot) {
    return window(s, slot)->world;
}

const Snapshot *frontier_view(const Session *s, int slot) {
    const GridWindow *grid = window(s, slot);
    return grid->view ? grid->view : session_view(s, UINT64_MAX);
}

const Snapshot *frontier_camera(const Session *s, const Snapshot *fallback, CameraRequest request) {
    if (!s->frontier || !request.mode || request.mode > CAMERA_FREE)
        return fallback;
    if (request.mode != CAMERA_FREE) {
        int slot = request.mode - 1;
        // Preserve the host's delayed snapshot when following within its grid.
        if (!fallback->remote[slot].player.spawned)
            return fallback;
        const Snapshot *target = frontier_view(s, slot);
        return target->players[slot].spawned ? target : fallback;
    }
    Position tile = regions_tile(request.center.x, request.center.y);
    const Frontier *f = s->frontier;
    for (int i = 0; i < f->count && f->windows[i].layout.slots; ++i) {
        const GridWindow *grid = &f->windows[i];
        int col = tile.x - grid->layout.origin.x / TILE;
        int row = tile.y - grid->layout.origin.y / TILE;
        // Overlapping grids only copy an active strip from their neighbor.
        if ((unsigned)col >= COLS || (unsigned)row >= ROWS ||
            sim_marked(&grid->excluded, row * COLS + col))
            continue;
        if (i)
            return grid->view ? grid->view : fallback;
        return fallback->frame.tick < s->verified ? fallback : session_view(s, UINT64_MAX);
    }
    return fallback;
}

bool frontier_resume_drag(const Session *s, int slot, Input *input) {
    const Frontier *f = s->frontier;
    for (int i = 0; i < f->count; ++i) {
        const World *w = f->windows[i].world;
        if (rigid_resume_drag(w, slot, input)) {
            input->x += w->origin.x;
            input->y += w->origin.y;
            return true;
        }
    }
    return false;
}

static Input local_input(Input in, Origin origin, bool external) {
    if (!in.radius)
        return in;
    int64_t x = (int64_t)in.x - origin.x, y = (int64_t)in.y - origin.y;
    if ((x >= 0 && x < ROOM_W && y >= 0 && y < ROOM_H) ||
        (external && sim_brush_reaches(in.op, x, y))) {
        in.x = x;
        in.y = y;
        return in;
    }
    // A stale pointer can be far outside the player's current grid. Retain
    // movement and avatar actions, never redirect a stamp to the new origin.
    in.x = in.y = 0;
    in.controls = (in.controls & MOVEMENT) | HIDE_CURSOR;
    if (in.op != TOGGLE_FLIGHT && in.op != KICK && in.op != DIG && in.op != JUMP &&
        in.op != CUSTOM) {
        in.op = IDLE;
        in.action = 0;
    }
    return in;
}

static void release(GridWindow *grid) {
    if (grid->world)
        sim_close(grid->world);
    free(grid->world);
    *grid = (GridWindow){0};
}

static bool arrange(Session *s, const Frame *frame, const CharacterEdit edits[PLAYERS]) {
    Frontier *f = s->frontier;
    Position positions[PLAYERS];
    Player players[PLAYERS];
    Origin origins[PLAYERS];
    Input previous[PLAYERS];
    unsigned slots = 0, spawned = 0, departed = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        if (frame->slots[i].op == DESPAWN) {
            if (!frame_valid_slot(frame->slots[i]))
                return false;
            departed |= 1u << i;
            continue;
        }
        World *w = frontier_world(s, i);
        Player p = w->players[i];
        if (!edits[i].place) {
            if (!p.spawned)
                continue;
            if (edits[i].remove) {
                departed |= 1u << i;
                continue;
            }
        }
        slots |= 1u << i;
        if (p.spawned)
            spawned |= 1u << i;
        players[i] = edits[i].remove ? (Player){0} : p;
        origins[i] = w->origin;
        previous[i] = edits[i].place ? (Input){0} : w->previous[i];
        if (previous[i].radius) {
            previous[i].x += w->origin.x;
            previous[i].y += w->origin.y;
        }
        Origin pos = edits[i].place
                         ? edits[i].position
                         : (Origin){w->origin.x + p.x / SUBCELL, w->origin.y + p.y / SUBCELL};
        positions[i] = regions_tile(pos.x + PLAYER_W / 2, pos.y + PLAYER_H / 2);
    }
    // Clear grips throughout the frontier before freezing any grids.
    for (int slot = 0; slot < PLAYERS; ++slot) {
        if (!(departed & (1u << slot)) && !edits[slot].place)
            continue;
        for (int j = 0; j < f->count; ++j)
            sim_despawn(f->windows[j].world, slot);
    }
    int count = 0;
    if (slots) {
        TileRect all = {INT32_MIN / TILE, INT32_MIN / TILE, INT32_MAX / TILE + 1,
                        INT32_MAX / TILE + 1};
        Layout players[PLAYERS];
        partition(f, positions, slots, all, players, &count);
        for (int i = 0; i < count; ++i) {
            f->windows[i].next = players[i];
            f->windows[i].excluded = exclusions(players, count, i);
        }
    }
    if (s->script_state) {
        const ActiveZones *zones = session_zones(s->script_state);
        for (size_t i = 0; i < zones->count; ++i)
            if (!cover_zone(f, zones->items[i].bounds, &count))
                return false;
    }
    if (!count) {
        // Keep the primary grid even when the last avatar or zone leaves.
        f->windows[0].next = (Layout){.origin = s->world.origin};
        f->windows[0].excluded = (TileSet){0};
        count = 1;
    }
    bool changed = false;
    for (int i = 0; i < count || i < f->count; ++i) {
        GridWindow *grid = &f->windows[i];
        Layout old = grid->layout, next = grid->next;
        // Joining or leaving can keep the solver when grid ownership stays put.
        grid->move = i >= count || i >= f->count || old.origin.x != next.origin.x ||
                     old.origin.y != next.origin.y ||
                     (old.slots & ~departed) != (next.slots & spawned) ||
                     memcmp(&grid->world->excluded, &grid->excluded, sizeof grid->excluded);
        changed |= grid->move;
    }
    if (changed) {
        if (s->world.hash_state)
            f->history = sim_mix(f->history, s->world.digest);
        for (int i = 0; i < f->count; ++i)
            if (f->windows[i].move && !freeze(f, f->windows[i].world))
                return false;
        for (int i = count; i < f->count; ++i)
            release(&f->windows[i]);
        for (int i = f->count; i < count; ++i) {
            GridWindow *grid = &f->windows[i];
            grid->world = calloc(1, sizeof *grid->world);
            if (!grid->world)
                return false;
            grid->world->seeds = s->world.seeds;
            grid->world->textures = s->world.textures;
            grid->world->mat = s->world.mat;
            grid->world->tick = s->world.tick;
            grid->world->hash_state = s->world.hash_state;
            grid->world->activity.mode = s->world.activity.mode;
            grid->world->activity.limited = true;
        }
        f->count = count;
    }
    for (int j = 0; j < count; ++j) {
        GridWindow *grid = &f->windows[j];
        grid->layout = grid->next;
        // A visitor can enter or leave an existing zone without moving
        // the solver. Capture a complete first image on each visit.
        if (j && !s->headless && grid->layout.slots && !grid->view) {
            // Player grids precede any grids owned only by script zones.
            // Keep at most PLAYERS - 1 extra images. Refresh every tile and
            // start the new visit without a previous player's kick animation.
            if (!f->views[j]) {
                Snapshot *v = calloc(1, sizeof *v);
                if (!v)
                    return false;
                art_reset(&v->overlay.texel);
                memset(v->cells, BARRIER, sizeof v->cells);
                for (int t = 0; t < TILES; ++t)
                    art_fill(&v->overlay.texel, t, LOADING_INK);
                f->views[j] = v;
            }
            grid->view = f->views[j];
            memset(grid->view->kicks, 0, sizeof grid->view->kicks);
            memset(grid->view->supports, 0, sizeof grid->view->supports);
            memset(grid->view->coasting, 0, sizeof grid->view->coasting);
            sim_include(&grid->pending, (TileRect){0, 0, COLS, ROWS});
        } else if (!grid->layout.slots)
            grid->view = NULL;
        World *w = grid->world;
        if (grid->move) {
            restore(f, w, grid->layout.origin, grid->excluded);
            memset(w->players, 0, sizeof w->players);
            memset(w->previous, 0, sizeof w->previous);
        }
        for (int i = 0; i < PLAYERS; ++i) {
            if (!(slots & (1u << i)))
                continue;
            // The previous point of a paint stroke belongs to every grid
            // the next segment can touch, even after a cut changes hands.
            bool owner = grid->layout.slots & (1u << i);
            if (grid->move && previous[i].op == PAINT)
                w->previous[i] = local_input(previous[i], w->origin, !owner);
            if (!owner)
                continue;
            if (edits[i].place) {
                sim_place_player(w, i, players[i], edits[i].position);
            } else if (grid->move) {
                Player p = players[i];
                p.x += (origins[i].x - w->origin.x) * SUBCELL;
                p.y += (origins[i].y - w->origin.y) * SUBCELL;
                w->players[i] = p;
            }
        }
        if (grid->move && !rigid_reload(w, &f->store))
            return false;
    }
    if (changed)
        rigid_discard_transients(&f->store);
    return true;
}

bool frontier_open(Session *s) {
    if (s->world.tick || s->regions || s->frontier || s->world.activity.mode == RESIDENT)
        return false;
    Frontier *f = calloc(1, sizeof *f);
    if (!f)
        return false;
    if (!reserve(f, PLAYERS)) {
        free(f);
        return false;
    }
    s->frontier = f;
    f->count = 1;
    f->windows[0].world = &s->world;
    if (!map_loader_outside(s->world.map, sleep_arrival, s)) {
        frontier_close(s);
        return false;
    }
    s->world.endless = true;
    return true;
}

void frontier_close(Session *s) {
    Frontier *f = s->frontier;
    if (!f)
        return;
    for (size_t i = 1; i < f->capacity; ++i)
        release(&f->windows[i]);
    free(f->worlds);
    free(f->windows);
    for (int i = 1; i < PLAYERS; ++i)
        free(f->views[i]);
    for (int i = 0; i < BUCKETS; ++i)
        while (f->chunks[i]) {
            Chunk *c = f->chunks[i];
            f->chunks[i] = c->next;
            map_free_props(c->pending_props);
            map_free_chunk(c->arrival);
            free(c);
        }
    rigid_discard(&f->store);
    free(f);
    s->frontier = NULL;
}

static void step_grid(void *context) {
    GridWindow *grid = context;
    grid->ok = sim_step_window(grid->world, &grid->local, grid->layout.slots, &grid->neighbors);
}

// Run the first grid here. Other grids may reach Lua damage, event delivery
// or solver creation early, but only the owner services those calls, in order.
// Always join the whole batch before releasing scratch or reporting failure.
static bool step_grids(Frontier *f, Workers *workers) {
    GridWindow *grids = f->windows;
    if (!workers || f->count == 1) {
        for (int i = 0; i < f->count; ++i) {
            grids[i].world->workers = workers;
            step_grid(&grids[i]);
            grids[i].world->workers = NULL;
            if (!grids[i].ok)
                return false;
        }
        return true;
    }
    for (int i = 1; i < f->count; ++i) {
        grids[i].world->job = &grids[i].job;
        workers_submit(workers, &grids[i].job, step_grid, &grids[i]);
    }
    step_grid(grids);
    bool ok = grids->ok;
    for (int i = 1; i < f->count; ++i) {
        if (ok) {
            workers_wait(&grids[i].job);
            ok = grids[i].ok;
        } else {
            // Do not dispatch later events into a failed script.
            workers_discard(&grids[i].job);
        }
        grids[i].world->job = NULL;
    }
    return ok;
}

bool frontier_step(Session *s, Frame *frame) {
    Frontier *f = s->frontier;
    if (!frame->tick || frame->tick != s->world.tick + 1)
        return false;
    // Capture requests using the old origins, then deliver to the new owners.
    World **worlds = f->worlds;
    for (int i = 0; i < f->count; ++i)
        worlds[i] = f->windows[i].world;
    CharacterEdit edits[PLAYERS] = {0};
    if (s->script && !s->script(s->script_context, s, worlds, f->count, &f->store, frame, edits))
        return false;
    if (!map_submit(worlds, f->count, f->requests, f->request_count))
        return false;
    f->request_count = 0;
    if (!arrange(s, frame, edits))
        return false;
    worlds = f->worlds;
    for (int i = 0; i < f->count; ++i)
        worlds[i] = f->windows[i].world;
    if (!map_receive(worlds, f->count, sleep_arrival, s))
        return false;
    if (s->script_state)
        for (int i = 0; i < f->count; ++i) {
            rigid_bind_events(worlds[i], &s->script_state->events);
            worlds[i]->damage = s->script_state->damage;
        }
    // Project the same pre-step poses into every overlapping grid. A player
    // can see across a cut even when the next player is many columns away.
    for (int j = 0; j < f->count; ++j)
        f->windows[j].neighbors = (Footprint){.active = session_zone_tiles(s, worlds[j])};
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!in.radius && !edits[i].place)
            continue;
        const World *owner = frontier_world(s, i);
        const Player *p = &owner->players[i];
        if (!p->spawned)
            continue;
        for (int j = 0; j < f->count; ++j) {
            const World *w = f->windows[j].world;
            if (owner == w)
                continue;
            int64_t dx = (int64_t)owner->origin.x - w->origin.x;
            int64_t dy = (int64_t)owner->origin.y - w->origin.y;
            if (dx <= -ROOM_W || dx >= ROOM_W || dy <= -ROOM_H || dy >= ROOM_H)
                continue;
            int left = dx + p->x / SUBCELL + PLAYER_W / 2 - VIEW_W / 2;
            int top = dy + p->y / SUBCELL + PLAYER_H / 2 - VIEW_H / 2;
            sim_include_view(&f->windows[j].neighbors, p, in.controls, left, top);
        }
    }
    for (int j = 0; j < f->count; ++j) {
        GridWindow *grid = &f->windows[j];
        World *w = worlds[j];
        Frame local = {.tick = frame->tick};
        for (int i = 0; i < PLAYERS; ++i) {
            bool owner = grid->layout.slots & (1u << i);
            Input in = local_input(frame->slots[i], w->origin, !owner);
            // Route actions to neighboring solvers too. An idle cursor needs
            // only the slot's view, even when the slot has no character.
            if (in.radius && (in.op != IDLE || window(s, i) == grid))
                local.slots[i] = in;
        }
        grid->local = local;
    }
    if (!step_grids(f, s->workers))
        return false;
    if (!s->world.hash_state)
        return true;
    // Combine off-grid history with the current grids in solver order.
    uint64_t digest = f->history;
    for (int j = 0; j < f->count; ++j) {
        const World *w = worlds[j];
        digest = sim_mix(sim_mix(digest, w->origin.x), w->origin.y);
        digest = sim_mix(digest, w->digest);
    }
    s->world.digest = digest;
    return true;
}

// Borrow presentation pixels only. Keep the true loaded/active masks and
// collision fields separate, and undo these overlays on the next refresh.
static void share_view(Snapshot *v, TileSet *pending, const World *w, const Snapshot *other,
                       unsigned slots) {
    // Keep the original owner coordinates even for non-overlapping grids.
    for (int i = 0; i < PLAYERS; ++i)
        if (slots & (1u << i))
            v->remote[i] = (PlayerLocation){other->origin, other->players[i]};
    int64_t dx = (int64_t)other->origin.x - v->origin.x;
    int64_t dy = (int64_t)other->origin.y - v->origin.y;
    if (dx <= -ROOM_W || dx >= ROOM_W || dy <= -ROOM_H || dy >= ROOM_H)
        return;
    for (int i = 0; i < PLAYERS; ++i) {
        GripPose grip = other->grips[i];
        if (rigid_holding(grip) && !rigid_holding(v->grips[i])) {
            grip.x += dx;
            grip.y += dy;
            if ((unsigned)grip.x < ROOM_W && (unsigned)grip.y < ROOM_H)
                v->grips[i] = grip;
        }
        if (!(slots & (1u << i)))
            continue;
        Player p = session_project_player(v->remote[i], v->origin);
        if (!p.spawned)
            continue;
        Input in = other->frame.slots[i];
        if (in.radius) {
            in.x += other->origin.x;
            in.y += other->origin.y;
        }
        v->players[i] = p;
        v->frame.slots[i] = local_input(in, v->origin, false);
        v->kicks[i] = other->kicks[i];
        v->supports[i] = other->supports[i];
        v->coasting[i] = other->coasting[i];
    }
    for (int word = 0; word < TILE_WORDS; ++word) {
        WorkSet edge = w->excluded.words[word] & v->active_tiles.words[word];
        while (edge) {
            int t = 64 * word + work_pop(&edge);
            int x = t % COLS - dx / TILE, y = t / COLS - dy / TILE;
            if ((unsigned)x >= COLS || (unsigned)y >= ROWS)
                continue;
            int from = y * COLS + x;
            if (!sim_marked(&other->loaded_tiles, from))
                continue;
            memcpy(v->cells[t], other->cells[from], TILE_BYTES);
            skin_copy_tile(&v->overlay.texel, t, &other->overlay.texel, from,
                           &other->overlay.skins);
            uint64_t *to[] = {v->overlay.pickable, v->overlay.airborne, v->overlay.foreground,
                              v->overlay.background};
            const uint64_t *src[] = {other->overlay.pickable, other->overlay.airborne,
                                     other->overlay.foreground, other->overlay.background};
            for (int i = 0; i < 4; ++i)
                memcpy(to[i] + t * TILE, src[i] + from * TILE, TILE * sizeof(uint64_t));
            sim_mark(pending, t);
        }
    }
}

void frontier_publish(Session *s, Snapshot *host) {
    Frontier *f = s->frontier;
    // Player grids come first and own every tile in their combined
    // footprint. The remaining grids supply no pixels to these views.
    int count = 1;
    for (; count < f->count && f->windows[count].view; ++count) {
        GridWindow *grid = &f->windows[count];
        World *w = grid->world;
        for (int j = 0; j < TILE_WORDS; ++j)
            grid->pending.words[j] |= w->redraw.words[j];
        w->redraw = (TileSet){0};
        session_capture(w, grid->view, grid->view, &grid->pending);
        session_add_neighbor(host, grid->view);
    }
    for (int i = 0; i < count; ++i) {
        GridWindow *grid = &f->windows[i];
        Snapshot *v = i ? grid->view : host;
        TileSet *pending = i ? &grid->pending : &s->pending[host->frame.tick % (DELAY + 1)];
        for (int j = 0; j < count; ++j)
            if (i != j)
                share_view(v, pending, grid->world, j ? f->windows[j].view : host,
                           f->windows[j].layout.slots);
    }
}
