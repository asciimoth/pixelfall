#include "demo.h"
#include "frontier.h"
#include "checkpoint.h"
#include "map.h"
#include "map_loader.h"
#include "stream_check.h"

#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static MapBatch generate(MapLoader *loader, Origin origin) {
    MapRequest request = {.origin = origin, .age = LOAD_TICKS};
    MapBatch batch;
    assert(map_loader_step(loader, &request, 1, &batch));
    return batch;
}

static void single(MapLoader *loader, MapBatch *batch, Origin origin) {
    map_loader_dispose(batch);
    *batch = generate(loader, origin);
    assert(batch->count == 1);
    assert(batch->chunks[0]->origin.x == origin.x && batch->chunks[0]->origin.y == origin.y);
}

static void terrain(void) {
    MapLoader *loader = map_loader_open(seed_systems(ROOM_SEED).map, ON_DEMAND,
                                        &(MapStart){.source = map_source(demo_textures())});
    assert(loader);
    MapBatch batch = {0};
    single(loader, &batch, (Origin){INT32_MIN, -TILE});
    for (int i = 0; i < TILE * TILE; ++i)
        assert(!batch.chunks[0]->cells[i] && !batch.chunks[0]->wall[i]);
    single(loader, &batch, (Origin){-TILE, 640});
    for (int i = 0; i < TILE * TILE; ++i) {
        const MapChunk *c = batch.chunks[0];
        assert(c->cells[i] == GRAIN || !strcmp(demo_materials()->names[c->cells[i]], "soil"));
        assert(!c->wall[i]);
    }
    single(loader, &batch, (Origin){INT32_MAX - TILE + 1, 704});
    for (int i = 0; i < TILE * TILE; ++i)
        assert(batch.chunks[0]->cells[i] == (i / TILE < 8 ? AIR : WATER));
    single(loader, &batch, (Origin){ROOM_W, 768});
    for (int i = 0; i < TILE * TILE; ++i)
        assert(batch.chunks[0]->cells[i] == (i / TILE < 16 ? GRAIN : ROCK));
    for (int i = 0; i < 3; ++i) {
        int y = (int[]){ROOM_H - TILE, ROOM_H, INT32_MAX - TILE + 1}[i];
        single(loader, &batch, (Origin){3136, y});
        for (int k = 0; k < TILE * TILE; ++k)
            assert(batch.chunks[0]->cells[k] == (k % TILE >= 12 && k % TILE < 36 ? AIR : ROCK));
    }
    map_loader_dispose(&batch);
    map_loader_close(loader);
}

// The incline crosses tile seams. Its center must stay clear even when the
// underlying landscape and the position of the cave openings change.
static void mine(uint64_t seed) {
    MapLoader *loader = map_loader_open(seed_systems(seed).map, ON_DEMAND,
                                        &(MapStart){.source = map_source(demo_textures())});
    assert(loader);
    MapBatch batch = {0};
    single(loader, &batch, (Origin){-832, 576});
    assert(batch.chunks[0]->cells[sim_index(60, 5)] == WOOD);
    for (int i = 0; i <= 128; ++i) {
        int x = -772 - i, y = 632 + i;
        Origin origin = {(x - TILE + 1) / TILE * TILE, y / TILE * TILE};
        if (batch.chunks[0]->origin.x != origin.x || batch.chunks[0]->origin.y != origin.y)
            single(loader, &batch, origin);
        assert(batch.chunks[0]->cells[sim_index(x - origin.x, y - origin.y)] == AIR);
    }

    const Materials *m = demo_materials();
    size_t coal = 0, stone = 0, vines = 0, mushrooms = 0;
    bool beach = false, lava = false, limestone = false;
    for (int y = 832; y < 1664; y += TILE)
        for (int x = -1152; x < -640; x += TILE) {
            single(loader, &batch, (Origin){x, y});
            const MapChunk *c = batch.chunks[0];
            if (y < 1152 && c->props)
                mushrooms += c->props->count;
            for (int i = 0; i < TILE * TILE; ++i) {
                int cell = c->cells[i];
                if (y < 1152) {
                    if (cell == WOOD && c->wall[i] == 'g')
                        ++vines;
                    limestone |= !strcmp(m->names[cell], "limestone");
                    beach |= cell == WATER && i + TILE < TILE * TILE && c->cells[i + TILE] == GRAIN;
                } else if (y >= 1344) {
                    coal += !strcmp(m->names[cell], "coal");
                    stone += cell == ROCK;
                    lava |= !strcmp(m->names[cell], "lava");
                }
            }
        }
    assert(beach && vines && mushrooms && limestone);
    assert(lava && coal && coal < stone / 10);
    map_loader_dispose(&batch);
    map_loader_close(loader);
}

static Player hover(int x, int y) {
    return (Player){.x = x * SUBCELL, .y = y * SUBCELL, .spawned = true, .flying = true};
}

static int x_at(const World *w, int slot) {
    return w->origin.x + w->players[slot].x / SUBCELL;
}

static int y_at(const World *w, int slot) {
    return w->origin.y + w->players[slot].y / SUBCELL;
}

static void step(Session *s, int slot, Input in) {
    assert(session_input(s, slot, in));
    assert(session_seal(s));
}

// The same chunk can be at different offsets in two solver grids. A change
// of origin alone must not change the fire cycle or liquid mixing samples.
static void reactions(World *w) {
    uint64_t reference[12];
    memset(w->players, 0, sizeof w->players);
    for (int offset = 1; offset <= 2; ++offset) {
        memset(w->cells, 0, sizeof w->cells);
        int t = sim_tile(offset * TILE, TILE);
        uint8_t *cells = w->cells[t];
        cells[5 * TILE + 5] = EMBER;
        cells[5 * TILE + 6] = WOOD;
        for (int y = 30; y <= 50; ++y)
            for (int x = 20; x <= 50; ++x)
                cells[y * TILE + x] = x == 20 || x == 50 || y == 50 ? ROCK
                                      : (x + y) % 2                 ? WATER
                                                                    : BLOOD;
        assert(demo_restore(w, ROOM_SEED, 0));
        w->endless = true;
        w->origin = (Origin){-(offset + 1) * TILE, -2 * TILE};
        for (int i = 0; i < 12; ++i) {
            assert(sim_step(w, &(Frame){.tick = i + 1}, false));
            if (offset == 1)
                reference[i] = w->tile_hashes[t];
            else
                assert(reference[i] == w->tile_hashes[t]);
        }
    }
}

static void catch_basin_boat(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    w->players[0] = hover(264, SURFACE_Y + 260);
    for (int i = 0; i < 2 * HZ; ++i)
        step(s, 0, (Input){.radius = 1});
    PieceInfo boat;
    assert(rigid_piece(w, 0, &boat));
    assert(boat.pixels == 8 * 128 + 2 * 8 * 8 && !boat.background && !boat.anchored);
    assert(boat.x + w->origin.x >= 134 && boat.x + w->origin.x + 128 <= 279);
    assert(boat.y + w->origin.y > SURFACE_Y + 331 && boat.y + w->origin.y < SURFACE_Y + 347);
    session_close(s);
}

static void castle_batch(void) {
    enum { LEFT = -24, TOP = 5, WIDTH = 10, HEIGHT = 5 };
    MapLoader *loader = map_loader_open(seed_systems(ROOM_SEED).map, ON_DEMAND,
                                        &(MapStart){.source = map_source(demo_textures())});
    assert(loader);
    // Start in empty sky. Even that returns the gate at the opposite end.
    MapBatch expected = generate(loader, (Origin){LEFT * TILE, TOP * TILE});
    assert(expected.count == WIDTH * HEIGHT);
    const MapChunk *gate = expected.chunks[4 * WIDTH + 8];
    assert(gate->cells[sim_index(554, 319)] == AIR);
    assert(gate->cells[sim_index(520, 319)] == ROCK && gate->wall[sim_index(520, 319)]);
    for (int row = TOP + HEIGHT - 1; row >= TOP; --row)
        for (int col = LEFT + WIDTH - 1; col >= LEFT; --col) {
            MapBatch batch = generate(loader, (Origin){col * TILE, row * TILE});
            assert(batch.count == expected.count);
            for (int i = 0; i < WIDTH * HEIGHT; ++i) {
                const MapChunk *chunk = batch.chunks[i];
                assert(chunk->origin.x == (LEFT + i % WIDTH) * TILE);
                assert(chunk->origin.y == (TOP + i / WIDTH) * TILE);
                assert(!memcmp(chunk->cells, expected.chunks[i]->cells, TILE * TILE));
                assert(!memcmp(chunk->wall, expected.chunks[i]->wall, sizeof chunk->wall));
                assert(!chunk->props);
            }
            map_loader_dispose(&batch);
        }
    map_loader_dispose(&expected);
    MapBatch batch = {0};
    single(loader, &batch, (Origin){(LEFT - 1) * TILE, TOP * TILE});
    single(loader, &batch, (Origin){(LEFT + WIDTH) * TILE, TOP * TILE});
    single(loader, &batch, (Origin){LEFT * TILE, (TOP - 1) * TILE});
    single(loader, &batch, (Origin){LEFT * TILE, (TOP + HEIGHT) * TILE});
    map_loader_dispose(&batch);
    map_loader_close(loader);
}

// Host edits precede grid placement. A support check belongs to the edited
// world position even when the first player moves the grid in the same tick.
static void moving_bridge(Session *s) {
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    int x = 310, y = SURFACE_Y + 80;
    assert(!w->activity.wait[sim_tile(x, y)]);
    sim_begin_edits(w);
    sim_material(w, x, y, 6, AIR, false);
    for (int i = 0; i < 5; ++i)
        sim_material(w, x + i, y, 0, WOOD, false);
    sim_material(w, x, y, 0, AIR, false);
    assert(w->support.pending && sim_at(w, x + 1, y) == WOOD);
    step(s, 0, (Input){.radius = 1});
    assert(w->origin.x || w->origin.y);
    assert(rigid_at(w, x + 1 - w->origin.x, y - w->origin.y) == WOOD);
    session_close(s);
}

// The far end of a batch outside all grids must already be installed when
// the player moves the grid over it, even before another request can finish.
static void castle_edge(Session *s) {
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    w->players[0] = hover(300, 500);
    Input idle = {.radius = 1};
    step(s, 0, idle);
    assert(w->origin.x > -24 * TILE && w->origin.x <= -15 * TILE);
    TileSet forecast = {0};
    sim_mark(&forecast, sim_tile(-15 * TILE - w->origin.x, 5 * TILE - w->origin.y));
    map_request(w, &(TileSet){0}, forecast);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(s, 0, idle);
    w->players[0] = hover(-16 * TILE - w->origin.x, 370 - w->origin.y);
    step(s, 0, idle);
    assert(w->origin.x <= -24 * TILE);
    int x = -24 * TILE - w->origin.x, y = 628 - w->origin.y;
    assert(!w->activity.wait[sim_tile(x, y)]);
    assert(sim_at(w, x + 15, y) == ROCK && sim_at(w, x, y) == AIR);
    session_close(s);
}

// Discard the preloaded starting area before moving the test grid by hand.
static void start_cold(World *w) {
    memset(w->activity.wait, COLD, TILES);
    for (int t = 0; t < TILES; ++t) {
        map_free_props(w->pending_props[t]);
        w->pending_props[t] = NULL;
    }
}

// A single forecast on the east side loads both halves across a solver cut.
// Neither player is close enough to trigger a second request or activate the ruins.
static void split_castle(Session *s) {
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(frontier_open(s));
    World *west = &s->world;
    west->origin.x = -40 * TILE;
    start_cold(west);
    west->players[0] = hover(5 * TILE, 500);
    west->players[1] = hover(37 * TILE, 500);
    Input idle = {.radius = 1};
    assert(session_input(s, 1, idle));
    step(s, 0, idle);
    World *east = frontier_world(s, 1);
    assert(east != west);
    int request = sim_tile(-15 * TILE - east->origin.x, 9 * TILE - east->origin.y);
    TileSet forecast = {0};
    sim_mark(&forecast, request);
    assert(east->activity.wait[request] == COLD);
    map_request(east, &(TileSet){0}, forecast);
    for (int i = 0; i < LOAD_TICKS; ++i)
        step(s, 0, idle);
    MapLoader *loader = map_loader_open(seed_systems(ROOM_SEED).map, ON_DEMAND,
                                        &(MapStart){.source = map_source(demo_textures())});
    assert(loader);
    MapBatch reference = generate(loader, (Origin){-15 * TILE, 9 * TILE});
    assert(reference.count == 50);
    for (int row = 5; row < 10; ++row)
        for (int col = -24; col < -14; ++col) {
            World *owner = col < -19 ? west : east;
            int t = sim_tile(col * TILE - owner->origin.x, row * TILE - owner->origin.y);
            assert(!owner->activity.wait[t] && !owner->activity.remaining[t]);
            const MapChunk *chunk = reference.chunks[(row - 5) * 10 + col + 24];
            assert(!memcmp(owner->cells[t], chunk->cells, TILE * TILE));
            assert(!memcmp(art_read(&owner->wall, t), chunk->wall, sizeof chunk->wall));
        }

    map_loader_dispose(&reference);
    map_loader_close(loader);

    // Reunite beyond the castle, then bring the edited tower back into the grid.
    int x = -24 * TILE + 48, y = 600;
    assert(sim_at(west, x - west->origin.x, y - west->origin.y) == ROCK);
    sim_write(west, x - west->origin.x, y - west->origin.y, AIR);
    west->players[0].x = (-12 * TILE - west->origin.x) * SUBCELL;
    step(s, 0, idle);
    assert(frontier_world(s, 1) == west);
    for (int i = 0; i < 2; ++i) {
        west->players[0].x += 18 * TILE * SUBCELL;
        west->players[1].x += 18 * TILE * SUBCELL;
        step(s, 0, idle);
    }
    assert(west->origin.x > x);
    for (int i = 0; i < 2; ++i) {
        west->players[0].x -= 18 * TILE * SUBCELL;
        west->players[1].x -= 18 * TILE * SUBCELL;
        step(s, 0, idle);
    }
    assert(west->origin.x <= x);
    assert(sim_at(west, x - west->origin.x, y - west->origin.y) == AIR);
    assert(sim_at(west, x + 1 - west->origin.x, y - west->origin.y) == ROCK);
    session_close(s);
}

static void split_boat(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    w->players[0] = hover(32, 500);
    w->players[1] = hover(32 * TILE + 32, 500);
    Input idle = {.radius = 1};
    assert(session_input(s, 1, idle));
    step(s, 0, idle);
    // The boat crosses the cut at column 16. Prefetch each half separately.
    int y = SURFACE_Y + 300;
    assert(frontier_world(s, 1) != w);
    for (int i = 0; i < 2; ++i) {
        World *part = frontier_world(s, i);
        int t = sim_tile((15 + i) * TILE - part->origin.x, y - part->origin.y);
        TileSet forecast = {0};
        sim_mark(&forecast, t);
        map_request(part, &(TileSet){0}, forecast);
        assert(part->activity.wait[t] == 1);
    }
    for (int tick = 0; tick < LOAD_TICKS; ++tick)
        step(s, 0, idle);
    assert(!rigid_at(w, 1008 - w->origin.x, y - w->origin.y));
    w->players[0].x += 6 * TILE * SUBCELL;
    step(s, 0, idle);
    assert(frontier_world(s, 1) == w);
    assert(rigid_at(w, 1008 - w->origin.x, y - w->origin.y) == WOOD);
    assert(rigid_at(w, 1040 - w->origin.x, y - w->origin.y) == WOOD);
    // Removing a pixel must survive another split and reunion.
    step(s, 0, (Input){1040, y, CUT, 3, 1, 0});
    w->players[0].x -= 6 * TILE * SUBCELL;
    step(s, 0, idle);
    // After regrouping, a reused view must match a fresh composite, including
    // the cells and prop masks behind unloaded tiles.
    World *east = frontier_world(s, 1);
    assert(east != w);
    const Snapshot *view = frontier_view(s, 1);
    Snapshot *fresh = calloc(1, sizeof *fresh);
    assert(fresh);
    memcpy(fresh->cells, east->cells, CELLS);
    rigid_draw(east, fresh->cells, &fresh->overlay);
    for (int t = 0; t < TILES; ++t) {
        // The published view borrows the active edge from the other grid.
        if (sim_marked(&east->excluded, t) && sim_marked(&view->active_tiles, t))
            continue;
        assert(!memcmp(view->cells[t], fresh->cells[t], TILE * TILE));
        const RigidOverlay *a = &view->overlay, *b = &fresh->overlay;
        assert(!memcmp(art_read(&a->texel, t), art_read(&b->texel, t), sizeof(ArtTile)));
        for (int i = t * TILE; i < (t + 1) * TILE; ++i) {
            assert(a->foreground[i] == b->foreground[i] && a->background[i] == b->background[i]);
            assert(a->pickable[i] == b->pickable[i] && a->airborne[i] == b->airborne[i]);
        }
    }
    free(fresh);
    w->players[0].x += 6 * TILE * SUBCELL;
    step(s, 0, idle);
    assert(!rigid_at(w, 1040 - w->origin.x, y - w->origin.y));
    session_close(s);
}

static void split_map(Session *s, TestStream *link) {
    assert(demo_room(s, ROOM_SEED, false, SLOW_CHUNKS, false));
    assert(frontier_open(s));
    World *host = &s->world;
    // Three players fit on the host's map but occupy two solver grids.
    int rows[] = {6, 0, 11};
    for (int i = 0; i < 3; ++i)
        host->players[i] = hover(317, rows[i] * TILE + 8);
    for (int tick = 0; tick <= SLOW_MAX; ++tick) {
        for (int i = 0; i < 3; ++i)
            assert(session_input(s, i, (Input){.radius = 1}));
        assert(session_seal(s));
        if (tick && tick != SLOW_MAX)
            continue;
        const Snapshot *v = session_view(s, UINT64_MAX);
        assert(v->neighbor_count == 1);
        Camera chart = {-20 * TILE - v->origin.x, -3 * TILE - v->origin.y};
        MapPlayers map = session_map_players(v, chart);
        assert(map.slots == 7);
        for (int i = 0; i < 3; ++i) {
            World *w = frontier_world(s, i);
            assert(!w->hash_state && !w->digest);
            assert(map.centers[i].x == x_at(w, i) + PLAYER_W / 2 + 20 * TILE);
            assert(map.centers[i].y == y_at(w, i) + PLAYER_H / 2 + 3 * TILE);
            const Snapshot *owner = frontier_view(s, i);
            assert(session_spawned(owner) == 7);
            assert(frontier_camera(s, v, (CameraRequest){.mode = i + 1}) == owner);
            int t = sim_tile(x_at(w, i) - owner->origin.x, y_at(w, i) - owner->origin.y);
            // Only the starting tank is installed while both other players wait.
            assert(sim_marked(&owner->loaded_tiles, t) == (i == 0 || tick == SLOW_MAX));
            assert(sim_marked(&owner->active_tiles, t));
        }
    }
    // The bottom of player 2's view extends a few cells past the partition.
    // That edge must show the owning grid and accept a stamp on both sides.
    memset(link, 0, sizeof *link);
    int x = 320, y = 3 * TILE;
    const Snapshot *v = frontier_view(s, 1);
    int u = x - v->origin.x, b = y - v->origin.y;
    assert(v->cells[sim_tile(u, b)][sim_index(u, b)] == AIR);
    assert(session_input(s, 0, (Input){.radius = 1}));
    assert(session_input(s, 2, (Input){.radius = 1}));
    step(s, 1, (Input){x, y, BUILD_ROCK, 2, 1, 0});
    v = frontier_view(s, 1);
    const StreamView *peer = stream_update(link, v, 1, 1);
    for (int j = -1; j <= 1; ++j) {
        World *owner = j < 0 ? frontier_world(s, 1) : host;
        assert(sim_at(owner, x - owner->origin.x, y + j - owner->origin.y) == ROCK);
        int idx = stream_index(u / TILE, (b + j) / TILE);
        assert(peer->tiles[idx].cells[sim_index(u, b + j)] == ROCK);
    }
    // Moving the cut during a drag must not break the paint stroke on the
    // grid across the cut, even though it has no avatar for this slot.
    y = 4 * TILE;
    step(s, 1, (Input){x, y, BUILD_ROCK, 8, 2, 0});
    step(s, 1, (Input){x, y - 6, PAINT, 1, 3, 0});
    host->players[0].y += TILE * SUBCELL;
    step(s, 1, (Input){x, y + 6, PAINT_END, 1, 4, 0});
    for (int j = -6; j <= 6; ++j) {
        World *owner = j < 0 ? frontier_world(s, 1) : host;
        int a = x - owner->origin.x, b = y + j - owner->origin.y;
        assert(art_read(&owner->wall, sim_tile(a, b))[sim_index(a, b)] == BRUSH_INK);
    }
    session_close(s);
}

// A single drag in a tall window can start more than VIEW_H above the
// neighboring grid and still paint both sides of the cut at y = TILE.
static void portrait_stroke(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *lower = &s->world;
    lower->players[0] = hover(900, 5 * TILE + 8);
    lower->players[1] = hover(900, -3 * TILE + 8);
    for (int i = 0; i <= LOAD_TICKS; ++i) {
        assert(session_input(s, 0, (Input){.radius = 1}));
        step(s, 1, (Input){.radius = 1});
    }
    assert(!lower->origin.y && frontier_world(s, 1) != lower);
    step(s, 1, (Input){900, TILE, BUILD_ROCK, 6, 1, 0});
    step(s, 1, (Input){900, -480, PAINT, 1, 2, 0});
    step(s, 1, (Input){900, 110, PAINT_END, 1, 3, 0});
    for (int y = TILE - 4; y <= TILE + 4; ++y) {
        const World *owner = y < TILE ? frontier_world(s, 1) : lower;
        int a = 900 - owner->origin.x, b = y - owner->origin.y;
        assert(art_read(&owner->wall, sim_tile(a, b))[sim_index(a, b)] == BRUSH_INK);
    }
    session_close(s);
}

static void guarded_views(Session *s, TestStream *link) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *host = &s->world;
    host->players[0] = hover(317, 4 * TILE + 8);
    Input idle = {.radius = 1};
    step(s, 0, idle);
    Camera camera = session_follow(&host->players[0]);
    assert(camera.top >= GUARD * TILE && camera.top + VIEW_H + GUARD * TILE <= ROOM_H);
    size_t size = 1;
    assert(!session_checkpoint(s, &size) && !size);
    assert(!checkpoint_encode(host, SIZE_MAX, &size) && !size);
    session_close(s);

    // A view reaches past a horizontal cut. No player on the other side
    // is close enough to load these chunks on their own.
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    host->players[0] = hover(317, 6 * TILE + 8);
    host->players[1] = hover(1250, 8);
    host->players[2] = hover(317, 11 * TILE + 8);
    for (int tick = 0; tick <= LOAD_TICKS; ++tick) {
        assert(session_input(s, 0, idle) && session_input(s, 2, idle));
        step(s, 1, idle);
    }
    assert(frontier_world(s, 1) != host);
    int x = 1250 - host->origin.x, y = 3 * TILE - host->origin.y;
    CameraRequest fixed = {CAMERA_FREE, {1250, 3 * TILE}};
    assert(frontier_camera(s, frontier_view(s, 1), fixed) == frontier_view(s, 0));
    assert(!host->activity.wait[sim_tile(x, y)]);
    assert(host->activity.remaining[sim_tile(x, y)] == GRACE + 1);
    const Snapshot *v = frontier_view(s, 1);
    x = 1250 - v->origin.x;
    y = 3 * TILE - v->origin.y;
    assert(v->cells[sim_tile(x, y)][sim_index(x, y)] == AIR);

    // A visible box across the cut must respond to the same grab, hotkey
    // and release sequence as a box in the player's own grid.
    int target = 3 * TILE + 7;
    step(s, 1, (Input){1250, target, SPAWN_BOX(8), 8, 1, 0});
    v = frontier_view(s, 1);
    assert(rigid_marked(v->overlay.pickable, x, y + 7));
    step(s, 1, (Input){1250, target, GRAB, 1, 2, 0});
    assert(s->controls[1].latest.op == DRAG);
    memset(link, 0, sizeof *link);
    v = frontier_view(s, 1);
    const StreamView *peer = stream_update(link, v, 1, 2);
    assert(peer->state.grips[1].id && peer->state.grips[1].x == x);
    step(s, 1, (Input){.op = JUMP, .action = 3, .radius = 1});
    assert(s->controls[1].latest.op == DRAG && s->controls[1].latest.x == 1250);
    // Move the cut past the held box, then back. The grip follows the mask.
    for (int dir = 1; dir >= -1; dir -= 2) {
        host->players[0].y += dir * TILE * SUBCELL;
        step(s, 1, (Input){1250, target, DRAG, 1, 0, 0});
        v = frontier_view(s, 1);
        assert(stream_update(link, v, 1, 3)->state.grips[1].id);
    }
    step(s, 1, (Input){1270, target, TOSS, 1, 4, 0});
    assert(!frontier_view(s, 1)->grips[1].id);
    session_close(s);
}

// Changing the crop must not move the viewer's controls to the target's grid.
static void camera_travel(Session *s, TestStream *link) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, false));
    assert(frontier_open(s));
    s->world.players[0] = hover(300, 500);
    s->world.players[1] = hover(8500, 500);
    Input idle = {.radius = 1};
    assert(session_input(s, 1, idle));
    step(s, 0, idle);

    memset(link, 0, sizeof *link);
    link->base.camera = (CameraRequest){.mode = 2};
    const Snapshot *host = frontier_view(s, 0);
    const Snapshot *target = frontier_camera(s, host, link->base.camera);
    assert(target != host && target == frontier_view(s, 1));
    const StreamView *peer = stream_update(link, target, 0, 0);
    assert(peer->state.camera.mode == 2 && peer->state.spawned == 3);
    assert(!peer->state.players[0].spawned && peer->state.players[1].spawned);
    PlayerLocation viewer = stream_viewer(&peer->state, 0);
    assert(viewer.player.spawned && viewer.player.flying);
    assert(viewer.origin.x + viewer.player.x / SUBCELL == 300);

    session_depart(s, 1);
    step(s, 0, idle);
    host = frontier_view(s, 0);
    assert(frontier_camera(s, host, link->base.camera) == host);
    peer = stream_update(link, host, 0, 0);
    assert(!peer->state.camera.mode && peer->state.spawned == 1);
    assert(!peer->state.remote.player.spawned && peer->state.players[0].spawned);

    // A new occupant of the same slot resumes the original request.
    assert(session_input(s, 1, idle));
    step(s, 0, idle);
    target = frontier_camera(s, frontier_view(s, 0), link->base.camera);
    peer = stream_update(link, target, 0, 0);
    assert(peer->state.camera.mode == 2 && peer->state.spawned == 3);
    session_close(s);
}

static void independent_travel(Session *s) {
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(frontier_open(s));
    World *host = &s->world;
    host->players[0] = hover(300, 500);
    host->players[1] = hover(3000, 500);
    Input idle = {.radius = 1};
    assert(session_input(s, 1, idle));
    step(s, 0, idle);
    for (int i = 0; i < 6; ++i) {
        World *remote = frontier_world(s, 1);
        assert(remote != host);
        remote->players[1].x += 1200 * SUBCELL;
        host->redraw = (TileSet){0};
        assert(session_input(s, 1, idle));
        step(s, 0, idle);
        // Once the grids no longer overlap, only the moving one is rebuilt.
        if (i >= 3)
            assert(sim_count(&host->redraw) < TILES);
    }
    session_close(s);
}

static void player_grip_travel(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    int x = (VIEW_W / (2 * TILE) + GUARD + 2) * TILE + 8, y = SURFACE_Y - 128;
    w->players[0] = hover(x, y);
    w->players[1] = hover(x + 24, y);
    Input idle = {.radius = 1};
    for (int i = 0; i <= LOAD_TICKS; ++i) {
        assert(session_input(s, 1, idle));
        step(s, 0, idle);
    }
    assert(w->origin.x == 0);
    Input grab = {x + 24 + PLAYER_W / 2, y + PLAYER_H / 2, GRAB, 1, 1, 0};
    step(s, 0, grab);
    assert(rigid_grip(w, 0).player == 2);

    w->players[0].x -= (TILE / 2) * SUBCELL;
    w->players[1].x -= (TILE / 2) * SUBCELL;
    Input drag = grab;
    drag.op = DRAG;
    drag.action = 0;
    step(s, 0, drag);
    assert(w->origin.x < 0 && rigid_grip(w, 0).player == 2);
    Input resumed = idle;
    assert(frontier_resume_drag(s, 0, &resumed) && resumed.x == drag.x && resumed.y == drag.y);

    w->players[1].x += 40 * TILE * SUBCELL;
    assert(session_input(s, 1, idle));
    step(s, 0, drag);
    World *other = frontier_world(s, 1);
    assert(w != other && !rigid_holding(rigid_grip(w, 0)));
    other->players[1].x = (x + 24 - other->origin.x) * SUBCELL;
    step(s, 0, drag);
    assert(frontier_world(s, 1) == w && !rigid_holding(rigid_grip(w, 0)));
    session_close(s);
}

static void diagonal_split(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *host = &s->world;
    host->players[0] = hover(317, 6 * TILE + 8);
    host->players[1] = hover(2100, 8);
    host->players[2] = hover(317, 11 * TILE + 8);
    Input idle = {.radius = 1};
    for (int tick = 0; tick <= LOAD_TICKS; ++tick) {
        assert(session_input(s, 0, idle) && session_input(s, 2, idle));
        step(s, 1, idle);
    }
    // The lower grid ends partway across the upper player's viewport.
    // Both sides of that corner must be installed and editable.
    World *upper = frontier_world(s, 1);
    int edge = host->origin.x + ROOM_W, y = 3 * TILE + 6;
    assert(upper != host && edge > upper->origin.x && edge < upper->origin.x + ROOM_W);
    step(s, 1, (Input){edge, y, BUILD_ROCK, 2, 1, 0});
    const Snapshot *v = frontier_view(s, 1);
    for (int x = edge - 1; x <= edge + 1; ++x) {
        int u = x - v->origin.x, b = y - v->origin.y;
        assert(session_texel(v, u, b) != LOADING_INK);
        assert(v->cells[sim_tile(u, b)][sim_index(u, b)] == ROCK);
        int t = sim_tile(u, b);
        assert(sim_marked(&upper->excluded, t) == (x < edge));
    }
    session_close(s);
}

static void limits(Session *s, TestStream *link, bool east) {
    memset(link, 0, sizeof *link);
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    // Start cold in the far corner of the sky, a few steps from both limits.
    World *w = &s->world;
    start_cold(w);
    w->origin = (Origin){east ? INT32_MAX - (ROOM_W - 1) : INT32_MIN, INT32_MIN};
    w->players[0] = hover(east ? ROOM_W - 10 : 3, 5);
    Input in = {east ? INT32_MAX : INT32_MIN,
                INT32_MIN,
                IDLE,
                2,
                0,
                MOVE_UP | (east ? WALK_RIGHT : WALK_LEFT)};
    for (int i = 0; i < 12; ++i)
        step(s, 0, in);
    assert(w->players[0].y == 0);
    assert(w->players[0].x == (east ? ROOM_W - PLAYER_W : 0) * SUBCELL);
    in.y += TILE;
    in.op = BUILD_ROCK;
    in.action = 1;
    step(s, 0, in);
    assert(sim_at(w, east ? ROOM_W - 1 : 0, TILE) == ROCK);
    const StreamState *peer = &stream_check(link, s, 0)->state;
    assert(peer->origin.x == w->origin.x && peer->origin.y == w->origin.y);
    session_close(s);
}

static void travel(Session *s, TestStream *link) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    w->players[0] = hover(3, 500);
    w->players[1] = hover(3157, ROOM_H - 24);
    Input west = {.radius = 1, .controls = WALK_LEFT};
    Input down = {.radius = 1, .controls = MOVE_DOWN};
    for (int i = 0; i < 520; ++i) {
        assert(session_input(s, 1, down));
        step(s, 0, west);
        World *shaft = frontier_world(s, 1);
        assert(shaft != w);
        if (i % 32 == 0) {
            const Snapshot *v = frontier_view(s, 1);
            const StreamView *peer = stream_update(link, v, 1, 0);
            assert(peer->state.origin.y == shaft->origin.y);
        }
    }
    assert(x_at(w, 0) < -740);
    assert(y_at(frontier_world(s, 1), 1) > ROOM_H + 700);
    assert(rigid_stats(w).bodies);
    for (int i = 0; i < 2; ++i)
        step(s, 0, (Input){.radius = 1});
    int x = x_at(w, 0);
    step(s, 0, (Input){x, 460, BUILD_ROCK, 4, 1, 0});
    assert(sim_at(w, x - w->origin.x, 460 - w->origin.y) == ROCK);
    step(s, 0, (Input){x, 460, PAINT, 2, 2, 0});
    assert(session_texel(frontier_view(s, 0), x - w->origin.x, 460 - w->origin.y) == BRUSH_INK);

    // Also store an image reference on a uniform tile. Its sleeping record
    // has a wall plane but no material plane.
    enum { DEPTH = 640, IMAGE = 50001 };
    int col = x - w->origin.x, row = DEPTH - w->origin.y;
    int t = sim_tile(col, row);
    assert(!w->activity.wait[t]);
    for (int dy = 0; dy < TILE; ++dy)
        for (int dx = 0; dx < TILE; ++dx)
            sim_write(w, col - col % TILE + dx, row + dy, ROCK);
    assert(!memcmp(w->cells[t], w->cells[t] + 1, TILE * TILE - 1));
    Texel ref = texture_ref(IMAGE, UINT16_MAX);
    art_edit(&w->wall, t)[sim_index(col, row)] = ref;
    sim_mark(&w->redraw, t);

    // The neighboring tile holds an aged gas sealed in rock. Preserve its
    // timer through eviction without waking it for the whole trip.
    for (int dy = 1; dy <= 3; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            sim_write(w, col + TILE + dx, row + dy, ROCK);
    sim_put(w, col + TILE, row + 2, (CellUnit){SMOKE, 6});
    // Force several grid shifts without a long real-time walk. Restore the
    // painted chunk after it leaves the entire local physics grid.
    for (int dir = -1; dir <= 1; dir += 2) {
        for (int i = 0; i < 3; ++i) {
            w->players[0].x += dir * 1200 * SUBCELL;
            for (int j = 0; j <= LOAD_TICKS; ++j)
                step(s, 0, (Input){.radius = 1});
        }
        if (dir < 0)
            assert(w->origin.x + ROOM_W < x);
    }
    assert(x_at(w, 0) == x);
    assert(sim_at(w, x - w->origin.x, 460 - w->origin.y) == ROCK);
    CellUnit trapped = sim_unit(w, x - w->origin.x + TILE, DEPTH - w->origin.y + 2);
    assert(trapped.material == SMOKE && trapped.age >= 6);
    // A fresh stream after eviction receives the restored edit at the same
    // signed position, including the correct tile and cell offsets.
    memset(link, 0, sizeof *link);
    const StreamView *late = stream_check(link, s, 0);
    int u = x - late->state.origin.x, v = 460 - late->state.origin.y;
    const StreamTile *tile = &late->tiles[stream_index(u / TILE, v / TILE)];
    assert(tile->cells[sim_index(u, v)] == ROCK &&
           stream_texel(tile, sim_index(u, v)) == BRUSH_INK);
    v = DEPTH - late->state.origin.y;
    assert(stream_contains(late->state.live, u / TILE, v / TILE));
    tile = &late->tiles[stream_index(u / TILE, v / TILE)];
    assert(tile->cells[sim_index(u, v)] == ROCK && stream_texel(tile, sim_index(u, v)) == ref);
    assert(texture_marked(&link->base.live.textures, IMAGE));
    session_close(s);
}

static void sea(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    w->players[0] = hover(ROOM_W - 20, 650);
    Input east = {.radius = 1, .controls = WALK_RIGHT};
    for (int i = 0; i < 120; ++i)
        step(s, 0, east);
    int x = x_at(w, 0);
    assert(x > ROOM_W + TILE);
    assert(sim_at(w, x - w->origin.x, 712 - w->origin.y) == WATER);
    assert(sim_at(w, x - w->origin.x, 774 - w->origin.y) == GRAIN);
    assert(sim_at(w, x - w->origin.x, 784 - w->origin.y) == ROCK);
    // A late player appears at the tank, even when the first player is
    // several thousand cells east. The two windows merge on the return trip.
    step(s, 1, (Input){.radius = 1});
    assert(frontier_world(s, 1) != w);
    assert(x_at(frontier_world(s, 1), 1) == 331);
    w->players[0] = hover(1800 - w->origin.x, 400 - w->origin.y);
    step(s, 0, (Input){.radius = 1});
    assert(frontier_world(s, 1) == w && x_at(w, 1) == 331 && x_at(w, 0) == 1800);
    session_close(s);
}

// A requested bridge pier stays closed until the scheduled tick.
static void delivery(Session *s) {
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(frontier_open(s));
    World *w = &s->world;
    int x = 840, y = SURFACE_Y + 211;
    int t = sim_tile(x, y);
    TileSet forecast = {0};
    sim_mark(&forecast, t);
    map_request(w, &(TileSet){0}, forecast);
    for (int i = 1; i < LOAD_TICKS; ++i) {
        Frame frame = {.tick = i};
        assert(frontier_step(s, &frame));
        assert(w->tick == frame.tick && w->activity.wait[t] && w->activity.wait[t] != COLD);
        assert(!w->cells[t][sim_index(x, y)] && sim_at(w, x, y) == BARRIER);
    }
    assert(frontier_step(s, &(Frame){.tick = LOAD_TICKS}));
    assert(!w->activity.wait[t] && w->cells[t][sim_index(x, y)] == ROCK);
    session_close(s);
}

// The demo checks the entire body before placing the suit. A blocked
// bottom corner moves it up exactly one cell.
static void obstructed_start(Session *s) {
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(frontier_open(s));
    game_play_attach(&demo, s);
    Origin start = demo_position(0);
    sim_write(&s->world, start.x + PLAYER_W - 1, start.y + PLAYER_H - 1, ROCK);
    assert(session_input(s, 0, (Input){.op = TOGGLE_FLIGHT, .radius = 1, .action = 1}));
    assert(session_seal(s));
    assert(x_at(&s->world, 0) == start.x && y_at(&s->world, 0) == start.y - 1);
    session_close(s);
}

typedef struct {
    pthread_t owner;
    int calls;
    bool fail;
} BlastLog;

static bool blast_hit(void *context, World *w, const DamageEvent *event, bool *carve) {
    BlastLog *log = context;
    assert(pthread_equal(log->owner, pthread_self()));
    assert(log->calls < 2 && event->kind == DAMAGE_BLAST);
    assert(event->source_instance == (unsigned)log->calls + 1);
    assert(w->events->count == event->source_instance);
    ++log->calls;
    *carve = false;
    return !log->fail;
}

// Both grids detonate on the same tick. Each event must precede its own
// damage callback and follow every callback from the preceding grid.
static void split_blast(Session *s, bool fail) {
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    assert(frontier_open(s));
    s->workers = workers_open(2);
    assert(s->workers);
    s->world.players[0] = hover(300, 150);
    s->world.players[1] = hover(3000, 150);
    Input idle = {.radius = 1};
    for (int i = 0; i <= LOAD_TICKS; ++i) {
        assert(session_input(s, 1, idle));
        step(s, 0, idle);
    }
    assert(frontier_world(s, 1) != &s->world);
    BlastLog log = {.owner = pthread_self(), .fail = fail};
    ScriptState *state = calloc(1, sizeof *state);
    assert(state);
    s->script_state = state;
    state->damage = (DamageSink){.props = 1u << DAMAGE_BLAST, .context = &log, .emit = blast_hit};
    PropDef bomb = {.width = 5, .height = 5, .radius = 8, .reach = 12, .fuse = 1};
    PropDef target = {.width = 1, .height = 1};
    for (int i = 0; i < 2; ++i) {
        World *w = frontier_world(s, i);
        int x = w->players[i].x / SUBCELL + 40, y = w->players[i].y / SUBCELL;
        assert(rigid_spawn_prop(w, &bomb, x, y, i + 1));
        assert(rigid_spawn_prop(w, &target, x + 5, y, 0));
    }
    assert(session_input(s, 1, idle));
    assert(session_input(s, 0, idle));
    uint64_t verified = s->verified;
    assert(session_seal(s) == !fail);
    assert(s->verified == verified + !fail);
    // A failed first handler must also stop delivery from later grids.
    int expected = fail ? 1 : 2;
    assert(log.calls == expected && state->events.count == (size_t)expected);
    for (int i = 0; i < expected; ++i)
        assert(state->events.items[i].exploded &&
               state->events.items[i].instance == (unsigned)i + 1);
    session_close(s);
    s->script_state = NULL;
    free(state);
}

static void replay(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    assert(frontier_open(s));
    FILE *file = tmpfile();
    assert(file && session_header(s, file, true));
    game_play_attach(&demo, s);
    for (int i = 0; i < 420; ++i) {
        Input fly = {.radius = 1, .controls = MOVE_UP | WALK_LEFT};
        if (!i) {
            fly.op = TOGGLE_FLIGHT;
            fly.action = 1;
        }
        if (i == 390)
            fly = (Input){-240, -120, BUILD_ROCK, 2, 2, MOVE_UP | WALK_LEFT};
        assert(session_input(s, 1, (Input){.radius = 1}));
        assert(session_input(s, 0, fly) && session_record(s, file));
    }
    World *w = &s->world;
    assert(frontier_world(s, 1) != w);
    assert(x_at(w, 0) < 0 && y_at(w, 0) < 0);
    assert(sim_at(w, -240 - w->origin.x, -120 - w->origin.y) == ROCK);
    assert(session_input(s, 1, (Input){.radius = 1}));
    Input home = {-240, -120, CUSTOM, 1, 3, HIDE_CURSOR};
    assert(session_input(s, 0, home) && session_record(s, file));
    assert(frontier_world(s, 1) == w);
    Origin spawn = demo_position(0);
    assert(x_at(w, 0) == spawn.x);
    assert(y_at(w, 0) == spawn.y);
    assert(w->players[0].flying && !w->players[0].vy);
    assert(x_at(w, 1) == demo_position(1).x);
    // A retried key press carries new movement without teleporting again.
    home.controls |= MOVE_UP;
    for (int i = 0; i < LOAD_TICKS + 2; ++i) {
        assert(session_input(s, 0, home) && session_record(s, file));
    }
    assert(y_at(w, 0) < spawn.y);
    assert(session_finish(file));
    uint64_t digest = w->digest;
    session_close(s);
    assert(demo_room(s, ROOM_SEED, true, ON_DEMAND, true));
    rewind(file);
    assert(session_header(s, file, false));
    // Replay the serial recording across a split and reunion with workers.
    s->workers = workers_open(3);
    assert(s->workers);
    game_play_attach(&demo, s);
    bool done = false;
    while (!done)
        assert(session_load(s, file, &done));
    assert(w->digest == digest);
    fclose(file);
    session_close(s);
}

int main(void) {
    Session *s = malloc(sizeof *s);
    TestStream *link = calloc(1, sizeof *link);
    assert(s && link);
    terrain();
    mine(ROOM_SEED);
    mine(0);
    castle_batch();
    moving_bridge(s);
    castle_edge(s);
    split_castle(s);
    reactions(&s->world);
    catch_basin_boat(s);
    split_boat(s);
    split_map(s, link);
    portrait_stroke(s);
    camera_travel(s, link);
    guarded_views(s, link);
    diagonal_split(s);
    memset(link, 0, sizeof *link);
    independent_travel(s);
    player_grip_travel(s);
    travel(s, link);
    limits(s, link, false);
    limits(s, link, true);
    sea(s);
    delivery(s);
    obstructed_start(s);
    split_blast(s, false);
    split_blast(s, true);
    replay(s);
    free(link);
    free(s);
    return 0;
}
