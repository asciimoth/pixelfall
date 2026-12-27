#include "stream_check.h"
#include "demo.h"
#include "game_material.h"
#include "session.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static const Input idle = {.radius = 1};

static void hover(Player *p, int x) {
    *p = (Player){.spawned = true, .flying = true, .x = x * SUBCELL, .y = 4 * SUBCELL};
}

static bool active(const World *w, int x, int y) {
    TileSet tiles = sim_active_tiles(w);
    return sim_marked(&tiles, sim_tile(x, y));
}

static void advance(Session *s, Session *peer, bool second) {
    assert(session_input(s, 0, idle));
    if (second)
        assert(session_input(s, 1, idle));
    if (peer)
        memcpy(peer->controls, s->controls, sizeof s->controls);
    assert(session_seal(s));
    if (peer) {
        assert(session_seal(peer) && peer->world.digest == s->world.digest);
        const Snapshot *a = session_view(s, UINT64_MAX), *b = session_view(peer, UINT64_MAX);
        assert(!memcmp(&a->active_tiles, &b->active_tiles, sizeof(TileSet)));
    }
}

static void join(Session *s, Session *peer) {
    TestStream *link = calloc(1, sizeof *link);
    assert(link);
    stream_check(link, s, 0);
    free(link);
    size_t n;
    uint8_t *data = session_checkpoint(s, &n);
    assert(data && session_join(peer, data, n));
    free(data);
    assert(s->world.digest == peer->world.digest);
    assert(!memcmp(&s->world.activity, &peer->world.activity, sizeof(Activity)));
}

// A single activation even under overlapping players. Leave one at the gate,
// move one away, and restore a peer partway through the grace period.
static void split(Session *s, Session *peer) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(demo_room(peer, ROOM_SEED, false, ON_DEMAND, true));
    World *w = &s->world;
    sim_put(w, 160, 210, (CellUnit){FIRE, 0});
    advance(s, NULL, true);
    assert(sim_at(w, 160, 210) == FIRE && sim_unit(w, 160, 210).age == 1);
    TileSet expected = {0};
    int center = w->players[0].y / SUBCELL + PLAYER_H / 2;
    int reach = VIEW_H / 2 + GUARD * TILE;
    sim_include(&expected,
                sim_rect(0, center - reach, VIEW_W + GUARD * TILE - 1, center + reach - 1));
    TileSet tiles = sim_active_tiles(w);
    assert(!memcmp(&tiles, &expected, sizeof tiles));
    hover(&w->players[1], 2800);
    advance(s, NULL, true);
    assert(active(w, 2800, 20));
    assert(!active(w, 1550, 20));
    // Live cameras stay independent. A recording follows the first live
    // slot, even if the host is watching without an avatar.
    const Snapshot *v = session_view(s, UINT64_MAX);
    assert(session_camera(v, -1).left < 0 && session_camera(v, 1).left > 0);
    assert(v->active_cells == w->active);
    for (int i = 0; i < 3; ++i) {
        assert(session_input(s, 1, idle));
        assert(session_seal(s));
    }
    v = session_view(s, UINT64_MAX);
    assert(!v->frame.slots[0].radius && session_camera(v, -1).left == session_camera(v, 1).left);
    hover(&w->players[1], 320);
    for (int i = 0; i < GRACE / 2; ++i)
        advance(s, NULL, true);
    join(s, peer);
    for (int i = GRACE / 2; i < GRACE; ++i)
        advance(s, peer, true);
    assert(active(w, 2800, 20));
    advance(s, peer, true);
    assert(!active(w, 2800, 20));
    assert(active(w, 160, 210));
    session_close(s);
    session_close(peer);
}

// Freeze the entire far scene at tick zero, including a queued explosion,
// a burning moving prop, a falling grain and a drop from a player hit.
static void freeze(Session *s, Session *peer, bool vertical) {
    assert(demo_room(s, ROOM_SEED, false, RESIDENT, true));
    assert(demo_room(peer, ROOM_SEED, false, ON_DEMAND, true));
    World *w = &s->world;
    hover(&w->players[1], 2800);
    if (vertical) {
        hover(&w->players[0], 2800);
        w->players[0].y = 500 * SUBCELL;
    }
    sim_write(w, 2850, 20, GRAIN);
    sim_put(w, 2900, 20, (CellUnit){FIRE, 0});
    sim_write(w, 2940, 20, FUSE);
    assert(rigid_open(w) && rigid_add(w, 2800, 30, 16, 8, 5, 1));
    rigid_edit(w, 2804, 32, IGNITE);
    assert(rigid_particle(w, BLOOD, 2800, 20, 1, -2));
    PieceInfo start, paused;
    assert(rigid_piece(w, 0, &start));
    RigidStats before = rigid_stats(w);
    for (int i = 0; i < 10; ++i)
        advance(s, NULL, false);
    assert(rigid_piece(w, 0, &paused));
    assert(paused.x == start.x && paused.y == start.y && paused.sine == start.sine);
    assert(paused.vy == start.vy && paused.omega == start.omega);
    assert(rigid_stats(w).particles == before.particles && rigid_stats(w).burning == 1);
    assert(rigid_at(w, 2804, 32) == FIRE);
    assert(sim_at(w, 2850, 20) == GRAIN && sim_at(w, 2900, 20) == FIRE &&
           sim_at(w, 2940, 20) == FUSE);
    assert(!sim_marked(&w->work.scanned, sim_tile(2850, 20)));
    join(s, peer);
    advance(s, peer, false);
    advance(s, peer, true);
    assert(sim_at(w, 2850, 21) == GRAIN && sim_at(w, 2900, 20) == FIRE &&
           sim_unit(w, 2900, 20).age == 1 && sim_at(w, 2940, 20) == FIRE);
    assert(rigid_stats(w).particles != before.particles);
    assert(rigid_piece(w, 0, &paused) && paused.y > start.y && paused.sine != start.sine);
    for (int i = 0; i < 12; ++i)
        advance(s, peer, true);
    session_close(s);
    session_close(peer);
}

// A closed edge holds the last water unit. Reopening it wakes settled
// neighbors even if the active side had no dirty rows left.
static void seam(World *w) {
    demo_world(w, ROOM_SEED);
    hover(&w->players[0], 306);
    int edge = VIEW_W + GUARD * TILE;
    sim_write(w, edge - 2, 30, ROCK);
    sim_write(w, edge - 1, 31, ROCK);
    sim_write(w, edge, 31, ROCK);
    sim_write(w, edge - 1, 30, WATER);
    sim_write(w, edge - 1, 20, ROCK);
    sim_write(w, edge + 1, 20, ROCK);
    sim_put(w, edge, 20, (CellUnit){SMOKE, 0});
    Frame f = {.slots = {idle}};
    for (int i = 1; i <= 10; ++i) {
        f.tick = i;
        assert(sim_step(w, &f, false));
        assert(sim_at(w, edge - 1, 30) == WATER && sim_at(w, edge, 20) == SMOKE);
    }
    hover(&w->players[0], 500);
    ++f.tick;
    assert(sim_step(w, &f, false));
    assert(sim_at(w, edge, 30) == WATER && sim_at(w, edge, 19) == SMOKE &&
           sim_unit(w, edge, 19).age == 1);
}

// A beam spanning the edge wakes a second prop beyond the guard. After
// the last input expires, neither prop should keep the other awake.
static void reach(World *w) {
    demo_world(w, ROOM_SEED);
    hover(&w->players[0], 306);
    int edge = VIEW_W + GUARD * TILE;
    assert(rigid_open(w));
    // Add the outer prop first so following the chain needs a second pass.
    assert(rigid_add(w, edge + 98, 10, 16, 8, 2, 0));
    assert(rigid_add(w, edge - 20, 10, 72, 8, 2, 0));
    Frame f = {.tick = 1, .slots = {{.x = 2600, .radius = 1}}};
    assert(sim_step(w, &f, false));
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece) && piece.y > 10);
    assert(active(w, edge + 98, 20));
    assert(!active(w, 2600, 20));

    // A delayed stamp at the same cursor position does wake its target.
    f.slots[0].op = POUR_WATER;
    ++f.tick;
    assert(sim_step(w, &f, false));
    assert(active(w, 2600, 20));
    assert(!active(w, 1800, 20));
    // A full-width radius byte reaches beyond the ordinary view guard.
    f.slots[0] = (Input){1800, 20, BUILD_ROCK, UINT8_MAX, 0, 0};
    ++f.tick;
    assert(sim_step(w, &f, false));
    assert(active(w, 2055, 20) && sim_at(w, 2055, 20) == ROCK);
    assert(sim_at(w, 2056, 20) == AIR);
    f.slots[0] = (Input){0};
    for (int i = 0; i <= GRACE; ++i) {
        ++f.tick;
        assert(sim_step(w, &f, false));
    }
    TileSet tiles = sim_active_tiles(w);
    assert(!sim_count(&tiles) && !w->work.tested && !w->active);
    rigid_close(w);
}

// A delayed cosmetic edit can arrive after its target has gone to sleep.
// Ink persists, but a nearby fuse and the simulation digest must be unchanged.
static void paint_asleep(World *w, World *plain) {
    demo_world(w, ROOM_SEED);
    demo_world(plain, ROOM_SEED);
    sim_write(w, 2900, 20, FUSE);
    sim_write(plain, 2900, 20, FUSE);
    const Input marks[] = {{2900, SURFACE_Y + 350, PAINT, 2, 1, 0},
                           {2920, SURFACE_Y + 350, PAINT_END, 2, 2, 0},
                           {2740, SURFACE_Y + 350, SPRAY, 2, 3, 0}};
    for (unsigned i = 0; i < sizeof marks / sizeof *marks; ++i) {
        Frame f = {.tick = i + 1, .slots = {marks[i]}};
        assert(sim_step(w, &f, false));
        f.slots[0] = idle;
        assert(sim_step(plain, &f, false));
        assert(sim_at(w, 2900, 20) == FUSE);
        assert(w->digest == plain->digest);
    }
    assert(art_read(&w->wall, sim_tile(2910, SURFACE_Y + 350))[sim_index(2910, SURFACE_Y + 350)] ==
           BRUSH_INK);
}

// Tall stationary trees must not form a chain of overlapping fall zones
// that wakes every tile. Only the cut tree needs room for its crown to fall.
static void forest(Session *s, Session *peer) {
    assert(demo_room(s, ROOM_SEED, false, RESIDENT, true));
    assert(demo_room(peer, ROOM_SEED, false, ON_DEMAND, true));
    World *w = &s->world;
    hover(&w->players[0], 306);
    int edge = VIEW_W + GUARD * TILE;
    int first = edge + TILE / 2;
    for (int x = first; x < ROOM_W; x += 2 * TILE) {
        for (int y = 0; y < 100; ++y)
            for (int i = x - 16; i <= x + 16; ++i)
                sim_write(w, i, y, AIR);
        assert(rigid_spawn(w, (Input){x, 90, SPAWN_FIR(MAX_RADIUS), MAX_RADIUS, 1, 0}));
    }
    sim_write(w, ROOM_W - 2, 10, FIRE);
    advance(s, NULL, false);
    assert(active(w, edge - 1, 20) && !active(w, edge, 20));
    assert(sim_at(w, ROOM_W - 2, 10) == FIRE);
    join(s, peer);
    int trees = rigid_stats(w).bodies;
    assert(session_input(s, 0, (Input){first, 85, ERASE, 3, 1, 0}));
    memcpy(peer->controls, s->controls, sizeof s->controls);
    assert(session_seal(s) && session_seal(peer));
    assert(w->digest == peer->world.digest);
    assert(active(w, first + TILE, 20));
    assert(!active(w, first + 4 * TILE, 20));
    PieceInfo crown;
    assert(rigid_piece(w, trees, &crown) && !crown.anchored && crown.vy > 0);
    advance(s, peer, false);
    session_close(s);
    session_close(peer);
}

// Two players at the same x coordinate leave a sleeping band between them.
// Restore halfway through the upper player's grace period, then return.
static void vertical_split(Session *s, Session *peer) {
    assert(demo_room(s, ROOM_SEED, false, RESIDENT, true));
    assert(demo_room(peer, ROOM_SEED, false, ON_DEMAND, true));
    World *w = &s->world;
    hover(&w->players[0], 3157);
    hover(&w->players[1], 3157);
    w->players[1].y = 1100 * SUBCELL;
    sim_put(w, 3160, 550, (CellUnit){FIRE, 0});
    advance(s, NULL, true);
    assert(active(w, 3160, 0) && active(w, 3160, ROOM_H - 1));
    assert(!active(w, 3160, 550) && sim_at(w, 3160, 550) == FIRE);
    w->players[0].y = 1030 * SUBCELL;
    for (int i = 0; i < GRACE / 2; ++i)
        advance(s, NULL, true);
    join(s, peer);
    for (int i = GRACE / 2; i < GRACE; ++i)
        advance(s, peer, true);
    assert(active(w, 3160, 0));
    advance(s, peer, true);
    assert(!active(w, 3160, 0) && active(w, 3160, ROOM_H - 1));
    assert(!sim_marked(&w->work.scanned, sim_tile(3160, 550)));
    assert(session_input(s, 0, (Input){3160, 180, BUILD_ROCK, 1, 1, 0}));
    memcpy(peer->controls, s->controls, sizeof s->controls);
    assert(session_seal(s) && session_seal(peer));
    assert(w->digest == peer->world.digest && sim_at(w, 3160, 180) == ROCK);
    assert(active(w, 3160, 180) && !active(w, 3160, 550));
    w->players[0].y = peer->world.players[0].y = 550 * SUBCELL;
    advance(s, peer, true);
    assert(sim_at(w, 3160, 550) == FIRE && sim_unit(w, 3160, 550).age == 1);
    session_close(s);
    session_close(peer);
}

// Gravity must stop on a closed horizontal seam. Reopening the row wakes a
// settled grain on the active side and resumes the smoke on the sleeping side.
static void vertical_seam(World *w) {
    demo_world(w, ROOM_SEED);
    hover(&w->players[0], 100);
    int edge = 6 * TILE;
    sim_write(w, 100, edge - 1, GRAIN);
    sim_write(w, 109, edge, ROCK);
    sim_write(w, 111, edge, ROCK);
    sim_put(w, 110, edge, (CellUnit){SMOKE, 0});
    Frame f = {.slots = {idle}};
    for (int i = 1; i <= 10; ++i) {
        f.tick = i;
        assert(sim_step(w, &f, false));
        assert(sim_at(w, 100, edge - 1) == GRAIN && sim_at(w, 110, edge) == SMOKE);
    }
    w->players[0].y = 100 * SUBCELL;
    ++f.tick;
    assert(sim_step(w, &f, false));
    assert(sim_at(w, 100, edge) == GRAIN && sim_at(w, 110, edge - 1) == SMOKE &&
           sim_unit(w, 110, edge - 1).age == 1);
}

static void gas_vent(World *w, bool full_scan) {
    enum {
        EDGE = 2 * TILE,
        SKY = 2,
        ROOF = 6,
        BLOCKED = 10,
        COLD_SIDE = 14,
        SPLIT = 18,
        OPEN = 22,
        PROP = 26
    };
    const int columns[] = {SKY, ROOF, BLOCKED, COLD_SIDE, SPLIT, OPEN, PROP};
    Activity activity = {.mode = ON_DEMAND, .limited = true};
    activity.wait[sim_tile((COLD_SIDE - 1) * TILE, EDGE - 1)] = COLD;
    memset(w->cells, AIR, sizeof w->cells);
    // The roof uses the uniform-solid indexing path when the grid is restored.
    memset(w->cells[sim_tile(ROOF * TILE, EDGE - 1)], ROCK, TILE * TILE);
    assert(sim_resume_assets(w, ROOM_SEED, 0, activity, demo_textures()));
    sim_mark(&w->excluded, sim_tile((SPLIT + 1) * TILE, EDGE - 1));
    sim_write(w, (BLOCKED + 1) * TILE, EDGE - TILE, ROCK);

    Footprint area = {0};
    sim_include(&area.active, sim_rect(0, EDGE, ROOM_W - 1, EDGE));
    sim_mark(&area.active, sim_tile(OPEN * TILE, EDGE - 1));
    uint8_t steam = game_material_find(demo.lua, w->mat, "steam");
    assert(steam != AIR && !w->mat->cells[steam].lifetime);
    for (size_t i = 0; i < sizeof columns / sizeof *columns; ++i) {
        int x = columns[i] * TILE + TILE / 2;
        sim_write(w, x - 1, EDGE, ROCK);
        sim_write(w, x + 1, EDGE, ROCK);
        sim_put(w, x, EDGE, (CellUnit){i ? steam : SMOKE, i ? 0 : 6});
    }
    int prop_x = PROP * TILE + 8, prop_y = EDGE - 52;
    assert(rigid_open(w) && rigid_add(w, prop_x, prop_y, 8, 8, 0, 0));

    assert(sim_step_room(w, &(Frame){.tick = 1}, full_scan, &area));
    assert(w->transfers.removed == 2 && w->active == 5);
    for (size_t i = 0; i < sizeof columns / sizeof *columns; ++i) {
        int col = columns[i], x = col * TILE + TILE / 2;
        bool stays = col == ROOF || col == BLOCKED || col == COLD_SIDE || col == SPLIT;
        CellUnit unit = sim_unit(w, x, EDGE);
        assert(unit.material == (stays ? steam : AIR) && !unit.age);
        assert(sim_at(w, x, EDGE - 1) == (col == OPEN ? steam : col == ROOF ? ROCK : AIR));
    }
    assert(!active(w, prop_x, prop_y) && rigid_foreground_at(w, prop_x, prop_y) == WOOD);
    sim_close(w);
}

static void clipped_tiles(void) {
    TileSet tiles = {0};
    assert(sim_include(&tiles, (TileRect){INT32_MIN, INT32_MIN, 1, 1}));
    assert(sim_include(&tiles, (TileRect){COLS - 1, ROWS - 1, INT32_MAX, INT32_MAX}));
    assert(!sim_include(&tiles, (TileRect){-1, -1, 1, 1}));
    assert(!sim_include(&tiles, (TileRect){COLS, 0, COLS + 1, ROWS}));
    assert(!sim_include(&tiles, (TileRect){0, -1, COLS, 0}));
    assert(sim_count(&tiles) == 2 && sim_marked(&tiles, 0) && sim_marked(&tiles, TILES - 1));
}

int main(void) {
    clipped_tiles();
    Session *s = malloc(sizeof *s), *peer = malloc(sizeof *peer);
    assert(s && peer);
    split(s, peer);
    vertical_split(s, peer);
    vertical_seam(&s->world);
    gas_vent(&s->world, false);
    gas_vent(&s->world, true);
    freeze(s, peer, false);
    freeze(s, peer, true);
    seam(&s->world);
    reach(&s->world);
    paint_asleep(&s->world, &peer->world);
    forest(s, peer);
    free(peer);
    free(s);
    return 0;
}
