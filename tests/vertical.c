#include "demo.h"
#include "stream_check.h"
#include "session.h"

#include <assert.h>
#include <stdlib.h>

static void terrain(const World *w) {
    // The raised tanks keep their gates and the ground pools have no buried floor.
    assert(sim_at(w, 320, SURFACE_Y + 123) == WOOD);
    assert(sim_at(w, 320, SURFACE_Y + 132) == AIR);
    const int pools[] = {200, 410, 900, 1040, 1200, 2080, 2450};
    for (size_t i = 0; i < sizeof pools / sizeof *pools; ++i)
        for (int y = SURFACE_Y + 347; y < ROOM_H - 16; ++y)
            assert(sim_at(w, pools[i], y) == WATER);

    for (int x = 0; x < ROOM_W; ++x) {
        assert(sim_at(w, x, ROOM_H - 1) == (x >= 3148 && x < 3172 ? AIR : ROCK));
        uint8_t above = sim_at(w, x, SURFACE_Y + 368);
        uint8_t expected = x >= 3148 && x < 3172 ? AIR : above == WATER ? WATER : ROCK;
        for (int y = SURFACE_Y + 369; y < ROOM_H - 16; ++y)
            assert(sim_at(w, x, y) == expected);
    }
    for (int y = SURFACE_Y + 327; y < ROOM_H - 16; ++y)
        assert(sim_at(w, 3160, y) == AIR);

    // Both islands have room to land, and open sky beneath them.
    assert(sim_at(w, 450, 159) == AIR && sim_at(w, 450, 160) == ROCK);
    assert(sim_at(w, 2190, 93) == AIR && sim_at(w, 2190, 94) == ROCK);
    for (int x = 0; x < ROOM_W; ++x)
        assert(sim_at(w, x, SURFACE_Y - 1) == AIR);
}

int main(void) {
    Session *s = malloc(sizeof *s);
    assert(s);
    demo_world(&s->world, ROOM_SEED);
    terrain(&s->world);
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    TestStream *links = calloc(3, sizeof *links);
    assert(links);
    assert(session_camera(session_view(s, 0), 0).top == SURFACE_Y);

    // Fly from spawn while another player dives through the old floor and
    // a third descends the shaft. Replay follows the first participating slot.
    DemoHits events;
    demo_track_damage(&s->world, &events);
    Player *players = s->world.players;
    players[1] = (Player){.spawned = true, .x = 200 * SUBCELL, .y = (SURFACE_Y + 347) * SUBCELL};
    players[2] = (Player){
        .spawned = true, .flying = true, .x = 3157 * SUBCELL, .y = (SURFACE_Y + 318) * SUBCELL};
    for (int t = 1; t <= 340; ++t) {
        Input up = {.radius = 1, .controls = MOVE_UP};
        if (t == 1) {
            up.op = TOGGLE_FLIGHT;
            up.action = 1;
        }
        Input down = {.radius = 1, .controls = MOVE_DOWN};
        assert(session_input(s, 0, up) && session_input(s, 1, down) && session_input(s, 2, down));
        assert(session_seal(s));
        const Snapshot *v = session_view(s, UINT64_MAX);
        for (int i = 0; i < 3; ++i) {
            const StreamView *client = stream_check(&links[i], s, i);
            int top = session_follow(&client->state.players[i]).top;
            int y = v->players[i].y / SUBCELL;
            assert(top + VIEW_H / 2 == y + PLAYER_H / 2);
            assert(!events.players[i]);
        }
    }
    const Snapshot *v = session_view(s, UINT64_MAX);
    assert(!players[0].y && session_camera(v, -1).top == PLAYER_H / 2 - VIEW_H / 2);
    assert(players[2].grounded && players[2].y == (ROOM_H - PLAYER_H) * SUBCELL);
    assert(players[1].grounded && players[1].y == (ROOM_H - 16 - PLAYER_H) * SUBCELL);
    for (int i = 1; i < 3; ++i)
        assert(session_camera(v, i).top + VIEW_H > ROOM_H);
    session_close(s);
    free(links);
    free(s);
    return 0;
}
