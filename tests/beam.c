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
    assert(a->tick == b->tick && a->digest == b->digest);
    RigidStats left = rigid_stats(a), right = rigid_stats(b);
    assert(left.masks == right.masks && left.coverage == right.coverage);
    assert(left.particles == right.particles && left.bodies == right.bodies);
    for (int i = 0; i < left.bodies; ++i) {
        PieceInfo p, q;
        assert(rigid_piece(a, i, &p) && rigid_piece(b, i, &q));
        assert(p.id == q.id && p.revision == q.revision && p.pixels == q.pixels);
    }
    const Snapshot *v = session_view(host, a->tick), *u = session_view(other, b->tick);
    assert(v->frame.tick == u->frame.tick && !memcmp(v->cells, u->cells, CELLS));
    for (int i = 0; i < 2; ++i) {
        assert(v->players[i].damage == u->players[i].damage);
        assert(v->players[i].burning == u->players[i].burning);
    }
}

int main(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    FILE *file = tmpfile();
    assert(host && peer && file);
    session_init(host, ROOM_SEED);
    session_init(peer, ROOM_SEED);
    assert(session_beam(host) && session_beam(peer));
    for (int y = 71; y < 112; ++y)
        for (int x = 465; x < 600; ++x)
            assert(sim_at(&host->world, x, y) == WATER);
    assert(session_header(host, file, true));
    World *w = &host->world;
    uint64_t digests[TICKS + 1];
    Session *reference = malloc(sizeof *reference);
    assert(reference);
    session_init(reference, ROOM_SEED);
    assert(session_beam(reference));
    int units = mass(w), first = 0, gate = 0;
    unsigned ejected = 0, landed = 0, builds = 0;
    double build = 0, step = 0;
    for (int t = 1; t <= TICKS; ++t) {
        assert(session_beam_demo(host));
        const Record *r = session_seal(host);
        assert(r && session_save(host, file));
        assert(session_receive(peer, r->bytes, r->bytes[0] + 9) && session_advance(peer));
        compare(host, peer);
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
        if (!gate && sim_at(w, 276, 132) == WATER)
            gate = t;
        if (t < 80)
            assert(a.bodies == 1);
        if (t == 75)
            assert(a.burning == 49 && m.converted >= 49);
        if (t == 80) {
            PieceInfo p, q;
            assert(a.bodies == 2 && a.burning == 49 && rigid_piece(w, 0, &p) &&
                   rigid_piece(w, 1, &q));
            assert(p.id == 1 && p.pixels == 410 && q.id == 2 && q.pixels == 320);
            const Snapshot *v = session_view(host, UINT64_MAX);
            assert(v->cells[sim_tile(507, 33)][sim_index(507, 33)] >= FIRE);
            assert(v->cells[sim_tile(536, 31)][sim_index(536, 31)] == AIR);
        }
        if (t == 81)
            assert(a.burning == 72); // First spread in the cut mask.
        if (t == 92) {
            PieceInfo p, q;
            assert(a.bodies == 2 && rigid_piece(w, 0, &p) && rigid_piece(w, 1, &q));
            assert(p.sine > 0.3f && q.sine < -0.4f && p.pixels == 407 && q.pixels == 317);
        }
        if (t == 110)
            assert(a.airborne > 0 && a.burning > 0);
        if (t <= 160)
            for (int x = 465; x < 600; ++x)
                assert(sim_at(w, x, 121) != WATER); // no spill through the tank floor
        if (t < 210)
            assert(!w->players[0].damage && !w->players[1].damage);
        if (t == 210)
            assert(w->players[0].damage == 1 && w->players[1].damage == 1);
        // A pocket at (485,72) closes under the rotating mask. On retry
        // the drop can reach the surface through that same piece.
        if (t == 326)
            assert(a.airborne == 1 && m.ejected == 1);
        if (t == 327)
            assert(!a.airborne && m.landed == 1 && sim_at(w, 484, 69) == WATER);
    }
    assert(gate == 11 && first == 103 && ejected == 14 && ejected == landed);
    // The left side burns into three remnants. The right fragment stays
    // intact across the cut, with both sides back at the waterline.
    RigidStats end = rigid_stats(w);
    PieceInfo left, right;
    assert(end.bodies == 4 && !end.burning);
    assert(rigid_piece(w, 0, &left) && left.id == 1 && left.pixels == 42);
    assert(rigid_piece(w, 1, &right) && right.id == 2 && right.pixels == 317);
    assert(rigid_at(w, 510, 71) == WOOD && rigid_at(w, 570, 71) == WOOD);
    assert(session_finish(file));
    rewind(file);
    assert(session_header(peer, file, false));
    bool done;
    for (int t = 1; t <= TICKS; ++t) {
        assert(session_load(peer, file, &done) && !done);
        assert(peer->world.digest == digests[t]);
    }
    assert(session_load(peer, file, &done) && done);
    compare(host, peer);
    printf("Beam: gate %d, fracture 80 (1:410 2:320), splash %d, %u landed, heat 210, "
           "%u builds %.3f ms, solver %.3f ms, tick %d %016" PRIx64 "\n",
           gate, first, landed, builds, build, step, TICKS, w->digest);
    fclose(file);
    rigid_close(&reference->world);
    free(reference);
    rigid_close(&peer->world);
    rigid_close(w);
    free(peer);
    free(host);
    return 0;
}
