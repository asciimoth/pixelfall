#include "net_enet.h"
#include "frontier.h"
#include "map_worker.h"
#include "../stream_check.h"

// Exercise the real compressed, ordered channel without client sessions.
static void follow(Net *host, Session *s, Net *peer) {
    do {
        assert(net_pump(host, s) && net_pump(peer, NULL));
    } while (!peer->slot || peer->streams[0]->state.frame.tick < s->verified ||
             host->outstanding[peer->slot]);
    const Snapshot *v = s->frontier ? frontier_view(s, peer->slot) : session_view(s, UINT64_MAX);
    check_view(peer->streams[0], v, peer->slot);
}

static void stalled_viewer(Session *s) {
    Net host, observer, stalled;
    assert(session_init(s, ROOM_SEED));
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
    session_close(s);
}

static void reconnect(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(frontier_open(s));
    // Keep the host far enough east to give the client a separate solver.
    s->world.players[0] =
        (Player){.spawned = true, .flying = true, .x = 3000 * SUBCELL, .y = 500 * SUBCELL};
    assert(session_input(s, 0, (Input){.radius = 1}) && session_seal(s));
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
        World *remote = frontier_world(s, 1);
        assert(remote != &s->world);
        if (!i) {
            // Send a signed stamp over ENet once the western sky is installed.
            for (int t = 0; t < LOAD_TICKS; ++t)
                assert(session_seal(s));
            assert(net_input(&peer, (Input){-32, 390, BUILD_ROCK, 3, 2, 0}));
            while (host.samples[1] < 2)
                assert(net_pump(&host, s));
            assert(session_seal(s));
            net_broadcast(&host, s);
            follow(&host, s, &peer);
            assert(peer.streams[0]->state.accepted == 2);
        }
        // The next connection reuses the slot and gets the edited tile.
        int x = -32 - remote->origin.x, y = 390 - remote->origin.y;
        assert(!remote->activity.wait[sim_tile(x, y)] && sim_at(remote, x, y) == ROCK);
        const StreamView *view = peer.streams[0];
        assert(stream_contains(view->state.live, x / TILE, y / TILE));
        assert(view->tiles[stream_index(x / TILE, y / TILE)].cells[sim_index(x, y)] == ROCK);
        net_close(&peer);
        while (host.streams[1])
            assert(net_pump(&host, s));
        assert(!host.samples[1] && !s->controls[1].accepted && !s->controls[1].latest.radius);
    }
    net_close(&host);
    session_close(s);
}

int main(void) {
    Session *s = malloc(sizeof *s);
    assert(s);
    stalled_viewer(s);
    reconnect(s);
    free(s);
    return 0;
}
