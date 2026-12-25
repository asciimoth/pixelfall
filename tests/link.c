#include "stream_check.h"
#include "demo.h"
#include "net/link.h"

#include "session.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void painted_room(void) {
    Session *host = malloc(sizeof *host);
    TestStream *peer = calloc(1, sizeof *peer);
    Snapshot *reference = malloc(sizeof *reference);
    assert(host && peer && reference);
    assert(session_init_room(host, ROOM_SEED, false, RESIDENT, true));
    World *w = &host->world;
    memset(w->cells, AIR, CELLS);
    assert(demo_restore(w, ROOM_SEED, 0));
    w->textures = demo_textures();
    enum { FLOOR = ROOM_H - TILE };
    for (int x = 0; x < ROOM_W; ++x)
        for (int y = FLOOR; y < FLOOR + 8; ++y)
            sim_write(w, x, y, ROCK);
    for (int x = 16; x < ROOM_W; x += 32)
        assert(rigid_spawn(w, (Input){x, FLOOR - 4, SPAWN_BOX(8), 8, 1, 0}));
    sim_stain(w, 16, FLOOR - 4, BLOOD);
    sim_stain(w, 63, FLOOR, BLOOD);
    w->players[0] =
        (Player){.spawned = true, .flying = true, .x = 240 * SUBCELL, .y = (FLOOR - 50) * SUBCELL};
    session_start(host);
    assert(session_seal(host));
    const StreamView *initial = stream_check(peer, host, 0);
    assert(stream_texel(&initial->tiles[stream_index(0, FLOOR / TILE - 1)],
                        sim_index(16, FLOOR - 4)) == BLOOD_INK);
    assert(stream_texel(&initial->tiles[stream_index(0, FLOOR / TILE)], sim_index(63, FLOOR)) ==
           BLOOD_INK);

    enum { TICKS = 210 };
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
        // ENet delivers reliably in order. Coalesce unsent ticks while
        // the link is blocked, including the cut during the outage.
        if (!d.copies && i != TICKS)
            continue;
        stream_check(peer, host, 0);
        if (i % 20 == 0 || i == TICKS) {
            const Snapshot *v = session_view(host, UINT64_MAX);
            memcpy(reference->cells, w->cells, CELLS);
            rigid_draw(w, reference->cells, &reference->overlay);
            assert(!memcmp(v->cells, reference->cells, CELLS));
            assert(rigid_overlay_equal(&v->overlay, &reference->overlay));
            reference->origin = w->origin;
            reference->frame = v->frame;
            check_tiles(&peer->client, reference);
        }
    }
    assert(link.lost && link.burst && link.outage);
    const Snapshot *last = session_view(host, UINT64_MAX);
    assert(session_texel(last, 820, 64) == BRUSH_INK);
    assert(!rigid_marked(last->overlay.foreground, 48, FLOOR - 4));
    rigid_close(w);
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
