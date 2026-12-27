#include "stream_check.h"
#include "demo.h"
#include "checkpoint.h"
#include "rigid.h"
#include "session.h"
#include "texture.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static const Snapshot *step(Session *host, TestStream *peer, FILE *file, Input input) {
    assert(session_input(host, 0, input));
    assert(session_record(host, file));
    stream_check(peer, host, 0);
    return session_view(host, UINT64_MAX);
}

static void verify_replay(Session *host, FILE *file) {
    Session *replay = malloc(sizeof *replay);
    assert(replay);
    demo_session(replay, ROOM_SEED);
    World *w = &host->world;
    assert(session_finish(file));
    rewind(file);
    assert(demo_replay(replay, file));
    replay->world.damage = host->world.damage;
    bool done = false;
    while (!done)
        assert(session_load(replay, file, &done));
    assert(replay->world.digest == w->digest);
    const Snapshot *a = session_view(host, UINT64_MAX), *b = session_view(replay, UINT64_MAX);
    assert(art_equal(&a->overlay.texel, &b->overlay.texel));
    for (int i = 0; i < PLAYERS; ++i) {
        KickPose expected = session_view(host, UINT64_MAX)->kicks[i];
        KickPose replayed = session_view(replay, UINT64_MAX)->kicks[i];
        assert(replayed.ticks_left == expected.ticks_left &&
               replayed.facing_left == expected.facing_left);
    }
    assert(art_equal(&w->wall, &replay->world.wall));
    fclose(file);
    session_close(host);
    session_close(replay);
    free(replay);
}

static void play(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    // A clipped placement, occupied cells and grabbing grid wood are no-ops.
    step(host, peer, file, (Input){0, 0, SPAWN_BEAM(6), 6, 1, 0});
    step(host, peer, file, (Input){300, SURFACE_Y + 126, SPAWN_BEAM(6), 6, 2, 0});
    step(host, peer, file, (Input){300, SURFACE_Y + 126, GRAB, 6, 3, 0});
    assert(!rigid_stats(w).bodies && sim_at(w, 300, SURFACE_Y + 126) == WOOD);

    Input spawn = {320, 30, SPAWN_BEAM(8), 8, 4, 0};
    assert(session_input(host, 1, (Input){320, 30, SPAWN_BEAM(8), 8, 1, 0}));
    step(host, peer, file, spawn);
    PieceInfo p;
    assert(w->transfers.added >= 512 && rigid_piece(w, 0, &p) && p.pixels == 512);
    assert(rigid_stats(w).bodies == 1 && rigid_at(w, 320, 30) == WOOD);
    const Snapshot *placed = session_view(host, UINT64_MAX);
    assert(rigid_marked(placed->overlay.pickable, 320, 30));
    assert(rigid_marked(placed->overlay.foreground, 320, 30));
    assert(!rigid_marked(placed->overlay.foreground, 587, SURFACE_Y + 298));
    assert(!rigid_marked(placed->overlay.pickable, 300, SURFACE_Y + 126)); // Grid wood.
    assert(!snapshot_ink(placed, 300, SURFACE_Y + 126));
    uint8_t grain = snapshot_ink(placed, 346, 30);
    assert(grain);
    step(host, peer, file, spawn);
    assert(rigid_stats(w).bodies == 1);

    // Slot order wins even when P2 submits first. Retrying cannot re-pick.
    Input grab = {346, 30, GRAB, 6, 5, 0};
    assert(session_input(host, 1, (Input){300, 30, GRAB, 6, 2, 0}));
    const Snapshot *v = step(host, peer, file, grab);
    assert(v->grips[0].id == 1 && !v->grips[1].id);
    assert(!rigid_marked(v->overlay.pickable, 320, 30));
    assert(rigid_marked(session_view(host, w->tick)->overlay.pickable, 320, 30));
    v = step(host, peer, file, grab);
    assert(v->frame.slots[0].op == DRAG && v->grips[0].id == 1);
    // Split off the shorter right end. The held pixel must follow the child.
    assert(session_input(host, 1, (Input){324, 30, CUT, 6, 3, 0}));
    v = step(host, peer, file, (Input){346, 30, DRAG, 6, 0, 0});
    assert(v->grips[0].id == 2 && rigid_stats(w).bodies == 2);
    assert(snapshot_ink(v, v->grips[0].x, v->grips[0].y) == grain);
    RigidSave *save = rigid_save(w);
    assert(save);
    Input drag = {355, 12, DRAG, 6, 0, WALK_LEFT};
    v = step(host, peer, file, drag);
    assert(rigid_piece(w, 1, &p) && p.vy < 0 && p.vx > 0 && p.omega < -0.1f);
    uint64_t digest = w->digest;
    assert(rigid_restore(w, save) && sim_step(w, &v->frame, false) && w->digest == digest);
    free(save);

    float speed = p.vx;
    v = step(host, peer, file, (Input){400, 12, TOSS, 6, 6, 0});
    assert(!v->grips[0].id && rigid_piece(w, 1, &p) && p.vx > speed);
    float x = p.x;
    for (int i = 0; i < 6; ++i)
        step(host, peer, file, (Input){.radius = 6});
    assert(rigid_piece(w, 1, &p) && p.x > x + 10);
    step(host, peer, file, (Input){125, 30, SPAWN_BOX(MAX_RADIUS), MAX_RADIUS, 7, 0});
    assert(rigid_piece(w, 2, &p) && p.pixels == 256 && p.x == 117);
    // A fast flick can arrive with no intermediate drag samples.
    step(host, peer, file, (Input){125, 30, GRAB, 6, 8, 0});
    step(host, peer, file, (Input){10, 30, TOSS, 6, 9, 0});
    assert(rigid_piece(w, 2, &p) && p.vx < -10 && p.vx >= -16);
    verify_replay(host, file);
}

// A remote hotkey can take several ticks to confirm. Neither a missed sample
// nor a retry should turn a held grab into a release or repeat the action.
static void retry_while_holding(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    step(host, peer, file, (Input){320, 30, SPAWN_BEAM(8), 8, 1, 0});
    const Snapshot *v = step(host, peer, file, (Input){320, 30, GRAB, 6, 2, 0});
    assert(v->grips[0].id == 1);
    const Operation keys[] = {TOGGLE_FLIGHT, DIG, JUMP, CUT, KICK};
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i) {
        Input key = {320, 30, keys[i], 6, i + 3, 0};
        if (key.op == CUT)
            key.x = 350; // Remove the far end, leaving the anchor intact.
        v = step(host, peer, file, key);
        assert(v->grips[0].id == 1 && v->frame.slots[0].action == key.action);
        key.controls = WALK_RIGHT;
        v = step(host, peer, file, key);
        assert(v->grips[0].id == 1 && v->frame.slots[0].op == DRAG);
        assert(!v->frame.slots[0].action && v->frame.slots[0].controls == WALK_RIGHT);
        // The cut at the far end isn't a drag sample. Keep pulling toward
        // the original target until a new pointer sample arrives.
        assert(v->frame.slots[0].x == 320 && v->frame.slots[0].y == 30);
    }
    v = step(host, peer, file, (Input){320, 30, TOSS, 6, 8, 0});
    assert(!v->grips[0].id);
    verify_replay(host, file);
}

static Input player_grab(const Snapshot *v, int target, unsigned action) {
    const Player *p = &v->players[target];
    return (Input){
        p->x / SUBCELL + PLAYER_W / 2, p->y / SUBCELL + PLAYER_H / 2, GRAB, 1, action, 0};
}

static void grab_players(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    assert(session_input(host, 1, (Input){.op = TOGGLE_FLIGHT, .radius = 1, .action = 1}));
    assert(session_input(host, 2, (Input){.radius = 1}));
    const Snapshot *v = step(host, peer, file, (Input){.radius = 1});
    v = step(host, peer, file, player_grab(v, 0, 1));
    assert(!rigid_holding(v->grips[0]));

    // Simultaneous attempts resolve in slot order, even when slot one submits first.
    Input at_a = player_grab(v, 0, 2), at_b = player_grab(v, 1, 2);
    assert(session_input(host, 1, at_a));
    assert(session_input(host, 2, player_grab(v, 1, 1)));
    v = step(host, peer, file, at_b);
    assert(v->grips[0].player == 2);
    assert(!rigid_holding(v->grips[1]) && !rigid_holding(v->grips[2]));
    assert(peer->client.state.grips[0].player == 2);

    size_t size;
    uint8_t *data = session_checkpoint(host, &size);
    assert(data);
    World *restored =
        checkpoint_decode(data, size, ROOM_SEED, v->frame.tick, true, host->world.textures);
    free(data);
    assert(restored && rigid_grip(restored, 0).player == 2);

    // A new grab still fails while held. Movement input cannot cancel the pull.
    at_a = player_grab(v, 0, 3);
    at_a.controls = WALK_LEFT;
    assert(session_input(host, 1, at_a));
    Player before = v->players[1];
    Input drag = {at_b.x + 25, at_b.y - 20, DRAG, 1, 0, 0};
    v = step(host, peer, file, drag);
    assert(v->grips[0].player == 2 && !rigid_holding(v->grips[1]));
    assert(v->players[1].x > before.x && v->players[1].y < before.y);
    assert(sim_step(restored, &v->frame, false) && restored->digest == host->world.digest);
    sim_close(restored);
    free(restored);

    // Release before processing the reverse grab, and apply the final flick.
    assert(session_input(host, 1, player_grab(v, 0, 4)));
    int speed = v->players[1].vx;
    v = step(host, peer, file, (Input){drag.x + 80, drag.y, TOSS, 1, 3, 0});
    assert(!rigid_holding(v->grips[0]) && v->grips[1].player == 1);
    assert(v->players[1].vx > speed);
    v = step(host, peer, file, (Input){.op = CUSTOM, .radius = 1, .action = 4});
    assert(!rigid_holding(v->grips[1]));
    verify_replay(host, file);
}

static void kick_replay(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    demo_damage(&host->world);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    step(host, peer, file,
         (Input){.op = TOGGLE_FLIGHT, .radius = 1, .action = 1, .controls = WALK_LEFT});
    const Snapshot *v = step(host, peer, file,
                             (Input){296, SURFACE_Y + 120, SPAWN_BOX(DEFAULT_RADIUS),
                                     DEFAULT_RADIUS, 2, BACKGROUND_PROP});
    assert(v->players[0].facing_left);
    PieceInfo p;
    assert(rigid_piece(&host->world, 0, &p) && p.background);
    Input kick = {400, SURFACE_Y + 120, KICK, 1, 3, 0};
    v = step(host, peer, file, kick);
    assert(v->frame.slots[0].op == KICK && rigid_piece(&host->world, 0, &p) && p.vx < -10);
    assert(p.omega != 0 && p.pixels == DEFAULT_RADIUS * DEFAULT_RADIUS - 1);
    assert(v->kicks[0].ticks_left == KICK_POSE_TICKS && v->kicks[0].facing_left);
    KickPose remote = peer->client.state.kicks[0];
    assert(remote.ticks_left == KICK_POSE_TICKS && remote.facing_left);
    float speed = p.vx, spin = p.omega;
    kick.controls = WALK_RIGHT;
    v = step(host, peer, file, kick);
    assert(v->frame.slots[0].op == IDLE && rigid_piece(&host->world, 0, &p));
    assert(p.vx == speed && p.omega == spin && p.pixels == DEFAULT_RADIUS * DEFAULT_RADIUS - 1);
    assert(v->kicks[0].ticks_left == KICK_POSE_TICKS - 1 && v->kicks[0].facing_left);
    assert(!v->players[0].facing_left);
    for (int i = KICK_POSE_TICKS - 2; i >= 0; --i) {
        v = step(host, peer, file, (Input){.radius = 1});
        assert(v->kicks[0].ticks_left == i);
    }
    v = step(host, peer, file, (Input){.op = KICK, .radius = 1, .action = 4});
    assert(v->kicks[0].ticks_left == KICK_POSE_TICKS && !v->kicks[0].facing_left);

    // A kick that destroys the last pixel also releases the other player's grip.
    assert(session_input(host, 1, (Input){311, SURFACE_Y + 120, GRAB, 1, 1, 0}));
    v = step(host, peer, file, (Input){311, SURFACE_Y + 120, SPAWN_BOX(1), 1, 5, BACKGROUND_PROP});
    assert(v->grips[1].id == 2);
    v = step(host, peer, file, (Input){.op = KICK, .radius = 1, .action = 6});
    assert(!v->grips[1].id && rigid_stats(&host->world).bodies == 1);
    verify_replay(host, file);
}

static void release(Session *s) {
    demo_session(s, ROOM_SEED);
    assert(session_beam(s));
    Input grab = {531, SURFACE_Y + 32, GRAB, 1, 1, 0};
    assert(session_input(s, 0, grab) && session_seal(s));
    Input jump = {531, SURFACE_Y + 32, JUMP, 1, 2, 0};
    assert(session_input(s, 0, jump) && session_seal(s));
    for (int i = 0; i < 2; ++i) {
        assert(session_seal(s));
        assert(session_view(s, UINT64_MAX)->grips[0].id);
    }
    assert(session_seal(s) && !session_view(s, UINT64_MAX)->grips[0].id);
    grab.action = 3;
    assert(session_input(s, 0, grab) && session_seal(s));
    assert(session_view(s, UINT64_MAX)->grips[0].id);
    assert(session_input(s, 1, (Input){531, SURFACE_Y + 32, ERASE, 2, 1, 0}) && session_seal(s));
    assert(!session_view(s, UINT64_MAX)->grips[0].id);
    session_close(s);
}

static void spray(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    // The bottom of the stencil crosses from a resting beam onto its stone shelf.
    step(host, peer, file, (Input){430, SURFACE_Y + 222, SPAWN_BEAM(8), 8, 1, 0});
    const Snapshot *v = step(host, peer, file, (Input){454, SURFACE_Y + 222, SPRAY, 1, 2, 0});
    uint8_t center = demo_spray(SPRAY_W / 2, SPRAY_H / 2);
    assert(snapshot_ink(v, 454, SURFACE_Y + 222) == center);
    assert(snapshot_ink(v, 454, SURFACE_Y + 226) == demo_spray(6, 9));
    assert(rigid_at(w, 454, SURFACE_Y + 222) == WOOD && sim_at(w, 454, SURFACE_Y + 226) == ROCK);

    // Pick the painted point, split off the shorter end and move it.
    v = step(host, peer, file, (Input){454, SURFACE_Y + 222, GRAB, 1, 3, 0});
    assert(v->grips[0].id == 1);
    assert(session_input(host, 1, (Input){434, SURFACE_Y + 222, CUT, 1, 1, 0}));
    v = step(host, peer, file, (Input){454, SURFACE_Y + 214, DRAG, 1, 0, 0});
    assert(v->grips[0].id == 2 && v->grips[0].y < SURFACE_Y + 222);
    assert(snapshot_ink(v, v->grips[0].x, v->grips[0].y) == center);
    verify_replay(host, file);
}

static void paint_stroke(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    step(host, peer, file, (Input){430, SURFACE_Y + 222, SPAWN_BEAM(8), 8, 1, 0});
    Input press = {404, SURFACE_Y + 222, PAINT, 1, 2, 0};
    step(host, peer, file, press);
    step(host, peer, file, press); // A retry must not break the stroke.
    const Snapshot *v = step(host, peer, file, (Input){454, SURFACE_Y + 222, PAINT, 1, 0, 0});
    for (int x = 404; x <= 454; ++x) {
        assert(rigid_at(w, x, SURFACE_Y + 222) == WOOD &&
               snapshot_ink(v, x, SURFACE_Y + 222) == BRUSH_INK);
        assert(snapshot_ink(v, x, SURFACE_Y + 220) >= GRAIN_EDGE);
    }
    RigidSave *save = rigid_save(w);
    assert(save);
    v = step(host, peer, file, (Input){454, SURFACE_Y + 231, PAINT_END, 1, 3, 0});
    assert(snapshot_ink(v, 454, SURFACE_Y + 227) == BRUSH_INK);
    assert(rigid_restore(w, save) && sim_step(w, &v->frame, false));
    free(save);
    v = step(host, peer, file, (Input){454, SURFACE_Y + 222, GRAB, 1, 4, 0});
    assert(v->grips[0].id);
    v = step(host, peer, file, (Input){454, SURFACE_Y + 200, DRAG, 1, 0, 0});
    assert(v->grips[0].y < SURFACE_Y + 222);
    assert(snapshot_ink(v, v->grips[0].x, v->grips[0].y) == BRUSH_INK);
    verify_replay(host, file);
}

static void fell_fir(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    step(host, peer, file, (Input){430, 78, SPAWN_FIR(MAX_RADIUS), MAX_RADIUS, 1, 0});
    step(host, peer, file, (Input){430, SURFACE_Y + 226, SPAWN_FIR(MAX_RADIUS), MAX_RADIUS, 2, 0});
    assert(!rigid_stats(w).bodies); // Clipped tip and buried roots.
    const Snapshot *v = step(
        host, peer, file, (Input){430, SURFACE_Y + 210, SPAWN_FIR(MAX_RADIUS), MAX_RADIUS, 3, 0});
    PieceInfo fir;
    assert(rigid_piece(w, 0, &fir) && fir.anchored && fir.background && !fir.tmp);
    assert(rigid_marked(v->overlay.background, 430, SURFACE_Y + 210));
    assert(!rigid_marked(v->overlay.pickable, 430, SURFACE_Y + 150));
    uint8_t needles = snapshot_ink(v, 430, SURFACE_Y + 150);
    assert(texture_color(needles) && needles != snapshot_ink(v, 430, SURFACE_Y + 200));
    v = step(host, peer, file, (Input){430, SURFACE_Y + 150, GRAB, 1, 4, 0});
    assert(!v->grips[0].id);
    step(host, peer, file, (Input){430, SURFACE_Y + 200, ERASE, 1, 0, 0});
    unsigned removed = w->transfers.removed;
    PieceInfo trunk;
    assert(rigid_stats(w).bodies == 1 && rigid_piece(w, 0, &trunk));
    assert(trunk.anchored && trunk.x == fir.x && trunk.y == fir.y && trunk.pixels < fir.pixels);

    v = step(host, peer, file, (Input){430, SURFACE_Y + 200, ERASE, 3, 0, 0});
    PieceInfo crown;
    assert(rigid_stats(w).bodies == 2 && rigid_piece(w, 0, &trunk) && rigid_piece(w, 1, &crown));
    assert(trunk.anchored && !trunk.tmp && trunk.id == fir.id && trunk.y == fir.y && !trunk.vy);
    assert(crown.tmp && !crown.anchored && crown.background && crown.id != fir.id && crown.vy > 0);
    assert(trunk.pixels + crown.pixels + removed + w->transfers.removed == fir.pixels);
    assert(snapshot_ink(v, 430, SURFACE_Y + 150) == needles);
    assert(rigid_marked(v->overlay.pickable, 430, SURFACE_Y + 150));
    assert(!rigid_marked(v->overlay.pickable, 430, SURFACE_Y + 210));
    v = step(host, peer, file, (Input){430, SURFACE_Y + 150, GRAB, 1, 5, 0});
    assert(v->grips[0].id == crown.id);
    step(host, peer, file, (Input){400, SURFACE_Y + 140, DRAG, 1, 0, 0});
    assert(rigid_piece(w, 1, &crown) && crown.vx < 0 && crown.omega != 0);
    assert(rigid_piece(w, 0, &trunk) && trunk.x == fir.x && trunk.y == fir.y && !trunk.omega);
    verify_replay(host, file);
}

static void barrel(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    step(host, peer, file,
         (Input){600, SURFACE_Y + 300, SPAWN_BARREL(MAX_RADIUS), MAX_RADIUS, 1, 0});
    assert(!rigid_stats(w).bodies); // Blocked by the wooden house.

    Input in = {320, 30, SPAWN_BARREL(DEFAULT_RADIUS), DEFAULT_RADIUS, 2, 0};
    const Snapshot *v = step(host, peer, file, in);
    PropShape shape = demo_shape(in);
    const Texture *mask = prop_placement(w->textures, in.op)->mask;
    PropRect b = shape.bounds;
    assert(b.width == 9 && b.height == 11);
    assert(!rigid_footprint(shape, mask, 0, 0) && rigid_footprint(shape, mask, 0, 5));
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            int col = b.x + x, row = b.y + y;
            bool solid = rigid_footprint(shape, mask, x, y);
            assert(rigid_at(w, col, row) == (solid ? WOOD : AIR));
            uint8_t texel = snapshot_ink(v, col, row);
            assert((texture_color(texel) != 0) == solid);
        }

    // Remove the middle. Each cap retains its original sample after fracture.
    int top = 25 * ROOM_W + 320, bottom = 35 * ROOM_W + 320;
    uint8_t lid = snapshot_ink(v, 320, 25), base = snapshot_ink(v, 320, 35);
    assert(lid && base && lid != base);
    v = step(host, peer, file, (Input){320, 30, ERASE, 4, 0, 0});
    assert(!rigid_same_piece(w, top, bottom) && !rigid_at(w, 320, 30));
    assert(snapshot_ink(v, 320, 25) == lid && snapshot_ink(v, 320, 35) == base);
    step(host, peer, file, (Input){320, 25, IGNITE, 1, 0, 0});
    assert(rigid_stats(w).burning);
    verify_replay(host, file);
}

static void boat(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    step(host, peer, file, (Input){1, 30, SPAWN_BOAT(1), 1, 1, 0});
    assert(!rigid_stats(w).bodies);

    // Only the floor and short walls are solid, even at maximum size.
    step(host, peer, file, (Input){200, 30, SPAWN_BOAT(MAX_RADIUS), MAX_RADIUS, 2, 0});
    PieceInfo p;
    assert(rigid_stats(w).bodies == 1 && rigid_piece(w, 0, &p));
    assert(p.pixels == 128 * 8 + 2 * 8 * 8);
    assert(rigid_at(w, 136, 22) == WOOD && rigid_at(w, 263, 22) == WOOD);
    assert(rigid_at(w, 200, 22) == AIR && rigid_at(w, 200, 30) == WOOD);
    step(host, peer, file, (Input){200, 30, SPAWN_BOAT(MAX_RADIUS), MAX_RADIUS, 3, 0});
    assert(rigid_stats(w).bodies == 1);

    // A click high in the hollow is beyond reach of its floor and walls.
    const Snapshot *s = step(host, peer, file, (Input){200, 22, GRAB, 1, 4, 0});
    assert(!s->grips[0].id);
    s = step(host, peer, file, (Input){138, 25, GRAB, 1, 5, 0});
    assert(s->grips[0].id == p.id);
    step(host, peer, file, (Input){145, 10, DRAG, 1, 0, 0});
    assert(rigid_piece(w, 0, &p) && p.vy < 0 && p.omega > 0);
    s = step(host, peer, file, (Input){167, 10, TOSS, 1, 6, 0});
    assert(!s->grips[0].id && rigid_piece(w, 0, &p) && p.vx > 0);
    verify_replay(host, file);
}

static void background(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    demo_session(host, ROOM_SEED);
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    Input beam = {320, 30, SPAWN_BEAM(8), 8, 1, BACKGROUND_PROP};
    assert(session_input(host, 0, beam));
    // Updating movement before sealing cannot change the layer of a queued tap.
    const Snapshot *v = step(host, peer, file, (Input){.radius = 1, .controls = WALK_RIGHT});
    assert(v->frame.slots[0].controls == (BACKGROUND_PROP | WALK_RIGHT));
    assert(rigid_marked(v->overlay.background, 320, 30));
    assert(rigid_marked(v->overlay.pickable, 320, 30));
    v = step(host, peer, file, beam);
    assert(!v->frame.slots[0].controls && rigid_stats(w).bodies == 1);
    v = step(host, peer, file, (Input){320, 30, CUT, 1, 2, 0});
    PieceInfo p;
    assert(rigid_piece(w, 0, &p) && p.background);
    assert(rigid_piece(w, 1, &p) && p.background);
    assert(rigid_marked(v->overlay.background, 344, 30));
    v = step(host, peer, file, (Input){344, 30, GRAB, 1, 3, 0});
    assert(v->grips[0].id == p.id);
    // A newer foreground box wins both drawing and picking.
    v = step(host, peer, file, (Input){344, 30, SPAWN_BOX(8), 8, 4, 0});
    assert(rigid_piece(w, 2, &p) && !p.background);
    assert(!rigid_marked(v->overlay.background, 344, 30));
    v = step(host, peer, file, (Input){344, 30, GRAB, 1, 5, 0});
    assert(v->grips[0].id == p.id);
    // Background placement is also legal inside an existing foreground prop or water.
    step(host, peer, file, (Input){344, 30, SPAWN_BOX(4), 4, 6, BACKGROUND_PROP});
    v = step(host, peer, file, (Input){530, SURFACE_Y + 98, SPAWN_BOAT(6), 6, 7, BACKGROUND_PROP});
    assert(rigid_stats(w).bodies == 5 && rigid_at(w, 530, SURFACE_Y + 99));
    assert(v->cells[sim_tile(530, SURFACE_Y + 99)][sim_index(530, SURFACE_Y + 99)] == WATER);
    assert(rigid_marked(v->overlay.background, 530, SURFACE_Y + 99));
    assert(snapshot_ink(v, 530, SURFACE_Y + 99));
    assert(rigid_marked(v->overlay.pickable, 530, SURFACE_Y + 99));
    v = step(host, peer, file, (Input){530, SURFACE_Y + 99, GRAB, 1, 8, 0});
    assert(rigid_piece(w, 4, &p) && v->grips[0].id == p.id);
    assert(!rigid_marked(v->overlay.pickable, 530, SURFACE_Y + 99));
    v = step(host, peer, file, (Input){530, SURFACE_Y + 70, DRAG, 1, 0, 0});
    assert(v->grips[0].id == p.id && v->grips[0].y < SURFACE_Y + 99);

    // Burning background pixels lose their grain but stay behind the grid.
    step(host, peer, file, (Input){125, 30, SPAWN_BOX(8), 8, 9, BACKGROUND_PROP});
    v = step(host, peer, file, (Input){125, 30, IGNITE, 1, 0, 0});
    assert(rigid_at(w, 125, 30) == FIRE && rigid_marked(v->overlay.background, 125, 30));
    assert(v->cells[sim_tile(125, 30)][sim_index(125, 30)] == AIR);
    assert(!snapshot_ink(v, 125, 30) && snapshot_ink(v, 128, 30));
    verify_replay(host, file);
}

static void growth(Session *host, TestStream *peer) {
    FILE *file = tmpfile();
    // Use the bare terrain so the world-wide brush cannot add map props to the ID test.
    assert(demo_room(host, ROOM_SEED, false, RESIDENT, true));
    memset(peer, 0, sizeof *peer);
    assert(file && session_header(host, file, true));
    World *w = &host->world;
    // Catch the thin beams before they can fracture on impact.
    for (int x = 12; x < ROOM_W; x += 24)
        step(host, peer, file, (Input){x, 32, BUILD_ROCK, MAX_RADIUS, 0, 0});
    for (int i = 0; i < 64; ++i) {
        if (i == 63)
            assert(session_input(host, 1, (Input){574, 5, GRAB, 1, 1, 0}));
        step(host, peer, file, (Input){5 + i * 9, 5, SPAWN_BEAM(1), 1, i + 1, 0});
        assert(rigid_stats(w).bodies == i + 1);
    }
    assert(session_view(host, UINT64_MAX)->grips[1].id == 64);
    RigidSave *save = rigid_save(w);
    assert(save);

    // The eraser used to end the session here. Growth must preserve both
    // parts, including the grip on the smaller part, and the pre-split save.
    const Snapshot *v = step(host, peer, file, (Input){572, 5, ERASE, 1, 0, 0});
    PieceInfo left, right;
    assert(rigid_stats(w).bodies == 65 && v->grips[1].id == 65);
    assert(rigid_piece(w, 63, &left) && left.id == 64 && left.pixels == 3);
    assert(rigid_piece(w, 64, &right) && right.id == 65 && right.pixels == 2);
    uint64_t digest = w->digest;
    assert(rigid_restore(w, save) && sim_step(w, &v->frame, false) && w->digest == digest);
    free(save);

    v = step(host, peer, file, (Input){572, 5, ERASE, 4, 0, 0});
    assert(!v->grips[1].id && rigid_stats(w).bodies == 63);
    // Cross the old limit again, then force another growth by placement.
    for (int i = 0; i < 70; ++i) {
        step(host, peer, file, (Input){5 + i * 9, 5, SPAWN_BEAM(1), 1, i + 65, 0});
        assert(rigid_stats(w).bodies == 64 + i);
    }
    verify_replay(host, file);
}

int main(void) {
    Session *host = malloc(sizeof *host);
    TestStream *peer = malloc(sizeof *peer);
    assert(host && peer);
    play(host, peer);
    boat(host, peer);
    barrel(host, peer);
    fell_fir(host, peer);
    spray(host, peer);
    paint_stroke(host, peer);
    retry_while_holding(host, peer);
    grab_players(host, peer);
    kick_replay(host, peer);
    release(host);
    background(host, peer);
    growth(host, peer);
    free(peer);
    free(host);
    return 0;
}
