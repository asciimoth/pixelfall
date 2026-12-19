#include "frontier.h"
#include "map.h"
#include "regions.h"

#include <stdlib.h>
#include <string.h>

// The local grids are caches, never a modulus on world positions. A sleeping
// chunk needs its own bytes only if it differs from the procedural source.
enum { BUCKETS = 4096, TILE_BYTES = TILE * TILE };
typedef struct Chunk {
    struct Chunk *next;
    int col, row;
    uint8_t wait, remaining;
    MapChunk *image;
} Chunk;

typedef struct {
    unsigned slots;
    TileRect bounds; // Exclusive ownership in signed world tiles.
    Origin origin;
} Layout;

typedef struct {
    Layout layout;
    World *world;
    Snapshot *view; // Additional grids need only their latest streamed image.
    TileSet pending;
} GridWindow;

typedef struct Frontier {
    GridWindow windows[PLAYERS];
    int count;
    Chunk *chunks[BUCKETS];
    RigidStore store;
    unsigned resolved_props;
    uint64_t history;
} Frontier;

static Chunk **lookup(Frontier *f, int col, int row) {
    unsigned bucket = texture_noise(col, row) % BUCKETS;
    Chunk **link = &f->chunks[bucket];
    while (*link && ((*link)->col != col || (*link)->row != row))
        link = &(*link)->next;
    return link;
}

// Route a spanning response before any solver steps. Each grid installs its
// own cells through map_complete, sharing the primary grid's generation cache.
// Outside every grid, record a pristine sleeping tile for the next restore.
static bool route_batch(Frontier *f, TileRect bounds, TileSet routed[]) {
    for (int row = bounds.top; row < bounds.bottom; ++row)
        for (int col = bounds.left; col < bounds.right; ++col) {
            bool resident = false;
            for (int i = 0; i < f->count; ++i) {
                World *w = f->windows[i].world;
                int t = map_local_tile(w, col, row);
                if (t < 0)
                    continue;
                if (w->activity.wait[t])
                    w->activity.wait[t] = 1;
                sim_mark(&routed[i], t);
                resident = true;
                break;
            }
            if (resident)
                continue;
            Chunk **link = lookup(f, col, row);
            if (!*link) {
                *link = calloc(1, sizeof **link);
                if (!*link)
                    return false;
                (*link)->col = col;
                (*link)->row = row;
            }
            (*link)->wait = 0;
        }
    return true;
}

static bool route_arrivals(Frontier *f) {
    TileSet routed[PLAYERS] = {0};
    for (int i = 0; i < f->count; ++i) {
        const World *w = f->windows[i].world;
        for (int t = 0; t < TILES; ++t) {
            if (w->activity.wait[t] != 1 || sim_marked(&routed[i], t))
                continue;
            Origin origin = {w->origin.x + t % COLS * TILE, w->origin.y + t / COLS * TILE};
            TileRect b = map_batch_bounds(origin);
            if (map_spans_tiles(b) && !route_batch(f, b, routed))
                return false;
        }
    }
    return true;
}

static const MapChunk *pristine(Frontier *f, int col, int row) {
    Origin origin = {col * TILE, row * TILE};
    MapBatch batch = map_generate(&f->windows[0].world->source, origin);
    return map_chunk(batch, origin);
}

static bool freeze(Frontier *f, World *w) {
    f->resolved_props |= w->resolved_props;
    if (!rigid_unload(w, &f->store))
        return false;
    for (int t = 0; t < TILES; ++t) {
        if (w->activity.wait[t] == COLD)
            continue;
        int col = w->origin.x / TILE + t % COLS, row = w->origin.y / TILE + t / COLS;
        Chunk **link = lookup(f, col, row);
        Chunk *c = malloc(sizeof *c);
        if (!c)
            return false;
        *c = (Chunk){.col = col,
                     .row = row,
                     .wait = w->activity.wait[t],
                     .remaining = w->activity.remaining[t]};
        *link = c;
        if (c->wait)
            continue;
        const MapChunk *chunk = pristine(f, col, row);
        if (!memcmp(chunk->cells, w->cells[t], TILE_BYTES) &&
            !memcmp(chunk->wall, w->wall[t], TILE_BYTES))
            continue;
        c->image = malloc(sizeof *c->image);
        if (!c->image)
            return false;
        memcpy(c->image->cells, w->cells[t], TILE_BYTES);
        memcpy(c->image->wall, w->wall[t], TILE_BYTES);
    }
    return true;
}

static void restore(Frontier *f, World *w, Origin origin, TileSet excluded) {
    w->endless = true;
    w->resolved_props = f->resolved_props;
    w->origin = origin;
    w->excluded = excluded;
    memset(w->cells, 0, sizeof w->cells);
    memset(w->wall, 0, sizeof w->wall);
    memset(w->activity.wait, COLD, TILES);
    memset(w->activity.remaining, 0, TILES);
    for (int t = 0; t < TILES; ++t) {
        if (sim_marked(&excluded, t))
            continue;
        int col = w->origin.x / TILE + t % COLS, row = w->origin.y / TILE + t / COLS;
        Chunk **link = lookup(f, col, row);
        Chunk *c = *link;
        if (!c)
            continue;
        *link = c->next;
        w->activity.wait[t] = c->wait;
        w->activity.remaining[t] = c->remaining;
        if (c->image) {
            memcpy(w->cells[t], c->image->cells, TILE_BYTES);
            memcpy(w->wall[t], c->image->wall, TILE_BYTES);
        } else if (!c->wait) {
            const MapChunk *chunk = pristine(f, col, row);
            memcpy(w->cells[t], chunk->cells, TILE_BYTES);
            memcpy(w->wall[t], chunk->wall, TILE_BYTES);
        }
        free(c->image);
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

static GridWindow *window(const Session *s, int slot) {
    Frontier *f = s->frontier;
    for (int i = 0; i < f->count; ++i)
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
        (external && sim_brush_reaches(in.tool, x, y))) {
        in.x = x;
        in.y = y;
        return in;
    }
    // A stale pointer can be far outside the player's current grid. Retain
    // movement and avatar actions, never redirect a stamp to the new origin.
    in.x = in.y = 0;
    in.controls = (in.controls & MOVEMENT) | HIDE_CURSOR;
    if (in.tool != TOGGLE_FLIGHT && in.tool != KICK && in.tool != DIG && in.tool != JUMP &&
        in.tool != RETURN_TO_SPAWN) {
        in.tool = IDLE;
        in.action = 0;
    }
    return in;
}

static void release(GridWindow *grid) {
    if (grid->world)
        rigid_close(grid->world);
    free(grid->world);
    free(grid->view);
    *grid = (GridWindow){0};
}

static bool arrange(Session *s, const Frame *frame) {
    Frontier *f = s->frontier;
    Position positions[PLAYERS];
    Player players[PLAYERS];
    Origin origins[PLAYERS];
    Input previous[PLAYERS];
    unsigned slots = 0, spawned = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        World *w = frontier_world(s, i);
        Player p = w->players[i];
        if (!p.spawned && !frame->slots[i].radius)
            continue;
        slots |= 1u << i;
        if (p.spawned)
            spawned |= 1u << i;
        players[i] = p;
        origins[i] = w->origin;
        previous[i] = w->previous[i];
        if (previous[i].radius) {
            previous[i].x += w->origin.x;
            previous[i].y += w->origin.y;
        }
        Origin center = sim_spawn_center(i);
        if (p.spawned && frame->slots[i].tool != RETURN_TO_SPAWN)
            center = (Origin){w->origin.x + p.x / SUBCELL + PLAYER_W / 2,
                              w->origin.y + p.y / SUBCELL + PLAYER_H / 2};
        positions[i] = regions_tile(center.x, center.y);
    }
    if (!slots)
        return true;
    Layout layout[PLAYERS];
    int count = 0;
    TileRect all = {INT32_MIN / TILE, INT32_MIN / TILE, INT32_MAX / TILE + 1, INT32_MAX / TILE + 1};
    partition(f, positions, slots, all, layout, &count);
    bool move[PLAYERS] = {0}, changed = false;
    TileSet excluded[PLAYERS];
    for (int i = 0; i < count || i < f->count; ++i) {
        if (i < count)
            excluded[i] = exclusions(layout, count, i);
        if (i >= count || i >= f->count) {
            move[i] = true;
        } else {
            Layout old = f->windows[i].layout, next = layout[i];
            // A new avatar can join an unchanged grid without resetting its solver.
            move[i] = old.origin.x != next.origin.x || old.origin.y != next.origin.y ||
                      old.slots != (next.slots & spawned) ||
                      memcmp(&f->windows[i].world->excluded, &excluded[i], sizeof excluded[i]);
        }
        changed |= move[i];
    }
    if (changed) {
        f->history = sim_mix(f->history, s->world.digest);
        for (int i = 0; i < f->count; ++i)
            if (move[i] && !freeze(f, f->windows[i].world))
                return false;
        for (int i = count; i < f->count; ++i)
            release(&f->windows[i]);
        for (int i = f->count; i < count; ++i) {
            GridWindow *grid = &f->windows[i];
            grid->world = calloc(1, sizeof *grid->world);
            if (!s->headless)
                grid->view = calloc(1, sizeof *grid->view);
            if (!grid->world || (!s->headless && !grid->view))
                return false;
            grid->world->seed = s->world.seed;
            grid->world->tick = s->world.tick;
            grid->world->activity.mode = s->world.activity.mode;
            grid->world->activity.limited = true;
            grid->world->shared_source = &s->world.source;
        }
        f->count = count;
    }
    for (int j = 0; j < count; ++j) {
        GridWindow *grid = &f->windows[j];
        grid->layout = layout[j];
        World *w = grid->world;
        if (move[j]) {
            restore(f, w, layout[j].origin, excluded[j]);
            memset(w->players, 0, sizeof w->players);
            memset(w->previous, 0, sizeof w->previous);
        }
        for (int i = 0; i < PLAYERS; ++i) {
            if (!(slots & (1u << i)))
                continue;
            // The previous point of a paint stroke belongs to every grid
            // the next segment can touch, even after a cut changes hands.
            bool owner = layout[j].slots & (1u << i);
            if (move[j] && previous[i].tool == PAINT)
                w->previous[i] = local_input(previous[i], w->origin, !owner);
            if (!owner)
                continue;
            if (!players[i].spawned || frame->slots[i].tool == RETURN_TO_SPAWN) {
                w->players[i] = players[i];
                sim_spawn(w, i, false);
            } else if (move[j]) {
                Player p = players[i];
                p.x += (origins[i].x - w->origin.x) * SUBCELL;
                p.y += (origins[i].y - w->origin.y) * SUBCELL;
                w->players[i] = p;
            }
        }
        if (move[j] && !rigid_reload(w, &f->store))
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
    s->frontier = f;
    f->count = 1;
    f->windows[0].world = &s->world;
    s->world.endless = true;
    return true;
}

void frontier_close(Session *s) {
    Frontier *f = s->frontier;
    if (!f)
        return;
    for (int i = 1; i < PLAYERS; ++i)
        release(&f->windows[i]);
    for (int i = 0; i < BUCKETS; ++i)
        while (f->chunks[i]) {
            Chunk *c = f->chunks[i];
            f->chunks[i] = c->next;
            free(c->image);
            free(c);
        }
    rigid_discard(&f->store);
    free(f);
    s->frontier = NULL;
}

bool frontier_step(Session *s, const Frame *frame) {
    Frontier *f = s->frontier;
    if (!frame->tick || frame->tick != s->world.tick + 1 || !arrange(s, frame) ||
        !route_arrivals(f))
        return false;
    // Project the same pre-step poses into every overlapping grid. A player
    // can see across a cut even when the next player is many columns away.
    Footprint neighbors[PLAYERS] = {0};
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (!in.radius)
            continue;
        const World *owner = frontier_world(s, i);
        const Player *p = &owner->players[i];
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
            sim_include_view(&neighbors[j], p, in.controls, left, top);
        }
    }
    World *worlds[PLAYERS];
    for (int j = 0; j < f->count; ++j) {
        GridWindow *grid = &f->windows[j];
        World *w = grid->world;
        worlds[j] = w;
        Frame local = {.tick = frame->tick};
        for (int i = 0; i < PLAYERS; ++i) {
            bool owner = grid->layout.slots & (1u << i);
            Input in = local_input(frame->slots[i], w->origin, !owner);
            // A prop under the pointer can belong to a neighboring grid.
            // Its solver also needs hotkeys that interrupt a drag for one tick.
            if (owner || in.tool != IDLE)
                local.slots[i] = in;
        }
        if (!sim_step_window(w, &local, grid->layout.slots, &neighbors[j]))
            return false;
    }
    if (!rigid_limit_tmp(worlds, f->count, sim_mix(s->world.seed, frame->tick)))
        return false;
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
        Player p = other->players[i];
        Input in = other->frame.slots[i];
        if (!(slots & (1u << i)) || !p.spawned || !in.radius)
            continue;
        p.x += dx * SUBCELL;
        p.y += dy * SUBCELL;
        if (p.x < 0 || p.y < 0 || p.x > (ROOM_W - PLAYER_W) * SUBCELL ||
            p.y > (ROOM_H - PLAYER_H) * SUBCELL)
            continue;
        in.x += other->origin.x;
        in.y += other->origin.y;
        v->players[i] = p;
        v->frame.slots[i] = local_input(in, v->origin, false);
        v->kicks[i] = other->kicks[i];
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
            memcpy(v->overlay.texel[t], other->overlay.texel[from], TILE_BYTES);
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
    for (int i = 1; i < f->count; ++i) {
        GridWindow *grid = &f->windows[i];
        World *w = grid->world;
        for (int j = 0; j < TILE_WORDS; ++j)
            grid->pending.words[j] |= w->redraw.words[j];
        w->redraw = (TileSet){0};
        session_capture(w, grid->view, grid->view, &grid->pending);
        session_add_neighbor(host, grid->view);
    }
    for (int i = 0; i < f->count; ++i) {
        GridWindow *grid = &f->windows[i];
        Snapshot *v = i ? grid->view : host;
        TileSet *pending = i ? &grid->pending : &s->pending[host->frame.tick % (DELAY + 1)];
        for (int j = 0; j < f->count; ++j)
            if (i != j)
                share_view(v, pending, grid->world, j ? f->windows[j].view : host,
                           f->windows[j].layout.slots);
    }
}
