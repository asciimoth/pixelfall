#include "demo.h"
#include "stream_check.h"
#include "rigid.h"
#include "session.h"

#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

enum { TICKS = 360 };

static int mass(const World *w) {
    int units = rigid_stats(w).airborne;
    PieceInfo b;
    for (int i = 0; rigid_piece(w, i, &b); ++i)
        units += b.pixels;
    for (int t = 0; t < TILES; ++t)
        for (int i = 0; i < TILE * TILE; ++i)
            units += w->cells[t][i] != AIR;
    return units;
}

static void compare(const Session *host, const Session *other) {
    const World *a = &host->world, *b = &other->world;
    assert(a->tick == b->tick);
    RigidStats left = rigid_stats(a), right = rigid_stats(b);
    assert(left.solver == right.solver);
    assert(left.masks == right.masks && left.coverage == right.coverage);
    assert(left.particles == right.particles && left.bodies == right.bodies);
    for (int i = 0; i < left.bodies; ++i) {
        PieceInfo p, q;
        assert(rigid_piece(a, i, &p) && rigid_piece(b, i, &q));
        assert(p.id == q.id && p.revision == q.revision && p.pixels == q.pixels);
    }
    const Snapshot *v = session_view(host, a->tick), *u = session_view(other, b->tick);
    assert(v->frame.tick == u->frame.tick && !memcmp(v->cells, u->cells, CELLS));
    for (int i = 0; i < 2; ++i)
        assert(v->players[i].burning == u->players[i].burning);
}

int main(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    TestStream *link = calloc(1, sizeof *link);
    assert(link);
    FILE *file = tmpfile();
    assert(host && peer && file);
    assert(demo_room(host, ROOM_SEED, false, ON_DEMAND, true));
    assert(demo_room(peer, ROOM_SEED, false, ON_DEMAND, false));
    assert(session_beam(host) && session_beam(peer));
    for (int y = SURFACE_Y + 71; y < SURFACE_Y + 112; ++y)
        for (int x = 465; x < 600; ++x)
            assert(sim_at(&host->world, x, y) == WATER);
    assert(session_header(host, file, true));
    World *w = &host->world;
    uint64_t digests[TICKS + 1];
    Session *reference = malloc(sizeof *reference);
    assert(reference);
    assert(demo_room(reference, ROOM_SEED, false, ON_DEMAND, true));
    assert(session_beam(reference));
    demo_place(&reference->world, 0);
    demo_place(&reference->world, 1);
    DemoHits events;
    demo_track_damage(w, &events);
    demo_damage(&peer->world);
    demo_damage(&reference->world);
    int units = mass(w), first = 0, gate = 0;
    unsigned ejected = 0, landed = 0, builds = 0;
    double build = 0, step = 0;
    for (int t = 1; t <= TICKS; ++t) {
        assert(session_beam_demo(host));
        assert(session_record(host, file));
        assert(session_beam_demo(peer) && session_seal(peer));
        assert(!peer->world.digest && !memcmp(w->cells, peer->world.cells, CELLS));
        stream_check(link, host, 1);
        // Compare tile skipping with all passes and hashes recomputed.
        const Frame *f = &session_view(host, UINT64_MAX)->frame;
        assert(sim_step(&reference->world, f, true));
        assert(reference->world.digest == w->digest);
        digests[t] = w->digest;
        RigidStats a = rigid_stats(w);
        Transfers m = w->transfers;
        units += (int)m.added - (int)m.removed;
        assert(mass(w) == units);
        builds += a.builds;
        build += a.build_ms;
        step += a.step_ms;
        ejected += m.ejected;
        landed += m.landed;
        assert(ejected - landed == (unsigned)a.airborne);
        if (!first && m.ejected)
            first = t;
        if (!gate && sim_at(w, 275, SURFACE_Y + 132) == WATER)
            gate = t;
        if (t < 80)
            assert(a.bodies == (t == 1 ? 1 : 2));
        if (t == 2) {
            PieceInfo panel;
            assert(rigid_piece(w, 1, &panel) && panel.id == 2 && panel.pixels == 799);
        }
        // The gate reaches the hearth before the beam ignites. Burning
        // counts include both structures.
        if (t == 75)
            assert(a.burning == 175 && m.converted >= 49);
        if (t == 80) {
            PieceInfo p, q;
            assert(a.bodies == 3 && a.burning == 211 && rigid_piece(w, 0, &p) &&
                   rigid_piece(w, 2, &q));
            assert(p.id == 1 && p.pixels == 410 && q.id == 3 && q.pixels == 320);
            const Snapshot *v = session_view(host, UINT64_MAX);
            assert(v->cells[sim_tile(507, SURFACE_Y + 33)][sim_index(507, SURFACE_Y + 33)] == FIRE);
            assert(v->cells[sim_tile(536, SURFACE_Y + 31)][sim_index(536, SURFACE_Y + 31)] == AIR);
        }
        if (t == 81)
            assert(a.burning == 221);
        if (t == 92) {
            PieceInfo p, q;
            assert(a.bodies == 3 && rigid_piece(w, 0, &p) && rigid_piece(w, 2, &q));
            assert(p.sine > 0.3f && q.sine < -0.4f && p.pixels == 407 && q.pixels == 317);
        }
        if (t == 110)
            assert(a.airborne > 0 && a.burning > 0);
        if (t <= 160)
            for (int x = 465; x < 600; ++x)
                assert(sim_at(w, x, SURFACE_Y + 121) != WATER); // no spill through the tank floor
        if (t <= 25) {
            assert(w->players[0].grounded && w->players[1].grounded);
            assert(!events.players[0] && !events.players[1]);
        }
        if (t == 60)
            assert(events.players[0] == 1 && events.players[1] == 1);
        if (t == 225)
            assert(!a.airborne && landed == 13);
    }
    assert(gate == 11 && first == 103);
    assert(ejected == 20 && ejected == landed);
    assert(!rigid_save(&peer->world));
    // Two remnants of the left side and the right fragment survive alongside the gate debris.
    RigidStats end = rigid_stats(w);
    PieceInfo left, right, chip;
    assert(end.bodies == 11 && end.burning == 50);
    assert(rigid_piece(w, 0, &left) && left.id == 1 && left.pixels == 84);
    assert(rigid_piece(w, 2, &right) && right.id == 3 && right.pixels == 317);
    assert(rigid_piece(w, 9, &chip) && chip.id == 56 && chip.pixels == 8);
    assert(rigid_at(w, 500, SURFACE_Y + 71) == AIR && rigid_at(w, 570, SURFACE_Y + 71) == WOOD);
    compare(host, peer);
    assert(session_finish(file));
    rewind(file);
    assert(demo_replay(peer, file));
    demo_damage(&peer->world);
    bool done;
    for (int t = 1; t <= TICKS; ++t) {
        assert(session_load(peer, file, &done) && !done);
        assert(peer->world.digest == digests[t]);
    }
    assert(session_load(peer, file, &done) && done);
    compare(host, peer);
    printf("Beam: gate %d, fracture 80 (1:410 3:320), splash %d, %u landed, "
           "%u builds %.3f ms, solver %.3f ms, tick %d %016" PRIx64 "\n",
           gate, first, landed, builds, build, step, TICKS, w->digest);
    fclose(file);
    session_close(reference);
    free(reference);
    session_close(peer);
    session_close(host);
    free(link);
    free(peer);
    free(host);
    return 0;
}
