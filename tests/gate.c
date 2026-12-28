#include "demo.h"
#include "stream_check.h"
#include "session.h"
#include "player.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum { TICKS = 250 };

typedef struct {
    int exposed, released, water, embers;
    uint8_t players[PLAYERS][PLAYER_BYTES];
} Observation;

static uint8_t cell(const World *w, int x, int y) {
    return w->cells[sim_tile(x, SURFACE_Y + y)][sim_index(x, SURFACE_Y + y)];
}

static Observation observe(const Session *s) {
    const World *w = &s->world;
    const Snapshot *view = session_view(s, UINT64_MAX);
    Observation o = {.exposed = -1, .released = -1};
    // First open gate cell and first water below the original gate, left to right.
    for (int x = 260; x < 380; ++x) {
        if (o.exposed < 0 && cell(w, x, 123) == AIR)
            o.exposed = x;
        if (o.released < 0 && cell(w, x, 132) == WATER)
            o.released = x;
    }
    for (int y = 132; y < 313; ++y)
        for (int x = 250; x < 390; ++x) {
            o.water += cell(w, x, y) == WATER;
            o.embers += cell(w, x, y) == EMBER;
        }
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &view->players[i];
        assert(player_encode(o.players[i], PLAYER_BYTES, p));
        assert(p->spawned);
        if (w->tick <= 2)
            assert(p->grounded && !p->vy && p->y == (SURFACE_Y + 113) * SUBCELL);
        if (w->tick == 75)
            assert(p->grounded && p->y / SUBCELL == SURFACE_Y + 294);
        if (w->tick == TICKS)
            assert(p->grounded && !p->burning);
    }
    return o;
}

static void compare(const Observation *expected, const Session *s) {
    Observation got = observe(s);
    assert(expected->exposed == got.exposed && expected->released == got.released);
    assert(expected->water == got.water && expected->embers == got.embers);
    assert(!memcmp(expected->players, got.players, sizeof got.players));
}

int main(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    Observation *trace = calloc(TICKS + 1, sizeof *trace);
    TestStream *link = calloc(1, sizeof *link);
    assert(link);
    FILE *file = tmpfile();
    assert(host && peer && file && trace);
    assert(demo_room(host, ROOM_SEED, false, ON_DEMAND, true));
    assert(demo_room(peer, ROOM_SEED, false, ON_DEMAND, true));
    assert(session_header(host, file, true));
    DemoHits events;
    demo_track_damage(&host->world, &events);
    int release = 0, peak = 0;
    for (int t = 1; t <= TICKS; ++t) {
        for (int i = 0; i < PLAYERS; ++i) {
            // Hold down as the five players ride the detached gate into the hearth.
            Input in = {.radius = 4, .controls = MOVE_DOWN};
            if (t == 2 && i < 2)
                in = (Input){i ? 380 : 260, SURFACE_Y + 127, CUT, 4, 1, MOVE_DOWN};
            assert(session_input(host, i, in));
        }
        assert(session_record(host, file));
        stream_check(link, host, 1);
        trace[t] = observe(host);
        if (trace[t].released >= 0 && !release)
            release = t;
        if (trace[t].water > trace[peak].water)
            peak = t;
        if (t == 1)
            assert(cell(&host->world, 320, 123) == WOOD);
        if (t == 2) {
            assert(cell(&host->world, 320, 123) == AIR);
            assert(rigid_at(&host->world, 320, SURFACE_Y + 123) == WOOD);
        }
        if (t == 25) {
            PieceInfo panel;
            assert(rigid_piece(&host->world, 0, &panel) && panel.pixels == 799 &&
                   panel.y > SURFACE_Y + 150);
        }
    }
    for (int i = 0; i < PLAYERS; ++i)
        assert(events.players[i] > 0);
    assert(session_finish(file));
    printf("Gate: exposed (%d,%d) tick 2, water (%d,%d) tick %d, peak %d tick %d, "
           "%d embers left at tick %d\n",
           trace[2].exposed, SURFACE_Y + 123, trace[release].released, SURFACE_Y + 132, release,
           trace[peak].water, peak, trace[TICKS].embers, TICKS);
    assert(trace[1].exposed == -1 && trace[2].exposed == 260 && !trace[1].water);
    assert(release == 11 && trace[release].released == 275);
    assert(peak == 70 && trace[peak].water == 6462 && !trace[TICKS].embers);
    rewind(file);
    assert(demo_replay(peer, file));
    demo_damage(&peer->world);
    bool done;
    for (int t = 1; t <= TICKS; ++t) {
        assert(session_load(peer, file, &done) && !done);
        compare(&trace[t], peer);
    }
    assert(session_load(peer, file, &done) && done);
    fclose(file);
    session_close(peer);
    session_close(host);
    free(trace);
    free(link);
    free(peer);
    free(host);
    return 0;
}
