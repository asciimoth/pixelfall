#include "net/link.h"

#include "session.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

// Send overlapping live records through the same fault schedule as the UDP
// relay. Reliable repairs may arrive after all the newer live packets.
static void deliver(Session *host, Session *peer, uint64_t first, int count, unsigned copies) {
    const Record *records[MAX_BATCH];
    for (int i = 0; i < count; ++i)
        records[i] = session_find(host, first + i);
    uint8_t packet[BATCH_BYTES];
    size_t size = session_pack(packet, records, count);
    assert(size);
    for (unsigned i = 0; i < copies; ++i)
        assert(session_receive_batch(peer, packet, size));
}

static void painted_room(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    Snapshot *reference = malloc(sizeof *reference);
    assert(host && peer && reference);
    session_init_headless(host, ROOM_SEED);
    session_init(peer, ROOM_SEED);
    World *w = &host->world;
    memset(w->cells, AIR, CELLS);
    assert(sim_restore(w, ROOM_SEED, 0));
    enum { FLOOR = ROOM_H - TILE };
    for (int x = 0; x < ROOM_W; ++x)
        for (int y = FLOOR; y < FLOOR + 8; ++y)
            sim_write(w, x, y, ROCK);
    for (int x = 16; x < ROOM_W; x += 32)
        assert(rigid_spawn(w, (Input){x, FLOOR - 4, SPAWN_BOX, 8, 1, 0}));
    sim_stain(w, 16, FLOOR - 4);
    sim_stain(w, 63, FLOOR);
    assert(session_seal(host));
    size_t size;
    uint8_t *data = session_checkpoint(host, &size);
    assert(data && size < CELLS && session_join(peer, data, size));
    free(data);
    const Snapshot *initial = session_view(peer, UINT64_MAX);
    assert(session_texel(initial, 16, FLOOR - 4) == BLOOD_INK);
    assert(session_texel(initial, 63, FLOOR) == BLOOD_INK);

    enum { TICKS = 210 };
    typedef struct {
        uint64_t tick;
        unsigned due_us, copies;
    } Packet;
    Packet packets[TICKS];
    int queued = 0;
    Link link = {.seed = 22};
    Profile wifi = {.rtt_ms = 20, .jitter_ms = 5, .loss_per_mille = 20, .disrupt = true};
    for (int i = 1; i <= TICKS; ++i) {
        Input inputs[PLAYERS] = {
            {100 + i * 14, FLOOR + 3, PAINT, 2, 0, 0},
            {16 + 32 * (i % 100), FLOOR - 4, SPRAY, 2, i, 0},
            {ROOM_W - 1 - i * 9, FLOOR - 20, POUR_BLOOD, 2, 0, 0},
            {i * 4, 64, BUILD_WOOD, 4, 0, 0},
            {i * 4, 64, PAINT, 2, 0, 0},
        };
        if (i == 180)
            inputs[4] = (Input){48, FLOOR - 4, CUT, 8, 1, 0};
        for (int slot = 0; slot < PLAYERS; ++slot)
            assert(session_input(host, slot, inputs[slot]));
        assert(session_seal(host));
        unsigned sent = i * 1000000 / HZ;
        Delivery d = link_schedule(&link, wifi, sent / 1000);
        if (!d.copies)
            continue;
        // The host retains the whole trace, so only queue the tick and deadline.
        Packet packet = {w->tick, sent + d.delay_us, d.copies};
        int at = queued++;
        while (at && packets[at - 1].due_us > packet.due_us) {
            packets[at] = packets[at - 1];
            --at;
        }
        packets[at] = packet;
    }
    bool reordered = false, duplicated = false;
    for (int i = 0; i < queued; ++i) {
        Packet p = packets[i];
        reordered |= p.tick < peer->latest;
        duplicated |= p.copies > 1;
        int count = p.tick - peer->start;
        if (count > 3)
            count = 3;
        deliver(host, peer, p.tick + 1 - count, count, p.copies);
    }
    assert(link.lost && link.burst && link.outage && reordered && duplicated);
    int repairs = 0;
    while (peer->verified < w->tick) {
        if (!session_find(peer, peer->verified + 1)) {
            int count = w->tick - peer->verified;
            deliver(host, peer, peer->verified + 1, count < MAX_BATCH ? count : MAX_BATCH, 1);
            ++repairs;
        }
        assert(session_advance(peer));
        if (peer->verified % 20 == 0 || peer->verified + DELAY >= w->tick) {
            // Check the incremental view against an independent full redraw.
            const Snapshot *v = session_view(peer, UINT64_MAX);
            memcpy(reference->cells, peer->world.cells, CELLS);
            rigid_draw(&peer->world, reference->cells, &reference->overlay);
            assert(!memcmp(v->cells, reference->cells, CELLS));
            assert(!memcmp(&v->overlay, &reference->overlay, sizeof v->overlay));
        }
    }
    assert(repairs >= 2 && peer->world.digest == w->digest);
    assert(!memcmp(w->wall, peer->world.wall, CELLS));
    memcpy(reference->cells, w->cells, CELLS);
    rigid_draw(w, reference->cells, &reference->overlay);
    const Snapshot *last = session_view(peer, UINT64_MAX);
    assert(!memcmp(last->cells, reference->cells, CELLS));
    assert(!memcmp(&last->overlay, &reference->overlay, sizeof last->overlay));
    assert(session_texel(last, 820, 64) == BRUSH_INK);
    assert(!rigid_marked(last->overlay.foreground, 48, FLOOR - 4));
    rigid_close(w);
    rigid_close(&peer->world);
    free(reference);
    free(peer);
    free(host);
}

int main(void) {
    Link a = {.seed = 22}, b = a;
    Profile wifi = {.rtt_ms = 5, .jitter_ms = 5};
    Profile lossy = wifi;
    lossy.loss_per_mille = 10;
    unsigned min = 7500, max = 0;
    for (int i = 1; i <= 150; ++i) {
        Delivery clean = link_schedule(&a, wifi, 0);
        Delivery noisy = link_schedule(&b, lossy, 0);
        assert(clean.copies == 1 && clean.delay_us >= 2500 && clean.delay_us < 7500);
        if (clean.delay_us < min)
            min = clean.delay_us;
        if (clean.delay_us > max)
            max = clean.delay_us;
        if (i == 25 || i == 128)
            assert(!noisy.copies);
        else
            assert(noisy.copies == 1 && noisy.delay_us == clean.delay_us);
    }
    assert(max - min > 4000 && b.lost == 2);
    assert(!link_schedule(&a, (Profile){.loss_per_mille = 1000}, 0).copies);

    Link link = {0};
    Profile disrupted = {.rtt_ms = 20, .disrupt = true};
    for (int i = 1; i <= 66; ++i) {
        Delivery d = link_schedule(&link, disrupted, 0);
        if (i >= 60 && i < 66)
            assert(!d.copies);
        else {
            assert(d.copies == (i == 45 ? 2u : 1u));
            assert(d.delay_us == (i == 30 ? 60000u : 10000u));
        }
    }
    assert(link_schedule(&link, disrupted, 2899).copies == 1);
    assert(!link_schedule(&link, disrupted, 2900).copies);
    assert(!link_schedule(&link, disrupted, 3149).copies);
    assert(link_schedule(&link, disrupted, 3150).copies == 1);
    assert(link.outage == 2 && link.burst == 6);
    painted_room();
    return 0;
}
