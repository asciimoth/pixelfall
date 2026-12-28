#include "particle.h"
#include "player.h"
#include "rigid.h"

#include <stdlib.h>
#include <string.h>

enum { TRAPPED = UINT8_MAX };

static bool enqueue(World *w, Particles *p, Drop launch) {
    if (p->count == DROPS || p->next == UINT64_MAX || !particle_valid(w->mat, launch))
        return false;
    launch.id = ++p->next;
    launch.retries = 0;
    p->items[p->count++] = launch;
    ++w->transfers.ejected;
    return true;
}

bool particle_eject(World *w, Particles *p, int x, int y, Drop launch) {
    CellUnit unit = sim_unit(w, x, y);
    launch.material = unit.material;
    launch.age = unit.age;
    if (!enqueue(w, p, launch))
        return false;
    sim_write(w, x, y, AIR);
    return true;
}

// Round to whole cells per tick and preserve the blast speed after tilting.
static int blast_component(int scaled) {
    int speed = (scaled + (scaled < 0 ? -8 : 8)) / 16;
    return speed < -8 ? -8 : speed > 8 ? 8 : speed;
}

static void scatter(Drop *d, int dx, int dy, int reach, uint64_t sample) {
    int extent = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
    int speed = 5 + (reach - extent) / 24 + (int)(sample % 2);
    if (speed > 8)
        speed = 8;
    if (!extent)
        extent = 1;
    int vx = dx * speed / extent;
    // Give shallow angles enough lift to clear the surface.
    int lift = dy > 0 && dy * 2 >= abs(dx) ? 0 : 5 + (int)((sample >> 8) % 4);
    int vy = dy * speed / extent - lift;
    if (vy < -8)
        vy = -8;
    // Add a small perpendicular component, tilting the launch by up to 11 degrees.
    int tilt = (int)((sample >> 16) % 7) - 3;
    d->vx = blast_component(16 * vx - tilt * vy);
    d->vy = blast_component(16 * vy + tilt * vx);
    d->retries = 0;
}

void particle_blast(World *w, Particles *p, int cx, int cy, int reach, uint64_t seed) {
    uint64_t drops = seed_word(seed, 1), cells = seed_word(seed, 2);
    for (int i = 0; i < p->count; ++i) {
        Drop *d = &p->items[i];
        int dx = d->x - cx, dy = d->y - cy;
        if (dx * dx + dy * dy <= reach * reach && !sim_blocked(w, d->x, d->y))
            scatter(d, dx, dy, reach, seed_word(drops, d->id));
    }
    // Strip the exposed surface first. Scan bottom-up so vacating a cell
    // cannot expose the next row of a deep pool in the same blast.
    for (int dy = reach; dy >= -reach; --dy)
        for (int dx = -reach; dx <= reach; ++dx) {
            int x = cx + dx, y = cy + dy;
            if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H || sim_blocked(w, x, y) ||
                dx * dx + dy * dy > reach * reach)
                continue;
            uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if ((!material_powder(w->mat, c) && !material_liquid(w->mat, c)) ||
                sim_at_for(w, x, y - 1, c) != AIR)
                continue;
            Drop drop = {.x = x, .y = y - 1};
            scatter(&drop, dx, dy, reach, seed_word(cells, sim_cell_key(w, x, y)));
            if (!particle_eject(w, p, x, y, drop))
                return;
        }
}

bool particle_spawn(World *w, Particles *p, Drop launch) {
    if (!launch.age)
        launch.age = sim_initial_age(w, launch.x, launch.y, launch.material, w->tick);
    if (!enqueue(w, p, launch))
        return false;
    ++w->transfers.added;
    return true;
}

bool particle_release(World *w, Particles *p, int x, int y, uint8_t material) {
    Drop drop = {
        .x = x, .y = y, .material = material, .age = sim_initial_age(w, x, y, material, w->tick)};
    if (!enqueue(w, p, drop))
        return false;
    ++w->transfers.converted;
    return true;
}

static bool deposit(World *w, const Drop *d) {
    if (sim_at_for(w, d->x, d->y, d->material) != AIR)
        return false;
    sim_put(w, d->x, d->y, (CellUnit){d->material, d->age});
    return true;
}

void particle_settle(World *w, Particles *p, int first) {
    int kept = first;
    for (int i = first; i < p->count; ++i)
        if (!deposit(w, &p->items[i]))
            p->items[kept++] = p->items[i];
    w->transfers.landed += p->count - kept;
    p->count = kept;
}

static const int dx[] = {0, -1, 1, 0}, dy[] = {-1, 0, 0, 1};

enum Mark {
    VISITED = 1,
    EXCHANGE = 2,
    SELECTED = 4,
    OPEN_PRIMARY = 8,
    OPEN_OTHER = 16,
    INTERIOR = 32, // Open liquid with four in-bounds neighbors.
    CLOSED = 64,   // Fixed wall or foreground mask during this displacement pass.
    OPEN_LIQUID = OPEN_PRIMARY | OPEN_OTHER
};

// Batch contiguous material covered by the new mask. These cells seed one
// pressure search, even if a wide beam pushes hundreds of cells at once.
static int covered(World *w, int x, int y, uint8_t material) {
    int start = y * ROOM_W + x;
    w->component[0] = start;
    sim_visit(w, start, VISITED);
    int count = 1;
    for (int i = 0; i < count; ++i) {
        int pos = w->component[i];
        for (int k = 0; k < 4; ++k) {
            int a = pos % ROOM_W + dx[k], b = pos / ROOM_W + dy[k];
            int q = b * ROOM_W + a;
            if ((unsigned)a < ROOM_W && (unsigned)b < ROOM_H && !sim_blocked(w, a, b) &&
                !(w->visited[q] & VISITED) &&
                material_pool(w->mat, w->cells[sim_tile(a, b)][sim_index(a, b)]) ==
                    material_pool(w->mat, material) &&
                rigid_same_piece(w, start, q)) {
                sim_visit(w, q, VISITED);
                w->component[count++] = q;
            }
        }
    }
    return count;
}

enum Search { POOL, CAVITY, RETRY };

// Search one tile's worth of nearby sites first so submerged shelves
// can refill the space behind them before lifting the free surface.
enum { LOCAL_SEARCH = TILE * TILE };

static int search_position(const World *w, int count, int i) {
    return i < count ? w->component[i] : w->component[CELLS - 1 - (i - count)];
}

static uint8_t interior(int x, int y) {
    return x > 0 && x < ROOM_W - 1 && y > 0 && y < ROOM_H - 1 ? INTERIOR : 0;
}

// Exchange with displaced units in queue order. Use the row histogram
// to choose the end of the column and preserve each exact material/age.
static void settle_layers(World *w, int count, int surface, int rows[ROOM_H], uint8_t material,
                          int units) {
    int next = 0;
    // Rank the inserted units between every lighter and heavier layer.
    // Equal-density colors already share this pool and stay in place.
    int lighter = 0;
    for (int i = 0; i < count + surface; ++i) {
        int pos = search_position(w, count, i);
        if (!(w->visited[pos] & EXCHANGE))
            continue;
        uint8_t c =
            w->cells[sim_tile(pos % ROOM_W, pos / ROOM_W)][sim_index(pos % ROOM_W, pos / ROOM_W)];
        lighter += w->mat->cells[c].density < w->mat->cells[material].density;
    }
    for (int y = 0; y < ROOM_H; ++y) {
        int skip = lighter < rows[y] ? lighter : rows[y];
        lighter -= skip;
        rows[y] -= skip;
        if (rows[y] > units)
            rows[y] = units;
        units -= rows[y];
    }
    for (int i = 0; i < count + surface; ++i) {
        int pos = search_position(w, count, i);
        if (!(w->visited[pos] & EXCHANGE))
            continue;
        int y = pos / ROOM_W;
        if (rows[y]) {
            --rows[y];
            w->visited[pos] |= SELECTED;
        }
    }
    for (int i = 0; i < count + surface; ++i) {
        int pos = search_position(w, count, i);
        if (!(w->visited[pos] & SELECTED))
            continue;
        int x = pos % ROOM_W, y = pos / ROOM_W;
        uint8_t old = w->cells[sim_tile(x, y)][sim_index(x, y)];
        if (material_pool(w->mat, old) == material)
            continue;
        while (next < count + surface) {
            int q = search_position(w, count, next++);
            if ((w->visited[q] & (EXCHANGE | SELECTED)) != EXCHANGE)
                continue;
            int a = q % ROOM_W, b = q / ROOM_W;
            uint8_t c = w->cells[sim_tile(a, b)][sim_index(a, b)];
            if (material_pool(w->mat, c) != material)
                continue;
            CellUnit saved = sim_unit(w, x, y);
            sim_put(w, x, y, sim_unit(w, a, b));
            sim_put(w, a, b, saved);
            w->visited[pos] = w->visited[q] = VISITED;
            break;
        }
    }
}

// Liquid outside the final masks stays traversable during displacement.
// The visited bit lasts for one search. Remember the liquid until the next
// scratch reset, updating its class on exchange in settle_layers.
static inline void enqueue_open(World *w, int pos, int *count, int other, int rows[ROOM_H],
                                bool *mixed) {
    uint8_t mark = w->visited[pos];
    if (mark & VISITED)
        return;
    if (mark & other) {
        ++rows[pos / ROOM_W];
        *mixed = true;
        mark |= EXCHANGE;
    }
    w->visited[pos] = mark | VISITED;
    w->component[(*count)++] = pos;
}

// Once classified, an interior site needs no more grid or boundary
// lookups. Preserve the order of the general search in the queue.
static inline void expand_open(World *w, int pos, uint8_t mark, int *count) {
    if (!(mark & (VISITED | CLOSED))) {
        w->visited[pos] = mark | VISITED;
        w->component[(*count)++] = pos;
    }
}

// Both search paths enqueue up, left, right, down. Follow the first new
// neighbor immediately, keeping every alternative queued for dead ends.
// Never reorder the covered prefix or the separate surface layer.
static void prioritize(int *queue, int head, int first, int count) {
    if (first == count)
        return;
    int tmp = queue[head];
    queue[head] = queue[first];
    queue[first] = tmp;
}

// Drain previously explored liquid up to the first unknown or exchange.
static int expand_pool(World *w, int *head, int count, int other, int climb) {
    int i = *head;
    while (i < count) {
        int pos = w->component[i];
        if (!(w->visited[pos] & INTERIOR))
            break;
        uint8_t up = w->visited[pos - ROOM_W], left = w->visited[pos - 1];
        uint8_t right = w->visited[pos + 1], down = w->visited[pos + ROOM_W];
        if (!up || !left || !right || !down || ((up | left | right | down) & other))
            break;
        int first = count;
        expand_open(w, pos - ROOM_W, up, &count);
        expand_open(w, pos - 1, left, &count);
        expand_open(w, pos + 1, right, &count);
        expand_open(w, pos + ROOM_W, down, &count);
        ++i;
        if (i >= climb)
            prioritize(w->component, i, first, count);
    }
    *head = i;
    return count;
}

// A fast player can overtake a grain by several cells. Let it escape through
// that player's interior, excluding walls and overlapping background props.
static const Player *sand_blocker(const World *w, int x, int y) {
    if (material_solid(w->mat, w->cells[sim_tile(x, y)][sim_index(x, y)]) ||
        (w->rigid && rigid_blocking_at(w, x, y)))
        return NULL;
    return player_at(w->players, x, y);
}

// Search from the first n positions in up, left, right, down order.
// Put newly filled sites at the opposite end of the scratch array so
// pressure spreads along the surface before building a second layer.
// Return the number of units still looking for space.
static int spread(World *w, int n, int units, CellUnit first, enum Search search) {
    uint8_t material = first.material;
    int count = n, surface = 0;
    int head = 0, layer = 0;
    uint8_t kind = material_pool(w->mat, material);
    bool powder = material_powder(w->mat, kind);
    const Player *player = NULL;
    if (powder && search != POOL) {
        int start = w->component[0];
        player = sand_blocker(w, start % ROOM_W, start / ROOM_W);
    }
    int other = search == POOL ? (kind == w->mat->liquid      ? OPEN_OTHER
                                  : kind == w->mat->secondary ? OPEN_PRIMARY
                                                              : OPEN_LIQUID)
                               : 0;
    int rows[ROOM_H] = {0};
    bool mixed = false;
    int climb = n + LOCAL_SEARCH;
    while (units) {
        // Grains also collide with background props and players. Only liquid
        // can reuse the cached neighbors of an unobstructed pool cell.
        if (!powder)
            count = expand_pool(w, &head, count, other, climb);
        if (head == count && layer == surface)
            break;
        int pos = head < count ? w->component[head++] : w->component[CELLS - 1 - layer++];
        int first_new = count;
        bool outside = !powder && (w->visited[pos] & OPEN_LIQUID);
        bool covered_now =
            !outside && w->rigid && rigid_at_for(w, pos % ROOM_W, pos / ROOM_W, material);
        for (int k = 0; k < 4 && units; ++k) {
            int x = pos % ROOM_W + dx[k], y = pos / ROOM_W + dy[k];
            if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H || sim_blocked(w, x, y))
                continue;
            int q = y * ROOM_W + x;
            // From inside a piece a cavity search may cross that piece's
            // own closed pixels. Only skip them when approaching from outside.
            if ((w->visited[q] & VISITED) || (outside && (w->visited[q] & CLOSED)))
                continue;
            // Initial displacement stays on the leading face. A queued
            // drop inside a piece can search through its interior, even
            // after it stops moving. The vacated wake stays off limits.
            if (covered_now && rigid_blocks_wake(w, x, y, material) &&
                !(search == RETRY && rigid_same_piece(w, pos, q)))
                continue;
            if (!powder && (w->visited[q] & OPEN_LIQUID)) {
                enqueue_open(w, q, &count, other, rows, &mixed);
                continue;
            }
            uint8_t cell = sim_at_for(w, x, y, material);
            if (cell == AIR) {
                --units;
                // Consume the covered tail first. The prefix stays available
                // for cavity search or retry with its original colors intact.
                CellUnit unit = first;
                if (n > 1) {
                    int src = w->component[units];
                    unit = sim_unit(w, src % ROOM_W, src / ROOM_W);
                }
                sim_put(w, x, y, unit);
                // Fill a submerged wake before raising the free surface.
                if (material_pool(w->mat, sim_at(w, x, y - 1)) == kind)
                    w->component[count++] = q;
                else
                    w->component[CELLS - 1 - surface++] = q;
            } else {
                if (material_solid(w->mat, cell)) {
                    // Never cross a neighboring piece or a second player.
                    if (search == POOL) {
                        if (!powder)
                            sim_visit(w, q, CLOSED);
                        continue;
                    }
                    bool same_piece = covered_now && rigid_same_piece(w, pos, q);
                    bool same_player = player && sand_blocker(w, x, y) == player;
                    if (!same_piece && !same_player)
                        continue;
                }
                if (search == POOL && material_pool(w->mat, cell) != kind &&
                    (powder || !material_liquid(w->mat, cell)))
                    continue;
                w->component[count++] = q;
            }
            int mark = VISITED;
            if (material_liquid(w->mat, cell) && (material_pool(w->mat, cell) == w->mat->liquid ||
                                                  material_pool(w->mat, cell) == w->mat->secondary))
                mark |=
                    (material_pool(w->mat, cell) != w->mat->liquid ? OPEN_OTHER : OPEN_PRIMARY) |
                    interior(x, y);
            if (search == POOL && material_pool(w->mat, cell) != kind) {
                mixed |= cell != AIR;
                mark |= EXCHANGE;
                ++rows[y];
            }
            sim_visit(w, q, mark);
        }
        if (!powder && head >= climb)
            prioritize(w->component, head, first_new, count);
    }
    // Later landings only consume air. Cache sealed cavities for this pass.
    if (search == RETRY && units)
        return units;
    if (search == POOL && mixed && n > units)
        settle_layers(w, count, surface, rows, kind, n - units);
    for (int i = 0; i < count; ++i)
        w->visited[w->component[i]] &= OPEN_LIQUID | INTERIOR;
    for (int i = 0; i < surface; ++i)
        w->visited[w->component[CELLS - 1 - i]] = 0;
    return units;
}

static bool relocate(World *w, const Drop *d) {
    int pos = d->y * ROOM_W + d->x;
    if (w->visited[pos] & VISITED)
        return false;
    w->component[0] = pos;
    sim_visit(w, pos, VISITED);
    // Prefer an outlet on the struck face before crossing the interior.
    // Otherwise a partly submerged beam can send a drop onto its dry top.
    if (w->rigid && rigid_at_for(w, d->x, d->y, d->material)) {
        if (!spread(w, 1, 1, (CellUnit){d->material, d->age}, CAVITY))
            return true;
        sim_visit(w, pos, VISITED);
    }
    return spread(w, 1, 1, (CellUnit){d->material, d->age}, RETRY) == 0;
}

bool particle_displace(World *w, Particles *p, int x, int y) {
    CellUnit unit = sim_unit(w, x, y);
    int n = covered(w, x, y, unit.material);
    // Route pressure through the pool first. Going straight through a
    // partly immersed plank would deposit water on its dry top.
    int left = spread(w, n, n, unit, POOL);
    // An isolated pocket may push through other loose material.
    if (left) {
        for (int i = 0; i < n; ++i)
            sim_visit(w, w->component[i], VISITED);
        left = spread(w, n, left, unit, CAVITY);
    }
    for (int i = n - 1; i >= 0; --i) {
        int pos = w->component[i];
        int a = pos % ROOM_W, b = pos / ROOM_W;
        if (i >= left) {
            sim_write(w, a, b, AIR);
            continue;
        }
        if (!particle_eject(w, p, a, b, (Drop){.x = a, .y = b}))
            return false;
        p->items[p->count - 1].retries = TRAPPED;
    }
    return true;
}

static bool spill(World *w, Drop *d) {
    if (++d->retries < 3)
        return false;
    d->retries = 0;
    ++w->transfers.spills;
    return relocate(w, d);
}

static bool blocked(World *w, const Drop *d, int x, int y) {
    uint8_t cell = sim_at_for(w, x, y, d->material);
    if (material_solid(w->mat, cell) && w->mat->cells[d->material].stain)
        sim_stain(w, x, y, d->material);
    return cell != AIR && !(material_flame(w->mat, cell) && material_powder(w->mat, d->material));
}

// Cross grid boundaries in parametric order. At an exact corner either
// occupied side blocks passage. A collision deposits at the last free cell.
static bool advance(World *w, Drop *d) {
    if ((w->rigid && rigid_at_for(w, d->x, d->y, d->material)) ||
        (material_powder(w->mat, d->material) && player_occupies(w->players, d->x, d->y))) {
        if (w->mat->cells[d->material].stain)
            sim_stain(w, d->x, d->y, d->material);
        return relocate(w, d);
    }
    if (d->retries == TRAPPED)
        return deposit(w, d) || relocate(w, d);
    int ax = abs(d->vx), ay = abs(d->vy);
    int sx = d->vx > 0 ? 1 : -1, sy = d->vy > 0 ? 1 : -1;
    int i = 0, j = 0;
    while (i < ax || j < ay) {
        int a = (2 * i + 1) * ay, b = (2 * j + 1) * ax;
        int x = d->x + (a <= b ? sx : 0), y = d->y + (b <= a ? sy : 0);
        if (blocked(w, d, x, y) || (a == b && (blocked(w, d, x, d->y) || blocked(w, d, d->x, y))))
            return deposit(w, d) || spill(w, d);
        d->x = x;
        d->y = y;
        i += a <= b;
        j += b <= a;
    }
    if (d->vy < 8)
        ++d->vy;
    return false;
}

void particle_step(World *w, Particles *p, int n) {
    if (!n)
        return;
    sim_clear_visits(w);
    int kept = 0;
    for (int i = 0; i < n; ++i)
        if (sim_blocked(w, p->items[i].x, p->items[i].y) || !advance(w, &p->items[i]))
            p->items[kept++] = p->items[i];
    memmove(p->items + kept, p->items + n, (size_t)(p->count - n) * sizeof *p->items);
    w->transfers.landed += n - kept;
    p->count -= n - kept;
}

uint64_t particle_digest(const Particles *p) {
    uint64_t hash = sim_mix(p->next, p->count);
    for (int i = 0; i < p->count; ++i) {
        const Drop *d = &p->items[i];
        hash = sim_mix(hash, d->id);
        hash = sim_mix(hash, d->x);
        hash = sim_mix(hash, d->y);
        hash = sim_mix(hash, d->vx);
        hash = sim_mix(hash, d->vy);
        hash = sim_mix(hash, d->material | d->age << 8);
        hash = sim_mix(hash, d->retries);
    }
    return hash;
}
