#include "demo.h"
#include "rigid.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static World *empty(void) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_resume_assets(w, 0, 0, (Activity){0}, demo_textures()));
    return w;
}

static void release(World *w) {
    rigid_close(w);
    free(w);
}

static PieceInfo piece(World *w, int i) {
    PieceInfo p;
    assert(rigid_piece(w, i, &p));
    return p;
}

static void step(World *w) {
    assert(sim_step(w, &(Frame){.tick = w->tick + 1}, false));
}

// No other liquid sources in these rooms. Check every unit, including drops
// displaced by a moving fragment.
static void conserved(World *w, PieceInfo original) {
    unsigned units = rigid_stats(w).airborne;
    PieceInfo p;
    for (int i = 0; rigid_piece(w, i, &p); ++i) {
        assert(p.liquid == original.liquid);
        units += p.volume;
    }
    for (int t = 0; t < TILES; ++t)
        for (int c = WATER; c <= OIL; ++c) {
            int count = w->liquids[t][c];
            assert(!count || c == original.liquid);
            units += count;
        }
    assert(units == original.volume);
}

static void spawn(void) {
    World *w = empty();
    unsigned kinds = 0;
    for (int r = 1; r <= MAX_RADIUS; ++r) {
        Input in = {20 * r, 80, SPAWN_BARREL(r), r, 1, 0};
        assert(rigid_spawn(w, in));
        PieceInfo p = piece(w, r - 1);
        assert(material_liquid(demo_materials(), p.liquid) && p.volume == 10 * p.pixels);
        kinds |= 1u << p.liquid;
        assert(rigid_spawn(w, in)); // No reservoir for blocked placements.
    }
    assert(kinds == ((1u << WATER) | (1u << OIL) | (1u << BLOOD)));
    for (int i = 0; i < 20; ++i)
        step(w);
    assert(rigid_stats(w).bodies == MAX_RADIUS && !w->active);
    for (int i = 0; i < MAX_RADIUS; ++i) {
        PieceInfo p = piece(w, i);
        assert(!p.revision && p.volume == 10 * p.pixels);
    }
    release(w);
}

static void pinhole(void) {
    World *w = empty();
    for (int x = 62; x <= 66; ++x)
        sim_write(w, x, 64, ROCK);
    assert(rigid_spawn(w, (Input){64, 60, SPAWN_BARREL(1), 1, 1, 0}));
    PieceInfo p = piece(w, 0);
    assert(p.pixels == 48 && w->transfers.added == p.pixels + p.volume);
    rigid_edit(w, 67, 60, ERASE);
    sim_write(w, 67, 60, ROCK);
    for (int i = 0; i < 60; ++i) {
        step(w);
        assert(piece(w, 0).volume == p.volume && sim_at(w, 67, 60) == ROCK);
    }
    RigidSave *save = rigid_save(w);
    assert(save);
    sim_write(w, 67, 60, AIR);
    for (int i = 0; i < 120; ++i) {
        unsigned before = piece(w, 0).volume;
        step(w);
        conserved(w, p);
        if (piece(w, 0).volume != before) {
            assert(sim_at(w, 67, 60) == p.liquid);
            assert(piece(w, 0).volume == before - 1);
        }
    }
    unsigned narrow = piece(w, 0).volume;
    assert(narrow && narrow < p.volume);
    assert(rigid_restore(w, save));
    free(save);
    sim_write(w, 67, 60, AIR);
    rigid_edit(w, 67, 59, ERASE);
    rigid_edit(w, 67, 61, ERASE);
    for (int i = 0; i < 2400 && piece(w, 0).volume; ++i) {
        step(w);
        conserved(w, p);
        if (i == 119)
            assert(piece(w, 0).volume < narrow);
    }
    assert(!piece(w, 0).volume);
    rigid_edit(w, 66, 60, ERASE);
    for (int i = 0; i < 20; ++i) {
        step(w);
        conserved(w, p);
        assert(!piece(w, 0).volume);
    }
    release(w);
}

static void split(void) {
    World *w = empty();
    for (int x = 59; x <= 68; ++x)
        sim_write(w, x, 64, ROCK);
    assert(rigid_spawn(w, (Input){64, 58, SPAWN_BARREL(8), 8, 1, 0}));
    PieceInfo p = piece(w, 0);
    // A hole in the lid must overflow even after its first drop fills it.
    rigid_edit(w, 64, 52, CUT);
    for (int i = 0; i < 45; ++i) {
        step(w);
        conserved(w, p);
    }
    unsigned left = piece(w, 0).volume;
    assert(left && left + 1 < p.volume);
    for (int y = 52; y < 64; ++y)
        for (int x = 63; x <= 64; ++x)
            rigid_edit(w, x, y, CUT);
    // Check the split before the next leak pass can spend either share.
    assert(rigid_prepare(w, &(Frame){0}));
    PieceInfo a = piece(w, 0), b = piece(w, 1);
    assert(a.pixels == b.pixels && a.volume == left / 2 && b.volume == left - a.volume);
    for (int i = 0; i < 30; ++i) {
        step(w);
        conserved(w, p);
    }
    assert(piece(w, 0).volume < a.volume && piece(w, 1).volume < b.volume);
    // Split just the left half again.
    for (int x = 59; x <= 62; ++x)
        rigid_edit(w, x, 55, CUT);
    step(w);
    assert(rigid_stats(w).bodies == 3);
    conserved(w, p);
    RigidSave *save = rigid_save(w);
    assert(save);
    size_t size = rigid_checkpoint_size(w);
    uint8_t *data = malloc(size);
    assert(data && rigid_encode(w, data, size));
    World *peer = empty();
    memcpy(peer->cells, w->cells, CELLS);
    memcpy(peer->ages, w->ages, CELLS);
    assert(sim_restore_assets(peer, w->seeds.game, w->tick, w->activity, w->textures));
    // Corrupt just the hidden state in the first piece record.
    uint8_t *first =
        data + 48 + 18 * PLAYERS + TILES * (17 + 8 * TILE) + 17 * frame_get(data + 8, 4);
    first[30] = GRAIN;
    assert(!rigid_decode(peer, data, size));
    first[30] = p.liquid;
    frame_put(first + 31, p.volume + 1, 2);
    assert(!rigid_decode(peer, data, size));
    frame_put(first + 31, piece(w, 0).volume, 2);
    assert(rigid_decode(peer, data, size) && peer->digest == w->digest);
    free(data);
    for (int i = 0; i < 30; ++i) {
        step(w);
        assert(sim_step(peer, &(Frame){.tick = peer->tick + 1}, true));
        assert(w->digest == peer->digest);
        conserved(w, p);
    }
    assert(rigid_restore(w, save));
    free(save);
    for (int i = 0; i < 30; ++i)
        step(w);
    assert(w->digest == peer->digest);
    release(peer);
    release(w);
}

static void many_leaks(void) {
    enum { COUNT = 70 };
    World *w = empty();
    unsigned before[COUNT];
    for (int i = 0; i < COUNT; ++i) {
        int x = 5 + 9 * i;
        assert(rigid_spawn(w, (Input){x, 60, SPAWN_BARREL(1), 1, 1, BACKGROUND_PROP}));
        before[i] = piece(w, i).volume;
        for (int y = 56; y < 64; ++y)
            rigid_edit(w, x + 2, y, ERASE);
        for (int y = 58; y < 62; ++y)
            rigid_edit(w, x + 3, y, ERASE);
    }
    bool simultaneous = false;
    for (int tick = 0; tick < 60; ++tick) {
        step(w);
        int changed = 0;
        for (int i = 0; i < COUNT; ++i) {
            unsigned volume = piece(w, i).volume;
            changed += volume != before[i];
            assert(before[i] - volume <= 3);
            before[i] = volume;
        }
        simultaneous |= changed > 16;
    }
    assert(simultaneous);
    for (int i = 0; i < COUNT; ++i)
        assert(before[i] < 480);
    release(w);
}

static void cleanup(void) {
    World *w = empty();
    while (w->tick < HZ - 1)
        step(w);
    Input barrel = {64, 60, SPAWN_BARREL(1), 1, 1, 0};
    assert(rigid_spawn(w, barrel));
    PieceInfo original = piece(w, 0);
    PropRect b = demo_shape(barrel).bounds;
    // Leave three pixels from the bottom row just before a cleanup pass.
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x)
            if (y != b.height - 1 || x < 2 || x > 4)
                rigid_edit(w, b.x + x, b.y + y, ERASE);
    step(w);
    assert(!rigid_stats(w).bodies && !sim_count(&w->prop_tiles));
    assert(w->transfers.removed == 3u + original.volume);
    release(w);
}

int main(void) {
    spawn();
    pinhole();
    split();
    many_leaks();
    cleanup();
}
