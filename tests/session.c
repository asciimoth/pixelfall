#include "session.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static bool deliver(Session *peer, const Record *record) {
    return session_receive(peer, record->bytes, record->bytes[0] + 9);
}

// The caller retries a discrete action with fresh movement until it sees the
// verified frame. Changing direction during that wait must not stall the peer.
static void retry_movement(Session *host, Session *peer) {
    session_init(host, ROOM_SEED);
    session_init(peer, ROOM_SEED);
    Input toggle = {.radius = 1, .tool = TOGGLE_FLIGHT, .action = 1};
    assert(session_input(host, 1, toggle));
    for (int t = 1; t <= 6; ++t) {
        toggle.controls = t <= 4 ? MOVE_UP : t == 5 ? MOVE_DOWN : 0;
        assert(session_input(host, 1, toggle));
        const Record *r = session_seal(host);
        assert(r && deliver(peer, r) && session_advance(peer));
        const Snapshot *v = session_view(peer, UINT64_MAX);
        const Player *p = &v->players[1];
        assert(v->frame.slots[1].action == (t == 1));
        assert(v->frame.slots[1].controls == toggle.controls);
        assert(p->flying && p->vy == (t <= 4 ? -24 : t == 5 ? 24 : 0));
    }
}

int main(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    assert(host && peer);
    retry_movement(host, peer);
    session_init(host, ROOM_SEED);
    session_init(peer, ROOM_SEED);
    Input cut = {260, SURFACE_Y + 128, CUT, 1, 1, 0};
    assert(!session_input(host, -1, cut));
    assert(!session_input(host, PLAYERS, cut));
    assert(!session_input(host, 0, (Input){ROOM_W, 0, CUT, 1, 1, 0}));
    assert(!session_input(host, 0, (Input){0}));
    assert(session_input(host, 0, cut));
    assert(session_input(host, 1, (Input){64, 10, POUR_WATER, 1, 0, 0}));
    assert(!session_input(host, 2, (Input){64, 10, CUT, 1, 4, 0}));
    for (int i = 1; i <= 6; ++i) {
        const Record *r = session_seal(host);
        assert(r && session_input(host, 0, cut));
        Frame f;
        assert(frame_decode(&f, r->bytes + 1, r->bytes[0]));
        assert(f.slots[0].action == (i == 1));
        assert(f.slots[1].tool == (i <= 3 ? POUR_WATER : IDLE));
        assert(f.slots[1].radius == (i <= 3 ? 1 : 0));
        if (i != 4)
            assert(deliver(peer, r) && deliver(peer, r));
    }
    assert(session_view(host, 6)->frame.tick == 4);
    for (int i = 0; i < 3; ++i)
        assert(session_advance(peer));
    assert(!session_advance(peer));
    assert(session_view(peer, 20)->frame.tick == 3);
    Record gap = *session_find(host, 4);
    assert(deliver(peer, &gap));
    gap.bytes[gap.bytes[0] + 1] ^= 1;
    assert(!deliver(peer, &gap));
    for (int i = 0; i < 3; ++i)
        assert(session_advance(peer));
    assert(host->world.digest == peer->world.digest);
    assert(session_view(peer, 7)->frame.tick == 5 && session_view(peer, 8)->frame.tick == 6);
    for (int i = 0; i <= HISTORY; ++i)
        assert(session_seal(host));
    assert(!session_find(host, 7));
    assert(deliver(peer, session_find(host, 6 + HISTORY)));
    assert(!deliver(peer, session_find(host, host->world.tick)));
    session_init(peer, ROOM_SEED);
    session_init(host, ROOM_SEED);
    for (int i = 0; i < 3; ++i) {
        const Record *r = session_seal(host);
        assert(r && deliver(peer, r) && session_advance(peer));
    }
    Record bad = *session_seal(host);
    bad.bytes[bad.bytes[0] + 1] ^= 1;
    assert(deliver(peer, &bad));
    assert(!session_advance(peer));
    assert(session_view(peer, 9)->frame.tick == 3);
    assert(!session_seal(peer));
    free(peer);
    free(host);
    return 0;
}
