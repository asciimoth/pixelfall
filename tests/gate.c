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
    return w->cells[sim_tile(x, y)][sim_index(x, y)];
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
        if (w->tick == 1)
            assert(p->spawned && p->grounded && !p->vy);
        if (w->tick == 2)
            assert(!p->grounded && p->vy == 4 && p->y == 113 * SUBCELL + 4);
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
    FILE *file = tmpfile();
    assert(host && peer && file && trace);
    session_init(host, ROOM_SEED);
    session_init(peer, ROOM_SEED);
    assert(session_header(host, file, true));
    int release = 0, peak = 0, out = 0, contact[PLAYERS] = {0};
    for (int t = 1; t <= TICKS; ++t) {
        for (int i = 0; i < PLAYERS; ++i) {
            // Dive so all five stand on the submerged plank as it drops.
            Input in = {.radius = 4, .controls = MOVE_DOWN};
            if (t == 2 && i < 2)
                in = (Input){i ? 380 : 260, 127, CUT, 4, 1, MOVE_DOWN};
            assert(session_input(host, i, in));
        }
        const Record *r = session_seal(host);
        assert(r && session_save(host, file));
        assert(session_receive(peer, r->bytes, r->bytes[0] + 9) && session_advance(peer));
        trace[t] = observe(host);
        compare(&trace[t], peer);
        if (trace[t].released >= 0 && !release)
            release = t;
        if (trace[t].water > trace[peak].water)
            peak = t;
        if (!trace[t].embers && !out)
            out = t;
        for (int i = 0; i < PLAYERS; ++i) {
            const Player *p = &host->world.players[i];
            if (p->burning && !contact[i]) {
                assert(p->damage == 1);
                contact[i] = t;
            }
        }
    }
    assert(session_finish(file));
    printf("Gate: exposed (%d,123) tick 2, water (%d,132) tick %d, peak %d tick %d, "
           "heat ticks %d %d %d %d %d, hearth out tick %d\n",
           trace[2].exposed, trace[release].released, release, trace[peak].water, peak, contact[0],
           contact[1], contact[2], contact[3], contact[4], out);
    assert(trace[1].exposed == -1 && trace[2].exposed == 260 && !trace[1].water);
    assert(release == 11 && trace[release].released == 276);
    assert(peak == 66 && trace[peak].water == 6462 && out == 237);
    const int expected[PLAYERS] = {210, 210, 210, 207, 217};
    for (int i = 0; i < PLAYERS; ++i)
        assert(contact[i] == expected[i] && !host->world.players[i].burning);
    rewind(file);
    assert(session_header(peer, file, false));
    bool done;
    for (int t = 1; t <= TICKS; ++t) {
        assert(session_load(peer, file, &done) && !done);
        compare(&trace[t], peer);
    }
    assert(session_load(peer, file, &done) && done);
    fclose(file);
    rigid_close(&peer->world);
    rigid_close(&host->world);
    free(trace);
    free(peer);
    free(host);
    return 0;
}
