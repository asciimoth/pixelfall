#include "checkpoint.h"
#include "demo.h"
#include "game_material.h"
#include "particle.h"
#include "rigid.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { BOMB_TICKS = 3 * HZ };

static World *room(void) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_resume_assets(w, 123, 0, (Activity){0}, demo_textures()));
    for (int x = 0; x < 256; ++x)
        sim_write(w, x, 128, ROCK);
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

static void rolling(void) {
    World *w = room();
    demo_damage(w);
    Input bomb = {120, 30, SPAWN_BOMB, DEFAULT_RADIUS, 1, 0};
    PropShape shape = demo_shape(bomb);
    const Texture *mask = texture_get(w->textures, demo_id(TEXTURE_BOMB));
    assert(!rigid_footprint(shape, mask, 0, 0) && rigid_footprint(shape, mask, BOMB_SIZE / 2, 0));
    assert(sim_step(w, &(Frame){1, {bomb}}, false));
    PieceInfo start = piece(w, 0);
    assert(start.sine && start.omega && fabsf(start.omega) <= 2.5f);
    assert(rigid_spawn(w, bomb) && rigid_stats(w).bodies == 1);
    rigid_edit(w, 120, 30, IGNITE);
    rigid_edit(w, 120, 30, ERASE);
    rigid_cut(w, 120, 30, MAX_RADIUS);
    // The fall exceeds the impact damage threshold. The shell must stay intact.
    while (w->tick < 80)
        step(w);
    PieceInfo landed = piece(w, 0);
    assert(landed.pixels == start.pixels && !landed.revision && !rigid_stats(w).burning);
    assert(landed.vx * start.omega > 0);
    size_t size;
    uint8_t *bytes = checkpoint_encode(w, SIZE_MAX, &size);
    assert(bytes);
    World *peer = checkpoint_decode(bytes, size, w->seeds.game, w->tick, true, w->textures);
    free(bytes);
    assert(peer);
    demo_damage(peer);
    while (w->tick < BOMB_TICKS) {
        assert(piece(w, 0).pixels == start.pixels);
        step(w);
        step(peer);
        assert(w->digest == peer->digest);
    }
    // The shell is gone. Only detached sections of the rock floor remain.
    assert(rigid_stats(w).bodies > 0 && !w->active);
    for (int i = 0; i < rigid_stats(w).bodies; ++i) {
        PieceInfo shard = piece(w, i);
        assert(!shard.fuse && shard.material == ROCK && shard.height == 1);
    }
    assert(w->transfers.removed > start.pixels);
    release(peer);
    release(w);
}

// Hold the bomb against a wall so the precise crater boundary is known.
static void blast(void) {
    World *w = room();
    demo_damage(w);
    enum { X = 100, Y = 122 };
    for (int y = Y - 5; y <= Y + 5; ++y) {
        sim_write(w, X - 6, y, ROCK);
        sim_write(w, X + 6, y, ROCK);
    }
    // Isolate the crater and ignition rim of a charge without a terrain cut.
    PropDef charge = *prop_placement(w->textures, SPAWN_BOMB);
    charge.cut = (BlastCut){0};
    assert(rigid_spawn_prop(w, &charge, X, Y, 0));
    for (int i = 1; i < BOMB_TICKS; ++i)
        step(w);

    sim_write(w, X, Y - DEFAULT_BLAST_RADIUS, ROCK);
    sim_write(w, X, Y - DEFAULT_BLAST_RADIUS - 1, ROCK);
    sim_write(w, X - DEFAULT_BLAST_RADIUS - 1, Y, WOOD);
    sim_write(w, X + DEFAULT_BLAST_RADIUS + 1, Y, OIL);
    sim_write(w, X + DEFAULT_BLAST_REACH + 1, Y, WOOD);
    sim_write(w, X - 35, Y - 10, GRAIN);
    sim_write(w, X + 35, Y - 10, WATER);
    sim_write(w, X - 35, Y - 20, BLOOD);
    sim_write(w, X + 35, Y - 20, OIL);
    assert(rigid_spawn(w, (Input){X, Y - 15, SPAWN_BOX(6), 6, 1, BACKGROUND_PROP}));
    assert(rigid_spawn(w, (Input){X + 37, Y, SPAWN_BOX(6), 6, 1, 0}));
    assert(rigid_spawn(w, (Input){X + 60, Y, SPAWN_BOX(6), 6, 1, 0}));
    // A younger bomb inside the crater keeps its own fuse and takes the impulse.
    assert(rigid_spawn(w, (Input){X - 17, Y - 12, SPAWN_BOMB, 1, 1, 0}));
    unsigned shell = piece(w, 4).pixels;
    sim_commit(w, false);
    RigidSave *save = rigid_save(w);
    assert(save);
    step(w);
    assert(sim_at(w, X, Y - DEFAULT_BLAST_RADIUS) == AIR);
    assert(sim_at(w, X, Y - DEFAULT_BLAST_RADIUS - 1) == ROCK);
    assert(sim_at(w, X - DEFAULT_BLAST_RADIUS - 1, Y) == FIRE);
    assert(sim_at(w, X + DEFAULT_BLAST_RADIUS + 1, Y) == FUSE);
    assert(sim_at(w, X + DEFAULT_BLAST_REACH + 1, Y) == WOOD);
    assert(rigid_stats(w).bodies == 3);
    assert(piece(w, 2).pixels == shell && piece(w, 2).vx < 0 && piece(w, 2).vy < 0);
    assert(piece(w, 0).vx > 25 && piece(w, 0).vy < 0);
    assert(piece(w, 1).vx > 10 && piece(w, 1).vx < piece(w, 0).vx);
    PieceInfo near = piece(w, 0), far = piece(w, 1);
    // Both boxes start along the same ray. Their launch slopes should differ.
    assert(fabsf(near.vy / near.vx - far.vy / far.vx) > 0.1f);
    assert(w->transfers.ejected == 4 && rigid_stats(w).airborne == 4);
    uint64_t digest = w->digest;
    assert(rigid_restore(w, save));
    DemoHits events;
    demo_track_damage(w, &events);
    step(w);
    assert(w->digest == digest);
    // Every occupied pixel in the box and resistant shell reports exactly once.
    assert(events.prop_kinds[DAMAGE_BLAST] == 36 + shell);
    assert(rigid_restore(w, save));
    step(w);
    // Without a damage policy the bomb still clears terrain and pushes the intact box.
    assert(sim_at(w, X, Y - DEFAULT_BLAST_RADIUS) == AIR);
    assert(rigid_stats(w).bodies == 4 && piece(w, 0).pixels == 36 && piece(w, 0).vy < 0);
    free(save);
    release(w);
}

// The crater cuts cells, the wider impulse affects both loose material and
// bodies. Each distance must survive a checkpoint taken before detonation.
static void configurable_blast(void) {
    enum { X = 140, Y = 70, RADIUS = 5, REACH = 16 };
    World *w = room();
    PropDef d = {.width = 5, .height = 5, .radius = RADIUS, .reach = REACH};
    assert(!rigid_valid_prop(&d));
    d.fuse = 2;
    d.reach = RADIUS + BLAST_RIM - 1;
    assert(!rigid_valid_prop(&d));
    d.reach = REACH;
    assert(rigid_valid_prop(&d));
    assert(rigid_spawn_prop(w, &d, X, Y, 0));
    PropDef target = {.width = 4, .height = 4};
    assert(rigid_spawn_prop(w, &target, X + 10, Y, 0));
    assert(rigid_spawn_prop(w, &target, X + 23, Y, 0));
    sim_write(w, X, Y - RADIUS, ROCK);
    sim_write(w, X, Y - RADIUS - 1, ROCK);
    step(w);
    size_t size;
    uint8_t *bytes = checkpoint_encode(w, SIZE_MAX, &size);
    assert(bytes);
    World *peer = checkpoint_decode(bytes, size, w->seeds.game, w->tick, true, w->textures);
    free(bytes);
    assert(peer);
    for (int i = 0; i < 2; ++i) {
        World *world = i ? peer : w;
        sim_write(world, X - REACH, Y, WATER);
        sim_write(world, X - REACH - 2, Y, WATER);
        step(world);
        assert(sim_at(world, X, Y - RADIUS) == AIR);
        assert(sim_at(world, X, Y - RADIUS - 1) == ROCK);
        assert(world->transfers.ejected == 1);
        assert(piece(world, 0).vx > 5 && piece(world, 1).vx == 0);
    }
    assert(w->digest == peer->digest);
    release(peer);
    release(w);
}

// Use the demo's placement definition in a world with no Lua tick or event handler.
static void demo_terrain_blast(void) {
    enum { X = 6, Y = 70 };
    World *w = room();
    // Clip the disk at the left edge before converting it to world coordinates.
    w->origin.x = INT32_MIN;
    PropDef bomb = *prop_placement(w->textures, SPAWN_BOMB);
    bomb.fuse = 1;
    assert(rigid_spawn_prop(w, &bomb, X, Y, 0));
    uint8_t soil = game_material_find(demo.lua, w->mat, "soil");
    assert(soil);
    sim_write(w, X, Y - 28, ROCK);
    sim_write(w, X, Y - 29, WOOD);
    sim_write(w, X, Y + 29, OIL);
    sim_write(w, X + 10, Y - 37, WATER);
    sim_write(w, X + 48, Y, ROCK);
    sim_write(w, X + 49, Y, ROCK);
    sim_write(w, X + 36, Y - 36, ROCK);
    for (int dy = -6; dy <= 6; ++dy)
        for (int dx = 30; dx <= 42; ++dx)
            sim_write(w, X + dx, Y + dy, soil);

    step(w);
    assert(sim_unit(w, X, Y - 28).material == AIR);
    assert(sim_unit(w, X, Y - 29).material == FIRE);
    assert(sim_unit(w, X, Y + 29).material == FUSE);
    assert(w->transfers.ejected == 1 && rigid_stats(w).airborne == 1);
    assert(sim_unit(w, X + 36, Y).material == AIR);
    assert(sim_unit(w, X + 48, Y).material == AIR);
    assert(sim_unit(w, X + 49, Y).material == ROCK);
    assert(sim_unit(w, X + 36, Y - 36).material == ROCK);
    assert(rigid_stats(w).bodies == 4);
    for (int i = 0; i < 4; ++i) {
        PieceInfo shard = piece(w, i);
        assert(shard.material == ROCK && shard.vx > 10 && shard.vy < 0);
    }
    release(w);
}

static void scatter(void) {
    World *w = room();
    Particles *p = calloc(1, sizeof *p);
    assert(p);
    enum { X = 96, Y = 96 };
    sim_write(w, X - DEFAULT_BLAST_REACH, Y, WATER);
    sim_write(w, X - DEFAULT_BLAST_REACH - 1, Y, GRAIN);
    sim_write(w, X, Y + DEFAULT_BLAST_REACH, BLOOD);
    sim_write(w, X, Y - DEFAULT_BLAST_REACH, OIL);
    sim_write(w, X + 36, Y, GRAIN);
    particle_blast(w, p, X, Y, DEFAULT_BLAST_REACH, 123);
    assert(p->count == 4 && sim_at(w, X - DEFAULT_BLAST_REACH - 1, Y) == GRAIN);
    for (int i = 0; i < p->count; ++i) {
        Drop d = p->items[i];
        assert(sim_at(w, d.x, d.y + 1) == AIR);
        if (d.material == GRAIN)
            assert(d.vx >= 5 && d.vy < 0);
        assert((d.x - X) * d.vx + (d.y - Y) * d.vy > 0);
        assert(abs(d.vx) <= 8 && abs(d.vy) <= 8);
    }
    // A second blast redirects the same units. A full queue leaves grid mass alone.
    p->next = UINT64_MAX;
    sim_write(w, X + DEFAULT_BLAST_REACH, Y, GRAIN);
    particle_blast(w, p, X, Y, DEFAULT_BLAST_REACH, 456);
    assert(p->count == 4 && sim_at(w, X + DEFAULT_BLAST_REACH, Y) == GRAIN);
    free(p);
    release(w);
}

static void scatter_directions(void) {
    World *w = room();
    Particles *p = calloc(1, sizeof *p);
    assert(p);
    enum { X = 96, Y = 64, COUNT = 16 };
    // Several airborne drops can share one cell. Their IDs still give each
    // a different sample when the blast redirects them.
    for (int i = 0; i < COUNT; ++i) {
        sim_write(w, X + i, Y, WATER);
        assert(particle_eject(w, p, X + i, Y, (Drop){.x = X, .y = Y + 48}));
    }
    particle_blast(w, p, X, Y, DEFAULT_BLAST_REACH, 123);
    bool left = false, right = false;
    for (int i = 0; i < COUNT; ++i) {
        Drop d = p->items[i];
        assert(d.vy > 0 && d.vy <= 8 && abs(d.vx) <= 2);
        left |= d.vx < 0;
        right |= d.vx > 0;
    }
    assert(p->count == COUNT && left && right);
    free(p);
    release(w);
}

static void sink(uint8_t top, uint8_t bottom) {
    World *w = room();
    for (int y = 0; y < 128; ++y) {
        sim_write(w, 59, y, ROCK);
        sim_write(w, 140, y, ROCK);
        if (y >= 76)
            for (int x = 60; x < 140; ++x)
                sim_write(w, x, y, y < 102 ? top : bottom);
    }
    assert(rigid_spawn(w, (Input){100, 68, SPAWN_BOMB, 1, 1, 0}));
    for (int tick = 1; tick <= 110; ++tick) {
        step(w);
        int units = rigid_stats(w).airborne;
        for (int t = 0; t < TILES; ++t)
            units += w->tiles[t].mobile;
        assert(units == 80 * 52);
    }
    bool on_floor = false;
    for (int x = 60; x < 140; ++x)
        on_floor |= rigid_foreground_at(w, x, 127) == ROCK;
    assert(on_floor);
    release(w);
}

static void players(void) {
    World *w = room();
    DemoHits events;
    demo_track_damage(w, &events);
    // Pin the center and leave the other players on solid ground, in flight
    // and in a pool outside the crater.
    for (int y = 116; y < 128; ++y) {
        sim_write(w, 94, y, ROCK);
        sim_write(w, 106, y, ROCK);
    }
    for (int y = 86; y < 128; ++y) {
        sim_write(w, 142, y, ROCK);
        sim_write(w, 176, y, ROCK);
        if (y >= 103)
            for (int x = 143; x < 176; ++x)
                sim_write(w, x, y, WATER);
    }
    assert(rigid_spawn(w, (Input){100, 122, SPAWN_BOMB, 1, 1, 0}));
    Player *p = w->players;
    p[0] = (Player){.spawned = true, .x = 37 * SUBCELL, .y = 118 * SUBCELL};
    p[1] = (Player){.spawned = true, .x = 97 * SUBCELL, .y = 58 * SUBCELL, .flying = true};
    p[2] = (Player){.spawned = true, .x = 155 * SUBCELL, .y = 99 * SUBCELL};
    p[3] = (Player){.spawned = true, .x = 187 * SUBCELL, .y = 118 * SUBCELL};
    p[4] = (Player){.spawned = true, .x = 65 * SUBCELL, .y = 118 * SUBCELL};
    while (w->tick < BOMB_TICKS - 1)
        step(w);
    assert(p[0].grounded && p[1].flying && p[2].swimming && p[3].grounded && p[4].grounded);
    step(w);
    assert(p[0].vx < 0 && p[0].vy < 0 && !p[0].grounded);
    assert(p[1].vy < 0 && p[1].flying);
    assert(p[2].vx > 0 && p[2].vy < 0);
    assert(!p[3].vx && !p[3].vy && p[3].grounded);
    assert(p[4].vx < p[0].vx && p[4].vy < p[0].vy);
    for (int i = 0; i < PLAYERS; ++i)
        assert(!events.players[i]);
    release(w);
}

static void flash(void) {
    World *w = room();
    // Keep the flash overlay clear of flying shards.
    PropDef charge = *prop_placement(w->textures, SPAWN_BOMB);
    charge.cut = (BlastCut){0};
    // The left blast is clipped. The second needs the whole shared cel.
    enum { Y = 122 };
    const int centers[] = {6, 150};
    for (int i = 0; i < 2; ++i) {
        int x = centers[i];
        for (int y = Y - 5; y <= Y + 5; ++y) {
            sim_write(w, x - 6, y, ROCK);
            sim_write(w, x + 6, y, ROCK);
        }
        assert(rigid_spawn_prop(w, &charge, x, Y, 0));
    }
    while (w->tick < BOMB_TICKS)
        step(w);
    Grid *cells = malloc(sizeof *cells);
    RigidOverlay *overlay = malloc(sizeof *overlay);
    assert(cells && overlay);
    memcpy(*cells, w->cells, sizeof *cells);
    rigid_draw(w, *cells, overlay);
    assert(!memcmp(*cells, w->cells, sizeof *cells));
    assert(!art_equal(&overlay->texel, &w->wall));
    TileSet pending = rigid_refresh(w, *cells, overlay, &w->redraw);
    for (int i = 0; i < FLASH_TICKS; ++i) {
        const Texture *frame = texture_get(w->textures, demo_id(TEXTURE_FLASH + i / FLASH_HOLD));
        assert(frame && frame->width == FLASH_SIDE && frame->height == FLASH_SIDE);
        for (int j = 0; j < 2; ++j)
            for (int dy = -FLASH_RADIUS; dy <= FLASH_RADIUS; ++dy)
                for (int dx = -FLASH_RADIUS; dx <= FLASH_RADIUS; ++dx) {
                    int x = centers[j] + dx, y = Y + dy;
                    if (x < 0)
                        continue;
                    const Texel *tile = art_read(&overlay->texel, sim_tile(x, y));
                    int k = (dy + FLASH_RADIUS) * FLASH_SIDE + dx + FLASH_RADIUS;
                    uint8_t ink = frame->pixels[k];
                    assert(tile[sim_index(x, y)] == (ink ? OVERLAY_INK | ink : 0));
                }
        step(w);
        pending = rigid_refresh(w, *cells, overlay, &pending);
        assert(!w->active && !rigid_stats(w).airborne);
    }
    assert(art_equal(&overlay->texel, &w->wall));
    free(overlay);
    free(cells);
    release(w);
}

int main(void) {
    rolling();
    blast();
    configurable_blast();
    demo_terrain_blast();
    scatter();
    scatter_directions();
    sink(WATER, WATER);
    sink(BLOOD, BLOOD);
    sink(OIL, OIL);
    sink(OIL, WATER);
    players();
    flash();
    return 0;
}
