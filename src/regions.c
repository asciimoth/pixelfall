#include "regions.h"
#include "checkpoint.h"
#include "player.h"
#include "rigid.h"

#include <stdlib.h>
#include <string.h>

_Static_assert(VIEW_W == STATION_W && VIEW_H == STATION_H, "scripted stations use one viewport");

enum { PAGE_COLS = STATION_W / TILE, PAGE_ROWS = STATION_H / TILE };

typedef struct Page {
    Position origin; // global top left tile
    struct Page *next;
    World *world;
    uint8_t *cold;
    size_t cold_size;
    uint64_t seed, frozen_digest;
    uint64_t until;
    bool room, wanted;
    CellUnit incoming[STATION_W];
    WorkSet drained[PAGE_COLS];
} Page;

typedef struct Regions {
    Route route;
    const TextureCatalog *textures;
    bool resident;
    RegionObserver observe;
    void *context;
    Grid scratch_cells;
    RigidOverlay scratch_overlay;
    RegionStats stats;
    Frame frame;
    Page *pages, *home[PLAYERS];
} Regions;

// Room centers in tiles. Empty ranges have no allocation.
static const Position stations[PLAYERS] = {{0, 0}, {-30, -18}, {30, 0}, {-60, -18}, {60, 0}};

static int divide(int n, int d) {
    return n / d - (n % d < 0);
}

Position regions_tile(int x, int y) {
    return (Position){divide(x, TILE), divide(y, TILE)};
}

static Position origin(Position tile) {
    return (Position){divide(tile.x + PAGE_COLS / 2, PAGE_COLS) * PAGE_COLS - PAGE_COLS / 2,
                      divide(tile.y + PAGE_ROWS / 2, PAGE_ROWS) * PAGE_ROWS - PAGE_ROWS / 2};
}

static Page *find(const Regions *r, Position tile) {
    Position key = origin(tile);
    for (Page *p = r->pages; p; p = p->next)
        if (p->origin.x == key.x && p->origin.y == key.y)
            return p;
    return NULL;
}

const World *regions_page(const Session *s, int x, int y) {
    Page *p = find(s->regions, regions_tile(x, y));
    return p ? p->world : NULL;
}

// The two flat approaches extend half a room past either side of the
// central walkway. Use the session grid as the local collision strip for
// both. The final PLAYER_W cells overlap the walkway for a seamless handoff.
enum { WALKWAY = 197, BRIDGE_LEFT = -480 };

Position regions_position(const Session *s, int slot) {
    const Player *outside = &s->world.players[slot];
    if (outside->spawned)
        return (Position){outside->x / SUBCELL + PLAYER_W / 2 + BRIDGE_LEFT,
                          outside->y / SUBCELL + PLAYER_H / 2 - STATION_H / 2};
    Page *p = s->regions->home[slot];
    const Player *player = &p->world->players[slot];
    return (Position){p->origin.x * TILE + player->x / SUBCELL + PLAYER_W / 2,
                      p->origin.y * TILE + player->y / SUBCELL + PLAYER_H / 2};
}

static void release(Page *p) {
    if (p->world) {
        sim_close(p->world);
        free(p->world);
        p->world = NULL;
    }
}

void regions_close(Session *s) {
    Regions *r = s->regions;
    if (!r)
        return;
    while (r->pages) {
        Page *p = r->pages;
        r->pages = p->next;
        release(p);
        free(p->cold);
        free(p);
    }
    free(r);
    s->regions = NULL;
}

RegionStats regions_stats(const Session *s) {
    return s->regions->stats;
}

void regions_configure(Session *s, bool resident, RegionObserver observe, void *context) {
    Regions *r = s->regions;
    r->resident = resident;
    r->observe = observe;
    r->context = context;
}

// Pages without players can be evicted as one interaction island. The local
// tick is the revision. It stops with all timers, drops and pending reactions.
static bool store(Page *p) {
    World *w = p->world;
    // Local storage has no transport size limit.
    p->cold = checkpoint_encode(w, SIZE_MAX, &p->cold_size);
    if (!p->cold)
        return false;
    p->seed = w->seeds.game;
    p->frozen_digest = w->digest;
    release(p);
    return true;
}

static bool load(Regions *r, Page *p) {
    if (p->world)
        return true;
    if (r->observe)
        r->observe(r->context, PAGE_LOAD);
    World *w = checkpoint_decode(p->cold, p->cold_size, p->seed, 0, false, r->textures);
    if (!w)
        return false;
    if (w->digest != p->frozen_digest) {
        sim_close(w);
        free(w);
        return false;
    }
    p->world = w;
    free(p->cold);
    p->cold = NULL;
    p->cold_size = 0;
    ++r->stats.loaded;
    return true;
}

static uint64_t key_hash(uint64_t hash, Position key) {
    return sim_mix(sim_mix(hash, (uint32_t)key.x), (uint32_t)key.y);
}

// The list is small even for five distant footprints. Keep it in global
// row order, with stable pointers across insertion and page replacement.
static Page *allocate(Regions *r, Position tile, uint64_t seed, bool room) {
    Position key = origin(tile);
    Page **link = &r->pages;
    while (*link &&
           ((*link)->origin.y < key.y || ((*link)->origin.y == key.y && (*link)->origin.x < key.x)))
        link = &(*link)->next;
    Page *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->next = *link;
    *link = p;
    p->origin = key;
    p->room = room;
    World *w = p->world = calloc(1, sizeof *w);
    if (!w)
        return NULL;
    if (!room) {
        w->textures = r->textures;
        w->mat = material_catalog(r->textures);
        // A catch basin below a drain.
        art_reset(&w->wall);
        w->hash_state = true;
        for (int y = 0; y < STATION_H; ++y)
            sim_write(w, STATION_W, y, w->mat->solid);
        w->seeds = seed_systems(seed_xy(seed, key.x, key.y));
        for (int x = 0; x < STATION_W; ++x)
            sim_write(w, x, 48, w->mat->solid);
        sim_commit(w, true);
        return p;
    }
    if (!sim_init_station(w, seed_xy(seed, key.x, key.y), r->textures))
        return NULL;
    for (int x = 0; x < STATION_W; ++x)
        sim_write(w, x, WALKWAY, w->mat->solid);
    for (int x = 260; x < 380; ++x)
        for (int y = 46; y < 67; ++y)
            sim_write(w, x, y, w->mat->liquid);
    if (!rigid_open(w) || !rigid_add(w, 268, 12, 104, 10, 1, 0))
        return NULL;
    return p;
}

static void commit(Session *s) {
    Regions *r = s->regions;
    World *root = &s->world;
    uint64_t rules = sim_mix(sim_mix(sim_fingerprint(), GRACE), GUARD);
    uint64_t hash = sim_mix(sim_mix(rules, r->route), root->tick);
    root->active = 0;
    for (Page *p = r->pages; p; p = p->next) {
        hash = key_hash(hash, p->origin);
        hash = sim_mix(sim_mix(hash, p->until), p->world ? p->world->digest : p->frozen_digest);
        if (p->until >= root->tick)
            root->active += p->world->active;
    }
    for (int i = 0; i < PLAYERS; ++i) {
        hash = key_hash(hash, r->home[i]->origin);
        hash = player_hash(hash, &root->players[i]);
    }
    if (root->rigid)
        hash = sim_mix(hash, rigid_digest(root));
    root->digest = hash;
}

static bool arrive(Session *s, int slot, int station) {
    Regions *r = s->regions;
    Page *p = find(r, stations[station]);
    if (!p)
        p = allocate(r, stations[station], s->world.seeds.regions, true);
    if (!p || !load(r, p))
        return false;
    Page *from = r->home[slot];
    if (from == p)
        return true;
    Player player = {0};
    if (from) {
        player = from->world->players[slot];
        from->world->players[slot] = (Player){0};
    }
    r->home[slot] = p;
    player.spawned = true;
    int gap = (slot / 2) * (PLAYER_W + 2);
    player.x = (slot % 2 ? 379 + gap : 253 - gap) * SUBCELL;
    player.y = (WALKWAY - PLAYER_H) * SUBCELL;
    player.vx = player.vy = 0;
    p->world->players[slot] = player;
    return true;
}

bool regions_open(Session *s, Route route) {
    if (s->world.tick || s->world.rigid || s->regions || route < SHARED || route > TRAVEL)
        return false;
    Regions *r = s->regions = calloc(1, sizeof *r);
    if (!r)
        return false;
    art_reset(&r->scratch_overlay.texel);
    // The local renderer samples neighbors just outside the station.
    // Clear the old room once so those samples stay empty across crops.
    if (!s->headless)
        for (int i = 0; i <= DELAY; ++i) {
            Snapshot *v = &s->views[i];
            memset(v->cells, 0, sizeof v->cells);
            memset(&v->overlay, 0, offsetof(RigidOverlay, texel));
        }
    r->textures = s->world.textures;
    r->route = route;
    for (int i = 0; i < PLAYERS; ++i)
        if (!arrive(s, i, route == SPLIT ? i : 0)) {
            regions_close(s);
            return false;
        }
    for (Page *p = r->pages; p; p = p->next)
        sim_commit(p->world, false);
    GameSeeds seeds = s->world.seeds;
    sim_close(&s->world);
    memset(&s->world, 0, offsetof(World, wall));
    art_reset(&s->world.wall);
    s->world.seeds = seeds;
    s->world.textures = r->textures;
    s->world.mat = material_catalog(r->textures);
    s->world.hash_state = true;
    for (int x = 0; x < -2 * BRIDGE_LEFT; ++x)
        sim_write(&s->world, x, WALKWAY, s->world.mat->solid);
    commit(s);
    session_start(s);
    return true;
}

// Teleports and remote work are scheduled by sealed tick.
static int destination(int slot, int tick) {
    if (tick < 85 || (tick >= 505 && tick < 701) || tick >= APPROACH)
        return 0;
    if (tick < 169 || (tick >= 421 && tick < 505))
        return slot < 2 ? 0 : 2;
    return slot;
}

bool regions_demo(Session *s) {
    uint64_t tick = s->world.tick + 1;
    int phase = s->world.tick % ROUTE_TICKS + 1;
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = {60 + (tick * 3 + 97 * i) % 520, 155, frame_fill(s->world.mat->liquid), 3, 0, 0};
        in.controls = (((phase - 1) / 84 + i) % 2) ? WALK_LEFT : WALK_RIGHT;
        if (phase == 12 || phase == 96 || phase == 180)
            in = (Input){320, 28, CUT, 4, s->controls[i].accepted + 1, in.controls};
        if (phase == 70 || phase == 154 || phase == 238)
            in = (Input){320, 126, ERASE, 8, s->controls[i].accepted + 1, in.controls};
        if (s->regions->route == TRAVEL && phase == 200)
            in = (Input){184, 376, ERASE, 10, 0, in.controls};
        if (s->regions->route == TRAVEL && phase == 225)
            in = (Input){184, 376, frame_fill(s->world.mat->solid), 12, 0, in.controls};
        if (s->regions->route == TRAVEL && phase == 418)
            in = (Input){400, 28, frame_fill(s->world.mat->solid), 3, 0, in.controls};
        if (phase == 420 || phase % 180 == 120)
            in = (Input){591, 300, IGNITE, 4, 0, in.controls};
        if (s->regions->route == TRAVEL && phase >= APPROACH) {
            // The two guards meet at x=0. Drop a new beam across the
            // join and pour across a tile corner as the players converge.
            in = (Input){.radius = 3, .controls = (i % 2 ? WALK_LEFT : WALK_RIGHT) | HIDE_CURSOR};
            if (!i && phase == APPROACH && prop_placement(s->world.textures, PLACEMENT_FIRST + 12))
                in = (Input){320,        12, PLACEMENT_FIRST + 12, 13, s->controls[i].accepted + 1,
                             in.controls};
            else if (i == 1 && phase < APPROACH + 32)
                in = (Input){320, 58, frame_fill(s->world.mat->liquid), 4, 0, in.controls};
        }
        if (!session_input(s, i, in))
            return false;
    }
    return true;
}

enum { WIDTH = PAGE_COLS + 2 * GUARD, HEIGHT = PAGE_ROWS + 2 * GUARD };

static void start_walk(Session *s) {
    for (int i = 0; i < PLAYERS; ++i) {
        Player *p = &s->regions->home[i]->world->players[i];
        Player *outside = &s->world.players[i];
        *outside = *p;
        *p = (Player){0};
        int gap = (i / 2) * (PLAYER_W + 2);
        int x = i % 2 ? 462 + gap : -447 - gap;
        outside->x = (x - BRIDGE_LEFT - PLAYER_W / 2) * SUBCELL;
        outside->y = (WALKWAY - PLAYER_H) * SUBCELL;
        outside->vx = outside->vy = 0;
    }
}

// Move once, after the room solve, with a single owner even while the
// avatar straddles the page boundary. The approaches have no hazards.
static bool walk(Session *s, const Frame *frame) {
    Frame bridge = {.tick = frame->tick};
    bool walking = false;
    for (int i = 0; i < PLAYERS; ++i)
        if (s->world.players[i].spawned) {
            bridge.slots[i] = (Input){.radius = 1, .controls = frame->slots[i].controls & MOVEMENT};
            walking = true;
        }
    if (!walking) {
        rigid_close(&s->world);
        return true;
    }
    if (!sim_step(&s->world, &bridge, false))
        return false;
    for (int i = 0; i < PLAYERS; ++i) {
        Player *outside = &s->world.players[i];
        if (!outside->spawned)
            continue;
        int x = outside->x + (BRIDGE_LEFT + STATION_W / 2) * SUBCELL;
        if (x < 0 || x > (STATION_W - PLAYER_W) * SUBCELL)
            continue;
        World *dest = s->regions->home[i]->world;
        dest->players[i] = *outside;
        dest->players[i].x = x;
        *outside = (Player){0};
        sim_commit(dest, false);
    }
    return true;
}

static void footprint(Session *s, uint64_t tick) {
    Regions *r = s->regions;
    for (Page *p = r->pages; p; p = p->next)
        p->wanted = false;
    Position centers[PLAYERS];
    for (int slot = 0; slot < PLAYERS; ++slot) {
        Position pos = regions_position(s, slot);
        Position c = centers[slot] = regions_tile(pos.x, pos.y);
        for (int y = c.y - HEIGHT / 2; y < c.y + HEIGHT / 2; ++y)
            for (int x = c.x - WIDTH / 2; x < c.x + WIDTH / 2; ++x) {
                bool duplicate = false;
                for (int j = 0; j < slot; ++j)
                    if ((unsigned)(x - centers[j].x + WIDTH / 2) < WIDTH &&
                        (unsigned)(y - centers[j].y + HEIGHT / 2) < HEIGHT)
                        duplicate = true;
                if (duplicate)
                    continue;
                ++r->stats.tiles;
                Page *p = find(r, (Position){x, y});
                if (!p || p->wanted)
                    continue;
                // Freeze the complete pressure, solver and particle island together.
                p->wanted = true;
                p->until = tick + GRACE;
            }
    }
}

// Resolve outlets before stepping. Remove each liquid once and deliver
// after the destination step so it cannot fall a second time.
static bool drains(Session *s, uint64_t tick) {
    Regions *r = s->regions;
    for (Page *p = r->pages; p; p = p->next) {
        if (!p->room || tick > p->until)
            continue;
        if (!load(r, p))
            return false;
        World *w = p->world;
        memset(p->drained, 0, sizeof p->drained);
        Position below = {p->origin.x, p->origin.y + PAGE_ROWS};
        for (int x = 0; x < STATION_W; ++x) {
            uint8_t c = sim_at(w, x, STATION_H - 1);
            if (!material_liquid(w->mat, c))
                continue;
            Page *q = find(r, below);
            if (!q)
                q = allocate(r, below, s->world.seeds.regions, false);
            if (!q || !load(r, q))
                return false;
            q->until = tick + GRACE;
            if (sim_at(q->world, x, 0) != AIR)
                continue;
            q->incoming[x] = sim_unit(w, x, STATION_H - 1);
            sim_write(w, x, STATION_H - 1, AIR);
            work_add(&p->drained[x / TILE], x % TILE);
        }
    }
    return true;
}

bool regions_step(Session *s, const Frame *frame, bool full_scan) {
    Regions *r = s->regions;
    uint64_t tick = frame->tick;
    if (!tick || tick != s->world.tick + 1 || tick > UINT64_MAX - GRACE)
        return false;
    for (int i = 0; i < PLAYERS; ++i)
        if (frame->slots[i].x >= STATION_W || frame->slots[i].y >= STATION_H ||
            frame->slots[i].op == DESPAWN)
            return false;
    r->stats = (RegionStats){0};
    int phase = (tick - 1) % ROUTE_TICKS + 1;
    if (r->route == TRAVEL) {
        for (int i = 0; i < PLAYERS; ++i)
            if (!arrive(s, i, destination(i, phase)))
                return false;
        if (phase == APPROACH)
            start_walk(s);
        if (phase == 651) {
            Page *target = find(r, stations[3]);
            if (!target)
                return false;
            target->until = tick + GRACE;
        }
    }
    footprint(s, tick);
    if (!drains(s, tick))
        return false;
    for (Page *p = r->pages; p; p = p->next) {
        if (tick > p->until) {
            if (p->world) {
                unsigned removed = p->world->transfers.removed;
                if (!rigid_expire_tmp(p->world, &(TileSet){0}))
                    return false;
                if (p->world->transfers.removed != removed)
                    sim_commit(p->world, false);
            }
            if (!r->resident && p->world) {
                if (!store(p))
                    return false;
                ++r->stats.stored;
            }
            ++r->stats.frozen;
            continue;
        }
        if (!load(r, p))
            return false;
        bool grace = !p->wanted && p->room;
        if (grace && r->observe)
            r->observe(r->context, GRACE_BEGIN);
        World *w = p->world;
        Frame local = {.tick = w->tick + 1};
        unsigned external = 0;
        // An edit can reach the room before its player does.
        for (int i = 0; i < PLAYERS; ++i) {
            if (r->home[i] != p)
                continue;
            local.slots[i] = frame->slots[i];
            if (s->world.players[i].spawned)
                external |= 1u << i;
        }
        if (!sim_step_station(w, &local, full_scan, external))
            return false;
        if (!p->room) {
            for (int x = 0; x < STATION_W; ++x) {
                if (!p->incoming[x].material)
                    continue;
                if (sim_at(w, x, 0) != AIR)
                    return false;
                sim_put(w, x, 0, p->incoming[x]);
                p->incoming[x] = (CellUnit){0};
                ++r->stats.crossings;
            }
            sim_commit(w, full_scan);
        }
        if (grace) {
            ++r->stats.abandoned;
            if (r->observe)
                r->observe(r->context, GRACE_END);
        }
        ++r->stats.pages;
        for (int y = 0; y < PAGE_ROWS; ++y)
            for (int x = 0; x < PAGE_COLS; ++x)
                r->stats.sleeping += !sim_marked(&w->work.scanned, y * COLS + x);
        // Drains precede sim_step's diagnostic reset. Count their source
        // cells unless they were already counted while refilling the outlet.
        for (int i = 0; i < PAGE_COLS; ++i)
            r->stats.changed +=
                work_count(p->drained[i] & ~w->work.written[(STATION_H - 1) * COLS + i]);
        r->stats.changed += w->work.changed;
        r->stats.tested += w->work.tested;
        r->stats.colliders += sim_count(&w->work.colliders);
        r->stats.ejected += w->transfers.ejected;
        r->stats.landed += w->transfers.landed;
        r->stats.spills += w->transfers.spills;
    }
    if (!walk(s, frame))
        return false;
    r->frame = *frame;
    s->world.tick = tick;
    commit(s);
    return true;
}

static Position camera_tile(const Session *s, int slot) {
    Position center = regions_position(s, slot);
    Position tile = regions_tile(center.x, center.y);
    return (Position){tile.x - PAGE_COLS / 2, tile.y - PAGE_ROWS / 2};
}

Origin regions_visit_view(const Session *s, int slot, RegionVisit visit, void *context) {
    Position camera = camera_tile(s, slot);
    for (const Page *p = s->regions->pages; p; p = p->next) {
        int x = camera.x - p->origin.x, y = camera.y - p->origin.y;
        if (p->world && abs(x) < PAGE_COLS && abs(y) < PAGE_ROWS)
            visit(context, p->world, (Camera){x * TILE, y * TILE});
    }
    Origin at = {camera.x * TILE, camera.y * TILE};
    if (s->world.rigid)
        visit(context, &s->world, (Camera){at.x - BRIDGE_LEFT, at.y + STATION_H / 2});
    return at;
}

void regions_draw(const Session *s, Snapshot *v, int slot) {
    Regions *r = s->regions;
    Page *page = r->home[slot];
    Position camera = camera_tile(s, slot);
    // Only the station rectangle is sampled. Reset its stale cells and masks,
    // including gaps between pages, before copying the visible parts.
    memset(v, 0, offsetof(Snapshot, cells));
    memset((uint8_t *)v + offsetof(Snapshot, players), 0, sizeof *v - offsetof(Snapshot, players));
    art_reset(&v->overlay.texel);
    skin_reset(&v->overlay.skins);
    for (int row = 0; row < PAGE_ROWS; ++row) {
        int t = row * COLS;
        memset(v->cells[t], 0, PAGE_COLS * sizeof v->cells[t]);
        size_t bytes = PAGE_COLS * TILE * sizeof(uint64_t);
        memset(v->overlay.pickable + t * TILE, 0, bytes);
        memset(v->overlay.airborne + t * TILE, 0, bytes);
        memset(v->overlay.foreground + t * TILE, 0, bytes);
        memset(v->overlay.background + t * TILE, 0, bytes);
    }
    v->frame.tick = r->frame.tick;
    v->active_cells = s->world.active;
    // Pristine approach tiles are generated by coordinate, without
    // allocating the empty space between stations.
    int y = WALKWAY - STATION_H / 2 - camera.y * TILE;
    if ((unsigned)y < STATION_H) {
        for (int x = 0; x < STATION_W; ++x) {
            int global = camera.x * TILE + x;
            if (global >= -STATION_W && global < STATION_W)
                v->cells[sim_tile(x, y)][sim_index(x, y)] = BARRIER;
        }
    }
    // Only rasterize visible pages. Picking is disabled in these read-only
    // traces, so only materials and texels need to survive in the view ring.
    TileSet visible = {0};
    sim_include(&visible, (TileRect){0, 0, PAGE_COLS, PAGE_ROWS});
    for (Page *p = r->pages; p; p = p->next) {
        int left = p->origin.x - camera.x, top = p->origin.y - camera.y;
        if (!p->world || abs(left) >= PAGE_COLS || abs(top) >= PAGE_ROWS)
            continue;
        rigid_refresh(p->world, r->scratch_cells, &r->scratch_overlay, &visible);
        for (int i = 0; i < PAGE_COLS * PAGE_ROWS; ++i) {
            int t = i / PAGE_COLS * COLS + i % PAGE_COLS;
            int x = left + i % PAGE_COLS, y = top + i / PAGE_COLS;
            if ((unsigned)x >= PAGE_COLS || (unsigned)y >= PAGE_ROWS)
                continue;
            int dest = y * COLS + x;
            memcpy(v->cells[dest], r->scratch_cells[t], TILE * TILE);
            skin_copy_tile(&v->overlay.texel, dest, &r->scratch_overlay.texel, t,
                           &r->scratch_overlay.skins);
        }
    }
    for (int i = 0; i < PLAYERS; ++i) {
        if (r->home[i] != page)
            continue;
        Input *in = &v->frame.slots[i];
        *in = r->frame.slots[i];
        int dx = (page->origin.x - camera.x) * TILE, dy = (page->origin.y - camera.y) * TILE;
        if (s->world.players[i].spawned) {
            v->supports[i] = rigid_support(&s->world, i);
            v->players[i] = s->world.players[i];
            v->players[i].x += (BRIDGE_LEFT + STATION_W / 2) * SUBCELL;
        } else {
            v->supports[i] = rigid_support(page->world, i);
            v->players[i] = page->world->players[i];
        }
        v->players[i].x += dx * SUBCELL;
        v->players[i].y += dy * SUBCELL;
        if ((unsigned)(in->x + dx) >= STATION_W || (unsigned)(in->y + dy) >= STATION_H)
            in->controls |= HIDE_CURSOR;
        else {
            in->x += dx;
            in->y += dy;
        }
    }
}
