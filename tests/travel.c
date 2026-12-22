#include "demo.h"
#include "stream_check.h"
#include "session.h"

#include <assert.h>
#include <stdlib.h>

static void step(Session *s, FILE *file, Input in) {
    assert(session_input(s, 0, in));
    assert(session_input(s, 1, (Input){.radius = 1, .controls = MOVE_DOWN}));
    assert(session_record(s, file));
    // Walking and jumping across the entire map must never outrun prefetch.
    for (int t = 0; t < TILES; ++t)
        assert(!s->world.activity.remaining[t] || !s->world.activity.wait[t]);
}

// Walk from the starting gate to the eastern dunes. Jump over the tank rims,
// between the tanks, up the porch and across the shaft.
static unsigned cross_world(Session *s, FILE *file) {
    const int jumps[] = {343, 381, 430, 557, 603, 1784, 1823, 3138};
    unsigned next = 0;
    const Player *p = &s->world.players[0];
    int last = 306 - VIEW_W / 2;
    assert(!session_camera(session_view(s, 0), 0).left);
    for (int i = 0; i < 2150; ++i) {
        Input in = {.radius = 1, .controls = i < 40 ? 0 : WALK_RIGHT};
        if (next < sizeof jumps / sizeof jumps[0] && p->x / SUBCELL >= jumps[next] &&
            (p->swimming || p->grounded)) {
            in.op = JUMP;
            in.action = ++next;
        }
        step(s, file, in);
        const Snapshot *v = session_view(s, UINT64_MAX);
        int left = session_camera(v, 0).left;
        assert(abs(left - last) <= 3);
        assert(session_camera(v, 1).left == 334 - VIEW_W / 2);
        assert(v->players[0].x / SUBCELL + PLAYER_W / 2 == left + VIEW_W / 2);
        assert(!p->flying);
        last = left;
    }
    assert(last + VIEW_W > ROOM_W && p->x == (ROOM_W - PLAYER_W) * SUBCELL);
    return next;
}

// Start from the far edge after opening the cistern. Jump up the quay,
// over the house, up the quarry and back over the lake to the starting tank.
static void return_home(Session *s, FILE *file, unsigned action, TestStream *link) {
    const int jumps[] = {3180, 2560, 1936, 1896, 1490, 1452, 1414, 1376, 1338, 1300, 992,
                         944,  896,  848,  800,  752,  704,  644,  500,  459,  419};
    unsigned next = 0;
    const Player *p = &s->world.players[0];
    int last = session_follow(p).left;
    for (int i = 0; i < 2100 && p->x / SUBCELL > 335; ++i) {
        Input in = {.radius = 1, .controls = WALK_LEFT};
        if (next < sizeof jumps / sizeof *jumps && p->x / SUBCELL <= jumps[next] &&
            (p->swimming || p->grounded)) {
            in.op = JUMP;
            in.action = ++action;
            ++next;
        }
        step(s, file, in);
        if (i % 2 == 0)
            stream_check(link, s, 0);
        int left = session_camera(session_view(s, UINT64_MAX), 0).left;
        assert(abs(left - last) <= 3);
        last = left;
    }
    assert(next == sizeof jumps / sizeof *jumps);
    assert(last == p->x / SUBCELL + PLAYER_W / 2 - VIEW_W / 2);
    assert(p->swimming && !p->flying);
    TileSet tiles = sim_active_tiles(&s->world);
    for (int y = 0; y < ROOM_H; y += TILE)
        assert(!sim_marked(&tiles, sim_tile(2880, y)));
}

int main(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    TestStream *link = calloc(1, sizeof *link);
    assert(link);
    FILE *file = tmpfile();
    assert(host && peer && file);
    assert(demo_room(host, ROOM_SEED, false, ON_DEMAND, true));
    assert(demo_room(peer, ROOM_SEED, false, ON_DEMAND, true));
    assert(session_header(host, file, true));
    DemoHits events;
    demo_track_damage(&host->world, &events);
    unsigned action = cross_world(host, file);

    // The painted tile and moving box both live beyond the first 128 tiles.
    step(host, file, (Input){3060, SURFACE_Y + 350, PAINT, 3, ++action, 0});
    step(host, file, (Input){3140, SURFACE_Y + 262, SPAWN_BOX(6), 6, ++action, 0});
    assert(sim_marked(&host->world.prop_tiles, sim_tile(3140, SURFACE_Y + 262)));
    const StreamView *v = stream_check(link, host, 0);
    const StreamTile *paint = &v->tiles[stream_index(3060 / TILE, (SURFACE_Y + 350) / TILE)];
    assert(stream_texel(paint, sim_index(3060, SURFACE_Y + 350)) == BRUSH_INK);
    const StreamTile *box = &v->tiles[stream_index(3140 / TILE, (SURFACE_Y + 262) / TILE)];
    assert(box->pickable[(SURFACE_Y + 262) % TILE] & (UINT64_C(1) << (3140 % TILE)));
    assert(!v->state.players[1].spawned);
    assert(session_follow(&v->state.players[0]).left >= ROOM_W - PLAYER_W - VIEW_W / 2);

    // Break the cistern plug and keep the western player at spawn.
    for (int i = 0; i < 40; ++i) {
        Input in = i ? (Input){.radius = 1} : (Input){2880, SURFACE_Y + 197, CUT, 10, ++action, 0};
        step(host, file, in);
        stream_check(link, host, 0);
    }
    const StreamTile *water = &v->tiles[stream_index(2880 / TILE, (SURFACE_Y + 217) / TILE)];
    assert(water->cells[sim_index(2880, SURFACE_Y + 217)] == WATER);
    return_home(host, file, action, link);
    assert(!events.players[0]);
    assert(!stream_contains(v->state.cached, 3060 / TILE, (SURFACE_Y + 350) / TILE));
    assert(session_finish(file));
    rewind(file);
    assert(demo_replay(peer, file));
    demo_damage(&peer->world);
    bool done = false;
    while (!done)
        assert(session_load(peer, file, &done));
    assert(host->world.digest == peer->world.digest);
    assert(session_texel(session_view(peer, UINT64_MAX), 3060, SURFACE_Y + 350) == BRUSH_INK);
    fclose(file);
    session_close(peer);
    session_close(host);
    free(link);
    free(peer);
    free(host);
    return 0;
}
