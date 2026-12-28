#include "checkpoint.h"
#include "demo.h"
#include "game_material.h"
#include "rigid.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static World *empty(void) {
    World *w = calloc(1, sizeof *w);
    assert(w && demo_restore(w, 42, 0));
    return w;
}

static void close_world(World *w) {
    sim_close(w);
    free(w);
}

static PieceInfo piece(const World *w, int index) {
    PieceInfo info;
    assert(rigid_piece(w, index, &info));
    return info;
}

static void step(World *w) {
    assert(sim_step(w, &(Frame){.tick = w->tick + 1}, false));
}

static World *restore(const World *w) {
    size_t size;
    uint8_t *bytes = checkpoint_encode(w, SIZE_MAX, &size);
    assert(bytes);
    World *peer = checkpoint_decode(bytes, size, w->seeds.game, w->tick, true, w->textures);
    free(bytes);
    assert(peer && peer->digest == w->digest);
    return peer;
}

static Texel ink(const World *w, int x, int y) {
    RigidOverlay *overlay = malloc(sizeof *overlay);
    Grid *grid = malloc(sizeof *grid);
    assert(grid && overlay);
    memcpy(*grid, w->cells, sizeof *grid);
    rigid_draw(w, *grid, overlay);
    Texel result = art_read(&overlay->texel, sim_tile(x, y))[sim_index(x, y)];
    if (texture_dynamic(texture_id(result)))
        result = skin_resolve(&overlay->skins, w->textures, result);
    free(overlay);
    free(grid);
    return result;
}

static void templates(void) {
    PropDef d = {.materials = demo_materials(), .width = 128, .height = 16};
    assert(rigid_valid_prop(&d));
    ++d.height;
    assert(!rigid_valid_prop(&d));
    d.width = 0;
    assert(!rigid_valid_prop(&d));
    d.width = 3;
    d.height = 5;
    PropRect b;
    assert(!rigid_make_prop(&d, INT_MIN, INT_MIN, 0, &b));
    d.liquid = WATER;
    assert(!rigid_valid_prop(&d));
    d.volume = 500;
    assert(rigid_valid_prop(&d));
    d.fuse = 3;
    assert(!rigid_valid_prop(&d));

    Texture *mask = texture_image(2, 2, (uint8_t[]){'J', 0, 0, 0}, 4);
    assert(mask);
    d = (PropDef){
        .materials = demo_materials(), .width = 6, .height = 8, .mask = mask, .rooted = true};
    assert(!rigid_valid_prop(&d));
    d.rooted = false;
    assert(rigid_valid_prop(&d));
    World *w = empty();
    TextureCatalog *catalog = texture_create();
    assert(catalog);
    material_install(catalog, demo_materials());
    w->textures = catalog;
    Input in = {100, 20, PLACEMENT_FIRST, 1, 0, 0};
    assert(rigid_spawn(w, in) && !w->rigid);
    Operation key = (Operation)in.op;
    assert(prop_bind(catalog, key, &d));
    texture_release(mask);
    PropShape preview = rigid_prop_shape(in, prop_placement(catalog, key));
    assert(preview.masked && preview.bounds.x == 97 && preview.bounds.y == 16);
    assert(rigid_spawn(w, in));
    assert(piece(w, 0).pixels == 12);
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 6; x++)
            assert((rigid_at(w, 97 + x, 16 + y) != AIR) == rigid_footprint(preview, d.mask, x, y));
    close_world(w);
    texture_destroy(catalog);
}

// A detached image and mask can disappear before map installation.
static void detached(void) {
    Texture *image = texture_image(2, 1, (uint8_t[]){0, 'J'}, 2);
    Texture *mask = texture_image(2, 1, (uint8_t[]){'w', 'w'}, 2);
    assert(image && mask);
    PropDef d = {.materials = demo_materials(),
                 .width = 6,
                 .height = 7,
                 .image = image,
                 .mask = mask,
                 .bottom = true,
                 .rooted = true,
                 .tile = true,
                 .background = true};
    PropRect b;
    struct Piece *ready = rigid_make_prop(&d, 73, 68, 0, &b);
    assert(ready && b.x == 70 && b.y == 62);
    texture_release(mask);
    texture_release(image);
    World *w = empty();
    assert(rigid_install(w, ready, b));
    rigid_finish_install(w);
    assert(piece(w, 0).anchored && piece(w, 0).background && piece(w, 0).pixels == 42);
    assert(ink(w, 70, 62) == BARE_INK + WOOD && ink(w, 71, 62) == 'J');
    assert(rigid_paint(w, 70, 62, 'P'));
    assert(ink(w, 70, 62) == 'P' && ink(w, 71, 62) == 'J');
    step(w);
    World *peer = restore(w);
    assert(ink(peer, 70, 62) == 'P' && ink(peer, 71, 62) == 'J');
    close_world(peer);
    close_world(w);
}

static void rock_surfaces(void) {
    World *w = empty();
    PropDef rock = {.width = 8, .height = 8, .rooted = true, .material = ROCK};
    assert(rigid_spawn_prop(w, &rock, 100, 50, 1));
    assert(rigid_paint(w, 100, 50, 'C'));
    assert(ink(w, 100, 50) == 'C');
    rigid_stain(w, 100, 50, BLOOD);
    assert(ink(w, 100, 50) == BLOOD_INK);

    // A transparent pixel must retain its material even when the skin is
    // large enough to be cached and the underlying cell belongs to water.
    rock.background = true;
    rock.image = texture_image(2, 1, (uint8_t[]){0, 'J'}, 2);
    assert(rock.image && rigid_spawn_prop(w, &rock, 120, 50, 2));
    texture_release(rock.image);
    sim_write(w, 116, 50, WATER);
    assert(ink(w, 116, 50) == (BARE_INK + ROCK) && ink(w, 120, 50) == 'J');
    assert(rigid_paint(w, 116, 50, 'P') && ink(w, 116, 50) == 'P');
    step(w);
    World *peer = restore(w);
    assert(ink(peer, 116, 50) == 'P' && ink(peer, 117, 50) == (BARE_INK + ROCK));
    assert(ink(peer, 100, 50) == BLOOD_INK);
    close_world(peer);
    close_world(w);
}

static void pass_through_roots(void) {
    World *w = empty();
    PropDef def = {
        .width = 16, .height = 20, .rooted = true, .background = true, .pass_through = true};
    assert(rigid_spawn_prop(w, &def, 100, 50, 1) && piece(w, 0).anchored);
    assert(ink(w, 100, 40) == BARE_INK + WOOD);
    uint8_t salt = game_material_find(demo.lua, w->mat, "salt");
    assert(material_powder(w->mat, salt));
    for (int x = 92; x < 108; ++x)
        sim_write(w, x, 59, ROCK);

    // Brush both powders into the mask. They settle on the real floor inside it.
    Frame fill = {.tick = 1,
                  .slots = {{.x = 96, .y = 45, .op = frame_fill(GRAIN), .radius = 1},
                            {.x = 104, .y = 45, .op = frame_fill(salt), .radius = 1}}};
    assert(sim_step(w, &fill, false));
    for (int i = 0; i < 25; ++i)
        step(w);
    assert(sim_at_for(w, 96, 58, GRAIN) == GRAIN && sim_at_for(w, 104, 58, salt) == salt);
    assert(rigid_at(w, 96, 58) == WOOD && rigid_at(w, 104, 58) == WOOD);
    assert(!rigid_stats(w).airborne && !w->transfers.ejected);

    World *peer = restore(w);
    for (int x = 92; x < 108; ++x) {
        rigid_edit(w, x, 50, CUT);
        rigid_edit(peer, x, 50, CUT);
    }
    step(w);
    step(peer);
    assert(peer->digest == w->digest && rigid_stats(w).bodies == 2);
    assert(piece(w, 0).anchored && !piece(w, 1).anchored && piece(w, 1).vy > 0);
    assert(sim_at_for(w, 100, 42, GRAIN) == BARRIER && sim_at_for(w, 100, 42, salt) == BARRIER);
    assert(sim_at_for(w, 100, 55, GRAIN) == AIR);
    close_world(peer);
    close_world(w);
}

static void split_and_sleep(void) {
    World *w = empty();
    RigidEvents *events = calloc(1, sizeof *events);
    assert(events);
    rigid_bind_events(w, events);
    Texture *image = texture_image(2, 1, (uint8_t[]){'J', 'P'}, 2);
    assert(image);
    PropDef d = {.materials = demo_materials(),
                 .width = 11,
                 .height = 6,
                 .rooted = true,
                 .image = image,
                 .liquid = OIL,
                 .volume = 300};
    const uint64_t id = UINT64_MAX - 7;
    assert(rigid_spawn_prop(w, &d, 100, 50, id));
    texture_release(image);
    assert(piece(w, 0).anchored && piece(w, 0).instance == id);
    assert(rigid_paint(w, 95, 47, 'R'));
    for (int y = 47; y < 53; y++)
        rigid_edit(w, 100, y, CUT);
    step(w);
    assert(events->count == 1 && !events->items[0].exploded && events->items[0].fragments == 2 &&
           events->items[0].instance == id);
    assert(piece(w, 0).instance == id && piece(w, 1).instance == 0);
    assert(piece(w, 0).volume + piece(w, 1).volume <= 300);
    assert(ink(w, 95, 47) == 'R' && ink(w, 96, 47) == 'J' && ink(w, 105, 47) == 'P');
    World *peer = restore(w);
    assert(ink(peer, 95, 47) == 'R' && ink(peer, 96, 47) == 'J' && ink(peer, 105, 47) == 'P');
    step(w);
    step(peer);
    assert(w->digest == peer->digest);
    assert(rigid_destroy_prop(peer, id) && rigid_stats(peer).bodies == 1);
    assert(rigid_destroy_prop(peer, id) && rigid_stats(peer).bodies == 1);
    RigidStore store = {0};
    assert(rigid_unload(w, &store));
    assert(rigid_reload(w, &store));
    assert(piece(w, 0).instance == id);
    assert(rigid_unload(w, &store));
    rigid_destroy_frozen(&store, id);
    assert(rigid_reload(w, &store) && rigid_stats(w).bodies == 1);
    rigid_discard(&store);
    free(events);
    close_world(peer);
    close_world(w);
}

static void long_props(void) {
    World *w = empty();
    assert(rigid_open(w));
    assert(!rigid_add(w, 50, 20, 1, 256, 0, 0));
    assert(!rigid_add(w, 50, 20, 9, 255, 0, 0));
    assert(rigid_add(w, 50, 20, 8, 255, 0, 0));
    assert(rigid_at(w, 57, 274) == WOOD);
    assert(!rigid_add(w, 70, 20, 256, 1, 0, 0));
    assert(!rigid_add(w, 70, 20, 255, 9, 0, 0));
    // Stretch across the full column array and sample both sides of offset 65536.
    uint8_t *pixels = malloc(512 * 256);
    assert(pixels);
    memset(pixels, 'C', 512 * 128);
    memset(pixels + 512 * 128, 'J', 512 * 128);
    Texture *image = texture_image(512, 256, pixels, 512 * 256);
    free(pixels);
    PropDef beam = {.width = 255, .height = 8, .image = image};
    assert(image && rigid_spawn_prop(w, &beam, 197, 24, 1));
    texture_release(image);
    assert(rigid_at(w, 324, 27) == WOOD);
    assert(ink(w, 324, 23) == 'C' && ink(w, 324, 24) == 'J');
    step(w);
    World *peer = restore(w);
    assert(piece(peer, 0).height == 255 && piece(peer, 0).pixels == 8 * 255);
    assert(piece(peer, 1).width == 255 && piece(peer, 1).pixels == 8 * 255);
    close_world(peer);
    close_world(w);
}

static void masked_fill(void) {
    uint8_t pixels[16 * 17] = {0};
    memset(pixels, 'J', 257);
    PropDef d = {.materials = demo_materials(),
                 .width = 16,
                 .height = 17,
                 .fill = UINT8_MAX,
                 .liquid = WATER};
    for (int extra = 0; extra <= 1; ++extra) {
        Texture *mask = texture_image(16, 17, pixels, sizeof pixels);
        assert(mask);
        d.mask = mask;
        assert(rigid_valid_prop(&d) == !extra);
        World *w = empty();
        assert(rigid_spawn_prop(w, &d, 200, 200, 1) == !extra);
        if (!extra) {
            assert(piece(w, 0).volume == UINT16_MAX);
            step(w);
            World *peer = restore(w);
            assert(piece(peer, 0).volume == UINT16_MAX);
            close_world(peer);
        }
        close_world(w);
        texture_release(mask);
        pixels[257] = 'J';
    }
}

static void components(void) {
    PropDef d = {.materials = demo_materials(),
                 .width = 16,
                 .height = 17,
                 .fill = UINT8_MAX,
                 .random_liquid = true};
    assert(!rigid_valid_prop(&d)); // Reservoir would overflow a checkpoint field.
    d.fill = 2;
    assert(rigid_valid_prop(&d));
    d.volume = 1;
    assert(!rigid_valid_prop(&d));
    d = (PropDef){.materials = demo_materials(),
                  .width = 7,
                  .height = 7,
                  .material = ROCK,
                  .circle = true,
                  .spin = true};
    assert(rigid_valid_prop(&d));
    ++d.height;
    assert(!rigid_valid_prop(&d));
    --d.height;
    d.material = WATER;
    assert(!rigid_valid_prop(&d));
    d.material = ROCK;
    d.rooted = true;
    assert(!rigid_valid_prop(&d));
    d.rooted = false;

    World *w = empty();
    TextureCatalog *c = texture_create();
    assert(c);
    material_install(c, demo_materials());
    w->textures = c;
    PropDef second = {.width = 3, .height = 5, .resistant = true, .allow_background = true};
    assert(prop_bind(c, PLACEMENT_FIRST, &d));
    assert(prop_bind(c, PLACEMENT_LAST, &second));
    Input in = {100, 70, PLACEMENT_FIRST, 1, 1, BACKGROUND_PROP};
    assert(rigid_spawn(w, in));
    assert(piece(w, 0).omega && !piece(w, 0).background && rigid_at(w, 100, 70) == ROCK);
    rigid_edit(w, 100, 70, CUT);
    in.x = 200;
    in.op = PLACEMENT_LAST;
    assert(rigid_spawn(w, in));
    assert(piece(w, 1).background && rigid_at(w, 200, 70) == WOOD);
    rigid_edit(w, 200, 70, CUT);
    step(w);
    assert(piece(w, 0).pixels == 48 && piece(w, 1).pixels == 15);
    World *peer = restore(w);
    rigid_cut(peer, 200, 70, CUT_RADIUS);
    step(peer);
    step(w);
    assert(w->digest == peer->digest);
    close_world(peer);
    close_world(w);
    texture_destroy(c);
}

static void seeded_fill(void) {
    World *w = empty();
    PropDef d = {
        .materials = demo_materials(), .width = 5, .height = 6, .fill = 7, .random_liquid = true};
    for (int i = 0; i <= OIL - WATER; ++i) {
        PropRect b;
        struct Piece *p = rigid_make_prop(&d, 50 + 10 * i, 100, i, &b);
        assert(p && rigid_install(w, p, b));
        assert(piece(w, i).liquid == WATER + i && piece(w, i).volume == 210);
    }
    rigid_finish_install(w);
    close_world(w);
}

static void short_fuse(void) {
    World *w = empty();
    PropDef d = {.materials = demo_materials(), .width = 4, .height = 3, .fuse = 2};
    RigidEvents *events = calloc(1, sizeof *events);
    assert(events);
    rigid_bind_events(w, events);
    assert(rigid_spawn_prop(w, &d, 100, 50, 42));
    step(w);
    World *peer = restore(w);
    assert(events->count == 0);
    step(w);
    step(peer);
    assert(w->digest == peer->digest && !rigid_stats(w).bodies);
    assert(events->count == 1 && events->items[0].exploded && !events->items[0].fragments &&
           events->items[0].instance == 42);
    free(events);
    close_world(peer);
    close_world(w);
}

static void hardness(void) {
    World *w = empty();
    demo_damage(w);
    assert(rigid_spawn(w, (Input){60, 60, SPAWN_BOX(6), 6, 1, 0}));
    assert(rigid_spawn(w, (Input){100, 60, SPAWN_STONE(6), 6, 1, 0}));
    PieceInfo stone = piece(w, 1);
    assert(stone.material == ROCK && stone.width == 16 && stone.height == 16);
    assert(!rigid_at(w, 92, 52) && rigid_at(w, 100, 52) == ROCK);
    sim_begin_edits(w);
    DamageEvent hit = {.kind = DAMAGE_MANUAL, .slot = -1, .name = "chip", .amount = 1};
    hit.piece = piece(w, 0).id;
    assert(rigid_damage(w, hit, false) && w->transfers.removed == 1);
    hit.piece = stone.id;
    hit.amount = 1.99;
    assert(rigid_damage(w, hit, false) && w->transfers.removed == 1);
    hit.amount = 2;
    assert(rigid_damage(w, hit, false) && w->transfers.removed == 1);
    step(w);
    assert(piece(w, 0).pixels == 35 && rigid_stats(w).bodies == 3);
    assert(piece(w, 1).pixels + piece(w, 2).pixels == stone.pixels);
    assert(piece(w, 2).pixels >= stone.pixels / 4);
    close_world(w);
}

// Both drops register a hard impact. Only the faster one splits stone.
static void stone_drop(int floor_y, bool split) {
    World *w = empty();
    DemoHits hits;
    demo_track_damage(w, &hits);
    for (int x = 80; x < 120; ++x)
        sim_write(w, x, floor_y, ROCK);
    assert(rigid_spawn(w, (Input){100, 40, SPAWN_STONE(6), 6, 1, 0}));
    unsigned pixels = piece(w, 0).pixels;
    while (!hits.prop_kinds[DAMAGE_IMPACT] && w->tick < 90)
        step(w);
    assert(hits.prop_kinds[DAMAGE_IMPACT] == 1);
    assert(rigid_stats(w).bodies == 1 + split && !w->transfers.removed);
    assert(piece(w, 0).pixels + (split ? piece(w, 1).pixels : 0) == pixels);
    close_world(w);
}

// Neither a packed section nor a one-cell bridge can yield to a dent.
// An explicit cut can still split the bridge into two separate pieces.
static void blocked_dents(void) {
    World *w = empty();
    demo_damage(w);
    const PropDef *cart = prop_placement(w->textures, SPAWN_TROLLEY);
    PropDef bar = {.width = 7, .height = 3, .material = cart->material, .rooted = true};
    assert(rigid_spawn_prop(w, &bar, 100, 100, 1));
    DamageEvent hit = {.kind = DAMAGE_MANUAL,
                       .slot = -1,
                       .instance = 1,
                       .name = "hammer",
                       .amount = 255,
                       .x = 100,
                       .y = 100};
    sim_begin_edits(w);
    assert(rigid_damage(w, hit, true));
    step(w);
    assert(!piece(w, 0).revision && piece(w, 0).pixels == 21);
    sim_begin_edits(w);
    rigid_edit(w, 100, 99, ERASE);
    rigid_edit(w, 100, 101, ERASE);
    assert(rigid_damage(w, hit, true));
    step(w);
    assert(rigid_stats(w).bodies == 1 && piece(w, 0).pixels == 19);
    assert(w->transfers.removed == 2 && rigid_at(w, 100, 100) == cart->material);
    rigid_edit(w, 100, 100, CUT);
    step(w);
    assert(rigid_stats(w).bodies == 2 && piece(w, 0).pixels == 9 && piece(w, 1).pixels == 9);
    close_world(w);
}

static void trolley(void) {
    World *w = empty();
    DemoHits hits;
    demo_track_damage(w, &hits);
    const PropDef *def = prop_placement(w->textures, SPAWN_TROLLEY);
    assert(def && !strcmp(w->mat->names[def->material], "steel"));
    assert(rigid_spawn(w, (Input){100, 100, SPAWN_TROLLEY, 1, 1, 0}));
    PieceInfo cart = piece(w, 0);
    assert(rigid_at(w, 100, 101) == def->material && !rigid_at(w, 99, 100));
    assert(rigid_paint(w, 100, 101, 'P'));
    sim_begin_edits(w);
    DamageEvent hit = {.kind = DAMAGE_MANUAL,
                       .slot = -1,
                       .piece = cart.id,
                       .name = "hammer",
                       .x = 100,
                       .y = 101,
                       .amount = 2};
    assert(rigid_damage(w, hit, true) && rigid_at(w, 100, 101) == def->material);
    hit.amount = 3;
    assert(rigid_damage(w, hit, true));
    step(w);
    assert(!rigid_at(w, 100, 101) && rigid_at(w, 99, 100) == def->material);
    assert(ink(w, 99, 100) == 'P');
    assert(!w->transfers.removed && !w->transfers.added && piece(w, 0).pixels == cart.pixels);
    World *peer = restore(w);
    demo_damage(peer);

    // Cover the entire mask, including destinations later in traversal order.
    PropDef bomb = {.width = 1, .height = 1, .fuse = 1, .radius = 40};
    assert(rigid_spawn_prop(w, &bomb, 100, 96, 0));
    assert(rigid_spawn_prop(peer, &bomb, 100, 96, 0));
    step(w);
    step(peer);
    assert(hits.prop_kinds[DAMAGE_BLAST] == cart.pixels);
    assert(w->digest == peer->digest && w->transfers.removed == 1);
    assert(rigid_stats(w).bodies == 1 && piece(w, 0).pixels == cart.pixels);
    assert(piece(w, 0).revision == 2 && piece(w, 0).id == cart.id);
    close_world(peer);
    close_world(w);
}

static bool spare_rivet(void *context, World *w, const DamageEvent *event, bool *carve) {
    if (!demo_hit(context, w, event, carve))
        return false;
    if (event->x == 100 && event->y == 99)
        *carve = false;
    return true;
}

// A veto in the back of a thin plate braces both faces. The spans on
// either side can still buckle, with no preferred traversal direction.
static void braced_plate(void) {
    World *w = empty();
    demo_damage(w);
    w->damage.emit = spare_rivet;
    uint8_t pixels[8][17] = {0};
    memset(pixels[2], 'S', 17);
    memset(pixels[3], 'D', 17);
    for (int y = 4; y < 8; ++y)
        pixels[y][0] = pixels[y][16] = 'D';
    Texture *mask = texture_image(17, 8, (uint8_t *)pixels, sizeof pixels);
    assert(mask);
    PropDef plate = {.width = 17,
                     .height = 8,
                     .rooted = true,
                     .mask = mask,
                     .material = prop_placement(w->textures, SPAWN_TROLLEY)->material};
    assert(rigid_spawn_prop(w, &plate, 100, 100, 1));
    texture_release(mask);
    PropDef bomb = {.width = 1, .height = 1, .fuse = 1};
    assert(rigid_spawn_prop(w, &bomb, 100, 92, 0));
    step(w);
    assert(rigid_stats(w).bodies == 1 && piece(w, 0).pixels == 42);
    assert(rigid_at(w, 100, 98) && rigid_at(w, 100, 99));
    assert(!rigid_at(w, 96, 98) && !rigid_at(w, 104, 98));
    for (int y = 98; y <= 103; ++y)
        for (int dx = 1; dx <= 8; ++dx)
            assert(rigid_at(w, 100 - dx, y) == rigid_at(w, 100 + dx, y));
    close_world(w);
}

// Fix the wheels in place to measure deformation separately from launch.
static void trolley_blast(void) {
    World *w = empty();
    demo_damage(w);
    PropDef cart = *prop_placement(w->textures, SPAWN_TROLLEY);
    cart.rooted = true;
    PropDef bomb = *prop_placement(w->textures, SPAWN_BOMB);
    bomb.fuse = 1;
    assert(rigid_spawn_prop(w, &cart, 100, 100, 1));
    unsigned pixels = piece(w, 0).pixels;
    assert(rigid_paint(w, 103, 102, 'P'));
    assert(!rigid_heat(w, 103, 105, 96));
    assert(rigid_spawn_prop(w, &bomb, 103, 95, 0));
    unsigned charge = piece(w, 1).pixels;
    step(w);
    assert(rigid_stats(w).bodies == 1 && piece(w, 0).pixels == pixels);
    assert(w->transfers.removed == charge && !w->transfers.added);

    // A continuous five-cell deck bows down between the wheel mounts.
    int previous = 102;
    for (int x = 96; x < 110; ++x) {
        int top = 101;
        while (top <= 106 && !rigid_at(w, x, top))
            ++top;
        assert(top <= 106 && abs(top - previous) <= 1);
        for (int y = top; y < top + 5; ++y)
            assert(rigid_at(w, x, y) == cart.material);
        assert(!rigid_at(w, x, top + 5));
        if (x == 103)
            assert(top >= 104 && rigid_temperature(w, x, top + 4) > 0);
        previous = top;
    }
    // Both uprights flare away from the blast. The wheel hubs stay put.
    assert(!rigid_at(w, 90, 95) && rigid_at(w, 86, 95) == cart.material);
    assert(!rigid_at(w, 117, 95) && rigid_at(w, 121, 95) == cart.material);
    assert(rigid_at(w, 92, 109) == cart.material && rigid_at(w, 113, 109) == cart.material);
    World *peer = restore(w);
    demo_damage(peer);
    for (int i = 0; i < FLASH_TICKS; ++i) {
        step(w);
        step(peer);
        assert(peer->digest == w->digest);
    }
    // The bright lip and painted stripe follow the steel after the flash.
    assert(ink(w, 103, 105) == 'S' && ink(peer, 103, 105) == 'S');
    assert(ink(w, 103, 106) == 'P' && ink(peer, 103, 106) == 'P');
    close_world(peer);
    close_world(w);
}

static float trolley_spin(int x) {
    World *w = empty();
    demo_damage(w);
    PropDef bomb = *prop_placement(w->textures, SPAWN_BOMB);
    bomb.fuse = 1;
    assert(rigid_spawn(w, (Input){100, 100, SPAWN_TROLLEY, 1, 1, 0}));
    assert(rigid_spawn_prop(w, &bomb, x, 95, 0));
    step(w);
    PieceInfo cart = piece(w, 0);
    assert(cart.revision && rigid_stats(w).bodies == 1);
    close_world(w);
    return cart.omega;
}

static uint8_t material(const World *w, const char *name) {
    return game_material_find(demo.lua, w->mat, name);
}

// Inspect the seam before the solver moves the fragments apart.
static uint64_t ice_crack(uint64_t seed) {
    World *w = calloc(1, sizeof *w);
    assert(w && demo_restore(w, seed, 0));
    demo_damage(w);
    const PropDef *cube = prop_placement(w->textures, SPAWN_ICE(6));
    assert(cube && cube->material == material(w, "ice"));
    assert(w->mat->cells[cube->material].alpha == w->mat->cells[material(w, "glass")].alpha);
    assert(rigid_spawn_prop(w, cube, 100, 100, 42));
    assert(piece(w, 0).pixels == 256);
    RigidEvents *events = calloc(1, sizeof *events);
    assert(events);
    rigid_bind_events(w, events);
    sim_begin_edits(w);
    DamageEvent hit = {.kind = DAMAGE_MANUAL,
                       .slot = -1,
                       .instance = 42,
                       .name = "tap",
                       .amount = 1,
                       .x = 91,
                       .y = 93};
    assert(rigid_damage(w, hit, true));
    assert(rigid_prepare(w, &(Frame){0}) && !piece(w, 0).revision);
    hit.x = 92;
    assert(rigid_paint(w, hit.x, hit.y, 'P'));
    assert(rigid_damage(w, hit, true) && rigid_prepare(w, &(Frame){0}));
    RigidStats stats = rigid_stats(w);
    assert(stats.bodies == 8 && !w->transfers.removed && !w->transfers.added);
    assert(events->count == 1 && events->items[0].instance == 42 &&
           events->items[0].fragments == 8);
    assert(piece(w, 0).instance == 42 && ink(w, hit.x, hit.y) == 'P');
    int at = hit.y * ROOM_W + hit.x;
    assert(!rigid_same_piece(w, at, at + 1) || !rigid_same_piece(w, at, at - ROOM_W) ||
           !rigid_same_piece(w, at, at + ROOM_W));
    unsigned total = 0;
    for (int i = 0; i < stats.bodies; ++i) {
        PieceInfo shard = piece(w, i);
        assert(shard.material == cube->material && shard.pixels >= SHARD_MIN_PIXELS &&
               shard.pixels < 80);
        total += shard.pixels;
    }
    uint8_t snow = material(w, "snow");
    unsigned snow_cells = 0;
    bool filled_seam = false;
    for (int y = 92; y < 108; ++y) {
        for (int x = 92; x < 108; ++x) {
            if (sim_unit(w, x, y).material != snow)
                continue;
            ++snow_cells;
            assert(!rigid_at(w, x, y));
            int pos = y * ROOM_W + x;
            filled_seam |= (rigid_at(w, x - 1, y) && rigid_at(w, x + 1, y) &&
                            !rigid_same_piece(w, pos - 1, pos + 1)) ||
                           (rigid_at(w, x, y - 1) && rigid_at(w, x, y + 1) &&
                            !rigid_same_piece(w, pos - ROOM_W, pos + ROOM_W));
        }
    }
    assert(filled_seam && total + snow_cells + stats.airborne == 256);
    assert(snow_cells + stats.airborne == w->transfers.converted);
    free(events);
    close_world(w);
    return stats.coverage;
}

static void crack_blast(void) {
    World *w = empty();
    DemoHits hits;
    demo_track_damage(w, &hits);
    PropDef bomb = {.width = 1, .height = 1, .fuse = 1, .radius = 40};
    assert(rigid_spawn(w, (Input){100, 100, SPAWN_STONE(6), 6, 1, 0}));
    unsigned pixels = piece(w, 0).pixels;
    assert(rigid_spawn_prop(w, &bomb, 100, 85, 0));
    step(w);
    assert(hits.prop_kinds[DAMAGE_BLAST] == pixels && w->transfers.removed == 1);
    assert(rigid_stats(w).bodies == 2 && piece(w, 0).pixels + piece(w, 1).pixels == pixels);
    World *peer = restore(w);
    demo_damage(peer);
    step(w);
    step(peer);
    assert(w->digest == peer->digest);
    close_world(peer);
    close_world(w);
}

static unsigned water_in_room(const World *w) {
    unsigned count = 0;
    for (int t = 0; t < TILES; ++t)
        count += w->liquids[t][WATER];
    return count;
}

static void water_bottle(void) {
    World *w = empty();
    enum { X = 100, BASE = 100, FLOOR = 107 };
    const int op = SPAWN_BOTTLE(0, BOTTLE_SAMPLE_SIZE);
    const PropDef *bottle = prop_placement(w->textures, op);
    uint8_t glass = material(w, "glass"), shards = material(w, "shards");
    assert(bottle && bottle->cavity && bottle->material == glass && bottle->liquid == WATER);
    assert(w->mat->props[glass].hardness > w->mat->props[material(w, "ice")].hardness);
    assert(w->mat->props[glass].crack == 2 && w->mat->props[glass].shard_material == shards);
    PropDef invalid = *bottle;
    invalid.volume = bottle->width * bottle->height;
    assert(!rigid_valid_prop(&invalid));

    for (int x = X - 30; x <= X + 30; ++x)
        sim_write(w, x, FLOOR, ROCK);
    sim_write(w, X, BASE - 2, ROCK);
    Input in = {X, BASE, op, BOTTLE_SAMPLE_SIZE, 1, 0};
    assert(rigid_spawn(w, in) && !w->rigid && !water_in_room(w));
    assert(sim_at(w, X, BASE - 2) == ROCK);
    sim_write(w, X, BASE - 2, AIR);
    sim_begin_edits(w);
    assert(rigid_spawn(w, in));
    PieceInfo intact = piece(w, 0);
    assert(!intact.volume && w->transfers.added == intact.pixels + bottle->volume);
    PropShape shape = rigid_prop_shape(in, bottle);
    const PropRect b = shape.bounds;
    unsigned filled = 0;
    for (int y = b.y; y <= BASE; ++y)
        for (int x = b.x; x < b.x + b.width; ++x)
            if (sim_at(w, x, y) == WATER) {
                assert(x > b.x && x < b.x + b.width - 1 && y > b.y && y < BASE);
                ++filled;
            }
    assert(filled == bottle->volume && water_in_room(w) == filled);
    assert(sim_at(w, X, b.y + 3) == AIR && sim_at(w, X, BASE - 2) == WATER);

    for (int i = 0; i < HZ; ++i)
        step(w);
    assert(water_in_room(w) == filled && !rigid_stats(w).airborne);
    assert(sim_at(w, X, FLOOR - 3) == WATER && sim_at(w, X - 6, FLOOR - 1) == AIR);
    World *peer = restore(w);
    assert(water_in_room(peer) == filled && !piece(peer, 0).volume);
    close_world(peer);

    demo_damage(w);
    DamageEvent hit = {.kind = DAMAGE_MANUAL,
                       .slot = -1,
                       .piece = intact.id,
                       .name = "tap",
                       .amount = 1,
                       .x = X - 5,
                       .y = FLOOR - 5};
    assert(rigid_damage(w, hit, true) && rigid_prepare(w, &(Frame){0}));
    assert(!piece(w, 0).revision && rigid_stats(w).bodies == 1);
    hit.amount = 2;
    sim_begin_edits(w);
    assert(rigid_damage(w, hit, true) && rigid_prepare(w, &(Frame){0}));
    assert(rigid_stats(w).bodies == 2 && w->transfers.converted);
    assert(piece(w, 0).pixels + piece(w, 1).pixels + w->transfers.converted == intact.pixels);
    for (int i = 0; i < HZ; ++i)
        step(w);
    assert(water_in_room(w) == filled && !rigid_stats(w).airborne);
    assert(sim_at(w, X - 6, FLOOR - 1) == WATER || sim_at(w, X + 6, FLOOR - 1) == WATER);
    close_world(w);
}

// Drop the sample bottle onto a two-to-one rock slope. The glass must
// fracture on impact and release water onto the flat ground below.
static void bottle_impact(void) {
    World *w = empty();
    DemoHits hits;
    demo_track_damage(w, &hits);
    for (int x = 192; x < 512; ++x) {
        int top = x < 256 ? 256 + (x - 192) / 2 : 288;
        for (int y = top; y < 320; ++y)
            sim_write(w, x, y, ROCK);
    }
    const int op = SPAWN_BOTTLE(0, BOTTLE_SAMPLE_SIZE);
    assert(rigid_spawn(w, (Input){224, 80, op, BOTTLE_SAMPLE_SIZE, 1, 0}));
    unsigned filled = water_in_room(w);
    while (!hits.prop_kinds[DAMAGE_IMPACT] && w->tick < 2 * HZ) {
        assert(rigid_stats(w).bodies == 1 && water_in_room(w) == filled);
        step(w);
    }
    assert(hits.prop_kinds[DAMAGE_IMPACT] && rigid_stats(w).bodies == 2);
    assert(w->transfers.converted);
    for (int i = 0; i < 2 * HZ; ++i)
        step(w);
    assert(water_in_room(w) == filled);
    unsigned downhill = 0;
    for (int x = 256; x < 512; ++x)
        downhill += sim_at(w, x, 287) == WATER;
    assert(downhill);
    close_world(w);
}

// Count only water between glass walls on the same row, excluding the wake.
static unsigned held_water(const World *w, PieceInfo p) {
    unsigned held = 0;
    int reach = p.width + p.height;
    for (int y = (int)p.y - reach; y <= (int)p.y + reach; ++y) {
        bool wall = false;
        unsigned row = 0;
        for (int x = (int)p.x - reach; x <= (int)p.x + reach; ++x) {
            if (rigid_at(w, x, y)) {
                held += row;
                row = 0;
                wall = true;
            } else if (wall && sim_at(w, x, y) == WATER) {
                ++row;
            }
        }
    }
    return held;
}

// The small bottle has single-pixel corners. Roll it onto its side
// across a tile seam without letting the neck leak during rotation.
static void tip_bottle(void) {
    World *w = empty();
    demo_damage(w);
    for (int x = 320; x < 448; ++x)
        for (int y = 270 + (x - 320) / 8; y < 320; ++y)
            sim_write(w, x, y, ROCK);
    int op = SPAWN_BOTTLE(0, 2);
    const PropDef *bottle = prop_placement(w->textures, op);
    assert(rigid_spawn(w, (Input){384, 272, op, 2, 1, 0}));
    bool restored = false;
    for (int t = 0; t < 3 * HZ; ++t) {
        step(w);
        PieceInfo p = piece(w, 0);
        assert(!p.revision && !rigid_stats(w).airborne);
        assert(water_in_room(w) == bottle->volume);
        assert(held_water(w, p) == bottle->volume);
        if (!restored && fabsf(p.sine) > 0.6f) {
            World *peer = restore(w);
            assert(held_water(peer, piece(peer, 0)) == bottle->volume);
            close_world(peer);
            restored = true;
        }
    }
    assert(restored && fabsf(piece(w, 0).sine) > 0.95f);
    close_world(w);
}

// A grip at the neck turns the bottle as it crosses several cells per tick.
static void drag_bottle(void) {
    World *w = empty();
    const int op = SPAWN_BOTTLE(0, BOTTLE_SAMPLE_SIZE);
    const PropDef *bottle = prop_placement(w->textures, op);
    assert(rigid_spawn(w, (Input){200, 200, op, BOTTLE_SAMPLE_SIZE, 1, 0}));
    bool sideways = false;
    for (int t = 0; t <= 60; ++t) {
        Input in = t ? (Input){(t / 20) % 2 ? 140 : 270, t < 30 ? 150 : 225, DRAG, 1, 0, 0}
                     : (Input){200, 180, GRAB, 1, 1, 0};
        assert(sim_step(w, &(Frame){w->tick + 1, {in}}, false));
        PieceInfo p = piece(w, 0);
        assert(rigid_grip(w, 0).id == p.id && !p.revision);
        sideways |= fabsf(p.sine) > 0.95f;
        unsigned held = held_water(w, p);
        assert(held == bottle->volume && water_in_room(w) == held);
        assert(!rigid_stats(w).airborne && !w->transfers.ejected);
    }
    assert(sideways);
    close_world(w);
}

static void bottle_fills(void) {
    World *w = empty();
    const char *const liquids[] = {"water", "oil", "wine", "acid", "molten_potassium_salt"};
    const PropDef *previous = NULL;
    int index = 0;
    for (int size = 1; size <= BOTTLE_SIZES; ++size) {
        const PropDef *water = prop_placement(w->textures, SPAWN_BOTTLE(0, size));
        assert(water && water->material == material(w, "glass"));
        if (previous)
            assert(water->width > previous->width && water->height > previous->height &&
                   water->volume > previous->volume);
        previous = water;
        for (int i = 0; i < (int)(sizeof liquids / sizeof *liquids); ++i) {
            uint8_t liquid = material(w, liquids[i]);
            Input in = {40 * size, 60 * (i + 1), SPAWN_BOTTLE(i, size), size, 1, 0};
            const PropDef *bottle = prop_placement(w->textures, in.op);
            assert(bottle && bottle->cavity && bottle->bottom && bottle->liquid == liquid &&
                   bottle->width == water->width && bottle->height == water->height &&
                   bottle->volume == water->volume && bottle->material == water->material);
            unsigned before = 0, after = 0;
            for (int t = 0; t < TILES; ++t)
                before += w->liquids[t][liquid];
            assert(rigid_spawn(w, in));
            PieceInfo glass = piece(w, index++);
            assert(glass.width == bottle->width && glass.height == bottle->height &&
                   glass.material == bottle->material);
            for (int t = 0; t < TILES; ++t)
                after += w->liquids[t][liquid];
            assert(after == before + bottle->volume);
        }
    }
    close_world(w);
}

static void tiny_crack(void) {
    World *w = empty();
    demo_damage(w);
    PropDef ice = {.width = 1, .height = 2, .material = material(w, "ice")};
    assert(rigid_spawn_prop(w, &ice, 60, 60, 1));
    ice.height = 1;
    assert(rigid_spawn_prop(w, &ice, 70, 60, 3));
    ice.height = 2;
    ice.resistant = true;
    assert(rigid_spawn_prop(w, &ice, 80, 60, 2));
    // A grid cell that needs displacement keeps its unit when the ice breaks.
    sim_write(w, 70, 60, WATER);
    sim_begin_edits(w);
    DamageEvent hit = {
        .kind = DAMAGE_MANUAL, .slot = -1, .instance = 2, .name = "tap", .amount = 1};
    assert(rigid_damage(w, hit, false));
    hit.instance = 1;
    assert(rigid_damage(w, hit, false));
    hit.instance = 3;
    assert(rigid_damage(w, hit, false) && rigid_prepare(w, &(Frame){0}));
    assert(rigid_stats(w).bodies == 1 && piece(w, 0).pixels == 2 && !piece(w, 0).revision);
    assert(rigid_stats(w).airborne == 1 && w->transfers.converted == 3);
    assert(!w->transfers.added && !w->transfers.removed);
    assert(sim_at(w, 60, 59) == material(w, "snow") && sim_at(w, 60, 60) == material(w, "snow"));
    assert(sim_at(w, 70, 60) == WATER);
    step(w);
    World *peer = restore(w);
    demo_damage(peer);
    step(w);
    step(peer);
    assert(w->digest == peer->digest);
    close_world(peer);
    close_world(w);
}

static void overlapping_cracks(void) {
    World *w = empty();
    demo_damage(w);
    PropDef chip = {.width = 1, .height = 1};
    PropDef ice = {.width = 16, .height = 16, .material = material(w, "ice"), .background = true};
    assert(rigid_spawn_prop(w, &chip, 96, 96, 1));
    assert(rigid_spawn_prop(w, &ice, 100, 100, 2));

    // Both masks are repaired in one pass. The foreground chip disappears
    // before the ice checks the raster for blockers along its crack.
    sim_begin_edits(w);
    DamageEvent hit = {
        .kind = DAMAGE_MANUAL, .slot = -1, .name = "tap", .amount = 1, .instance = 1};
    assert(rigid_damage(w, hit, false));
    hit.instance = 2;
    hit.x = 92;
    hit.y = 93;
    assert(rigid_damage(w, hit, true) && rigid_prepare(w, &(Frame){0}));
    assert(sim_unit(w, 96, 96).material == material(w, "snow"));
    assert(w->transfers.removed == 1);
    close_world(w);
}

static void floating_ice(void) {
    World *w = empty();
    assert(rigid_spawn(w, (Input){80, 96, SPAWN_ICE(6), 6, 1, 0}));
    unsigned pixels = piece(w, 0).pixels;
    for (int x = 39; x <= 120; ++x) {
        sim_write(w, x, 130, ROCK);
        for (int y = 40; y < 130; ++y) {
            if (x == 39 || x == 120)
                sim_write(w, x, y, ROCK);
            else if (y >= 70 && !rigid_at(w, x, y))
                sim_write(w, x, y, WATER);
        }
    }
    step(w);
    assert(piece(w, 0).vy < 0);
    for (int i = 0; i < 240; ++i)
        step(w);
    PieceInfo ice = piece(w, 0);
    assert(ice.y < 70 && ice.y + 16 > 70 && fabsf(ice.vy) < 0.5f);
    assert(ice.pixels == pixels && rigid_stats(w).bodies == 1);
    close_world(w);
}

// Keep a single contact stable through movement and across tile seams.
static void contact(World *w, int x, uint8_t shell, uint8_t neighbor) {
    for (int i = x - 1; i <= x + 2; ++i) {
        sim_write(w, i, 29, ROCK);
        sim_write(w, i, 31, ROCK);
    }
    sim_write(w, x - 1, 30, ROCK);
    sim_write(w, x + 2, 30, ROCK);
    PropDef def = {.width = 1, .height = 1, .material = shell, .rooted = true};
    assert(rigid_spawn_prop(w, &def, x, 30, 0));
    sim_write(w, x + 1, 30, neighbor);
}

static void environment(void) {
    World *w = empty();
    uint8_t steel = prop_placement(w->textures, SPAWN_TROLLEY)->material;
    uint8_t brine = material(w, "brine"), acid = material(w, "acid"), lava = material(w, "lava");
    contact(w, TILE - 1, steel, brine);
    contact(w, 10, ROCK, lava);
    contact(w, 20, material(w, "glass"), lava);
    contact(w, 30, material(w, "ice"), lava);
    contact(w, 40, material(w, "limestone"), acid);
    contact(w, 50, WOOD, acid);
    contact(w, 80, steel, lava);
    contact(w, 90, steel, WATER);
    assert(!rigid_heat(w, 80, 30, 240));
    assert(!rigid_heat(w, 90, 30, 160));
    step(w);
    assert(rigid_at(w, 10, 30) == ROCK && sim_at(w, 11, 30) == lava);
    assert(sim_at(w, 20, 30) == material(w, "liquid_glass"));
    assert(sim_at(w, 30, 30) == material(w, "steam") && sim_at(w, 31, 30) == ROCK);
    assert(sim_at(w, 40, 30) == material(w, "carbon_dioxide") && sim_at(w, 41, 30) == brine);
    assert(rigid_temperature(w, 80, 30) == 244);
    assert(rigid_temperature(w, 90, 30) == 96 && sim_at(w, 91, 30) == material(w, "steam"));
    assert(!w->transfers.added);
    for (int i = 2; i <= 4; ++i)
        step(w);
    assert(!rigid_at(w, 80, 30) && sim_at(w, 80, 30) == material(w, "molten_steel"));
    assert(sim_unit(w, 80, 30).age == 256 - LIQUID_BASE);
    for (int i = 5; i <= 59; ++i)
        step(w);
    assert(!rigid_at(w, 50, 30) && sim_at(w, 51, 30) == acid);
    assert(!rigid_at(w, TILE - 1, 30) && sim_at(w, TILE - 1, 30) == material(w, "rust"));
    assert(sim_at(w, TILE, 30) == brine);
    close_world(w);
}

static void prop_heat(void) {
    World *w = empty();
    uint8_t steel = material(w, "steel");
    PropDef def = {.width = 4, .height = 1, .material = steel, .rooted = true};
    assert(rigid_spawn_prop(w, &def, TILE, 30, 0));
    assert(rigid_paint(w, TILE, 30, 'P'));
    sim_put(w, TILE - 3, 30, (CellUnit){steel, 224});
    assert(sim_step(w, &(Frame){.tick = 1, .slots = {{TILE, 30, HEAT_TOOL, 1, 0, 0}}}, false));
    assert(rigid_temperature(w, TILE, 30) == 16);
    assert(ink(w, TILE, 30) == 'P');
    assert(!rigid_heat(w, TILE, 30, 144));
    assert(ink(w, TILE, 30) != 'P');
    sim_commit(w, false);
    World *peer = restore(w);
    for (int tick = 2; tick <= 7; ++tick) {
        step(w);
        assert(sim_step(peer, &(Frame){.tick = tick}, true));
        assert(w->digest == peer->digest);
        int total = sim_unit(w, TILE - 3, 30).age;
        for (int x = TILE - 2; x <= TILE + 1; ++x)
            total += rigid_temperature(w, x, 30);
        assert(total == 224 + 3 * 16 + 144);
    }
    assert(sim_unit(w, TILE - 3, 30).age < 224);
    assert(rigid_temperature(w, TILE + 1, 30) > 16);
    close_world(peer);
    assert(sim_step(w, &(Frame){.tick = 8, .slots = {{TILE, 30, COOL_TOOL, 1, 0, 0}}}, false));
    assert(ink(w, TILE, 30) == 'P');

    // Melting a bridge transfers one unit to the grid and preserves both
    // remaining pieces, their temperatures and their original paint.
    sim_begin_edits(w);
    int heat = rigid_temperature(w, TILE - 2, 30);
    assert(rigid_heat(w, TILE - 1, 30, MELT_HEAT));
    assert(!w->transfers.removed && !w->transfers.added && w->transfers.converted == 1);
    assert(sim_at(w, TILE - 1, 30) == material(w, "molten_steel"));
    step(w);
    assert(rigid_stats(w).bodies == 2 && piece(w, 0).pixels + piece(w, 1).pixels == 3);
    assert(rigid_temperature(w, TILE - 2, 30) == heat && ink(w, TILE, 30) == 'P');
    close_world(w);
}

int main(void) {
    pass_through_roots();
    environment();
    prop_heat();
    hardness();
    uint64_t coverage = ice_crack(42);
    uint64_t repeated = ice_crack(42), other = ice_crack(43);
    assert(coverage == repeated && coverage != other);
    water_bottle();
    bottle_impact();
    tip_bottle();
    drag_bottle();
    bottle_fills();
    crack_blast();
    tiny_crack();
    overlapping_cracks();
    floating_ice();
    stone_drop(120, false);
    stone_drop(200, true);
    blocked_dents();
    trolley();
    braced_plate();
    trolley_blast();
    float left = trolley_spin(96), right = trolley_spin(111);
    assert(left < -0.5f && right > 0.5f);
    templates();
    long_props();
    masked_fill();
    components();
    seeded_fill();
    detached();
    rock_surfaces();
    split_and_sleep();
    short_fuse();
    return 0;
}
