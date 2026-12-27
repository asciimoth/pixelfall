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
        0x6d98200814169536, 0x0e3fb2a364ea7483, 0xfe6e397b47b4115b, 0xd19d287f3efdec5e,
        0x84692a85ff4a0c17, 0x6b705d256feaaf86, 0x1f3bb7ca56ede3a7, 0x50d825d24c67528a,
        0x37a1f1d407f34929, 0xda0bc0d4cbc285c2, 0xce705fcc9fac4019, 0x6c482a1808f661d9,
        0xd1531703f92c96e6, 0xa31ab37c0dd3d3b9, 0x39179b12212d6a1c, 0x8096f8c3031d011e,
        0x75ffbb5ebfd7986c, 0x3c0754cd88597f60, 0x55c3d775d9fe693e, 0x81b9f06a17c945e3,
        0xec287c8a1179750f, 0x1e105092c3da4d38, 0xc1c19f4efc161f0f, 0x19d9f9a5859d0e01,
        0xacb4bcff2e9065f8, 0x019d34d189d9b10f, 0x8a6c80bd9d35ca0f, 0x1d41988bf6186a9b,
        0xc817b2f632f22b8d, 0xdb77830437c7eab6, 0x7d3cd454cd3aaa10, 0x05d46d34111d4f5b,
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
