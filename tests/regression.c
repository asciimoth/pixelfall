#include "session.h"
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
        assert(session_input(s, 1, (Input){320, 30, SPAWN_BEAM, 8, 1, 0}));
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
    // Rules revision 71. Compare every tick so a transient change cannot disappear
    // before the final frame, even if recording and playback change together.
    static const uint64_t expected[] = {
        0x5dea9d32e71c823d, 0xe13ee37c7ed163e4, 0x5aeb7af1188c09f2, 0x4a04cae0afdc8697,
        0x30e4bdaa3610bbde, 0xe91f249e521cf802, 0x93d8b0a76b3b5b4a, 0xedce8fbfce71a04e,
        0x72816f3ecbf04ea3, 0x708d90fc7a0f323f, 0xed8c30ec2d0aedbf, 0x514a186c3d65e290,
        0x448c1ab30f1669b0, 0x236a990e588a9bba, 0xcf286035db9b4aed, 0x366d935878d9dd87,
        0x9680a8e3f7ef6122, 0xa8633313e384d07f, 0x63cf3d99bed7edf1, 0x1f6e79f6f8ade163,
        0x8394a58f6e238d90, 0xc87b235bd85c9589, 0x703e0ac94faca93b, 0x1245d4d78453cbe5,
        0x0f43318c124ab9c6, 0xd42f7bb46ff9a312, 0x3e5767d6c37c44e6, 0x3b1d2aadcccc76c4,
        0x9bd2871a31667222, 0xd79aeab3a480f5b6, 0x7486076943c4580e, 0x282feaa8cd089df6,
    };
    enum { TICKS = sizeof expected / sizeof *expected };
    Session *live = malloc(sizeof *live);
    World *reference = malloc(sizeof *reference);
    Snapshot *scratch = malloc(sizeof *scratch);
    assert(live && reference && scratch);
    assert(session_init_room(live, ROOM_SEED, false, ON_DEMAND, false));
    assert(sim_init_room(reference, ROOM_SEED, ON_DEMAND, true));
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
