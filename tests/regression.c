#include "session.h"
#include "demo.h"
#include "player.h"
#include "texture.h"

#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

// Exercise the default demo without the viewer. Include simultaneous edits,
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
    // Compare every tick so a transient change cannot disappear
    // before the final frame, even if recording and playback change together.
    static const uint64_t expected[] = {
        0x2f34f694f81edc6d, 0xd7d27ab805dc099e, 0x65b18a7677b2e30e, 0x3236a7007c40161a,
        0xb9da00c1f3696035, 0x474a5cf7362d1c6a, 0xf981a708e2841471, 0xd17ae23a39774873,
        0x598f52c42fc4da45, 0x12750e054f017b2f, 0x105ed55c5f614964, 0x9309dd867c895d44,
        0xef1245d182614078, 0x47ef44938f5ffb2f, 0x4da05e203c3ed66d, 0xf2d294e701cfcfce,
        0x7a393eb644d58a2f, 0xedb8b57174924b6a, 0x02778cf0bb9a4729, 0x8445728cbae15c65,
        0x536472bf479baaff, 0xb7a9dc577e7c220f, 0x69250b6258e562ff, 0x7037d67a69eeb036,
        0x07849bc1aa0eb2d2, 0x77745031a8232b56, 0x0b9501f0c160f596, 0xa94a2134ebb63320,
        0x38edeb31f7d69d3f, 0x55f07b940eb06807, 0xa474ebf5447b3646, 0xbf164323e7c9e94c,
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
