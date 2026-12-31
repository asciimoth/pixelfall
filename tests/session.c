#include "demo.h"
#include "stream_check.h"
#include "session.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

// The caller retries a discrete action with fresh movement until it sees the
// verified frame. Changing direction during that wait must not stall the peer.
static void retry_movement(Session *host, TestStream *peer) {
    assert(demo_room(host, ROOM_SEED, false, ON_DEMAND, true));
    Input toggle = {.radius = 1, .op = TOGGLE_FLIGHT, .action = 1};
    assert(session_input(host, 1, toggle));
    for (int t = 1; t <= 6; ++t) {
        toggle.controls = t <= 4 ? MOVE_UP : t == 5 ? MOVE_DOWN : 0;
        assert(session_input(host, 1, toggle));
        assert(session_seal(host));
        const StreamState *v = &stream_check(peer, host, 1)->state;
        assert(v->accepted == 1);
        const Player *p = &v->players[1];
        assert(session_view(host, UINT64_MAX)->frame.slots[1].action == (t == 1));
        assert((v->frame.slots[1].controls & MOVEMENT) == toggle.controls);
        assert(p->flying && p->vy == (t == 1 || t == 5 ? -12 : t <= 4 ? -24 : 0));
    }
}

// Several packets may arrive before the next tick. Keep the first tap's
// op, layer and target but use movement from the newest valid sample.
static void pending_action(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    Input tap = {320, 30, SPAWN_BOX(4), 4, 1, BACKGROUND_PROP | WALK_LEFT};
    assert(session_input(s, 0, tap));
    assert(session_input(s, 0, (Input){400, 90, SPAWN_BOX(8), 8, 1, MOVE_DOWN}));
    assert(session_input(s, 0, (Input){.radius = 1, .controls = WALK_RIGHT}));
    assert(!session_input(s, 0, (Input){400, 90, CUT, 4, 2, MOVE_UP}));
    assert(session_seal(s));
    const Snapshot *v = session_view(s, UINT64_MAX);
    Input sealed = v->frame.slots[0];
    assert(sealed.x == tap.x && sealed.y == tap.y && sealed.radius == tap.radius);
    assert(sealed.op == SPAWN_BOX(4) && sealed.action == 1);
    assert(sealed.controls == (BACKGROUND_PROP | WALK_RIGHT));
    assert(rigid_marked(v->overlay.background, tap.x, tap.y));

    // A delayed copy of action 1 cannot steer action 2 or refresh its timeout.
    assert(session_input(s, 0, (Input){450, 20, BUILD_WOOD, 2, 2, MOVE_UP}));
    for (int i = 0; i < 4; ++i) {
        assert(session_input(s, 0, tap) && session_seal(s));
        sealed = session_view(s, UINT64_MAX)->frame.slots[0];
        assert(sealed.action == (i ? 0u : 2u));
        assert(sealed.op == (i ? IDLE : BUILD_WOOD));
        assert(sealed.controls == (i < 3 ? MOVE_UP : 0));
        assert(sealed.radius == (i < 3 ? 2 : 0));
    }
    session_close(s);
}

static void recording_write_failure(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    FILE *file = fopen("/dev/null", "rb");
    assert(file);
    Input toggle = {.radius = 1, .op = TOGGLE_FLIGHT, .action = 1};
    assert(session_input(s, 0, toggle));
    assert(!session_record(s, file));
    int write_failed = ferror(file);
    assert(write_failed);
    assert(s->verified == 1 && s->controls[0].accepted == 1);
    assert(session_input(s, 0, toggle) && session_seal(s));
    const Snapshot *view = session_view(s, UINT64_MAX);
    assert(view->frame.tick == 2 && !view->frame.slots[0].action && view->players[0].flying);
    fclose(file);
    session_close(s);
}

static void steady_flight(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    Input fly = {.op = TOGGLE_FLIGHT, .radius = 1, .action = 1, .controls = MOVE_UP};
    Input brush = {64, 10, POUR_WATER, 2, 0, MOVE_UP};
    assert(session_input(s, 1, fly) && session_seal(s));
    assert(session_input(s, 1, brush) && session_seal(s));
    for (int missed = 1; missed <= HZ / 5 + 1; ++missed) {
        assert(session_seal(s));
        const Snapshot *v = session_view(s, UINT64_MAX);
        Input in = v->frame.slots[1];
        assert(!in.action && in.op == (missed <= 2 ? POUR_WATER : IDLE));
        assert((in.controls & MOVEMENT) == (missed <= HZ / 5 ? MOVE_UP : 0));
        if (missed > 2 && missed <= HZ / 5)
            assert((in.controls & HIDE_CURSOR) && v->players[1].vy == -PLAYER_SPEED);
    }

    // A single sample doesn't establish sustained movement. A received
    // release always wins, including during the longer hold.
    Input up = {.radius = 1, .controls = MOVE_UP};
    assert(session_input(s, 1, up) && session_seal(s));
    for (int i = 0; i < 3; ++i)
        assert(session_seal(s));
    assert(!session_view(s, UINT64_MAX)->frame.slots[1].controls);
    for (int i = 0; i < 2; ++i)
        assert(session_input(s, 1, up) && session_seal(s));
    for (int i = 0; i < 3; ++i)
        assert(session_seal(s));
    assert(session_input(s, 1, (Input){.radius = 1}) && session_seal(s));
    assert(!session_view(s, UINT64_MAX)->frame.slots[1].controls);
    session_close(s);
}

// A short interruption keeps the anchor and sustained movement.
// A longer one releases it, and a late copy cannot reacquire the player.
static void drag_timeout(Session *s) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    FILE *file = tmpfile();
    assert(file && session_header(s, file, true));
    Input fly = {.op = TOGGLE_FLIGHT, .radius = 1, .action = 1};
    assert(session_input(s, 0, fly) && session_input(s, 1, fly) && session_record(s, file));
    Player p = s->world.players[0];
    Input grab = {
        p.x / SUBCELL + PLAYER_W / 2, p.y / SUBCELL + PLAYER_H / 2, GRAB, 1, 2, WALK_LEFT};
    Origin target = {grab.x + 1, grab.y - 1};
    assert(!session_grab(s, 1, grab, (Origin){-1, 0}));
    assert(!session_grab(s, 1, grab, (Origin){0, ROOM_H}));
    assert(!session_grab(s, 1, fly, target));
    assert(s->controls[1].accepted == 1 && !s->controls[1].latest.action);
    assert(session_grab(s, 1, grab, target) && session_record(s, file));
    assert(rigid_holding(rigid_grip(&s->world, 1)));
    // Once normal drag samples arrive, a retry of the original pickup
    // cannot overwrite their newer target.
    ++target.x;
    Input drag = {target.x, target.y, DRAG, 1, 0, WALK_LEFT};
    assert(session_input(s, 1, drag) && session_grab(s, 1, grab, (Origin){0, 0}));
    assert(session_record(s, file));
    Input held = session_view(s, UINT64_MAX)->frame.slots[1];
    assert(held.op == DRAG && held.x == target.x && held.y == target.y);
    for (int missed = 1; missed <= 9; ++missed) {
        assert(session_record(s, file));
        Input in = session_view(s, UINT64_MAX)->frame.slots[1];
        assert((in.controls & MOVEMENT) == WALK_LEFT);
        assert((in.op == DRAG) == (missed <= 8));
        if (missed <= 8)
            assert(in.x == target.x && in.y == target.y);
        assert(rigid_holding(rigid_grip(&s->world, 1)) == (missed <= 8));
    }
    assert(session_grab(s, 1, grab, target) && session_record(s, file));
    assert(!rigid_holding(rigid_grip(&s->world, 1)));
    // Playback has only the sealed frames, with no transport or pending targets.
    assert(session_finish(file));
    uint64_t digest = s->world.digest, ticks = s->verified;
    rewind(file);
    assert(demo_replay(s, file));
    bool done;
    do {
        assert(session_load(s, file, &done));
    } while (!done);
    assert(s->verified == ticks && s->world.digest == digest);
    fclose(file);
    session_close(s);
}

static void departure(Session *s, TestStream *observer) {
    assert(demo_room(s, ROOM_SEED, false, ON_DEMAND, true));
    FILE *file = tmpfile();
    assert(file && session_header(s, file, true));
    Input fly = {.op = TOGGLE_FLIGHT, .radius = 1, .action = 1};
    assert(session_input(s, 0, fly) && session_input(s, 1, fly) && session_record(s, file));
    Player p = s->world.players[1];
    Input grab = {p.x / SUBCELL + PLAYER_W / 2, p.y / SUBCELL + PLAYER_H / 2, GRAB, 1, 2, 0};
    assert(session_input(s, 0, grab) && session_record(s, file));
    const StreamState *view = &stream_check(observer, s, 0)->state;
    assert(view->players[1].spawned && view->grips[0].player == 2);

    session_depart(s, 1);
    // A new connection can submit input before the departure is sealed.
    Input jump = {.op = JUMP, .radius = 1, .action = 1};
    assert(session_input(s, 1, jump) && session_record(s, file));
    stream_check(observer, s, 0);
    assert(!view->players[1].spawned && !rigid_holding(view->grips[0]));
    assert(!s->world.players[1].spawned && !s->controls[1].accepted);
    assert(session_record(s, file));
    assert(s->world.players[1].spawned && !s->world.players[1].flying &&
           s->controls[1].accepted == 1);
    assert(session_finish(file));
    uint64_t digest = s->world.digest;
    rewind(file);
    assert(demo_replay(s, file));
    bool done;
    for (int tick = 1; tick <= 4; ++tick) {
        assert(session_load(s, file, &done) && !done);
        assert(s->world.players[1].spawned == (tick != 3));
    }
    assert(s->world.digest == digest && session_load(s, file, &done) && done);
    fclose(file);
    session_close(s);
}

int main(void) {
    Session *host = malloc(sizeof *host);
    TestStream *peer = calloc(1, sizeof *peer);
    assert(host && peer);
    steady_flight(host);
    drag_timeout(host);
    pending_action(host);
    recording_write_failure(host);
    departure(host, peer);
    memset(peer, 0, sizeof *peer);
    retry_movement(host, peer);
    session_close(host);
    memset(peer, 0, sizeof *peer);
    assert(demo_room(host, ROOM_SEED, false, ON_DEMAND, false));
    Input cut = {260, SURFACE_Y + 128, CUT, 1, 1, 0};
    assert(!session_input(host, -1, cut));
    assert(!session_input(host, PLAYERS, cut));
    assert(!session_input(host, 0, (Input){ROOM_W, 0, CUT, 1, 1, 0}));
    assert(!session_input(host, 0, (Input){0}));
    assert(session_input(host, 0, cut));
    assert(session_input(host, 1, (Input){64, 10, POUR_WATER, 1, 0, 0}));
    assert(!session_input(host, 2, (Input){64, 10, CUT, 1, 4, 0}));
    // An unhashed session must refuse recording without writing or consuming input.
    FILE *file = tmpfile();
    assert(file && !session_header(host, file, true) && !session_record(host, file));
    long written = ftell(file);
    assert(!written && !host->verified && !host->controls[0].accepted);
    fclose(file);
    for (int i = 1; i <= 6; ++i) {
        assert(session_seal(host) && session_input(host, 0, cut));
        const Frame *f = &session_view(host, UINT64_MAX)->frame;
        assert(!host->world.digest && !host->world.tile_hashes[sim_tile(cut.x, cut.y)]);
        assert(f->slots[0].action == (i == 1));
        assert(f->slots[1].op == (i <= 3 ? POUR_WATER : IDLE));
        assert(f->slots[1].radius == (i <= 3 ? 1 : 0));
        if (i != 4)
            stream_check(peer, host, 1);
        else
            assert(peer->client.state.frame.tick == 3);
    }
    assert(session_view(host, 6)->frame.tick == 4);
    assert(peer->client.state.frame.tick == 6);
    assert(session_view(host, 7)->frame.tick == 5 && session_view(host, 8)->frame.tick == 6);
    free(peer);
    session_close(host);
    free(host);
    return 0;
}
