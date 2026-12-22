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
    // Rules revision 75. Compare every tick so a transient change cannot disappear
    // before the final frame, even if recording and playback change together.
    static const uint64_t expected[] = {
        0xccf65e4a49475d5b, 0xb76b90fb5f2d40e5, 0xab8826eb343a8e16, 0xf439ea1cc7fb30ba,
        0x41e521694aaeae00, 0x0822f906aedb2a0d, 0x3833659b09ebd86e, 0x3f7bc2c963727838,
        0x1d38c72c69b5af28, 0x7c26a6941f791ed2, 0x1b867085040758a2, 0x14f3fd4458466564,
        0xefc033df06757cbc, 0xbf84cd2023153402, 0x7617f1fdba5ddd42, 0x39b3d52f4b887313,
        0xa1e935903e63615c, 0xa0403a14b12d40ec, 0x6af5f20cb0312518, 0xa739e0314f8aa3bc,
        0x868e91da44776a9d, 0xe6e74720d5e138d8, 0xc03e499d8aaac0c0, 0xecaa9b111ed432f3,
        0xb73b6afccbbffd3e, 0x38ab90eec1b41bdf, 0xef7ef034af68cd17, 0xbb0e9cbffddd28bc,
        0xe4cc7be62e374c0e, 0x013e51f6b2f4cb5c, 0xb834af0da9043464, 0xf730106008c7b279,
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
