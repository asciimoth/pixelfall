#include "stream_check.h"
#include "session.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

// The caller retries a discrete action with fresh movement until it sees the
// verified frame. Changing direction during that wait must not stall the peer.
static void retry_movement(Session *host, TestStream *peer) {
    assert(session_init(host, ROOM_SEED));
    Input toggle = {.radius = 1, .tool = TOGGLE_FLIGHT, .action = 1};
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

int main(void) {
    Session *host = malloc(sizeof *host);
    TestStream *peer = calloc(1, sizeof *peer);
    assert(host && peer);
    retry_movement(host, peer);
    session_close(host);
    memset(peer, 0, sizeof *peer);
    assert(session_init(host, ROOM_SEED));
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
