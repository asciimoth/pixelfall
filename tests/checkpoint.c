#include "stream_check.h"
#include "demo.h"
#include "checkpoint.h"
#include "player.h"
#include "map_loader.h"
#include "rigid.h"
#include "texture.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void join_room(const Session *host, Session *peer) {
    // A new viewer sees the same pixels even mid-impact or during a burn.
    TestStream *link = calloc(1, sizeof *link);
    assert(link);
    stream_check(link, host, 0);
    free(link);
    size_t size;
    uint8_t *data = session_checkpoint(host, &size);
    assert(data && size);
    uint64_t prior = peer->world.digest;
    assert(!session_join(peer, data, size - 1));
    data[size - 1] ^= 1;
    assert(!session_join(peer, data, size));
    assert(peer->world.digest == prior && peer->verified == peer->world.tick);
    data[size - 1] ^= 1;
    // A valid byte stream with the wrong world digest must discard even a
    // fully constructed solver without replacing the previous verified view.
    GameSeeds seeds = peer->world.seeds;
    peer->world.seeds = seed_systems(seeds.game ^ 1);
    assert(!session_join(peer, data, size));
    peer->world.seeds = seeds;
    assert(peer->world.digest == prior &&
           session_view(peer, UINT64_MAX)->frame.tick == peer->verified);
    assert(session_join(peer, data, size));
    free(data);
    if (host->world.damage.emit)
        demo_damage(&peer->world);
    assert(peer->world.digest == host->world.digest && peer->start == host->world.tick);
    const Snapshot *a = session_view(host, UINT64_MAX), *b = session_view(peer, UINT64_MAX);
    assert(!memcmp(a->cells, b->cells, CELLS));
    assert(
        !memcmp(&host->world.prop_tiles, &peer->world.prop_tiles, sizeof host->world.prop_tiles));
    assert(art_equal(&host->world.wall, &peer->world.wall));
    assert(rigid_overlay_equal(&a->overlay, &b->overlay));
    // Until the first live frame arrives, avatars and drag lines must be
    // drawn from the checkpoint without applying any of its actions again.
    uint8_t left[FRAME_BYTES], right[FRAME_BYTES];
    size_t n = frame_encode(left, sizeof left, &a->frame);
    assert(n && frame_encode(right, sizeof right, &b->frame) == n && !memcmp(left, right, n));
    for (int i = 0; i < PLAYERS; ++i) {
        assert(a->grips[i].id == b->grips[i].id);
        if (a->grips[i].id)
            assert(a->grips[i].x == b->grips[i].x && a->grips[i].y == b->grips[i].y);
    }
}

static void advance(Session *host, Session *peer) {
    // Exercise local checkpoint continuation under identical controls.
    memcpy(peer->controls, host->controls, sizeof host->controls);
    assert(session_seal(host) && session_seal(peer));
    assert(host->world.digest == peer->world.digest);
    const Snapshot *a = session_view(host, UINT64_MAX), *b = session_view(peer, UINT64_MAX);
    assert(art_equal(&a->overlay.texel, &b->overlay.texel));
}

// A valid checksum alone cannot make an image playable. Keep a pending
// action through failed joins and clear it on a successful replacement.
static void join_boundaries(Session *host, Session *peer) {
    assert(session_init_room(host, ROOM_SEED, true, RESIDENT, true));
    demo_session(peer, ROOM_SEED);
    assert(session_seal(peer));
    Input toggle = {.radius = 1, .op = TOGGLE_FLIGHT, .action = 1};
    assert(session_input(peer, 0, toggle));
    uint64_t prior = peer->world.digest;
    World *w = &host->world;
    w->tick = UINT64_MAX;
    sim_commit(w, true);
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data && !session_join(peer, data, size));
    free(data);

    w->tick = 7;
    w->players[0] = (Player){.spawned = true, .x = ROOM_W * SUBCELL};
    sim_commit(w, true);
    data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data && !session_join(peer, data, size));
    free(data);
    assert(peer->verified == 1 && peer->world.digest == prior);
    assert(session_seal(peer) && peer->world.players[0].flying);
    assert(session_input(peer, 0, (Input){.radius = 1, .op = KICK, .action = 2}));

    // The peer now has a solver. Restore a later image with a solver too.
    session_close(host);
    demo_session(host, ROOM_SEED);
    assert(session_beam(host));
    for (int i = 0; i < 7; ++i)
        assert(session_seal(host));
    data = session_checkpoint(host, &size);
    assert(data && session_join(peer, data, size));
    free(data);
    assert(session_view(peer, 0)->frame.tick == 7);
    assert(session_seal(peer) && session_seal(host));
    assert(!session_view(peer, UINT64_MAX)->frame.slots[0].radius);
    assert(peer->world.digest == host->world.digest);
    assert(session_input(peer, 0, toggle) && session_seal(peer));
    assert(peer->world.players[0].flying);
    session_close(peer);
    session_close(host);
}

static void solver_requirement(Session *host, Session *peer) {
    assert(demo_room(host, ROOM_SEED, true, RESIDENT, true));
    assert(demo_room(peer, ROOM_SEED, true, RESIDENT, true) && session_beam(peer));
    assert(session_seal(host) && !host->world.rigid);
    assert(session_seal(peer));
    uint64_t digest = peer->world.digest;
    size_t size;
    uint8_t *data = session_checkpoint(host, &size);
    assert(data && !session_join(peer, data, size));
    assert(peer->world.rigid && peer->world.digest == digest && peer->verified == 1);
    free(data);

    // The complete solver blob must fit after the room data.
    data = session_checkpoint(peer, &size);
    assert(data && size > 1);
    size_t limit = size, encoded;
    assert(!checkpoint_encode(&peer->world, limit - 1, &encoded) && !encoded);
    uint8_t *exact = checkpoint_encode(&peer->world, limit, &encoded);
    assert(exact && encoded == limit && !memcmp(data, exact, limit));
    assert(session_join(host, exact, encoded));
    assert(host->world.rigid && host->world.digest == digest && host->verified == 1);
    free(exact);
    free(data);
    session_close(peer);
    session_close(host);
}

static void cut_art(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    assert(session_input(host, 0, (Input){.radius = 1}) && session_seal(host));
    World *w = &host->world;
    for (int y = 420; y < 437; ++y)
        for (int x = 230; x < 253; ++x) {
            sim_write(w, x, y, ROCK);
            if (x % 2)
                art_edit(&w->wall, sim_tile(x, y))[sim_index(x, y)] = 'C';
        }
    sim_begin_edits(w);
    assert(rigid_cut_into_prop(w, &(PropCut){.area = {230, 420, 23, 17}, .shards = 4}));
    assert(!sim_unit(w, 231, 422).material && session_seal(host));
    const Snapshot *view = session_view(host, UINT64_MAX);
    int paint = 0, samples = 0;
    for (int y = 420; y < 437; ++y)
        for (int x = 230; x < 253; ++x) {
            Texel ink = session_texel(view, x, y);
            paint += ink == 'C';
            samples += texture_cut(ink);
        }
    assert(paint && samples);
    join_room(host, peer);
    for (int i = 0; i < 8; ++i)
        advance(host, peer);
    session_close(host);
    session_close(peer);
}

// Alternating rows force both planes to use every bit of every tile mask.
static void dense_paint(Session *host, Session *peer) {
    assert(session_init_headless(host, ROOM_SEED));
    demo_session(peer, ROOM_SEED);
    World *w = &host->world;
    for (int t = 0; t < TILES; ++t)
        for (int y = 0; y < TILE; ++y)
            memset(w->cells[t] + y * TILE, y % 2 ? WOOD : ROCK, TILE);
    sim_close(w);
    assert(sim_resume_assets(w, ROOM_SEED, 0, (Activity){0}, demo_textures()));
    for (int t = 0; t < TILES; ++t)
        for (int y = 0; y < TILE; ++y)
            for (int x = 0; x < TILE; ++x)
                art_edit(&w->wall, t)[y * TILE + x] = y % 2 ? BLOOD_INK : BRUSH_INK;
    assert(session_seal(host));
    size_t size;
    uint8_t *data = session_checkpoint(host, &size);
    assert(data && size > CELLS + TILES * sizeof(ArtTile) && session_join(peer, data, size));
    assert(!memcmp(w->cells, peer->world.cells, CELLS));
    assert(art_equal(&w->wall, &peer->world.wall));
    free(data);
    size_t limit = size - 1;
    assert(!checkpoint_encode(w, limit, &size) && !size);

    // The checksum and simulation digest both pass for an unknown palette entry.
    art_edit(&w->wall, TILES - 1)[TILE * TILE - 1] = 1;
    data = session_checkpoint(host, &size);
    assert(data && !session_join(peer, data, size));
    assert(art_read(&peer->world.wall, TILES - 1)[TILE * TILE - 1] == BLOOD_INK);
    free(data);
}

static void rooted_fir(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    assert(session_input(
        host, 0, (Input){430, SURFACE_Y + 210, SPAWN_FIR(DEFAULT_RADIUS), DEFAULT_RADIUS, 1, 0}));
    assert(session_seal(host));
    join_room(host, peer);
    assert(session_input(host, 0, (Input){430, SURFACE_Y + 180, PAINT, 2, 2, 0}));
    advance(host, peer);
    assert(session_input(host, 0, (Input){430, SURFACE_Y + 203, ERASE, 2, 3, 0}));
    advance(host, peer);
    assert(rigid_stats(&host->world).bodies == 2);
    join_room(host, peer);
    PieceInfo stump, crown;
    assert(rigid_piece(&peer->world, 0, &stump) && stump.anchored);
    assert(rigid_piece(&peer->world, 1, &crown) && !crown.anchored);
    for (int i = 0; i < 60; ++i)
        advance(host, peer);
    session_close(host);
    session_close(peer);
}

static void shared_barrels(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    World *w = &host->world;
    for (int slot = 0; slot < 3; ++slot)
        assert(session_input(host, slot,
                             (Input){400 + 40 * slot, SURFACE_Y + 220, SPAWN_BARREL(8), 8, 1, 0}));
    advance(host, peer);
    enum { BYTES = 10 * 12 };
    assert(!rigid_texture_bytes(w));
    const Snapshot *fresh = session_view(host, UINT64_MAX);
    uint8_t original = snapshot_ink(fresh, 400, SURFACE_Y + 220);
    assert(original && rigid_paint(w, 400, SURFACE_Y + 220, original) && !rigid_texture_bytes(w));
    // A private override must always be legal in the next checkpoint.
    const uint8_t invalid[] = {0, LOADING_INK, ARROW_FEATHER, ARROW_FLAME, '.', UINT8_MAX};
    for (size_t i = 0; i < sizeof invalid; ++i)
        assert(!rigid_paint(w, 400, SURFACE_Y + 220, invalid[i]));
    assert(!rigid_texture_bytes(w));
    RigidSave *save = rigid_save(w);
    assert(save);
    assert(session_input(host, 0, (Input){400, SURFACE_Y + 220, PAINT, 2, 2, 0}));
    advance(host, peer);
    assert(rigid_texture_bytes(w) == BYTES);
    const Snapshot *v = session_view(host, UINT64_MAX);
    assert(snapshot_ink(v, 400, SURFACE_Y + 220) == BRUSH_INK &&
           snapshot_ink(v, 440, SURFACE_Y + 220) == original);
    assert(snapshot_ink(fresh, 400, SURFACE_Y + 220) == original);
    join_room(host, peer);
    assert(rigid_texture_bytes(&peer->world) == BYTES);
    for (int slot = 0; slot < 3; ++slot)
        assert(session_input(host, slot,
                             (Input){400 + 40 * slot, SURFACE_Y + 220, SPRAY, 1, slot ? 2 : 3, 0}));
    advance(host, peer);
    // Repainting reuses the private overrides. Only edited pieces allocate.
    assert(rigid_texture_bytes(w) == 3 * BYTES && rigid_texture_bytes(&peer->world) == 3 * BYTES);
    join_room(host, peer);
    for (int slot = 0; slot < 3; ++slot)
        assert(session_input(host, slot,
                             (Input){400 + 40 * slot, SURFACE_Y + 220, CUT, 1, slot ? 3 : 4, 0}));
    advance(host, peer);
    assert(!rigid_texture_bytes(w) && !rigid_texture_bytes(&peer->world));
    join_room(host, peer);
    assert(rigid_restore(w, save) && !rigid_texture_bytes(w));
    free(save);
    session_start(host);
    assert(snapshot_ink(session_view(host, UINT64_MAX), 400, SURFACE_Y + 220) == original);
    session_close(host);
    session_close(peer);
}

// Crop a painted box twice. Its clean neighbor keeps the original image alive.
static void cropped_art(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    World *w = &host->world;
    for (int x = 300; x < 340; ++x)
        sim_write(w, x, 40, ROCK);
    PropDef box = {.width = 8, .height = 8, .damage_group = UINT8_MAX};
    assert(rigid_spawn_prop(w, &box, 314, 36, 77));
    assert(rigid_add(w, 330, 32, 8, 8, 0, 0));
    assert(rigid_set_texture(w, 1, demo_id(TEXTURE_GRAIN)));
    assert(rigid_set_texture(w, 2, demo_id(TEXTURE_GRAIN)));
    assert(!rigid_texture_bytes(w));
    assert(rigid_paint(w, 315, 38, BRUSH_INK));
    for (int x = 310; x < 318; ++x)
        rigid_edit(w, x, 32, ERASE);
    assert(session_seal(host) && rigid_texture_bytes(w) == 8 * 7);
    join_room(host, peer);
    assert(snapshot_ink(session_view(peer, UINT64_MAX), 315, 38) == BRUSH_INK);
    for (int y = 33; y < 40; ++y)
        rigid_edit(w, 310, y, ERASE);
    rigid_edit(w, 314, 35, ERASE);
    assert(session_seal(host) && rigid_texture_bytes(w) == 7 * 7);
    join_room(host, peer);
    const Snapshot *view = session_view(peer, UINT64_MAX);
    assert(!snapshot_ink(view, 314, 35) && snapshot_ink(view, 315, 38) == BRUSH_INK);
    assert(snapshot_ink(view, 316, 38) == snapshot_ink(view, 336, 38));
    // A runtime image belongs to the original mask. It survives each split
    // and checkpoint independently of paint and solver identity.
    TextureId replacement = demo_id(TEXTURE_BARREL);
    assert(rigid_set_texture(w, 1, replacement));
    // Split the cropped image into two different crops. The larger child
    // keeps the original ID even though its pixels are discovered second.
    uint8_t pink = demo_spray(SPRAY_W / 2, SPRAY_H / 2);
    assert(rigid_paint(w, 311, 33, pink));
    for (int y = 33; y < 40; ++y)
        rigid_edit(w, 313, y, ERASE);
    assert(session_seal(host) && rigid_texture_bytes(w) == 2 * 7 + 4 * 7);
    join_room(host, peer);
    view = session_view(peer, UINT64_MAX);
    assert(art_read(&view->overlay.texel, sim_tile(312, 33))[sim_index(312, 33)] ==
           texture_prop_mode(w->textures, replacement, 2, 1, 8, 8, false));
    assert(art_read(&view->overlay.texel, sim_tile(316, 38))[sim_index(316, 38)] ==
           texture_prop_mode(w->textures, replacement, 6, 6, 8, 8, false));
    assert(snapshot_ink(view, 311, 33) == pink && snapshot_ink(view, 315, 38) == BRUSH_INK);
    assert(!snapshot_ink(view, 313, 38) && !snapshot_ink(view, 314, 35));
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece) && piece.id == 1 && piece.pixels == 4 * 7 - 1);
    // All fragments retain the group across a checkpoint. Only the larger one keeps the instance.
    assert(rigid_piece(&peer->world, 0, &piece) && piece.damage_group == UINT8_MAX &&
           piece.instance == 77);
    assert(rigid_piece(&peer->world, 1, &piece) && !piece.damage_group && !piece.instance);
    assert(rigid_piece(&peer->world, 2, &piece) && piece.damage_group == UINT8_MAX &&
           !piece.instance);
    // Removing the last painted pixels frees both override planes.
    rigid_edit(w, 311, 33, ERASE);
    rigid_edit(w, 315, 38, ERASE);
    assert(session_seal(host) && !rigid_texture_bytes(w));
    join_room(host, peer);
    assert(!rigid_texture_bytes(&peer->world));
    session_close(host);
    session_close(peer);
}

// Check the private image behind an opaque overlay and a temporary flame.
static void hidden_art(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    World *w = &host->world;
    assert(
        session_input(host, 0, (Input){430, SURFACE_Y + 222, SPAWN_BOX(8), 8, 1, BACKGROUND_PROP}));
    assert(session_seal(host));
    uint8_t pink = demo_spray(SPRAY_W / 2, SPRAY_H / 2);
    assert(rigid_paint(w, 430, SURFACE_Y + 222, pink));
    rigid_edit(w, 430, SURFACE_Y + 222, IGNITE);
    assert(session_seal(host) && rigid_at(w, 430, SURFACE_Y + 222) == FIRE);
    join_room(host, peer);
    assert(!snapshot_ink(session_view(peer, UINT64_MAX), 430, SURFACE_Y + 222));

    // Water exposes the neighboring wood and quenches the flame. Neither
    // burning nor oil-covered wood takes fresh ink before that happens.
    for (int i = 0; i < 2; ++i) {
        World *world = i ? &peer->world : w;
        sim_write(world, 429, SURFACE_Y + 222, WATER);
        sim_write(world, 432, SURFACE_Y + 222, OIL);
    }
    assert(session_input(host, 0, (Input){430, SURFACE_Y + 222, PAINT, 3, 2, 0}));
    advance(host, peer);
    const Snapshot *v = session_view(peer, UINT64_MAX);
    assert(snapshot_ink(v, 429, SURFACE_Y + 222) == BRUSH_INK);
    assert(snapshot_ink(v, 430, SURFACE_Y + 222) == pink);
    assert(snapshot_ink(v, 432, SURFACE_Y + 222) >= GRAIN_EDGE);
    session_close(host);
    session_close(peer);
}

// Check the mapping independently of the transport checksum. Two valid
// solver handles can still be assigned to the wrong terrain tiles.
static void body_mapping(const World *source) {
    size_t size = rigid_checkpoint_size(source);
    uint8_t *data = malloc(size);
    World *staged = calloc(1, sizeof *staged);
    assert(data && staged && rigid_encode(source, data, size));
    memcpy(staged->cells, source->cells, CELLS);
    memcpy(staged->ages, source->ages, CELLS);
    memcpy(staged->players, source->players, sizeof staged->players);
    assert(sim_restore_assets(staged, source->seeds.game, source->tick, source->activity,
                              source->textures));

    // The rigid header, grips and player body IDs precede the fixed-width tile records.
    enum {
        FIRST_PLAYER = 48 + 10 * PLAYERS,
        FIRST_TILE = FIRST_PLAYER + 8 * PLAYERS,
        TILE_BYTES = 17 + 8 * TILE
    };
    uint8_t *player = data + FIRST_PLAYER;
    uint64_t handle = frame_get(player, 8);
    assert(handle && frame_get(player + 8, 8));
    frame_put(player, frame_get(player + 8, 8), 8);
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    frame_put(player, handle, 8);
    uint8_t *a = data + FIRST_TILE, *b = a + TILE_BYTES;
    uint64_t first = frame_get(a, 8), second = frame_get(b, 8);
    assert(first != second);
    frame_put(a, second, 8);
    frame_put(b, first, 8);
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    frame_put(a, first, 8);
    frame_put(b, second, 8);

    // Stale collider rows change which tiles get rebuilt on the next tick.
    // The verified digest must catch this even away from visible props.
    a[9] ^= 1;
    assert(rigid_decode(staged, data, size));
    assert(staged->digest != source->digest);
    rigid_close(staged);
    a[9] ^= 1;

    // After fracture there are two body records and no airborne particles.
    // A duplicated reference must not give two pieces the same solver body.
    enum { FIRST_PIECE = FIRST_TILE + TILES * TILE_BYTES, HEADER = 65 };
    assert(size > FIRST_PIECE + 2 * HEADER);
    assert(frame_get(data, 4) == 2 && !frame_get(data + 8, 4));
    a = data + FIRST_PIECE;
    int area = a[24] * a[25], art = frame_get(a + 28, 2);
    assert(area == 104 * 10 && art > 0 && art < area);
    b = a + HEADER + 2 * area + art;
    assert(!frame_get(b + 28, 2)); // The other fragment inherits only clean grain.
    assert(!rigid_decode(staged, data, b - data + HEADER - 1) && !staged->rigid);
    frame_put(a + 28, area + 1, 2);
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    frame_put(a + 28, art, 2);
    TextureId prior = frame_get(a + 49, 2);
    frame_put(a + 49, TEXTURE_DYNAMIC_FIRST, 2);
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    frame_put(a + 49, prior, 2);
    uint8_t components = a[27];
    a[27] = 255;
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    a[27] = components;
    uint8_t flags = a[26];
    a[26] |= 2;
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    a[26] = flags;
    a[62] = 48; // A fragment without a fuse cannot carry a terrain cut.
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    a[62] = 0;
    second = frame_get(b, 8);
    memcpy(b, a, 8);
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    frame_put(b, second, 8);
    // Even valid local anchors can't give two players the same piece.
    uint8_t *grip = data + 48;
    int local = 0;
    while (local < area && !a[HEADER + local])
        ++local;
    assert(local < area);
    // A valid repaint leaves the wood and solver digest intact.
    uint8_t *texel = a + HEADER + 2 * area;
    uint8_t original = *texel;
    *texel = LOADING_INK;
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    *texel = demo_spray(SPRAY_W / 2, SPRAY_H / 2);
    assert(rigid_decode(staged, data, size) && staged->digest == source->digest);
    rigid_close(staged);
    *texel = original;
    frame_put(grip, frame_get(a + 8, 4), 4);
    frame_put(grip + 4, local, 2);
    memcpy(grip + 10, grip, 10);
    assert(!rigid_decode(staged, data, size) && !staged->rigid);
    memset(grip, 0, 20);
    assert(rigid_decode(staged, data, size) && staged->digest == source->digest);
    sim_close(staged);
    free(staged);
    free(data);
}

static void sleeping_box(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    for (int x = 300; x <= 340; ++x)
        sim_write(&host->world, x, 40, ROCK);
    sim_write(&host->world, 320, 31, GRAIN);
    assert(session_input(host, 0, (Input){320, 36, SPAWN_BOX(8), 8, 1, 0}));
    for (int i = 0; i < 120; ++i)
        assert(session_seal(host));
    RigidStats rest = rigid_stats(&host->world);
    assert(rest.bodies == 1 && !rest.awake && rest.points);
    join_room(host, peer);
    assert(!rigid_stats(&peer->world).awake);
    // The restored collider must still exclude the carrier of this grain.
    advance(host, peer);
    assert(sim_at(&peer->world, 320, 31) == GRAIN);
    // Melting ice elsewhere can rebuild terrain. Restoring the sleeping
    // box must add no rebuilds beyond those on the uninterrupted host.
    assert(rigid_stats(&peer->world).builds == rigid_stats(&host->world).builds);
    // Remove the box completely. A subsequent join still needs the solver
    // and its ID pools, including the last assigned Pixelfall piece ID.
    assert(session_input(host, 0, (Input){320, 36, CUT, 8, 2, 0}));
    advance(host, peer);
    assert(!rigid_stats(&host->world).bodies);
    join_room(host, peer);
    assert(session_input(host, 0, (Input){320, 30, SPAWN_BOX(8), 8, 3, 0}));
    advance(host, peer);
    PieceInfo info;
    assert(session_input(host, 0, (Input){320, 30, SPAWN_BOX(8), 8, 4, BACKGROUND_PROP}));
    advance(host, peer);
    join_room(host, peer);
    advance(host, peer);
    assert(rigid_piece(&peer->world, 1, &info) && info.background);
    assert(rigid_piece(&peer->world, 0, &info) && info.id == 2);
    assert(session_input(
        host, 0,
        (Input){530, SURFACE_Y + 98, SPAWN_BARREL(MAX_RADIUS), MAX_RADIUS, 5, BACKGROUND_PROP}));
    assert(session_input(host, 1, (Input){600, SURFACE_Y + 300, ERASE, 5, 1, 0}));
    advance(host, peer);
    assert(session_input(host, 0, (Input){530, SURFACE_Y + 98, SPRAY, 1, 6, 0}));
    assert(session_input(host, 1, (Input){610, SURFACE_Y + 300, SPRAY, MAX_RADIUS, 2, 0}));
    advance(host, peer);
    join_room(host, peer);
    const Snapshot *painted = session_view(peer, UINT64_MAX);
    assert(rigid_marked(painted->overlay.background, 530, SURFACE_Y + 98));
    uint8_t ink = demo_spray(SPRAY_W / 2, SPRAY_H / 2);
    assert(snapshot_ink(painted, 530, SURFACE_Y + 98) == ink);
    assert(snapshot_ink(painted, 610, SURFACE_Y + 300) == ink);
    // A peer joining mid-stroke must connect the next sample to the same start.
    assert(session_input(host, 0, (Input){520, SURFACE_Y + 340, PAINT, 1, 7, 0}));
    assert(session_seal(host));
    join_room(host, peer);
    assert(session_input(host, 0, (Input){560, SURFACE_Y + 340, PAINT, 1, 0, 0}));
    advance(host, peer);
    assert(art_read(&peer->world.wall,
                    sim_tile(540, SURFACE_Y + 340))[sim_index(540, SURFACE_Y + 340)] == BRUSH_INK);
    assert(art_equal(&host->world.wall, &peer->world.wall));
    // A local restore followed by a new checkpoint must also preserve the brush.
    RigidSave *save = rigid_save(&host->world);
    assert(save && session_seal(host) && rigid_restore(&host->world, save));
    free(save);
    session_start(host);
    join_room(host, peer);
    assert(session_input(host, 0, (Input){600, SURFACE_Y + 340, PAINT_END, 1, 1, 0}));
    advance(host, peer);
    assert(art_read(&peer->world.wall,
                    sim_tile(580, SURFACE_Y + 340))[sim_index(580, SURFACE_Y + 340)] == BRUSH_INK);
    assert(art_equal(&host->world.wall, &peer->world.wall));
    session_close(host);
    session_close(peer);
}

// A burning prop can remove a static collider after the solver has stepped.
// Restore both the old collider and its pending refit, plus the queued blast.
static void burning_box(Session *host, Session *peer) {
    // Choose a seed where the wood catches on the same tick as the oil.
    demo_session(host, 41);
    demo_session(peer, 41);
    World *w = &host->world;
    for (int x = 310; x < 330; ++x)
        sim_write(w, x, 40, ROCK);
    sim_write(w, 318, 39, WOOD);
    sim_write(w, 320, 39, OIL);
    // Shield both fuels from the brush, leaving the box exposed from above.
    sim_write(w, 318, 38, ROCK);
    sim_write(w, 320, 38, ROCK);
    assert(session_input(host, 0, (Input){319, 39, SPAWN_BOX(1), 1, 1, 0}));
    assert(session_seal(host));
    assert(session_input(host, 0, (Input){319, 38, IGNITE, 1, 2, 0}));
    assert(session_seal(host) && session_seal(host));
    assert(sim_at(w, 318, 39) == FIRE && sim_at(w, 320, 39) == FUSE);
    join_room(host, peer);
    advance(host, peer);
    assert(sim_at(&peer->world, 320, 40) == AIR);
    session_close(host);
    session_close(peer);
}

// A rotating tip overlaps a wood cell on the tick it catches fire. The
// solved terrain still owns that cell until the next collider rebuild.
static void burning_overlap(Session *host, Session *peer) {
    // Choose a seed where the tip lights the wood at tick 12.
    demo_session(host, 68);
    demo_session(peer, 68);
    World *w = &host->world;
    memset(w->cells, AIR, CELLS);
    sim_close(w);
    assert(sim_resume_assets(w, 68, 0, (Activity){0}, demo_textures()) && rigid_open(w));
    for (int x = 30; x < 120; ++x) {
        sim_write(w, x, 80, ROCK);
        sim_write(w, x, 79, WOOD);
    }
    demo_damage(w);
    assert(rigid_add(w, 50, 59, 32, 1, 0, 6));
    for (int x = 50; x < 82; ++x)
        rigid_edit(w, x, 59, IGNITE);
    for (int i = 0; i < 12; ++i)
        assert(session_seal(host));
    assert(rigid_stats(w).overlaps && sim_at(w, 72, 79) == FIRE);
    join_room(host, peer);
    RigidSave *save = rigid_save(w);
    assert(save && rigid_restore(w, save));
    free(save);
    demo_damage(w);
    for (int i = 0; i < 60; ++i)
        advance(host, peer);
    session_close(host);
    session_close(peer);
}

static void held_beam(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    size_t size;
    assert(!session_checkpoint(host, &size) && !size);
    assert(session_seal(host));
    join_room(host, peer);
    assert(session_input(host, 0, (Input){320, 30, SPAWN_BEAM(8), 8, 1, 0}));
    assert(session_seal(host));
    join_room(host, peer);
    assert(session_input(host, 0, (Input){346, 30, GRAB, 6, 2, 0}));
    advance(host, peer);
    assert(session_view(host, UINT64_MAX)->grips[0].id);
    join_room(host, peer);
    uint8_t *old = session_checkpoint(host, &size);
    assert(old && session_input(host, 0, (Input){355, 12, DRAG, 6, 0, WALK_LEFT}));
    advance(host, peer);
    assert(!session_join(peer, old, size));
    assert(peer->world.digest == host->world.digest);
    free(old);
    join_room(host, peer);
    assert(session_view(peer, UINT64_MAX)->players[0].facing_left);
    assert(session_input(host, 0, (Input){400, 12, TOSS, 6, 3, 0}));
    for (int i = 0; i < 120; ++i)
        advance(host, peer);
    session_close(peer);
    session_close(host);
}

// An explicit reaction puts a particle in flight at the checkpoint boundary.
static bool launch_drop(void *context, World *w, const DamageEvent *event, bool *carve) {
    return demo_hit(context, w, event, carve) &&
           (event->kind != DAMAGE_FALL || rigid_particle(w, BLOOD, 205, 220, 1, -1));
}

// Join on the first tick of player damage in a room without props.
static void first_drop(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    World *w = &host->world;
    memset(w->cells, 0, CELLS);
    sim_close(w);
    assert(sim_resume_assets(w, ROOM_SEED, 0, (Activity){0}, demo_textures()));
    for (int x = 140; x < 260; ++x)
        sim_write(w, x, 226, ROCK);
    w->players[0] =
        (Player){.spawned = true, .x = 200 * SUBCELL, .y = 216 * SUBCELL, .vy = PLAYER_FALL_SPEED};
    DemoHits events;
    demo_track_damage(w, &events);
    w->damage.emit = launch_drop;
    // Land in a dying flame. The landing supplies the only drop.
    sim_put(w, 202, 220, (CellUnit){FIRE, FIRE_TICKS - 2});
    assert(session_seal(host));
    assert(w->players[0].burning && events.players[0] == 2);
    assert(events.player_kinds[DAMAGE_BURN] == 1 && events.player_kinds[DAMAGE_FALL] == 1);
    assert(w->transfers.ejected == 1 && w->transfers.added == 1);
    join_room(host, peer);
    assert(peer->world.players[0].burning);
    for (int i = 0; i < 24; ++i)
        advance(host, peer);
    assert(!rigid_stats(w).airborne);
    bool stained = false;
    for (int t = 0; t < TILES && !stained; ++t)
        for (int j = 0; j < TILE * TILE; ++j)
            if (art_read(&w->wall, t)[j] == BLOOD_INK)
                stained = true;
    assert(stained && memchr(w->cells, BLOOD, CELLS));
    join_room(host, peer);
    session_close(peer);
    session_close(host);
}

// Join before the strike, during knockback, and
// on the tick when the box chips against the floor.
static void impacts(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    World *w = &host->world;
    memset(w->cells, 0, CELLS);
    sim_close(w);
    assert(sim_resume_assets(w, ROOM_SEED, 0, (Activity){0}, demo_textures()));
    for (int x = 40; x < 80; ++x)
        sim_write(w, x, 120, ROCK);
    w->players[0] = (Player){.spawned = true, .flying = true, .x = 60 * SUBCELL, .y = 60 * SUBCELL};
    assert(rigid_open(w) && rigid_add(w, 60, 45, 6, 6, 20, 0));
    DemoHits events;
    demo_track_damage(w, &events);
    assert(session_seal(host) && !events.players[0]);
    join_room(host, peer);
    advance(host, peer);
    advance(host, peer);
    assert(events.players[0] == 1 && !w->transfers.ejected && w->transfers.removed == 1);
    join_room(host, peer);
    for (int i = 0; i < 60; ++i) {
        advance(host, peer);
        if (w->transfers.removed)
            break;
    }
    PieceInfo box;
    assert(rigid_piece(w, 0, &box) && box.revision == 2 && box.pixels == 34);
    join_room(host, peer);
    for (int i = 0; i < 60; ++i)
        advance(host, peer);
    advance(host, peer);
    assert(events.players[0] == 1 && rigid_piece(w, 0, &box) && box.pixels == 34);
    session_close(peer);
    session_close(host);
}

static void mixing_pool(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    World *w = &host->world;
    memset(w->cells, ROCK, CELLS);
    sim_close(w);
    assert(sim_resume_assets(w, ROOM_SEED, 0, (Activity){0}, demo_textures()));
    sim_write(w, 63, 64, BLOOD);
    sim_write(w, 64, 64, WATER);
    assert(session_seal(host) && session_seal(host));
    join_room(host, peer);
    bool swapped = false;
    for (int i = 0; i < 120; ++i) {
        uint8_t previous = sim_at(w, 64, 64);
        advance(host, peer);
        swapped |= previous != sim_at(w, 64, 64);
    }
    assert(swapped);
}

static void breaking_beam(Session *host, Session *peer) {
    demo_session(host, ROOM_SEED);
    demo_session(peer, ROOM_SEED);
    assert(session_beam(host) && session_beam(peer));
    demo_damage(&host->world);
    demo_damage(&peer->world);
    for (int i = 1; i <= 12 * HZ; ++i) {
        assert(session_beam_demo(host));
        if (i == 1)
            assert(session_input(host, 2, (Input){490, SURFACE_Y + 32, SPRAY, 1, 1, 0}));
        if (i == 80 || i == 104 || i == 110 || i == 10 * HZ + 1) {
            assert(session_seal(host));
            if (i == 80)
                body_mapping(&host->world);
            if (i == 110)
                assert(rigid_stats(&host->world).airborne && rigid_stats(&host->world).burning);
            if (i == 104)
                assert(rigid_stats(&host->world).airborne == 2);
            join_room(host, peer);
        } else
            advance(host, peer);
    }
    session_close(peer);
    session_close(host);
}

// A checkpoint owns pending props, even with no generator and a new
// catalog that assigns a different ID to a shared image. Include private art,
// a liquid payload, a terrain-cutting bomb and a malformed pending record.
static void pending_props(World *w) {
    TextureCatalog *first = texture_create(), *second = texture_create();
    assert(first && second);
    material_install(first, demo_materials());
    material_install(second, demo_materials());
    uint8_t ink = 'J';
    assert(texture_register(first, 7, "jar", 1, 1, &ink, 1));
    assert(texture_register(second, 9, "jar", 1, 1, &ink, 1));
    texture_set_layout(first, &(WorldLayout){.initial = {0, 0, TILE, TILE}});
    assert(sim_init_assets(w, ROOM_SEED, ON_DEMAND, true, first) && rigid_open(w));
    Texture *art = texture_image(1, 1, &ink, 1);
    assert(art);
    PropDef jar = {
        .materials = demo_materials(), .width = 8, .height = 8, .volume = 8, .liquid = WATER};
    for (int i = 0; i < 2; ++i) {
        MapProp prop = {0};
        jar.image = i ? art : texture_get(first, 7);
        jar.background = jar.rooted = jar.pass_through = i != 0;
        prop.piece = rigid_make_prop(&jar, 63, 12 + 20 * i, 0, &prop.bounds);
        assert(map_append_prop(&w->pending_props[0], prop));
    }
    MapProp prop = {0};
    PropDef bomb = *prop_placement(demo_textures(), SPAWN_BOMB);
    bomb.image = NULL;
    prop.piece = rigid_make_prop(&bomb, 63, 22, 0, &prop.bounds);
    assert(map_append_prop(&w->pending_props[0], prop));
    PropDef bottle = *prop_placement(demo_textures(), SPAWN_BOTTLE(0, BOTTLE_SAMPLE_SIZE));
    bottle.image = art;
    prop.piece = rigid_make_prop(&bottle, 63, 61, 0, &prop.bounds);
    assert(map_append_prop(&w->pending_props[0], prop));
    texture_release(art);
    assert(sim_step(w, &(Frame){.tick = 1}, false));
    assert(w->pending_props[0] && w->pending_props[0]->count == 4);
    size_t size;
    uint8_t *data = checkpoint_encode(w, SIZE_MAX, &size);
    assert(data);
    World *restored = checkpoint_decode(data, size, ROOM_SEED, 1, true, second);
    free(data);
    assert(restored && restored->pending_props[0] && restored->pending_props[0]->count == 4);
    RigidSave *save = rigid_save(w);
    assert(save && rigid_restore(w, save));
    free(save);
    size_t n = rigid_encode_pending(w, NULL, SIZE_MAX);
    uint8_t *encoded = malloc(n);
    assert(n && encoded && !rigid_encode_pending(w, encoded, n - 1));
    assert(rigid_encode_pending(w, encoded, n) == n);
    assert(map_request_chunk(&w, 1, (Origin){TILE, 0}));
    assert(map_request_chunk(&restored, 1, (Origin){TILE, 0}));
    for (int i = 1; i <= LOAD_TICKS; ++i) {
        Frame frame = {.tick = 1 + i};
        assert(sim_step(w, &frame, false) && sim_step(restored, &frame, false));
        assert(w->digest == restored->digest);
    }
    PieceInfo piece;
    assert(rigid_piece(restored, 0, &piece) && piece.texture == 9 && piece.volume == 8);
    assert(rigid_piece(restored, 1, &piece) && !piece.texture && piece.volume == 8);
    assert(piece.anchored && rigid_at(restored, 63, 32) == WOOD);
    assert(sim_at_for(restored, 63, 32, GRAIN) == AIR);
    assert(rigid_piece(restored, 2, &piece) && piece.fuse);
    assert(rigid_piece(restored, 3, &piece) && piece.material == bottle.material && !piece.volume);
    assert(sim_at(restored, 63, 59) == WATER);
    assert(restored->liquids[0][WATER] + restored->liquids[1][WATER] == bottle.volume);
    assert(!rigid_decode_pending(restored, encoded, n - 1, NULL));
    // Corrupt the bottle's baked ink. The staging world keeps the jars and bomb.
    encoded[n - 1] = 1;
    assert(!rigid_decode_pending(restored, encoded, n, NULL));
    assert(restored->pending_props[0] && restored->pending_props[0]->count == 3);
    free(encoded);
    sim_close(restored);
    free(restored);
    sim_close(w);
    texture_destroy(first);
    texture_destroy(second);
}

int main(void) {
    Session *host = malloc(sizeof *host), *peer = malloc(sizeof *peer);
    assert(host && peer);
    pending_props(&host->world);
    join_boundaries(host, peer);
    solver_requirement(host, peer);
    cut_art(host, peer);
    dense_paint(host, peer);
    rooted_fir(host, peer);
    shared_barrels(host, peer);
    cropped_art(host, peer);
    hidden_art(host, peer);
    sleeping_box(host, peer);
    burning_box(host, peer);
    burning_overlap(host, peer);
    held_beam(host, peer);
    first_drop(host, peer);
    impacts(host, peer);
    mixing_pool(host, peer);
    breaking_beam(host, peer);
    free(peer);
    free(host);
    return 0;
}
