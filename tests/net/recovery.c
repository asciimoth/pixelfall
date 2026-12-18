#include "net_enet.h"

#include <assert.h>
#include <stdlib.h>

typedef struct {
    Net net;
    Session *s;
} Replica;

static Replica open_room(uint16_t port, bool viewer) {
    Replica r = {.s = malloc(sizeof *r.s)};
    assert(r.s);
    if (viewer)
        session_init(r.s, ROOM_SEED);
    else
        session_init_headless(r.s, ROOM_SEED);
    assert(session_beam(r.s));
    assert(net_open(&r.net, port ? "127.0.0.1" : NULL, port, false, false, false));
    return r;
}

static void close_room(Replica *r) {
    net_close(&r->net);
    rigid_close(&r->s->world);
    free(r->s);
}

static void pump(Replica *r) {
    assert(net_pump(&r->net, r->s));
}

static void follow(Replica *host, Replica *peer) {
    Session *s = peer->s;
    do {
        pump(host);
        pump(peer);
        // With a stopped test clock there is no next live tick to piggyback
        // a dropped record. Repeat the latest batch until it arrives.
        if (peer->net.slot && peer->net.sync == NET_PLAYING && s->latest < host->s->verified)
            assert(net_broadcast(&host->net, host->s));
        assert(net_advance(&peer->net, s) != NET_FAILED);
    } while (!peer->net.slot || peer->net.sync != NET_PLAYING || s->verified < host->s->verified);
    assert(s->verified == host->s->verified && s->world.digest == host->s->world.digest);
}

static void step(Replica *host, Replica *observer) {
    assert(session_beam_demo(host->s) && session_seal(host->s));
    assert(net_broadcast(&host->net, host->s));
    follow(host, observer);
    assert(!observer->net.attempts);
}

static void detect_mismatch(Replica *host, Replica *peer) {
    Session *s = peer->s;
    uint64_t tick = s->verified, digest = s->verified_digest;
    const Snapshot *good = session_view(s, UINT64_MAX);
    while (!session_find(s, tick + 1)) {
        pump(peer);
        if (!session_find(s, tick + 1))
            assert(net_broadcast(&host->net, host->s));
    }
    assert(net_advance(&peer->net, s) == NET_WAITING && s->mismatch && s->world.tick == tick + 1);
    assert(s->verified == tick && s->verified_digest == digest);
    assert(session_view(s, UINT64_MAX) == good && good->frame.tick == tick);
    assert(peer->net.sync == NET_RESTORING && !net_input(&peer->net, (Input){.radius = 1}));
    assert(net_advance(&peer->net, s) == NET_WAITING);
    pump(peer);
    while (host->net.ready[peer->net.slot])
        pump(host);
}

static void diverge(Replica *host, Replica *observer, Replica *peer) {
    Session *s = peer->s;
    uint64_t tick = s->verified, repairs = peer->net.repairs;
    const Snapshot *good = session_view(s, UINT64_MAX);
    step(host, observer);
    if (tick == 109)
        assert(rigid_stats(&host->s->world).airborne);
    detect_mismatch(host, peer);
    // The host keeps advancing while this peer's checkpoint is in transit.
    for (int i = 0; i < MAX_BATCH + 1; ++i)
        step(host, observer);
    assert(session_view(s, UINT64_MAX) == good && good->frame.tick == tick);
    while (peer->net.sync != NET_CATCHING_UP) {
        pump(host);
        pump(peer);
    }
    assert(s->start == tick + 1 && !s->mismatch && peer->net.target == host->s->verified);
    assert(!net_input(&peer->net, (Input){.radius = 1}));
    follow(host, peer);
    assert(peer->net.repairs >= repairs + 2);
}

static void expired_gap(void) {
    Replica host = open_room(0, false);
    Replica peer = open_room(host.net.host->address.port, false);
    follow(&host, &peer);
    // A live batch carries only the last three ticks. Request tick one
    // while it still fits in the receive window.
    for (int i = 0; i < 4; ++i)
        assert(session_seal(host.s));
    while (!peer.net.requested) {
        assert(net_broadcast(&host.net, host.s));
        pump(&peer);
    }
    assert(peer.net.requested == 1 && peer.s->latest == 4);
    // Delay service on the host until the requested record is gone. No
    // further live batch arrives to tell the peer that it fell behind.
    while (host.s->verified <= HISTORY)
        assert(session_seal(host.s));
    while (peer.net.sync == NET_PLAYING) {
        pump(&host);
        pump(&peer);
    }
    assert(peer.net.sync == NET_RESTORING && !peer.s->expired && !peer.s->verified);
    follow(&host, &peer);
    assert(peer.s->start == HISTORY + 1 && peer.net.attempts == 1);
    close_room(&peer);
    close_room(&host);
}

static void persistent_failure(void) {
    Replica host = open_room(0, false);
    Replica peer = open_room(host.net.host->address.port, true);
    follow(&host, &peer);
    sim_write(&peer.s->world, 160, 210, NEW_FIRE);
    assert(session_seal(host.s) && net_broadcast(&host.net, host.s));
    // Corrupt every replacement after the original tick was sealed.
    host.s->world.digest ^= 1;
    detect_mismatch(&host, &peer);
    while (net_pump(&peer.net, peer.s))
        pump(&host);
    assert(host.net.generation[1] == 3 && peer.s->mismatch && !peer.s->verified);
    assert(session_view(peer.s, UINT64_MAX)->frame.tick == 0);
    close_room(&peer);
    close_room(&host);
}

int main(void) {
    Replica host = open_room(0, false);
    uint16_t port = host.net.host->address.port;
    assert(port);
    Replica observer = open_room(port, false);
    follow(&host, &observer);
    assert(observer.net.slot == 1);
    // Join during the burn, before the scripted fracture at tick 80.
    for (int i = 0; i < 78; ++i)
        step(&host, &observer);
    Replica peer = open_room(port, true);
    follow(&host, &peer);
    assert(peer.net.slot == 2 && peer.s->start == 78);
    step(&host, &observer);
    follow(&host, &peer);

    // Lose confirmation of a cut on the exact tick the local mask diverges.
    Input cut = {300, SURFACE_Y + 127, CUT, 2, 1, 0};
    do {
        assert(net_input(&peer.net, cut));
        pump(&host);
    } while (!host.s->controls[2].latest.action);
    rigid_cut(&peer.s->world, 490, SURFACE_Y + 33, 1);
    assert(rigid_stats(&peer.s->world).masks != rigid_stats(&host.s->world).masks);
    diverge(&host, &observer, &peer);
    assert(peer.net.accepted == 1 && host.s->controls[2].accepted == 1);
    // A delayed sample from before repair cannot act on the new state.
    cut.action = 2;
    --peer.net.generation[2];
    assert(net_input(&peer.net, cut));
    ++peer.net.generation[2];
    pump(&host);
    assert(!host.s->controls[2].latest.action);
    do {
        assert(net_input(&peer.net, cut));
        pump(&host);
    } while (!host.s->controls[2].latest.action);
    while (host.s->verified < 109) {
        step(&host, &observer);
        follow(&host, &peer);
        assert(session_view(peer.s, UINT64_MAX)->frame.slots[2].action ==
               (peer.s->verified == 94 ? 2u : 0u));
    }

    // A changed fire lifetime in the grid while fragments eject water.
    sim_write(&peer.s->world, 160, 210, NEW_FIRE);
    diverge(&host, &observer, &peer);
    assert(peer.net.accepted == 2);

    // A complete window of verified play renews the retry budget.
    while (peer.s->verified - peer.s->start < HISTORY) {
        step(&host, &observer);
        follow(&host, &peer);
    }

    // Keep the connection serviced while the simulation stalls past retention.
    uint64_t last = peer.s->verified;
    for (int i = 0; i <= HISTORY; ++i) {
        step(&host, &observer);
        pump(&peer);
    }
    while (peer.net.sync == NET_PLAYING) {
        assert(net_broadcast(&host.net, host.s));
        pump(&peer);
    }
    assert(peer.net.sync == NET_RESTORING && peer.s->verified == last);
    // Send a correctly compressed checkpoint with a wrong simulation digest.
    // The peer must keep its old view until it verifies the replacement.
    const Snapshot *good = session_view(peer.s, UINT64_MAX);
    host.s->world.digest ^= 1;
    while (host.net.ready[2])
        pump(&host);
    host.s->world.digest ^= 1;
    while (peer.net.attempts == 1) {
        pump(&peer);
        if (peer.net.attempts == 1)
            pump(&host);
    }
    assert(peer.net.attempts == 2 && peer.net.sync == NET_RESTORING);
    assert(session_view(peer.s, UINT64_MAX) == good && peer.s->verified == last);
    follow(&host, &peer);
    assert(peer.s->start == last + HISTORY + 1 && peer.net.accepted == 2);
    step(&host, &observer);
    follow(&host, &peer);
    // END can follow a checkpoint before the host has seen READY. GAP uses
    // another channel and could overtake READY, so wait for the host's target.
    sim_write(&peer.s->world, 160, 210, NEW_FIRE);
    step(&host, &observer);
    detect_mismatch(&host, &peer);
    step(&host, &observer);
    assert(net_finish(&host.net, host.s->verified));
    while (!peer.net.ending)
        pump(&peer);
    assert(peer.net.sync == NET_WAIT_TARGET && !peer.net.requested);
    follow(&host, &peer);
    assert(peer.s->verified == peer.net.end_tick);
    close_room(&peer);
    close_room(&observer);
    close_room(&host);
    expired_gap();
    persistent_failure();
    return 0;
}
