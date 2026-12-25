#include "session.h"
#include "demo.h"
#include "player.h"
#include "texture.h"

#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

// Keep this trace independent of the viewer demos. Include simultaneous edits,
// an action retry, held samples, timeouts and a stamp outside the starting area.
static void sample(Session *s, int tick) {
    if (tick <= 2) {
        assert(session_input(s, 0, (Input){260, SURFACE_Y + 127, CUT, 4, 1, MOVE_DOWN}));
        assert(session_input(s, 1, (Input){320, 30, SPAWN_BEAM(8), 8, 1, 0}));
    }
    if (tick == 1) {
        assert(session_input(s, 2, (Input){420, SURFACE_Y + 220, POUR_OIL, 5, 1, 0}));
        assert(session_input(s, 3, (Input){420, SURFACE_Y + 220, IGNITE, 1, 1, 0}));
        assert(session_input(s, 4, (Input){0, 0, TOGGLE_FLIGHT, 1, 1, MOVE_UP}));
    }
    if (tick == 3)
        assert(session_input(s, 1, (Input){320, 30, CUT, 6, 2, WALK_LEFT}));
    if (tick == 4)
        assert(session_input(s, 0, (Input){500, SURFACE_Y + 50, SHOOT_FIRE_ARROW, 1, 2, 0}));
    if (tick >= 3 && tick <= 10) {
        assert(session_input(s, 2, (Input){250 + tick, 190, POUR_SAND, 3, 0, 0}));
        assert(session_input(s, 3, (Input){264 - tick, 190, POUR_BLOOD, 3, 0, 0}));
    }
    if (tick == 6)
        assert(session_input(s, 4, (Input){2800, 20, BUILD_ROCK, 3, 2, WALK_RIGHT}));
    if (tick == 9)
        assert(session_input(s, 4, (Input){2800, 20, BUILD_ROCK, 3, 3, WALK_RIGHT}));
    if (tick == 10)
        assert(session_input(s, 4, (Input){2800, 20, PAINT, 2, 4, 0}));
    if (tick == 12)
        assert(session_input(s, 1, (Input){0, 0, KICK, 1, 3, WALK_LEFT}));
}

// Rebuild the image from scratch after the live host has already published
// newer frames. No dirty spans or transient masks are shared with the host.
static void compare(const Snapshot *v, const World *w, Snapshot *scratch) {
    assert(v->frame.tick == w->tick && v->active_cells == w->active);
    memcpy(scratch->cells, w->cells, CELLS);
    rigid_draw(w, scratch->cells, &scratch->overlay);
    assert(!memcmp(v->cells, scratch->cells, CELLS));
    assert(rigid_overlay_equal(&v->overlay, &scratch->overlay));
    TileSet active = sim_active_tiles(w);
    for (int t = 0; t < TILES; ++t) {
        assert(sim_marked(&v->active_tiles, t) == sim_marked(&active, t));
        assert(sim_marked(&v->loaded_tiles, t) == !w->activity.wait[t]);
    }
    for (int i = 0; i < PLAYERS; ++i) {
        uint8_t a[PLAYER_BYTES], b[PLAYER_BYTES];
        assert(player_encode(a, sizeof a, &v->players[i]));
        assert(player_encode(b, sizeof b, &w->players[i]));
        assert(!memcmp(a, b, sizeof a));
    }
}

int main(void) {
    // Rules revision 90. Compare every tick so a transient change cannot disappear
    // before the final frame, even if recording and playback change together.
    static const uint64_t expected[] = {
        0xb837063c312bdffd, 0x4f4a4868b7759e3d, 0xa1500d2709964ff2, 0x6c9293d990258160,
        0xf68393b34cecc5bf, 0x4a63937bf05cab7d, 0xb802b188764b7c00, 0x513f6d0de82456ae,
        0xb96da893f979f71d, 0x39f274dd60a27616, 0x67d86dea8efe61f9, 0x071d040dd276a788,
        0x374ad9b46b125ac2, 0xb8845d43d8c766c5, 0x806ba2dec52af3bf, 0x1c30fb8a190ed186,
        0x7fede02ddfbaa161, 0x62b2da5b5307ec40, 0xb48f61a4b683f766, 0x3ab524050301223a,
        0xaa9f00d106c2967d, 0xccb178b761696da7, 0xe0d7f270e2c8e24e, 0x3cf32a610b70d454,
        0xcd663a719c71bbc1, 0xfabe45f4b6e0b300, 0x771818c522ec3d02, 0xa142b9605e5a049d,
        0x0bbfd84c197b1e97, 0x2bba16230f023d48, 0x3c09d25250f93b97, 0x807174d4dea7d520,
    };
    enum { TICKS = sizeof expected / sizeof *expected };
    Session *live = malloc(sizeof *live);
    World *reference = malloc(sizeof *reference);
    Snapshot *scratch = malloc(sizeof *scratch);
    assert(live && reference && scratch);
    assert(demo_room(live, ROOM_SEED, false, ON_DEMAND, false));
    assert(sim_init_assets(reference, ROOM_SEED, ON_DEMAND, true, demo_textures()));
    for (int i = 0; i < PLAYERS; ++i)
        demo_place(reference, i);
    for (int now = 1; now <= TICKS + DELAY; ++now) {
        if (now <= TICKS) {
            sample(live, now);
            assert(session_seal(live));
        }
        if (now <= DELAY)
            continue;
        int tick = now - DELAY;
        const Snapshot *v = session_view(live, now);
        assert(v->frame.tick == (uint64_t)tick);
        assert(sim_step(reference, &v->frame, true));
        if (reference->digest != expected[tick - 1]) {
            fprintf(stderr, "Tick %d expected %016" PRIx64 " got %016" PRIx64 "\n", tick,
                    expected[tick - 1], reference->digest);
            abort();
        }
        if (tick == 3)
            assert(rigid_stats(reference).bodies == 2);
        if (tick == 12)
            assert(!reference->transfers.ejected); // No bleeding policy in this fixture.
        if (tick == 8)
            assert(sim_at(reference, 2800, 20) == AIR);
        if (tick >= 10)
            assert(session_texel(v, 2800, 20) == BRUSH_INK);
        compare(v, reference, scratch);
    }
    sim_close(reference);
    session_close(live);
    free(scratch);
    free(reference);
    free(live);
    return 0;
}
