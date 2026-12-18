#include "net_enet.h"
#include "../stream_check.h"

// Exercise the real compressed, ordered channel without client sessions.
static void follow(Net *host, Session *s, Net *peer) {
    do {
        assert(net_pump(host, s) && net_pump(peer, NULL));
    } while (!peer->slot || peer->streams[0]->state.frame.tick < s->verified ||
             host->outstanding[peer->slot]);
    check_view(peer->streams[0], session_view(s, UINT64_MAX), peer->slot);
}

static void stalled_viewer(Session *s) {
    Net host, observer, stalled;
    session_init(s, ROOM_SEED);
    assert(session_beam(s));
    assert(net_open(&host, NULL, 0, false, false, BEAM_SCRIPT));
    uint16_t port = host.host->address.port;
    assert(port && net_open(&observer, "127.0.0.1", port, false, false, BEAM_SCRIPT));
    follow(&host, s, &observer);
    assert(observer.slot == 1 && !net_input(&observer, (Input){.radius = 1}));
    for (int i = 1; i <= 120; ++i) {
        assert(session_beam_demo(s) && session_seal(s));
        net_broadcast(&host, s);
        if (i % 2 == 0)
            follow(&host, s, &observer);
        if (i == 78) {
            // Join during the burn and stop servicing this connection.
            assert(net_open(&stalled, "127.0.0.1", port, false, false, BEAM_SCRIPT));
            follow(&host, s, &stalled);
            assert(stalled.slot == 2);
        }
    }
    assert(stalled.streams[0]->state.frame.tick == 78);
    assert(host.outstanding[2] == 3 && host.streams[2]->state.frame.tick == 84);
    assert(!observer.streams[0]->state.accepted && s->controls[1].accepted == 2);
    // Force the final view through a full queue on an odd tick.
    assert(session_beam_demo(s) && session_seal(s) && net_finish(&host, s));
    while (!observer.ending || !stalled.ending) {
        assert(net_pump(&host, s));
        assert(net_pump(&observer, NULL) && net_pump(&stalled, NULL));
    }
    check_view(observer.streams[0], session_view(s, UINT64_MAX), 1);
    check_view(stalled.streams[0], session_view(s, UINT64_MAX), 2);
    net_close(&stalled);
    net_close(&observer);
    net_close(&host);
    rigid_close(&s->world);
}

static void reconnect(Session *s) {
    Net host, peer;
    session_init(s, ROOM_SEED);
    assert(net_open(&host, NULL, 0, false, false, INTERACTIVE));
    for (int i = 0; i < 2; ++i) {
        assert(net_open(&peer, "127.0.0.1", host.host->address.port, false, false, INTERACTIVE));
        follow(&host, s, &peer);
        assert(peer.slot == 1 && !peer.streams[0]->state.accepted);
        Input toggle = {.radius = 1, .tool = TOGGLE_FLIGHT, .action = 1};
        assert(net_input(&peer, toggle));
        while (!host.samples[1])
            assert(net_pump(&host, s));
        assert(session_seal(s));
        net_broadcast(&host, s);
        follow(&host, s, &peer);
        assert(peer.streams[0]->state.accepted == 1);
        assert(peer.streams[0]->state.players[1].flying == (i == 0));
        net_close(&peer);
        while (host.streams[1])
            assert(net_pump(&host, s));
        assert(!host.samples[1] && !s->controls[1].accepted && !s->controls[1].latest.radius);
    }
    net_close(&host);
}

int main(void) {
    Session *s = malloc(sizeof *s);
    assert(s);
    stalled_viewer(s);
    reconnect(s);
    free(s);
    return 0;
}
