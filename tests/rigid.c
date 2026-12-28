#include "rigid.h"
#include "checkpoint.h"
#include "demo.h"
#include "game_material.h"
#include "player.h"
#include "texture.h"

#include <assert.h>
#include <box2d/box2d.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static World *seeded(uint64_t seed) {
    World *w = calloc(1, sizeof *w);
    assert(w && sim_resume_assets(w, seed, 0, (Activity){0}, demo_textures()) && rigid_open(w));
    demo_damage(w);
    return w;
}

static World *empty(void) {
    return seeded(123);
}

static void release(World *w) {
    rigid_close(w);
    free(w);
}

static PieceInfo piece(const World *w, int i) {
    PieceInfo info;
    assert(rigid_piece(w, i, &info));
    return info;
}

static RigidStats step(World *w, Input in) {
    Frame f = {w->tick + 1, {in}};
    assert(sim_step(w, &f, false));
    return rigid_stats(w);
}

static void nearby_grab(void) {
    const struct {
        int x, y;
        uint8_t material;
        unsigned expected;
    } cases[] = {
        {0, 64, AIR, 1},  // Direct hit.
        {8, 64, ROCK, 2}, // Grid material with two props in range.
        {6, 64, AIR, 3},  // Equal distances favor the upper pixel.
        {0, 58, AIR, 1},  // The radius includes its boundary at the world edge.
        {0, 57, AIR, 0},  // One cell outside the radius.
        {16, 58, AIR, 0}, // Within the bounding square, outside the disk.
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        World *w = empty();
        assert(rigid_add(w, 0, 64, 1, 1, 0, 0));
        assert(rigid_add(w, 10, 64, 1, 1, 0, 0));
        assert(rigid_add(w, 6, 60, 1, 1, 0, 0));
        int x = cases[i].x, y = cases[i].y;
        if (cases[i].material != AIR)
            sim_write(w, x, y, cases[i].material);
        step(w, (Input){x, y, GRAB, 1, 1, 0});
        GripPose grip = rigid_grip(w, 0);
        assert(grip.id == cases[i].expected);
        Input drag = {.radius = 1};
        assert(rigid_resume_drag(w, 0, &drag) == (grip.id != 0));
        if (grip.id)
            assert(drag.x == x && drag.y == y);
        release(w);
    }
}

// Exercise both cached source offsets and the fallback after the table fills.
static void prop_scales(void) {
    World *w = empty();
    Grid *cells = malloc(sizeof *cells);
    RigidOverlay *overlay = malloc(sizeof *overlay);
    assert(cells && overlay);
    for (int width = 1; width <= 70; ++width) {
        assert(rigid_add(w, 20, width * 4, width, 3, 0, 0));
        assert(rigid_set_texture(w, piece(w, width - 1).id, demo_id(TEXTURE_BARREL)));
    }
    assert(!rigid_set_texture(w, 1, TEXTURE_DYNAMIC_FIRST));
    for (int pass = 0; pass < 2; ++pass) {
        if (pass)
            assert(rigid_set_texture(w, piece(w, 4).id, UINT16_MAX));
        memcpy(*cells, w->cells, sizeof *cells);
        rigid_draw(w, *cells, overlay);
        for (int width = 1; width <= 70; ++width) {
            TextureId id = pass && width == 5 ? UINT16_MAX : demo_id(TEXTURE_BARREL);
            for (int y = 0; y < 3; ++y)
                for (int x = 0; x < width; ++x) {
                    int tile = sim_tile(20 + x, width * 4 + y);
                    int k = sim_index(20 + x, width * 4 + y);
                    assert(art_read(&overlay->texel, tile)[k] ==
                           texture_prop_mode(demo_textures(), id, x, y, width, 3, false));
                }
        }
    }
    TextureId *map = calloc((size_t)UINT16_MAX + 1, sizeof *map);
    assert(map);
    map[demo_id(TEXTURE_BARREL)] = demo_id(TEXTURE_FIR);
    assert(!rigid_remap_textures(w, map) && piece(w, 0).texture == demo_id(TEXTURE_BARREL));
    map[UINT16_MAX] = TEXTURE_DYNAMIC_FIRST;
    assert(!rigid_remap_textures(w, map));
    map[UINT16_MAX] = demo_id(TEXTURE_BARREL);
    assert(rigid_remap_textures(w, map) && piece(w, 0).texture == demo_id(TEXTURE_FIR));
    assert(piece(w, 4).texture == demo_id(TEXTURE_BARREL));
    free(map);
    free(overlay);
    free(cells);
    release(w);
}

typedef struct {
    int polygons, points, normals;
} DebugCounts;

static void polygon(b2WorldTransform pose, const b2Vec2 *vertices, int count, float radius,
                    b2HexColor color, void *context) {
    (void)color;
    assert(count == 4 && !radius);
    for (int i = 0; i < count; ++i) {
        b2Pos p = b2TransformWorldPoint(pose, vertices[i]);
        assert(p.x * RIGID_CELLS_PER_METER > 47 && p.x * RIGID_CELLS_PER_METER < 81);
        assert(p.y * RIGID_CELLS_PER_METER > 57 && p.y * RIGID_CELLS_PER_METER < 66);
    }
    ++((DebugCounts *)context)->polygons;
}

static void point(b2Pos p, float size, b2HexColor color, void *context) {
    (void)size;
    (void)color;
    assert(fabsf(p.y * RIGID_CELLS_PER_METER - 64) < 1);
    ++((DebugCounts *)context)->points;
}

static void normal(b2Pos a, b2Pos b, b2HexColor color, void *context) {
    (void)color;
    assert(fabsf(b.y - a.y) > fabsf(b.x - a.x));
    ++((DebugCounts *)context)->normals;
}

static void debug_draw(const World *w) {
    uint64_t digest = rigid_digest(w);
    DebugCounts counts = {0};
    b2DebugDraw draw = b2DefaultDebugDraw();
    draw.context = &counts;
    draw.drawShapes = draw.drawContacts = draw.drawContactNormals = true;
    draw.DrawSolidPolygonFcn = polygon;
    draw.DrawPointFcn = point;
    draw.DrawLineFcn = normal;
    draw.drawingBounds = (b2AABB){{1, 1}, {2, 2}};
    rigid_debug_draw(w, &draw);
    assert(!counts.polygons && !counts.points && !counts.normals);
    draw.drawingBounds = (b2AABB){{3, 3}, {5, 5}};
    rigid_debug_draw(w, &draw);
    assert(counts.polygons == 3 && counts.points >= 2 && counts.normals == counts.points);
    assert(rigid_digest(w) == digest);
}

typedef struct {
    int polygons, slopes;
    uint8_t coverage[TILE][TILE];
} Colliders;

// Check the solver's actual convex boundaries at each cell center of tile (1, 1).
static void sample_polygon(b2WorldTransform pose, const b2Vec2 *vertices, int count, float radius,
                           b2HexColor color, void *context) {
    (void)color;
    Colliders *c = context;
    assert(!radius && count >= 3 && count <= B2_MAX_POLYGON_VERTICES);
    b2Hull hull = {.count = count};
    memcpy(hull.points, vertices, count * sizeof *vertices);
    assert(b2ValidateHull(&hull));
    ++c->polygons;
    for (int i = 0; i < count; ++i) {
        b2Vec2 edge = b2Sub(vertices[(i + 1) % count], vertices[i]);
        c->slopes += edge.x != 0 && edge.y != 0;
    }
    for (int y = 0; y < TILE; ++y)
        for (int x = 0; x < TILE; ++x) {
            b2Pos center = {(TILE + x + 0.5f) / RIGID_CELLS_PER_METER,
                            (TILE + y + 0.5f) / RIGID_CELLS_PER_METER};
            b2Vec2 p = b2InvTransformWorldPoint(pose, center);
            bool inside = true;
            for (int i = 0; i < count; ++i) {
                b2Vec2 edge = b2Sub(vertices[(i + 1) % count], vertices[i]);
                if (b2Cross(edge, b2Sub(p, vertices[i])) < 0) {
                    inside = false;
                    break;
                }
            }
            c->coverage[y][x] += inside;
        }
}

static Colliders tile_colliders(const World *w) {
    Colliders c = {0};
    b2DebugDraw draw = b2DefaultDebugDraw();
    draw.context = &c;
    draw.drawShapes = true;
    draw.DrawSolidPolygonFcn = sample_polygon;
    float side = (float)TILE / RIGID_CELLS_PER_METER;
    draw.drawingBounds = (b2AABB){{side, side}, {2 * side, 2 * side}};
    rigid_debug_draw(w, &draw);
    return c;
}

static int check_colliders(const World *w) {
    Colliders c = tile_colliders(w);
    assert(c.slopes);
    for (int y = 0; y < TILE; ++y)
        for (int x = 0; x < TILE; ++x) {
            bool solid = sim_at(w, TILE + x, TILE + y) == ROCK || rigid_at(w, TILE + x, TILE + y);
            assert(c.coverage[y][x] == solid);
        }
    return c.polygons;
}

static void terrain_surfaces(void) {
    World *w = empty();
    // A distant inclusion must not split a solid tile. Open a tunnel
    // below it and make sure the sand can fall and the gap reappears.
    for (int x = 64; x < 128; ++x)
        for (int y = 64; y < 128; ++y)
            sim_write(w, x, y, x >= 84 && x < 104 && y >= 80 && y < 96 ? GRAIN : ROCK);
    step(w, (Input){0});
    Colliders c = tile_colliders(w);
    assert(c.polygons == 1 && c.coverage[22][30] && sim_at(w, 94, 86) == GRAIN);
    for (int x = 84; x < 104; ++x)
        for (int y = 96; y < 110; ++y)
            sim_write(w, x, y, AIR);
    step(w, (Input){0});
    c = tile_colliders(w);
    assert(!c.coverage[40][30] && c.coverage[48][30]);
    assert(sim_at(w, 94, 96) == GRAIN);
    release(w);

    // A distant exposed pile crosses a tile seam. Only a solid roof
    // should join it to the floor, even several rows above the seam.
    w = empty();
    for (int x = 64; x < 128; ++x) {
        for (int y = 56; y < 80; ++y)
            sim_write(w, x, y, x == 64 || x == 127 ? ROCK : GRAIN);
        sim_write(w, x, 80, ROCK);
    }
    step(w, (Input){0});
    c = tile_colliders(w);
    assert(!c.coverage[8][32] && c.coverage[16][32]);
    for (int x = 64; x < 128; ++x)
        sim_write(w, x, 55, ROCK);
    step(w, (Input){0});
    c = tile_colliders(w);
    assert(c.coverage[8][32] && sim_at(w, 96, 72) == GRAIN);
    sim_write(w, 96, 55, AIR);
    step(w, (Input){0});
    c = tile_colliders(w);
    assert(!c.coverage[8][32] && c.coverage[8][31]);
    release(w);

    // The player is within reach but outside the sampled tile. A settled
    // pile should have one continuous incline on each side.
    w = empty();
    w->players[0] = (Player){.spawned = true, .flying = true, .x = 48 * SUBCELL, .y = 80 * SUBCELL};
    for (int x = 64; x < 128; ++x) {
        for (int y = 80 + abs(x - 96); y < 111; ++y)
            sim_write(w, x, y, GRAIN);
        sim_write(w, x, 111, ROCK);
    }
    step(w, (Input){0});
    c = tile_colliders(w);
    assert(c.slopes == 2 && c.polygons <= 4);
    release(w);

    // A rounded hill may differ at the surface by one pixel. Check the
    // whole width for gaps below the line or obstacles above it.
    w = empty();
    for (int x = 64; x < 128; ++x) {
        int top = 84 + ((x - 96) * (x - 96) + 40) / 80;
        for (int y = top; y < 128; ++y)
            sim_write(w, x, y, ROCK);
    }
    step(w, (Input){0});
    c = tile_colliders(w);
    assert(c.slopes >= 2 && c.polygons <= 8);
    for (int x = 0; x < TILE; ++x) {
        int top = 20 + ((x - 32) * (x - 32) + 40) / 80;
        for (int y = 0; y < TILE; ++y) {
            if (y < top - 1)
                assert(!c.coverage[y][x]);
            if (y > top)
                assert(c.coverage[y][x]);
        }
    }
    release(w);
}

static void sloped_colliders(void) {
    World *w = empty();
    // One gentle incline through the risers, eight cells apart.
    for (int x = 0; x < TILE; ++x)
        for (int y = 16 + x / 8; y < TILE; ++y)
            sim_write(w, TILE + x, TILE + y, ROCK);
    step(w, (Input){0});
    assert(check_colliders(w) == 1);
    release(w);

    w = empty();
    for (int y = 0; y < TILE / 2; ++y)
        for (int x = TILE - 2 * (y + 1); x < TILE; ++x)
            sim_write(w, TILE + x, TILE + y, ROCK);
    step(w, (Input){0});
    assert(check_colliders(w) == 1);
    // A one-cell hole and a split must survive a refit.
    sim_write(w, TILE + 40, TILE + 20, AIR);
    for (int y = 0; y < TILE / 2; ++y)
        sim_write(w, TILE + 52, TILE + y, AIR);
    step(w, (Input){0});
    assert(check_colliders(w) > 1);
    release(w);

    // A hollow diamond has sloping inner and outer edges. Its response to
    // an impulse depends on the occupied pixels, including the narrow tips.
    w = empty();
    enum { SIDE = 24 };
    uint8_t pixels[SIDE * SIDE] = {0};
    for (int y = 0; y < SIDE; ++y)
        for (int x = 0; x < SIDE; ++x) {
            int d = abs(2 * x + 1 - SIDE) + abs(2 * y + 1 - SIDE);
            if (d >= 14 && d <= SIDE)
                pixels[y * SIDE + x] = 'w';
        }
    Texture *mask = texture_image(SIDE, SIDE, pixels, sizeof pixels);
    PropDef prop = {.width = SIDE, .height = SIDE, .mask = mask};
    assert(mask && rigid_spawn_prop(w, &prop, 96, 96, 1));
    texture_release(mask);
    assert(check_colliders(w) < SIDE);
    float mass = (float)piece(w, 0).pixels / (RIGID_CELLS_PER_METER * RIGID_CELLS_PER_METER);
    rigid_force(w, 1, 0, HZ * mass, 0);
    assert(fabsf(piece(w, 0).vx - 1) < 1e-5f);
    release(w);
}

static void seams(void) {
    World *w = empty();
    assert(!rigid_open(w) && !rigid_add(w, -1, 0, 32, 4, 0, 0));
    assert(!rigid_add(w, 0, 0, 0, 4, 0, 0) && !rigid_add(w, 0, 0, 32, 4, NAN, 0));
    // Only two cells on either side of the corner hold up this beam.
    sim_write(w, 63, 64, ROCK);
    sim_write(w, 64, 64, ROCK);
    assert(rigid_add(w, 48, 58, 32, 6, 0, 0));
    assert(!rigid_add(w, 48, 63, 32, 6, 0, 0));
    RigidStats stats = step(w, (Input){0});
    assert(stats.builds == TILES && stats.points >= 2);
    debug_draw(w);
    for (int i = 0; i < 90; ++i) {
        stats = step(w, (Input){0});
        assert(!stats.builds);
    }
    assert(!stats.awake && piece(w, 0).pixels == 192);
    // Neither changing a timer nor moving liquid invalidates fixtures.
    for (int i = 0; i < 10; ++i) {
        Input input = {30, 30, i % 2 ? IGNITE : POUR_WATER, 1, 0, 0};
        stats = step(w, input);
        assert(!stats.builds && !stats.awake);
    }
    Frame f = {w->tick + 1, {{63, 65, ERASE, 1, 0, 0}, {64, 65, ERASE, 1, 0, 0}}};
    assert(sim_step(w, &f, false));
    stats = rigid_stats(w);
    assert(stats.builds == 4 && stats.awake == 1 && piece(w, 0).vy > 0);
    for (int i = 0; i < 20; ++i)
        step(w, (Input){0});
    assert(piece(w, 0).y > 70);
    release(w);
}

static void background_contacts(void) {
    World *w = empty();
    for (int x = 0; x < ROOM_W; ++x) {
        sim_write(w, x, 100, ROCK);
        for (int y = 90; y < 100; ++y)
            sim_write(w, x, y, GRAIN);
    }
    // Two background boxes fall through the first one and each other.
    step(w, (Input){64, 86, SPAWN_BOX(8), 8, 1, 0});
    step(w, (Input){64, 30, SPAWN_BOX(8), 8, 2, BACKGROUND_PROP});
    step(w, (Input){64, 50, SPAWN_BOX(8), 8, 3, BACKGROUND_PROP});
    step(w, (Input){128, 92, SPAWN_BOX(4), 4, 4, BACKGROUND_PROP});
    step(w, (Input){128, 102, SPAWN_BOX(4), 4, 5, BACKGROUND_PROP});
    assert(rigid_stats(w).bodies == 3);
    for (int i = 0; i < 120; ++i)
        step(w, (Input){0});
    for (int i = 0; i < 3; ++i) {
        PieceInfo p = piece(w, i);
        assert(!p.awake && fabsf(p.y - 82) < 0.5f);
    }
    release(w);

    w = empty();
    for (int x = 0; x < ROOM_W; ++x)
        sim_write(w, x, 100, ROCK);
    step(w, (Input){64, 96, SPAWN_BEAM(8), 8, 1, BACKGROUND_PROP});
    // Loose sand rests on the beam while a player falls to the rock below it.
    sim_write(w, 44, 80, GRAIN);
    Player *player = &w->players[0];
    *player = (Player){.spawned = true, .x = 64 * SUBCELL, .y = 64 * SUBCELL};
    for (int i = 0; i < 40; ++i)
        step(w, (Input){0});
    assert(player->grounded && player->y == (100 - PLAYER_H) * SUBCELL);
    assert(sim_at(w, 44, 91) == GRAIN && rigid_at(w, 44, 92) == WOOD);
    // A liquid brush can paint here, and the liquid can fall through the mask.
    step(w, (Input){64, 94, POUR_WATER, 1, 0, 0});
    assert(w->transfers.added == 5 && sim_at(w, 64, 96) == WATER);
    step(w, (Input){76, 94, POUR_OIL, 1, 0, 0});
    assert(w->transfers.added == 5 && sim_at(w, 76, 96) == OIL);
    step(w, (Input){84, 94, POUR_SAND, 1, 0, 0});
    assert(!w->transfers.added);
    step(w, (Input){88, 94, POUR_BLOOD, 1, 0, 0});
    assert(w->transfers.added == 5 && sim_at(w, 88, 96) == BLOOD);
    release(w);
}

static void background_liquid(uint8_t material) {
    World *w = empty();
    // Keep a falling player from adding blood to the liquid measurements.
    w->players[0] = (Player){.spawned = true, .flying = true};
    for (int x = 0; x < ROOM_W; ++x) {
        sim_write(w, x, 100, ROCK);
        for (int y = 70; y < 100; ++y)
            sim_write(w, x, y, material);
    }
    // Compare every grid byte during entry and after settling on the tank floor.
    Grid *pool = malloc(sizeof *pool);
    assert(pool);
    memcpy(*pool, w->cells, CELLS);
    step(w, (Input){80, 30, SPAWN_BEAM(8), 8, 1, BACKGROUND_PROP});
    step(w, (Input){180, 80, SPAWN_BOX(8), 8, 2, BACKGROUND_PROP});
    for (int i = 0; i < 100; ++i) {
        RigidStats s = step(w, (Input){0});
        assert(!s.airborne && !w->transfers.ejected && !memcmp(*pool, w->cells, CELLS));
    }
    assert(!rigid_stats(w).awake && rigid_at(w, 80, 99) && rigid_at(w, 180, 99));
    assert(sim_at(w, 80, 99) == material && sim_at(w, 180, 99) == material);
    // Only transparent water lets a player pick up the submerged beam.
    step(w, (Input){80, 96, GRAB, 1, 3, 0});
    assert(rigid_grip(w, 0).id == (material == WATER ? 1u : 0u));
    for (int i = 0; i < 24; ++i) {
        step(w, (Input){80, 40, DRAG, 1, 0, 0});
        assert(!w->transfers.ejected && !memcmp(*pool, w->cells, CELLS));
    }
    assert((piece(w, 0).y < 60) == (material == WATER));
    free(pool);
    release(w);
}

static void sand_bed(void) {
    World *w = empty();
    // The beam and the one-cell edge hit at maximum speed. Both span
    // tile boundaries between their contact and the bottom of the bed.
    for (int x = 0; x <= 208; ++x)
        for (int y = ROOM_H - 72; y < ROOM_H; ++y)
            sim_write(w, x, y, x == 208 ? ROCK : GRAIN);
    assert(rigid_add(w, 40, 240, 48, 6, 80, 0));
    assert(rigid_add(w, 160, 250, 1, 16, 80, 0));
    for (int i = 0; i < 180; ++i) {
        RigidStats a = step(w, (Input){0});
        assert(!a.airborne && !w->transfers.ejected);
        if (i >= 120)
            assert(!a.builds && !a.awake);
        for (int x = 0; x < 208; ++x)
            assert(sim_at(w, x, ROOM_H - 72) == GRAIN);
    }
    // The strongest contact chipped the beam at the tile seam. Both
    // neighbors still rest on the sand, and the narrow edge lost its tip.
    assert(!rigid_stats(w).awake && !rigid_at(w, 64, ROOM_H - 73));
    assert(rigid_at(w, 63, ROOM_H - 73) && rigid_at(w, 65, ROOM_H - 73));
    assert(piece(w, 0).pixels == 48 * 6 - 1 && piece(w, 1).pixels == 15);
    // Removal far below the sleeping beam breaks support across the seam.
    for (int x = 0; x < 208; ++x)
        for (int y = ROOM_H - 12; y < ROOM_H; ++y)
            sim_write(w, x, y, AIR);
    assert(step(w, (Input){0}).awake && piece(w, 0).vy > 0);
    for (int i = 0; i < 120; ++i)
        step(w, (Input){0});
    assert(!piece(w, 0).awake && rigid_at(w, 63, ROOM_H - 61));
    release(w);
}

static void sand_on_prop(bool background_beam, bool background_box) {
    World *w = empty();
    w->players[0] = (Player){.spawned = true, .flying = true};
    for (int x = 80; x < 176; ++x)
        sim_write(w, x, 76, ROCK);
    step(w, (Input){128, 72, SPAWN_BEAM(8), 8, 1, background_beam ? BACKGROUND_PROP : 0});
    step(w, (Input){128, 42, POUR_SAND, 8, 0, 0});
    int grains = w->active;
    for (int i = 0; i < 70; ++i)
        step(w, (Input){0});

    // The pile straddles both tile seams. Only the beam supports its base.
    assert(rigid_at(w, 128, 68) && sim_at(w, 128, 57) == GRAIN);
    step(w, (Input){128, 47, SPAWN_BOX(9), 9, 2, background_box ? BACKGROUND_PROP : 0});
    for (int i = 0; i < 140; ++i) {
        RigidStats stats = step(w, (Input){0});
        assert(!stats.airborne && !w->transfers.ejected && w->active == grains);
        for (int y = 57; y < 68; ++y)
            assert(sim_at(w, 128, y) == GRAIN);
    }
    assert(!rigid_stats(w).awake && rigid_at(w, 128, 56));

    // Removing the floor must free the whole stack.
    for (int x = 80; x < 176; ++x)
        sim_write(w, x, 76, AIR);
    for (int i = 0; i < 20; ++i)
        step(w, (Input){0});
    assert(piece(w, 0).y > 80 && piece(w, 1).y > 57);
    release(w);
}

// Two pieces share a footprint. Removing the foreground one changes
// the group of the row above the seam without moving a single grain.
static void change_carrier(void) {
    World *w = empty();
    for (int x = 72; x < 80; ++x) {
        sim_write(w, x, 72, ROCK);
        if (x > 72 && x < 79)
            sim_write(w, x, 63, GRAIN);
    }
    assert(rigid_add(w, 72, 64, 8, 8, 0, 0));
    assert(rigid_spawn(w, (Input){76, 68, SPAWN_BOX(8), 8, 1, BACKGROUND_PROP}));
    for (int i = 0; i < 90; ++i)
        step(w, (Input){0});
    RigidStats stats = rigid_stats(w);
    assert(!stats.awake && !stats.builds);
    for (int x = 72; x < 80; ++x)
        for (int y = 64; y < 72; ++y)
            rigid_edit(w, x, y, ERASE);
    assert(step(w, (Input){0}).bodies == 1 && piece(w, 0).background);
    assert(sim_marked(&w->work.colliders, sim_tile(76, 63)));
    assert(!step(w, (Input){0}).builds && w->active == 6);
    release(w);
}

static void sand_slope(void) {
    World *w = empty();
    for (int x = 42; x <= 188; ++x) {
        sim_write(w, x, 150, ROCK);
        for (int y = 78 + abs(x - 115); y < 150; ++y)
            sim_write(w, x, y, GRAIN);
    }
    assert(rigid_add(w, 65, 20, 48, 6, 0, 0));
    for (int t = 0; t < 180; ++t) {
        RigidStats a = step(w, (Input){0});
        assert(!a.airborne && !w->transfers.ejected);
        for (int x = 44; x <= 186; ++x)
            assert(sim_at(w, x, 78 + abs(x - 115)) == GRAIN);
    }
    PieceInfo beam = piece(w, 0);
    assert(!beam.awake && fabsf(beam.sine + 0.7071f) < 0.02f);
    release(w);
}

static void falling_sand(void) {
    World *w = empty();
    assert(rigid_add(w, 90, 29, 50, 4, 80, 0));
    for (int x = 90; x < 140; ++x)
        for (int y = 65; y < 78; ++y)
            sim_write(w, x, y, GRAIN);
    // A falling sheet cannot suspend a prop in midair or launch spray.
    for (int i = 0; i < 4; ++i) {
        RigidStats a = step(w, (Input){0});
        assert(!a.airborne && !w->transfers.ejected && (!i || !a.builds));
        assert(w->active == 50 * 13);
    }
    assert(piece(w, 0).y > 100);
    release(w);
}

static void swept(void) {
    World *w = empty();
    for (int x = 0; x < ROOM_W; ++x)
        sim_write(w, x, 64, ROCK);
    // No final coverage of the droplet or the initial footprint. The
    // sweep must eject the falling droplet on its way to the thin floor.
    sim_write(w, 64, 51, WATER);
    assert(rigid_add(w, 60, 43, 10, 2, 80, 0));
    RigidStats a = step(w, (Input){0});
    assert(a.airborne == 1 && w->transfers.ejected == 1 && !w->transfers.landed);
    assert(sim_at(w, 64, 52) == AIR && piece(w, 0).y > 53 && piece(w, 0).y < 63);
    for (int i = 0; i < 120; ++i) {
        a = step(w, (Input){0});
        assert(piece(w, 0).y < 63 && sim_at(w, 64, 64) == ROCK);
    }
    int water = 0;
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < ROOM_W; ++x)
            water += sim_at(w, x, y) == WATER;
    assert(!a.airborne && water == 1);
    release(w);
}

// Fill around the initial mask so even the first tick can start at depth.
static void fill_tank(World *w, int left, int right, int rim, uint8_t liquid) {
    for (int x = left; x <= right; ++x) {
        sim_write(w, x, 130, ROCK);
        for (int y = rim; y < 130; ++y) {
            if (x == left || x == right)
                sim_write(w, x, y, ROCK);
            else if (y >= 70 && !rigid_at(w, x, y))
                sim_write(w, x, y, liquid);
        }
    }
}

static void sand_layer(void) {
    World *w = empty();
    fill_tank(w, 39, 120, 40, AIR);
    assert(rigid_add(w, 64, 124, 32, 6, 0, 0));
    for (int x = 76; x < 84; ++x)
        sim_write(w, x, 123, GRAIN);
    assert(rigid_add(w, 77, 110, 6, 6, 0, 0));
    for (int i = 0; i < 90; ++i)
        step(w, (Input){0});
    // A single layer stops the box but must not pin its own carrier.
    assert(!rigid_stats(w).awake && rigid_at(w, 80, 122));
    for (int x = 76; x < 84; ++x)
        assert(sim_at(w, x, 123) == GRAIN);
    for (int x = 40; x < 120; ++x)
        for (int y = 70; y < 130; ++y)
            if (sim_at(w, x, y) == AIR)
                sim_write(w, x, y, WATER);
    for (int i = 0; i < 6; ++i)
        step(w, (Input){0});
    assert(piece(w, 0).y < 123.5f);
    release(w);
}

// The shelf is stationary when the sand colliders are fitted. An impact
// can lift it several rows before the next refit, in either creation order.
static void struck_shelf(int speed, bool pusher_first) {
    World *w = empty();
    sim_write(w, 64, 66, ROCK);
    sim_write(w, 95, 66, ROCK);
    if (pusher_first)
        assert(rigid_add(w, 72, 66, 16, 10, -speed, 0));
    assert(rigid_add(w, 64, 65, 32, 1, 0, 0));
    if (!pusher_first)
        assert(rigid_add(w, 72, 66, 16, 10, -speed, 0));
    for (int x = 75; x < 85; ++x)
        sim_write(w, x, 64, GRAIN);

    RigidSave *save = NULL;
    for (int i = 0; i < 2; ++i) {
        RigidStats stats = step(w, (Input){0});
        assert(!stats.overlaps && !stats.airborne && w->active == 10);
        int top = (int)roundf(piece(w, pusher_first ? 1 : 0).y);
        assert(top < 65);
        for (int x = 75; x < 85; ++x) {
            assert(rigid_at(w, x, top) == WOOD);
            assert(sim_at(w, x, top - 1) == GRAIN);
        }
        if (!i)
            save = rigid_save(w);
    }
    uint64_t next = w->digest;
    assert(save && rigid_restore(w, save));
    free(save);
    step(w, (Input){0});
    assert(w->digest == next);
    release(w);
}

static void submerged_sand(void) {
    World *w = empty();
    // Keep a falling player from adding blood to the liquid measurements.
    w->players[0] = (Player){.spawned = true, .flying = true};
    fill_tank(w, 39, 120, 40, OIL);
    for (int x = 40; x < 120; ++x)
        for (int y = 110; y < 130; ++y)
            sim_write(w, x, y, GRAIN);
    assert(rigid_add(w, 74, 42, 12, 12, 0, 0));
    // The block chips on impact. Sustained pressure against the same bed
    // must not keep chipping the block as the player pulls it down.
    for (int t = 1; t <= 240; ++t) {
        Input in = {0};
        if (t == 100) {
            assert(!piece(w, 0).awake && rigid_at(w, 80, 109));
            in = (Input){80, 104, GRAB, 1, 1, 0};
        } else if (t > 100 && t < 150)
            in = (Input){80, 200, DRAG, 1, 0, 0};
        else if (t == 150)
            in = (Input){80, 200, TOSS, 1, 2, 0};
        RigidStats a = step(w, in);
        int oil = a.airborne;
        for (int x = 40; x < 120; ++x)
            for (int y = 40; y < 130; ++y) {
                uint8_t c = sim_at(w, x, y);
                assert((c == GRAIN) == (y >= 110));
                oil += c == OIL;
            }
        assert(oil == 80 * 40);
    }
    assert(!piece(w, 0).awake && rigid_at(w, 80, 109));
    assert(piece(w, 0).pixels == 12 * 12 - 1);
    // Flood the bed with water. Contact with sand must allow lift.
    for (int x = 40; x < 120; ++x)
        for (int y = 40; y < 110; ++y)
            if (sim_at(w, x, y) == OIL)
                sim_write(w, x, y, WATER);
    step(w, (Input){0});
    assert(piece(w, 0).vy < 0);
    for (int t = 0; t < 150; ++t)
        step(w, (Input){0});
    assert(piece(w, 0).y < 70 && sim_at(w, 80, 110) == GRAIN);
    release(w);
}

static World *tank(int y, float vy, float omega) {
    World *w = empty();
    assert(rigid_add(w, 64, y, 32, 6, vy, omega));
    fill_tank(w, 39, 120, 70, WATER);
    return w;
}

// One blood unit touches the underside of a submerged beam. Displacement
// removes the whole connected patch starting from a different water cell.
static void submerged_stain(void) {
    World *w = tank(94, 20, 0);
    sim_write(w, 80, 100, BLOOD);
    RigidStats stats = step(w, (Input){0});
    assert(!stats.airborne && rigid_at(w, 80, 100));
    Grid *view = malloc(sizeof *view);
    RigidOverlay *overlay = malloc(sizeof *overlay);
    assert(view && overlay);
    memcpy(*view, w->cells, CELLS);
    rigid_draw(w, *view, overlay);
    int bottom = 100;
    while (rigid_at(w, 80, bottom + 1))
        ++bottom;
    assert(art_read(&overlay->texel, sim_tile(80, bottom))[sim_index(80, bottom)] == BLOOD_INK);
    free(overlay);
    free(view);
    release(w);
}

static void layered_tank(int radius, int half_width) {
    World *w = empty();
    int left = 120 - half_width, right = 120 + half_width;
    int width = 8 * radius;
    // Start within the oil so the beam crosses only the internal interface.
    assert(rigid_add(w, 120 - width / 2, 74, width, radius, 0, 0));
    fill_tank(w, left, right, 40, WATER);
    for (int x = left + 1; x < right; ++x)
        for (int y = 65; y < 85; ++y)
            if (!rigid_at(w, x, y))
                sim_write(w, x, y, OIL);

    int columns = right - left - 1;
    for (int tick = 1; tick <= 600; ++tick) {
        RigidStats stats = step(w, (Input){0});
        assert(!stats.airborne && !w->transfers.ejected);
        int water = 0, oil = 0;
        for (int x = left + 1; x < right; ++x)
            for (int y = 40; y < 130; ++y) {
                uint8_t cell = sim_at(w, x, y);
                if (cell == WATER) {
                    // Displaced water used to appear at the top of the oil.
                    assert(y >= 85 - radius - 2);
                    ++water;
                }
                oil += cell == OIL;
            }
        assert(water == columns * 45 && oil == columns * 20 - width * radius);
        if (tick >= 300)
            assert(!stats.awake);
    }
    PieceInfo beam = piece(w, 0);
    assert(beam.y >= 85 - 2 * radius && beam.y <= 85);
    // Removing the supporting layer must wake the beam even under oil.
    for (int x = left + 1; x < right; ++x)
        for (int y = 40; y < 130; ++y)
            if (sim_at(w, x, y) == WATER)
                sim_write(w, x, y, OIL);
    step(w, (Input){0});
    assert(piece(w, 0).vy > 0);
    release(w);
}

static void buoyancy(void) {
    World *w = tank(94, 0, 0);
    step(w, (Input){0});
    assert(piece(w, 0).vy < 0);
    for (int i = 0; i < 240; ++i)
        step(w, (Input){0});
    PieceInfo beam = piece(w, 0);
    assert(beam.y > 65 && beam.y < 71 && fabsf(beam.vy) < 0.5f);
    release(w);

    // Water running down both ends of the widest beam must stop
    // lifting it once the underside clears the pool.
    w = empty();
    assert(rigid_add(w, 56, 20, 128, 16, 0, 0));
    fill_tank(w, 20, 220, 45, WATER);
    for (int i = 0; i < 360; ++i) {
        step(w, (Input){0});
        if (i >= 80)
            assert(piece(w, 0).y > 50);
    }
    assert(piece(w, 0).y < 65);
    release(w);

    // A block dropped in oil settles on the floor. Flood the sleeping
    // block with water, then drain the tank after it reaches the surface.
    w = empty();
    assert(rigid_add(w, 74, 42, 12, 12, 0, 0));
    fill_tank(w, 39, 120, 40, OIL);
    for (int i = 0; i < 150; ++i)
        step(w, (Input){0});
    assert(!piece(w, 0).awake && piece(w, 0).y > 117);
    for (int y = 40; y < 130; ++y)
        for (int x = 40; x < 120; ++x)
            if (sim_at(w, x, y) == OIL)
                sim_write(w, x, y, WATER);
    step(w, (Input){0});
    assert(piece(w, 0).vy < 0);
    for (int i = 0; i < 300; ++i)
        step(w, (Input){0});
    PieceInfo block = piece(w, 0);
    assert(block.y > 62 && block.y < 69 && fabsf(block.vy) < 0.5f);
    for (int y = 40; y < 100; ++y)
        for (int x = 40; x < 120; ++x)
            if (sim_at(w, x, y) == WATER)
                sim_write(w, x, y, AIR);
    step(w, (Input){0});
    assert(piece(w, 0).vy > 0);
    for (int i = 0; i < 240; ++i)
        step(w, (Input){0});
    assert(piece(w, 0).y > 90 && piece(w, 0).y < 100);
    release(w);
}

// Pour through the normal brush, then lift the floor through the load
// and let it settle again. Count cargo above the mask separately from
// the tank, even when both contain water.
static void cargo(int op, uint8_t material, bool carved) {
    World *w = empty();
    // Keep a falling player from adding blood to the liquid measurements.
    w->players[0] = (Player){.spawned = true, .flying = true};
    int half_width = carved ? 28 : 24;
    fill_tank(w, 20, 220, 28, WATER);
    if (carved) {
        assert(rigid_add(w, 92, 61, 56, 9, 0, 0));
        for (int x = 97; x < 143; ++x)
            for (int y = 61; y < 66; ++y)
                rigid_edit(w, x, y, ERASE);
        step(w, (Input){0});
    } else {
        step(w, (Input){120, 67, SPAWN_BOAT(6), 6, 1, 0});
    }
    int grip = 0;
    for (int t = 1; t <= 480; ++t) {
        Input in = {0};
        if (t == 120)
            in = (Input){120, 45, op, 3, 0, 0};
        if (t == 265) {
            grip = 50;
            while (grip < 75 && !rigid_at(w, 120, grip))
                ++grip;
            assert(grip < 75);
            in = (Input){120, grip, GRAB, 1, 2, 0};
        }
        if (t > 265 && t < 305)
            in = (Input){120, grip - 4, DRAG, 1, 0, 0};
        if (t == 305)
            in = (Input){120, grip - 4, TOSS, 1, 3, 0};
        RigidStats stats = step(w, in);
        assert(stats.bodies == 1 && !stats.airborne && !w->transfers.ejected);
        if (t == 119 || t == 264 || t >= 430)
            assert(!stats.awake);
        if (t == 300)
            assert(rigid_at(w, 120, grip - 3));
        int carried = 0, pool = 0;
        for (int x = 21; x < 220; ++x) {
            bool aboard = x >= 120 - half_width && x < 120 + half_width;
            for (int y = 28; y < 130; ++y) {
                uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
                if (rigid_at(w, x, y)) {
                    assert(c == AIR);
                    aboard = false;
                } else if (c != AIR) {
                    assert(c == (aboard ? material : WATER));
                    if (aboard)
                        ++carried;
                    else
                        ++pool;
                }
            }
        }
        assert(carried == (t < 120 ? 0 : 29) && pool == 199 * 60);
    }
    release(w);
}

// Keep the pointer at a fixed offset from a flying character. Cross tile
// seams, reverse, and descend faster than the grid can fall on its own.
static void tow(int op, uint8_t material, bool background) {
    World *w = empty();
    Player *player = &w->players[0];
    *player = (Player){.spawned = true, .flying = true, .x = 400 * SUBCELL, .y = 200 * SUBCELL};
    int flags = background ? BACKGROUND_PROP : 0;
    assert(rigid_spawn(w, (Input){320, 256, op, op == SPAWN_TROLLEY ? 1 : 8, 1, flags}));
    PieceInfo start = piece(w, 0);
    int floor = (int)start.y;
    while (floor < start.y + start.height && !rigid_at(w, 320, floor))
        ++floor;
    assert(floor < start.y + start.height);
    int center = op == SPAWN_TROLLEY ? 324 : 320;
    int half = op == SPAWN_BOAT(8) ? 28 : op == SPAWN_TROLLEY ? 13 : 9;
    for (int x = center - half; x < center + half; ++x)
        for (int y = floor - 2; y < floor; ++y)
            sim_write(w, x, y, material);
    step(w, (Input){320, floor, GRAB, 1, 2, 0});
    for (int i = 0; i < 160; ++i) {
        int controls = i < 80 ? WALK_RIGHT : WALK_LEFT;
        controls |= i < 40 ? MOVE_UP : i >= 80 && i < 120 ? MOVE_DOWN : 0;
        int x = player->x / SUBCELL - 80, y = player->y / SUBCELL + floor - 200;
        RigidStats stats = step(w, (Input){x, y, DRAG, 1, 0, controls});
        PieceInfo p = piece(w, 0);
        assert(rigid_grip(w, 0).id == p.id && !stats.airborne && !w->transfers.ejected);
        if (i == 79) {
            assert(player->vx == PLAYER_SPEED);
            assert(p.x > start.x + 110 && p.y < start.y - 55);
        }
        if (i == 159)
            assert(fabsf(p.x - start.x) < 10 && fabsf(p.y - start.y) < 2);
        int deck = floor + (int)roundf(p.y - start.y);
        int middle = center + (int)roundf(p.x - start.x);
        int carried = 0;
        for (int a = middle - half - 2; a < middle + half + 2; ++a)
            for (int b = deck - 2; b < deck; ++b)
                carried += sim_unit(w, a, b).material == material;
        assert(carried == 4 * half && w->active == carried);
    }
    release(w);
}

static int trolley_surface(int x, int grade) {
    int run = 64 - abs(x - 192);
    return 184 - (run > 0 ? run * grade / 4 : 0);
}

// Cross several tile seams on level ground, then repeat over a soil hill
// and a sand pile. Keep the grab target at a fixed height above the surface.
static void roll_trolley(int grade, bool sand, float min_cosine, int min_cargo) {
    World *w = empty();
    uint8_t soil = game_material_find(demo.lua, w->mat, "soil");
    uint8_t coal = game_material_find(demo.lua, w->mat, "coal");
    for (int x = 32; x < 360; ++x)
        for (int y = trolley_surface(x, grade); y < 200; ++y)
            sim_write(w, x, y, sand ? (y < 196 ? GRAIN : ROCK) : soil);

    assert(rigid_spawn(w, (Input){80, 167, SPAWN_TROLLEY, 1, 1, 0}));
    for (int tick = 0; tick < 55; ++tick)
        step(w, (Input){0});
    PieceInfo start = piece(w, 0);
    int left = (int)roundf(start.x), top = (int)roundf(start.y);
    for (int x = left + 24; x < left + 32; ++x)
        for (int y = top + 10; y < top + 13; ++y)
            sim_write(w, x, y, coal);

    int handle = left + 12;
    step(w, (Input){handle, top + 1, GRAB, 1, 1, 0});
    enum { TRAVEL = 235 };
    for (int dx = 1; dx <= TRAVEL; ++dx) {
        int x = handle + dx;
        int y = top + 1 + trolley_surface(x, grade) - trolley_surface(handle, grade);
        RigidStats stats = step(w, (Input){x, y, DRAG, 1, 0, 0});
        PieceInfo cart = piece(w, 0);
        assert(stats.bodies == 1 && cart.pixels == start.pixels && rigid_grip(w, 0).id == start.id);
        assert(cart.cosine > min_cosine);
    }
    PieceInfo end = piece(w, 0);
    assert(fabsf(end.x - start.x - TRAVEL) < 4 && fabsf(end.y - start.y) < 1);
    int carried = 0;
    for (int x = (int)end.x + 12; x < end.x + 44; ++x)
        for (int y = (int)end.y + 2; y < end.y + 13; ++y)
            carried += sim_at(w, x, y) == coal;
    assert(carried >= min_cargo);
    release(w);
}

// Two carved compartments fall farther than their height. Neither unit
// reaches a floor before the solve, and the lower pocket has room for both.
static void enclosed_cargo(void) {
    World *w = empty();
    assert(rigid_add(w, 64, 64, 7, 11, 50, 0));
    for (int y = 65; y <= 68; ++y) {
        rigid_edit(w, 67, y, ERASE);
        rigid_edit(w, 67, y + 5, ERASE);
    }
    sim_write(w, 67, 65, WATER);
    sim_write(w, 67, 70, GRAIN);
    RigidStats stats = step(w, (Input){0});
    int top = (int)roundf(piece(w, 0).y);
    assert(top > 74 && stats.bodies == 1 && !stats.airborne && w->active == 2);
    assert(sim_at(w, 67, top + 4) == WATER && sim_at(w, 67, top + 9) == GRAIN);
    release(w);
}

// The beam slides under the wall. It can take the drop along but must
// leave the grain on the near side even when the destination is empty.
static void obstructed_cargo(void) {
    World *w = empty();
    uint8_t liquid = game_material_find(demo.lua, w->mat, "liquid_propane");
    assert(rigid_add(w, 32, 64, 64, 4, 0, 0));
    sim_put(w, 48, 63, (CellUnit){liquid, 90});
    sim_write(w, 64, 63, GRAIN);
    sim_write(w, 65, 63, ROCK);
    step(w, (Input){64, 66, GRAB, 1, 1, 0});
    step(w, (Input){124, 66, DRAG, 1, 0, 0});
    int dx = (int)roundf(piece(w, 0).x) - 32;
    assert(dx >= 2 && sim_at(w, 64, 63) == GRAIN && sim_at(w, 65, 63) == ROCK);
    CellUnit drop = sim_unit(w, 48 + dx, 63);
    assert(drop.material == liquid && drop.age == 92 && w->active == 2);
    release(w);
}

// A rising shelf moves one row into a full layer. Its old row is empty
// and closer than the free surface, but on the wrong side of the shelf.
static void thin_shelf(uint8_t material) {
    World *w = empty();
    assert(rigid_add(w, 48, 65, 32, 1, -3, 0));
    for (int x = 48; x < 80; ++x)
        for (int y = 62; y <= 64; ++y)
            sim_write(w, x, y, material);
    for (int y = 60; y < 66; ++y) {
        sim_write(w, 47, y, ROCK);
        sim_write(w, 80, y, ROCK);
    }
    RigidStats stats = step(w, (Input){0});
    assert(!stats.airborne && !w->transfers.ejected);
    for (int x = 48; x < 80; ++x) {
        assert(sim_at(w, x, 65) == AIR && rigid_at(w, x, 64) == WOOD);
        for (int y = 61; y <= 63; ++y)
            assert(sim_at(w, x, y) == material);
    }
    release(w);
}

// A fast lift can skip the entire load between successive raster poses.
// Leave room around the load so the shelf can move freely past the walls.
static void fast_lift(uint8_t material, int speed, bool background) {
    World *w = empty();
    assert(rigid_add(w, 32, 65, 64, 1, -speed, 0));
    // A background beam in the swept path cannot interrupt a liquid lift.
    if (background)
        assert(rigid_spawn(w, (Input){64, 62, SPAWN_BEAM(4), 4, 1, BACKGROUND_PROP}));
    for (int x = 55; x < 73; ++x)
        for (int y = 62; y <= 64; ++y)
            sim_write(w, x, y, material);
    RigidStats stats = step(w, (Input){0});
    int floor = (int)roundf(piece(w, 0).y);
    assert(floor <= 63 && rigid_at(w, 64, floor));
    int carried = 0;
    for (int x = 32; x < 96; ++x)
        for (int y = 0; y < floor; ++y)
            carried += sim_at(w, x, y) == material;
    assert(!stats.airborne && carried == 54 && w->active == 54);
    release(w);
}

static void submerged_lift(uint8_t material, int thickness) {
    World *w = empty();
    assert(rigid_add(w, 64, 110, 32, thickness, -25, 0));
    fill_tank(w, 39, 120, 35, material);
    RigidStats stats = step(w, (Input){0});
    assert(piece(w, 0).y < 105 && !stats.airborne);
    for (int x = 40; x < 120; ++x) {
        assert(sim_at(w, x, 69) == AIR);
        for (int y = 70; y < 130; ++y)
            assert(rigid_at(w, x, y) || sim_at(w, x, y) == material);
    }
    release(w);
}

static void passenger(void) {
    World *w = empty();
    fill_tank(w, 20, 220, 40, WATER);
    step(w, (Input){120, 62, SPAWN_BOAT(8), 8, 1, 0});
    for (int i = 0; i < 80; ++i)
        step(w, (Input){0});
    Player *p = &w->players[0];
    *p = (Player){.spawned = true, .x = 117 * SUBCELL, .y = 55 * SUBCELL};
    for (int i = 0; i < 50; ++i)
        step(w, (Input){0});
    PieceInfo boat = piece(w, 0);
    int y = (int)boat.y + 6;
    step(w, (Input){120, y, GRAB, 1, 2, 0});
    assert(p->grounded && rigid_grip(w, 0).id == boat.id);
    float start = (float)p->x / SUBCELL - boat.x;
    for (int i = 1; i <= 44; ++i) {
        step(w, (Input){120 - i, y, DRAG, 1, 0, 0});
        boat = piece(w, 0);
        assert(p->grounded && fabsf((float)p->x / SUBCELL - boat.x - start) < 0.5f);
    }
    assert(boat.x < 55);
    release(w);
}

static void boats(void) {
    World *w = empty();
    // A cell inside the cavity allows placement. A cell in a side blocks it.
    sim_write(w, 120, 18, ROCK);
    sim_write(w, 104, 18, ROCK);
    Input place = {120, 20, SPAWN_BOAT(4), 4, 1, 0};
    assert(rigid_spawn(w, place) && !rigid_stats(w).bodies);
    sim_write(w, 104, 18, AIR);
    assert(rigid_spawn(w, place) && piece(w, 0).pixels == 72);
    assert(w->transfers.added == 72 && sim_at(w, 120, 18) == ROCK);
    release(w);

    enum { WATER_ONLY, OIL_ONLY, LAYERED };
    for (int mode = WATER_ONLY; mode <= LAYERED; ++mode) {
        w = empty();
        fill_tank(w, 20, 220, 40, mode == OIL_ONLY ? OIL : WATER);
        if (mode == LAYERED)
            for (int y = 55; y < 70; ++y)
                for (int x = 21; x < 220; ++x)
                    sim_write(w, x, y, OIL);
        step(w, (Input){120, 42, SPAWN_BOAT(6), 6, 1, 0});
        for (int i = 0; i < 300; ++i)
            step(w, (Input){0});
        PieceInfo boat = piece(w, 0);
        // Only the boat that sinks through oil strikes the tank floor.
        assert(boat.pixels == (mode == OIL_ONLY ? 161u : 162u) && fabsf(boat.sine) < 0.05f);
        if (mode == OIL_ONLY)
            assert(boat.y > 123 && !boat.awake);
        else
            assert(boat.y > 64 && boat.y < 69 && fabsf(boat.vy) < 0.5f);
        if (mode == LAYERED)
            assert(!boat.awake);
        release(w);
    }
}

typedef struct {
    int left, right, top;
} Spray;

static Spray water_step(World *w, Input input, int units) {
    RigidStats stats = step(w, input);
    Grid *overlay = calloc(1, sizeof *overlay);
    RigidOverlay *marks = malloc(sizeof *marks);
    assert(overlay && marks);
    rigid_draw(w, *overlay, marks);
    Spray spray = {ROOM_W, -1, ROOM_H};
    int total = stats.airborne;
    for (int y = 0; y < ROOM_H; ++y)
        for (int x = 0; x < ROOM_W; ++x) {
            int t = sim_tile(x, y), i = sim_index(x, y);
            if (w->cells[t][i] == WATER) {
                assert(!rigid_at(w, x, y));
                ++total;
            }
            assert(rigid_marked(marks->airborne, x, y) == ((*overlay)[t][i] == WATER));
            if ((*overlay)[t][i] != WATER)
                continue;
            if (x < spray.left)
                spray.left = x;
            if (x > spray.right)
                spray.right = x;
            if (y < spray.top)
                spray.top = y;
        }
    assert(total == units);
    free(marks);
    free(overlay);
    return spray;
}

static void splashes(void) {
    enum { FULL = 80 * 60 };
    World *w = tank(64, 2, 0);
    // Subcell motion still crosses a raster boundary. The water rises
    // around the beam without appearing on top of its dry face.
    water_step(w, (Input){0}, FULL);
    assert(rigid_at(w, 80, 70) && !w->transfers.ejected);
    assert(sim_at(w, 63, 69) == WATER && sim_at(w, 80, 64) == AIR);
    release(w);

    w = tank(94, 20, 0);
    for (int i = 0; i < 4; ++i) {
        water_step(w, (Input){0}, FULL - 32 * 6);
        assert(!w->transfers.ejected && !rigid_stats(w).airborne);
        assert(sim_at(w, 80, 94) == WATER && sim_at(w, 80, 69) == AIR);
    }
    assert(piece(w, 0).y > 110);
    release(w);

    w = tank(64, 12, 0);
    Spray start = water_step(w, (Input){0}, FULL);
    Spray slow = water_step(w, (Input){0}, FULL);
    assert(start.left < 64 && start.right >= 96 && start.top < 70);
    assert(slow.left < start.left && slow.right > start.right && slow.top < start.top);
    release(w);

    w = tank(64, 30, 0);
    water_step(w, (Input){0}, FULL);
    Spray fast = water_step(w, (Input){0}, FULL);
    assert(fast.top < slow.top && fast.left < slow.left && fast.right > slow.right);
    release(w);

    for (int side = -1; side <= 1; side += 2) {
        // The center barely moves. Only the descending tip makes spray.
        w = tank(64, 0, 10 * side);
        Spray tip = water_step(w, (Input){0}, FULL);
        Spray next = water_step(w, (Input){0}, FULL);
        assert(tip.top < 70 && next.top < tip.top);
        if (side < 0)
            assert(tip.right < 64 && next.right < tip.right);
        else
            assert(tip.left >= 96 && next.left > tip.left);
        release(w);

        w = tank(66, 0, 0);
        water_step(w, (Input){80, 69, GRAB, 1, 1, 0}, FULL - 32 * 2);
        assert(!w->transfers.ejected);
        Spray skim = water_step(w, (Input){80 + side * 60, 69, DRAG, 1, 0, 0}, FULL - 32 * 2);
        assert(skim.top < 70 && (side < 0 ? skim.right < 64 : skim.left >= 96));
        release(w);
    }
}

static void fire_contact(void) {
    // Two equally exposed pixels get independent chances on a flame's last tick.
    World *w = seeded(376);
    assert(rigid_add(w, 48, 40, 10, 2, 0, 0));
    sim_put(w, 50, 39, (CellUnit){FIRE, FIRE_TICKS - 1});
    sim_put(w, 51, 39, (CellUnit){FIRE, FIRE_TICKS - 1});
    RigidStats a = step(w, (Input){0});
    assert(a.burning == 1 && rigid_at(w, 50, 40) == FIRE && rigid_at(w, 51, 40) == WOOD);
    assert(sim_at(w, 50, 39) == SMOKE && sim_at(w, 51, 39) == SMOKE);
    release(w);

    // Both endpoints miss the flame. Only the swept mask sees it.
    w = empty();
    assert(rigid_add(w, 60, 40, 10, 2, 80, 0));
    sim_write(w, 65, 50, FIRE);
    a = step(w, (Input){0});
    assert(piece(w, 0).y > 50 && sim_at(w, 65, 50) == AIR);
    assert(a.burning == 1 && w->transfers.converted == 1 && w->transfers.removed == 1);
    release(w);

    // Fire can cross a contact between pieces, but cannot cascade into a
    // third piece on the same tick or jump an air gap.
    w = seeded(2);
    for (int x = 45; x <= 50; ++x) {
        sim_write(w, x, 41, ROCK);
        if (x != 45 && x != 49)
            assert(rigid_add(w, x, 40, 1, 1, 0, 0));
    }
    sim_write(w, 45, 40, EMBER);
    for (int t = 1; t <= 30; ++t) {
        a = step(w, (Input){0});
        assert(a.burning == (t >= 8) + (t >= 21) + (t >= 27));
        assert(rigid_at(w, 50, 40) == WOOD);
    }
    release(w);
}

static void burning_prop(void) {
    // Oil arms across the seam even when the wood misses its ignition
    // chance. Water still wins over both.
    for (int wet = 0; wet <= 1; ++wet) {
        World *w = empty();
        for (int x = 55; x <= 70; ++x)
            sim_write(w, x, 65, ROCK);
        assert(rigid_add(w, 63, 64, 1, 1, 0, 0));
        sim_write(w, 64, 63, ROCK); // Keep water from swapping diagonally with the oil.
        sim_write(w, 62, 64, WOOD);
        sim_write(w, 61, 64, OIL);
        sim_write(w, 64, 64, OIL);
        rigid_edit(w, 63, 64, IGNITE);
        step(w, (Input){0});
        assert(sim_at(w, 64, 64) == OIL && sim_at(w, 62, 64) == WOOD);
        if (wet)
            sim_write(w, 63, 63, WATER);
        step(w, (Input){0});
        assert(sim_at(w, 61, 64) == OIL);
        assert(sim_at(w, 64, 64) == (wet ? OIL : FUSE));
        assert(sim_at(w, 62, 64) == WOOD);
        assert(w->transfers.converted == 1);
        step(w, (Input){0});
        assert(sim_at(w, 64, 65) == (wet ? ROCK : AIR));
        assert(wet ? sim_at(w, 62, 64) == WOOD : sim_at(w, 62, 64) == FIRE);
        release(w);
    }
}

static void fire_spread(void) {
    // The two sides catch at different times. Rotation must not change
    // the local spread even when a pixel is skipped or sampled twice.
    for (int spin = 0; spin <= 4; spin += 4) {
        World *w = empty();
        assert(rigid_add(w, 60, 40, 11, 1, 0, spin));
        rigid_edit(w, 65, 40, IGNITE);
        for (int t = 1; t <= 60; ++t) {
            RigidStats a = step(w, (Input){0});
            if (t < 60)
                assert(a.burning == 1 + (t >= 16) + (t >= 31) + (t >= 58));
            else
                assert(a.bodies == 2 && a.burning == 3 && w->transfers.removed == 1);
        }
        release(w);
    }
}

static void heat(void) {
    World *w = empty();
    for (int x = 48; x < 80; ++x)
        sim_write(w, x, 64, ROCK);
    assert(rigid_add(w, 48, 58, 32, 6, 0, 0));
    // A submerged burning pixel cools without consuming a grid or body
    // unit. Its dry neighbors burn out and invalidate only the mask.
    sim_write(w, 60, 57, WATER);
    RigidStats a = step(w, (Input){60, 59, IGNITE, 1, 0, 0});
    assert(a.burning == 4 && w->transfers.converted == 6 && rigid_at(w, 60, 58) == WOOD);
    assert(sim_at(w, 60, 57) == WATER && sim_at(w, 60, 58) == BARRIER);
    for (int t = 2; t <= 59; ++t) {
        a = step(w, (Input){0});
        assert(a.burning >= 4 && !a.builds);
        if (t == 7)
            assert(a.burning > 4);
    }
    a = step(w, (Input){0});
    assert(a.burning > 0 && a.builds == 1 && w->transfers.removed == 4 &&
           piece(w, 0).pixels == 188);
    release(w);

    // A water-cooled pixel interrupts a narrow path even when repeatedly
    // exposed to both its burning neighbor and an adjacent ember.
    w = empty();
    assert(rigid_add(w, 60, 60, 3, 1, 0, 0));
    for (int x = 60; x <= 62; ++x)
        sim_write(w, x, 61, x == 61 ? EMBER : ROCK);
    sim_write(w, 60, 59, ROCK);
    sim_write(w, 62, 59, ROCK);
    sim_write(w, 61, 59, WATER);
    rigid_edit(w, 60, 60, IGNITE);
    for (int t = 1; t <= 30; ++t) {
        a = step(w, (Input){0});
        assert(a.burning == 1 && rigid_at(w, 61, 60) == WOOD && rigid_at(w, 62, 60) == WOOD);
    }
    release(w);
}

static void topology(void) {
    World *w = empty();
    assert(rigid_add(w, 40, 40, 9, 1, 0, 2));
    // Equal fragments keep the left ID. Their center speeds differ by
    // omega times the center separation (six cells at 16 cells/metre).
    RigidStats a = step(w, (Input){44, 40, ERASE, 1, 0, 0});
    PieceInfo l = piece(w, 0), r = piece(w, 1);
    assert(a.bodies == 2 && l.id == 1 && r.id == 2 && l.pixels == 3 && r.pixels == 3);
    assert(l.omega == 2 && r.omega == 2 && fabsf(r.vy - l.vy - 0.75f) < 0.00001f);
    assert(w->transfers.removed == 3);
    assert(step(w, (Input){44, 40, CUT, 1, 1, 0}).bodies == 0);
    release(w);

    w = seeded(376);
    assert(rigid_add(w, 60, 60, 2, 2, 0, 0));
    // Erase opposite corners, leaving two diagonal pixels. A simultaneous
    // cut and ignition of the same local pixel must not resurrect it.
    // Both survivors touch fire, but only one catches on the first tick.
    Frame f = {1, {{59, 60, ERASE, 1, 0, 0}, {62, 61, ERASE, 1, 0, 0}, {60, 59, IGNITE, 1, 0, 0}}};
    assert(sim_step(w, &f, false));
    a = rigid_stats(w);
    assert(a.bodies == 2 && piece(w, 0).pixels == 1 && piece(w, 1).pixels == 1);
    assert(rigid_at(w, 60, 60) == AIR && sim_at(w, 60, 60) == FIRE && a.burning == 1);
    release(w);
}

static void cleanup(void) {
    World *w = empty();
    int y = ROOM_H - 1;
    assert(rigid_add(w, 4, y, 1, 1, 0, 0));
    assert(rigid_add(w, 8, y, 2, 1, 0, 0));
    assert(rigid_add(w, 12, y, 4, 1, 0, 0));
    rigid_edit(w, 15, y, ERASE);
    assert(rigid_spawn(w, (Input){20, y, SPAWN_BOX(1), 1, 1, BACKGROUND_PROP}));
    assert(rigid_add(w, 24, y, 4, 1, 0, 0));
    for (int x = 32; x <= 56; x += 2)
        assert(rigid_add(w, x, y, 1, 1, 0, 0));

    while (w->tick < HZ - 2)
        step(w, (Input){0});
    assert(step(w, (Input){4, y, GRAB, 1, 1, 0}).bodies == 18);
    assert(piece(w, 2).pixels == 3 && piece(w, 3).background);
    Input drag = {.radius = 1};
    assert(rigid_resume_drag(w, 0, &drag));
    RigidSave *save = rigid_save(w);
    assert(save);

    assert(step(w, drag).bodies == 1 && w->transfers.removed == 20);
    assert(!rigid_resume_drag(w, 0, &drag));
    assert(piece(w, 0).id == 5 && piece(w, 0).pixels == 4);
    assert(rigid_at(w, 4, y) == AIR && rigid_at(w, 20, y) == AIR);
    uint64_t digest = w->digest;
    assert(rigid_restore(w, save));
    free(save);
    assert(step(w, drag).bodies == 1 && w->digest == digest);
    assert(rigid_at(w, 24, y) == WOOD && rigid_at(w, 56, y) == AIR);
    release(w);
}

// Keep only the far corner of a large, spinning mask. Its local coordinates
// stay far from the origin through every quadrant of the rotation.
static void corner_fragment(void) {
    World *w = empty();
    assert(rigid_add(w, 180, 150, 128, 16, -38, 10));
    for (int y = 150; y < 166; ++y)
        for (int x = 180; x < 308; ++x)
            if (x < 302 || y < 160)
                rigid_edit(w, x, y, ERASE);
    RigidProfile profile = {0};
    for (int tick = 1; tick <= 40; ++tick) {
        RigidStats stats = step(w, (Input){0});
        rigid_accumulate(w, &profile);
        assert(stats.bodies == 1 && piece(w, 0).pixels == 36);
        int visible = 0;
        TileSet covered = {0};
        for (int y = 0; y < ROOM_H; ++y)
            for (int x = 0; x < ROOM_W; ++x)
                if (rigid_at(w, x, y) == WOOD) {
                    ++visible;
                    sim_mark(&covered, sim_tile(x, y));
                    assert(sim_at(w, x, y) == BARRIER);
                }
        assert(!memcmp(&covered, &w->prop_tiles, sizeof covered));
        // A rotated six-cell square always contains a four-cell square.
        assert(visible >= 16);
    }
    assert(profile.builds == TILES + 1);

    // Forward-map the far corner of the rotated fragment. The origin is
    // outside the fragment, and a second hit may not count a pixel twice.
    PieceInfo p = piece(w, 0);
    int x = (int)floorf(p.x + (127.5f * p.cosine - 15.5f * p.sine));
    int y = (int)floorf(p.y + (127.5f * p.sine + 15.5f * p.cosine));
    uint64_t before = w->transfers.removed;
    rigid_cut(w, x + 32, y, 16);
    assert(w->transfers.removed == before);
    rigid_cut(w, x, y, 0);
    assert(w->transfers.removed > before);
    uint64_t removed = w->transfers.removed;
    rigid_cut(w, x, y, 0);
    assert(w->transfers.removed == removed);
    release(w);
}

enum { CONTINUE = 5000, SPLASH = 25 };
typedef struct {
    uint64_t digest;
    RigidStats rigid;
    int queued;
} Tick;

static Tick observe(const World *w) {
    Tick t = {.digest = w->digest, .rigid = rigid_stats(w)};
    for (int i = 0; i < TILES; ++i)
        t.queued += w->tiles[i].fuses;
    return t;
}

static void compare(Tick a, Tick b) {
    assert(a.rigid.solver == b.rigid.solver);
    assert(a.rigid.contacts == b.rigid.contacts && a.rigid.points == b.rigid.points);
    assert(a.rigid.impulses == b.rigid.impulses);
    assert(a.rigid.masks == b.rigid.masks && a.rigid.coverage == b.rigid.coverage);
    assert(a.rigid.particles == b.rigid.particles && a.rigid.airborne == b.rigid.airborne);
    assert(a.queued == b.queued && a.rigid.awake == b.rigid.awake);
    assert(a.digest == b.digest);
}

static void continuation(void) {
    World *w = empty();
    for (int x = 50; x < 78; ++x)
        sim_write(w, x, 128, ROCK);
    for (int y = 112; y >= 96; y -= 8)
        assert(rigid_add(w, 56, y, 16, 8, 0, 0));
    for (int x = 150; x < 232; ++x) {
        sim_write(w, x, 128, ROCK);
        for (int y = 100; y < 128; ++y)
            sim_write(w, x, y, x == 150 || x == 231 ? ROCK : WATER);
    }
    sim_write(w, 160, 76, ROCK);
    sim_write(w, 220, 76, ROCK);
    assert(rigid_add(w, 159, 68, 64, 8, 0, 0));
    for (int i = 0; i < 120; ++i)
        step(w, (Input){0});
    Tick rest = observe(w);
    assert(rest.rigid.bodies == 4 && !rest.rigid.awake && rest.rigid.points > 0);
    RigidSave *stack = rigid_save(w);
    assert(stack);
    World *other = empty();
    assert(!rigid_restore(other, stack));
    release(other);
    Tick *trace = calloc(CONTINUE + SPLASH + 1, sizeof *trace);
    assert(trace);
    RigidSave *splash = NULL;
    int saved = 0;
    uint64_t hash = 0;
    for (int pass = 0; pass < 3; ++pass) {
        if (pass == 1) {
            assert(rigid_restore(w, stack));
            demo_damage(w);
            compare(rest, observe(w));
        } else if (pass == 2) {
            assert(saved && splash && rigid_restore(w, splash));
            demo_damage(w);
            compare(trace[saved], observe(w));
        }
        for (int i = pass == 2 ? saved + 1 : 1; i <= CONTINUE + SPLASH; ++i) {
            Frame f = {.tick = w->tick + 1};
            if (i == 1)
                f.slots[0] = (Input){195, 70, CUT, 1, 1, 0};
            if (i == 10) {
                f.slots[0] = (Input){160, 77, ERASE, 2, 0, 0};
                f.slots[1] = (Input){220, 77, ERASE, 2, 0, 0};
            }
            if (i == SPLASH) {
                f.slots[0] = (Input){350, 60, POUR_OIL, 1, 0, 0};
                f.slots[1] = (Input){350, 60, IGNITE, 1, 0, 0};
            }
            if (i == 100)
                f.slots[0] = (Input){64, 128, CUT, 1, 2, 0};
            assert(sim_step(w, &f, false));
            Tick got = observe(w);
            if (pass == 0) {
                trace[i] = got;
                hash = sim_mix(hash, got.digest);
                if (i == 1)
                    assert(got.rigid.bodies == 5 && got.rigid.awake >= 2);
                if (i == SPLASH) {
                    assert(got.queued > 0 && got.rigid.airborne > 0);
                    saved = i;
                    splash = rigid_save(w);
                }
                if (i == 100)
                    assert(got.rigid.awake >= 3);
            } else
                compare(trace[i], got);
        }
    }
    printf("Restored stack and breaking beam: %d ticks %016" PRIx64 "\n", CONTINUE, hash);
    free(trace);
    free(splash);
    free(stack);
    release(w);
}

static void firs(void) {
    World *w = empty();
    for (int r = 1; r <= MAX_RADIUS; ++r) {
        Input in = {32 * r, 100, SPAWN_FIR(r), r, 1, 0};
        PropShape shape = demo_shape(in);
        PropRect b = shape.bounds;
        assert(b.y + b.height - 1 == in.y && b.x + b.width / 2 == in.x);
        assert(rigid_spawn(w, in));
        PieceInfo fir = piece(w, r - 1);
        assert(fir.anchored && fir.background && !fir.awake);
        assert(rigid_at(w, in.x, b.y) == WOOD && rigid_at(w, in.x, in.y) == WOOD);
        assert(sim_at_for(w, in.x, b.y, GRAIN) == AIR);
        assert(!rigid_foreground_at(w, in.x, in.y) && !rigid_at(w, b.x, b.y));
        // A clean slice through the bare trunk must leave exactly two
        // components, even at scales that skip rows of the source art.
        for (int x = b.x; x < b.x + b.width; ++x)
            rigid_edit(w, x, in.y - 5, ERASE);
    }
    // All trunks still have roots until the cuts are resolved. Only
    // detached crowns need terrain contact in the solver.
    assert(!tile_colliders(w).polygons);
    RigidStats stats = step(w, (Input){0});
    assert(tile_colliders(w).polygons);
    assert(stats.bodies == 2 * MAX_RADIUS && stats.awake == MAX_RADIUS);
    for (int i = 0; i < MAX_RADIUS; ++i) {
        PieceInfo stump = piece(w, i), crown = piece(w, MAX_RADIUS + i);
        assert(stump.anchored && stump.id == (unsigned)i + 1 && !stump.vy);
        assert(!crown.anchored && crown.background && crown.vy > 0 && crown.pixels > stump.pixels);
    }
    release(w);
}

static void last_root(void) {
    World *w = empty();
    Input in = {64, 90, SPAWN_FIR(MAX_RADIUS), MAX_RADIUS, 1, 0};
    step(w, in);
    PieceInfo tree = piece(w, 0);
    for (int x = 52; x <= 76; ++x)
        if (x != in.x)
            rigid_edit(w, x, in.y, ERASE);
    assert(step(w, (Input){0}).bodies == 1);
    assert(piece(w, 0).anchored && piece(w, 0).y == tree.y);
    // Burning the last anchor releases the entire surviving tree.
    rigid_edit(w, in.x, in.y, IGNITE);
    for (int i = 0; i < (FIRE_TICKS - 1); ++i) {
        step(w, (Input){0});
        assert(piece(w, 0).anchored && piece(w, 0).y == tree.y);
    }
    assert(step(w, (Input){0}).bodies == 1);
    PieceInfo free_tree = piece(w, 0);
    assert(!free_tree.anchored && free_tree.vy > 0 && free_tree.y > tree.y);
    release(w);
}

// The last 32 boxes reuse the first batch's support slots. Compare every
// tick across worker-count changes, a checkpoint, oil and collisions.
static void parallel_drop(void) {
    enum { COLUMNS = 68, ROWS_OF_BOXES = 8 };
    World *serial = empty(), *parallel = empty();
    Workers *two = workers_open(2), *four = workers_open(4);
    assert(two && four);
    for (int j = 0; j < 2; ++j) {
        World *w = j ? parallel : serial;
        w->hash_state = false;
        for (int x = 0; x < 10 * (COLUMNS + 2); ++x) {
            sim_write(w, x, 108, ROCK);
            sim_write(w, x, 107, OIL);
        }
        for (int i = 0; i < COLUMNS * ROWS_OF_BOXES; ++i)
            assert(
                rigid_add(w, 10 + 10 * (i % COLUMNS), 20 + 10 * (i / COLUMNS), 8, 8, 6, i % 3 - 1));
        w->hash_state = true;
        sim_commit(w, true);
    }
    for (int i = 0; i < 48; ++i) {
        if (i == 12) {
            // Restore the busy solver into a fresh shell and resume in parallel.
            size_t size;
            uint8_t *image = checkpoint_encode(parallel, SIZE_MAX, &size);
            assert(image);
            World *restored =
                checkpoint_decode(image, size, parallel->seeds.game, i, true, parallel->textures);
            free(image);
            assert(restored && !restored->workers && restored->digest == serial->digest);
            release(parallel);
            parallel = restored;
            demo_damage(parallel);
        }
        parallel->workers = i % 3 == 0 ? two : four;
        Frame frame = {.tick = serial->tick + 1};
        assert(sim_step(serial, &frame, false) && sim_step(parallel, &frame, false));
        assert(serial->digest == parallel->digest);
    }
    sim_close(parallel);
    free(parallel);
    release(serial);
    workers_close(four);
    workers_close(two);
}

int main(void) {
    parallel_drop();
    nearby_grab();
    prop_scales();
    firs();
    last_root();
    sloped_colliders();
    terrain_surfaces();
    seams();
    background_contacts();
    background_liquid(WATER);
    background_liquid(OIL);
    sand_bed();
    sand_on_prop(false, false);
    sand_on_prop(false, true);
    sand_on_prop(true, false);
    sand_on_prop(true, true);
    change_carrier();
    sand_slope();
    falling_sand();
    sand_layer();
    struck_shelf(5, false);
    struck_shelf(11, false);
    struck_shelf(11, true);
    submerged_sand();
    submerged_stain();
    swept();
    buoyancy();
    passenger();
    boats();
    tow(SPAWN_BOAT(8), WATER, false);
    tow(SPAWN_TROLLEY, OIL, false);
    tow(SPAWN_TROLLEY, game_material_find(demo.lua, demo_materials(), "coal"), false);
    roll_trolley(0, false, 0.995f, 24);
    roll_trolley(1, false, 0.8f, 24);
    roll_trolley(2, true, 0.8f, 24);
    // The 45-degree pile can shed loose cargo without overturning the cart.
    roll_trolley(4, true, 0.6f, 12);
    tow(SPAWN_BEAM(8), GRAIN, false);
    tow(SPAWN_BEAM(8), GRAIN, true);
    enclosed_cargo();
    obstructed_cargo();
    cargo(POUR_SAND, GRAIN, false);
    cargo(POUR_WATER, WATER, false);
    cargo(POUR_OIL, OIL, false);
    cargo(POUR_SAND, GRAIN, true);
    cargo(POUR_WATER, WATER, true);
    cargo(POUR_OIL, OIL, true);
    thin_shelf(GRAIN);
    thin_shelf(WATER);
    thin_shelf(OIL);
    for (int material = GRAIN; material <= OIL; ++material) {
        fast_lift(material, 7, false);
        fast_lift(material, 31, false);
    }
    for (int material = WATER; material <= OIL; ++material) {
        fast_lift(material, 31, true);
        submerged_lift(material, 1);
        submerged_lift(material, 6);
    }
    layered_tank(6, 100);
    layered_tank(4, 40);
    splashes();
    fire_contact();
    burning_prop();
    fire_spread();
    heat();
    topology();
    cleanup();
    corner_fragment();
    continuation();
    return 0;
}
