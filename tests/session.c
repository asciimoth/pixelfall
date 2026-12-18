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

static void batches(Session *host, Session *peer) {
    session_init_headless(host, ROOM_SEED);
    session_init_headless(peer, ROOM_SEED);
    const Record *records[MAX_BATCH];
    for (int i = 0; i < MAX_BATCH; ++i) {
        for (int slot = 0; slot < PLAYERS; ++slot)
            assert(session_input(host, slot, (Input){i, slot, PAINT, 1, i + 1, 0}));
        records[i] = session_seal(host);
        assert(records[i]);
    }
    uint8_t data[BATCH_BYTES];
    assert(!session_pack(data, records, 0) && !session_pack(data, records, MAX_BATCH + 1));
    size_t n = session_pack(data, records, MAX_BATCH);
    assert(n == BATCH_BYTES);
    for (size_t i = 0; i < n; ++i)
        assert(!session_receive_batch(peer, data, i));
    assert(!session_receive_batch(peer, data, n + 1));
    data[10] = 0; // Cannot reuse attributes from an earlier packet.
    assert(!session_receive_batch(peer, data, n));
    data[10] = data[9];
    data[9] = 1; // Changed mask includes absent slots.
    assert(!session_receive_batch(peer, data, n));
    data[9] = data[10];
    frame_put(data, UINT64_MAX, 8);
    assert(!session_receive_batch(peer, data, n));
    frame_put(data, 1, 8);
    // No valid prefix of a rejected packet may advance the receive window.
    assert(!peer->latest && !session_find(peer, 1));
    assert(deliver(peer, records[MAX_BATCH - 1]));
    data[n - 1] ^= 1;
    assert(!session_receive_batch(peer, data, n) && !session_find(peer, 1));
    data[n - 1] ^= 1;
    assert(session_receive_batch(peer, data, n));
    for (int i = 0; i < MAX_BATCH; ++i) {
        const Record *r = session_find(peer, i + 1);
        assert(r && !memcmp(r->bytes, records[i]->bytes, RECORD_BYTES));
        assert(session_advance(peer));
    }
    data[n - 1] ^= 1;
    assert(!session_receive_batch(peer, data, n));
    assert(peer->verified == MAX_BATCH && host->world.digest == peer->world.digest);

    // Two held samples, one empty tick after timeout, then one returning brush.
    // Its attributes still belong to the same packet even across an empty tick.
    for (int i = 0; i < 4; ++i) {
        if (i == 3)
            assert(session_input(host, 0, (Input){42, 30, PAINT, 1, 0, 0}));
        records[i] = session_seal(host);
        assert(records[i]);
    }
    n = session_pack(data, records, 4);
    assert(n == 9 + 4 * 10 + PLAYERS * INPUT_BYTES + (PLAYERS + 1) * 4);
    assert(!session_receive_batch(peer, data, n + 1) && peer->latest == MAX_BATCH);
    assert(session_receive_batch(peer, data, n));
    for (int i = 0; i < 4; ++i) {
        const Record *r = session_find(peer, records[i]->tick);
        assert(r && !memcmp(r->bytes, records[i]->bytes, records[i]->bytes[0] + 9));
        assert(session_advance(peer));
    }
    assert(peer->world.digest == host->world.digest);

    // A complete batch one tick beyond retention needs a new checkpoint.
    // Truncation is a protocol error, even if the tick range also expired.
    uint64_t last = peer->verified + HISTORY;
    frame_put(data, last - 2, 8);
    assert(!session_receive_batch(peer, data, n) && peer->expired);
    assert(!session_receive_batch(peer, data, n - 1) && !peer->expired);
    assert(peer->latest == peer->verified && !session_find(peer, last - 2));
    frame_put(data, last - 3, 8);
    assert(session_receive_batch(peer, data, n) && !peer->expired);
    assert(peer->latest == last && session_find(peer, last));
}

int main(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    assert(host && peer);
    batches(host, peer);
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
