#include "net_enet.h"
#include "encode.h"
#include "frontier.h"
#include "game_local.h"
#include "game_play.h"
#include "map_loader.h"
#include "../stream_check.h"
#include "../demo.h"

#include <lauxlib.h>
#include <zstd.h>

#ifdef _WIN32
// Winsock headers define these legacy memory model keywords.
#undef near
#undef far
#endif

enum { VIEW_ACK_BYTES = 3 + STREAM_CAMERA_BYTES }; // Tag, width and camera.

static bool open_game(Net *net, const char *address, uint16_t port, NetScript script,
                      const char *directory) {
    if (!net_open(net, address, port, false))
        return false;
    Game *game = calloc(1, sizeof *game);
    if (game && game_load(directory, address ? GAME_CLIENT : GAME_HOST, game) &&
        net_start(net, game, false, script))
        return true;
    net_close(net);
    if (game)
        game_close(game);
    free(game);
    return false;
}

static bool open_peer(Net *net, const char *address, uint16_t port, NetScript script) {
    return open_game(net, address, port, script, "demos/default");
}

static void close_peer(Net *net) {
    Game *game = net->game;
    net_close(net);
    game_close(game);
    free(game);
}

// Sending uses scattered command buffers. Receiving checks the contiguous
// datagram. Both must match ENet, including its byte order.
static void checksums(void) {
    Net host;
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    uint8_t bytes[1400];
    for (size_t i = 0; i < sizeof bytes; ++i)
        bytes[i] = seed_xy(0, i, 41);
    ENetBuffer packet = {.data = bytes, .dataLength = sizeof bytes};
    enet_uint32 expected = enet_crc32(&packet, 1);
    for (size_t i = 0; i <= sizeof bytes; ++i) {
        ENetBuffer parts[] = {{.data = bytes, .dataLength = i},
                              {0},
                              {.data = bytes + i, .dataLength = sizeof bytes - i}};
        assert(host.host->checksum(parts, 3) == expected);
    }
    close_peer(&host);
}

// Exercise the real ordered channel without client sessions.
static void follow(Net *host, Session *s, Net *peer) {
    do {
        assert(net_pump(host, s) && net_pump(peer, NULL));
    } while (!peer->slot || peer->view->state.frame.tick < s->verified ||
             host->outstanding[peer->slot]);
    const Snapshot *v = s->frontier ? frontier_view(s, peer->slot) : session_view(s, UINT64_MAX);
    assert(peer->view_seed == s->world.seeds.view);
    check_view(peer->view, v, peer->slot);
}

static void await_image(Net *host, Session *s, Net *peer, TextureId id) {
    assert(id && texture_get(host->textures, id));
    while (!texture_get(peer->textures, id) || host->delivery[peer->slot].count)
        assert(net_pump(host, s) && net_pump(peer, NULL));
    const Texture *a = texture_get(host->textures, id), *b = texture_get(peer->textures, id);
    assert(a && a != b && a->width == b->width && a->height == b->height);
    assert(texture_find(peer->textures, a->name) == id);
    assert(!memcmp(a->pixels, b->pixels, (size_t)a->width * a->height));
}

// Remap mask and stencil IDs to host images of different dimensions.
// A local source lookup would show a complete tree or a round bomb.
static void remote_previews(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    TextureCatalog *initial = host.textures;
    host.game->textures = host.textures = texture_create();
    assert(host.textures);
    material_install(host.textures, demo_materials());
    enum { FIR = 1000, WALL_IMAGE = 1250, BOMB = 1500, STENCIL = UINT16_MAX };
    const Operation ids[] = {SPAWN_FIR(1), SPAWN_BOMB};
    for (int i = 0; i < 2; ++i) {
        TextureId id = i ? BOMB : FIR;
        const uint8_t pixels[] = {'P', 0, 0, 0};
        assert(
            texture_register(host.textures, id, i ? "bomb" : "fir", 2, 2, pixels, sizeof pixels));
        PropDef def = {.width = 11, .height = 15, .mask = texture_get(host.textures, id)};
        assert(prop_bind(host.textures, ids[i], &def));
    }
    int x = 128, y = SURFACE_Y + 64;
    art_edit(&s->world.wall, sim_tile(x, y))[sim_index(x, y)] = texture_ref(WALL_IMAGE, 19);
    session_start(s);
    assert(texture_bind(host.textures, TEXTURE_SPRAY, STENCIL));
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    assert(!texture_at(peer.textures, 0));
    assert(texture_marked(&host.streams[peer.slot]->live.textures, WALL_IMAGE));
    assert(!texture_resolve(peer.textures, texture_ref(WALL_IMAGE, 19)));
    assert(!texture_resolve(peer.textures, texture_ref(TEXTURE_GRAIN, 0)));
    assert(!stream_texture(peer.textures, &peer.game->wanted, STENCIL));
    for (int i = 0; i < 2; ++i) {
        TextureId id;
        PropShape shape =
            stream_shape(&peer.view->manifest, (Input){.op = ids[i], .radius = MAX_RADIUS}, &id);
        assert(id == (i ? BOMB : FIR));
        assert(!texture_marked(&host.streams[peer.slot]->live.textures, id));
        const Texture *mask = stream_texture(peer.textures, &peer.game->wanted, id);
        assert(!mask && !rigid_footprint(shape, mask, shape.bounds.width / 2, 0));
        uint64_t sent = peer.bytes;
        await_image(&host, s, &peer, id);
        // Only the mask needs a pull. The wall image and stencil are covered at join.
        assert(peer.bytes == sent + 6);
        assert(!texture_marked(&host.delivery[peer.slot].requested, WALL_IMAGE));
        assert(texture_marked(&host.delivery[peer.slot].requested, STENCIL));

        mask = stream_texture(peer.textures, &peer.game->wanted, id);
        assert(mask && mask->pixels[0] == 'P');
        for (int y = 0; y < shape.bounds.height; ++y)
            for (int x = 0; x < shape.bounds.width; ++x)
                assert(rigid_footprint(shape, mask, x, y) ==
                       (x < shape.bounds.width / 2 && y < shape.bounds.height / 2));
    }
    assert(texture_register(host.textures, WALL_IMAGE, "wall", 1, 1, (uint8_t[]){'P'}, 1));
    await_image(&host, s, &peer, WALL_IMAGE);
    uint8_t grain[] = {'P', 'J'};
    assert(texture_register(host.textures, TEXTURE_GRAIN, "grain", 2, 1, grain, sizeof grain));
    assert(net_push_texture(&host, peer.slot, TEXTURE_GRAIN));
    await_image(&host, s, &peer, TEXTURE_GRAIN);
    assert(texture_resolve(peer.textures, texture_ref(TEXTURE_GRAIN, 0)) == 'P');
    assert(!texture_resolve(peer.textures, texture_ref(TEXTURE_GRAIN, 2)));
    assert(!texture_get(peer.textures, STENCIL));
    close_peer(&peer);
    texture_destroy(host.textures);
    host.game->textures = host.textures = initial;
    close_peer(&host);
    session_close(s);
}

// A late join receives just the placement geometry and the assigned key.
// The host can accept that key before the viewer receives the preview mask.
static void bound_placement(Session *s) {
    Net host, peer;
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    assert(!luaL_dostring(host.game->lua,
                          "local ink = asset.image('J',1,1)\n"
                          "local pine = asset.prop{image=ink,mask='fir',width=11,height=16,"
                          "layer='background',anchor='bottom',pivot='bottom_center'}\n"
                          "assert(asset.bind_placement(254, pine) == 254)\n"
                          "ink:release() pine:release()"));
    assert(game_start_world(host.game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, false, RESIDENT, true, host.textures));
    assert(session_seal(s));
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    StreamManifest *manifest = &peer.view->manifest;
    assert(manifest->placements[PLACEMENT_LAST].width == 11);
    Input input = {400, SURFACE_Y + 220, PLACEMENT_LAST, 1, 1, 0};
    TextureId id;
    PropShape shape = stream_shape(manifest, input, &id);
    assert(shape.masked && shape.background && shape.bounds.width == 11 &&
           shape.bounds.height == 16 && shape.bounds.y == input.y - 15);
    assert(id && id == texture_find(host.textures, "fir"));
    assert(!texture_get(peer.textures, id));
    assert(net_input(&peer, input, NULL));
    while (!host.samples[peer.slot])
        assert(net_pump(&host, s));
    assert(session_seal(s));
    PieceInfo piece;
    assert(rigid_piece(&s->world, 0, &piece) && piece.background && piece.anchored);
    net_broadcast(&host, s);
    follow(&host, s, &peer);
    // The skin travels with the view. Only the separately requested preview
    // mask needs a catalog entry after releasing both Lua handles.
    assert(!piece.texture && !stream_texture(peer.textures, &peer.game->wanted, id));
    await_image(&host, s, &peer, id);
    assert(peer.view->state.accepted == input.action);
    const Texture *mask = texture_get(peer.textures, id);
    unsigned cells = 0;
    for (int y = 0; y < shape.bounds.height; ++y)
        for (int x = 0; x < shape.bounds.width; ++x) {
            if (!rigid_footprint(shape, mask, x, y))
                continue;
            int i = shape.bounds.x + x, j = shape.bounds.y + y;
            const StreamTile *tile = &peer.view->tiles[stream_index(i / TILE, j / TILE)];
            Texel texel = stream_texel(tile, sim_index(i, j));
            assert(texture_dynamic(texture_id(texel)));
            assert(skin_resolve(&peer.view->skins, peer.textures, texel) == 'J');
            ++cells;
        }
    assert(cells == piece.pixels);

    // Valid wire representation, but no definition for this key.
    --input.op;
    ++input.action;
    assert(net_input(&peer, input, NULL));
    while (host.streams[peer.slot])
        assert(net_pump(&host, s));
    assert(!host.samples[peer.slot]);
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

static void textures(Session *s) {
    Net host, peer, other;
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    assert(game_start_world(host.game, UINT64_MAX));
    TextureId arrow = texture_find(host.textures, "arrow");
    TextureId bomb = texture_find(host.textures, "bomb");
    TextureId barrel = texture_find(host.textures, "barrel");
    TextureId fir = texture_find(host.textures, "fir");
    assert(session_init_assets(s, UINT64_MAX, false, ON_DEMAND, true, host.textures));
    uint16_t port = host.host->address.port;
    assert(open_peer(&peer, "127.0.0.1", port, INTERACTIVE));
    assert(!texture_at(peer.textures, 0));
    follow(&host, s, &peer);
    // Every binding survives the join independently of the order images arrive.
    for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role)
        assert(texture_binding(peer.textures, role) == texture_binding(host.textures, role));
    await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SPRAY));
    assert(!stream_texture(peer.textures, &peer.game->wanted,
                           texture_binding(host.textures, TEXTURE_SKY)));
    await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SKY));
    assert(!texture_get(peer.textures, texture_binding(host.textures, TEXTURE_SKY + 1)));
    assert(!texture_get(peer.textures, arrow));
    assert(!net_push_texture(&peer, 0, arrow) && !net_request_texture(&host, arrow));
    assert(!net_request_texture(&peer, 0) && !net_push_texture(&host, 1, 0));
    assert(!net_request_texture(&peer, TEXTURE_DYNAMIC_FIRST));
    assert(!net_push_texture(&host, peer.slot, TEXTURE_DYNAMIC_FIRST + TEXTURE_DYNAMIC_COUNT - 1));

    // Preload an image without any reference in the current view.
    assert(open_peer(&other, "127.0.0.1", port, INTERACTIVE));
    follow(&host, s, &other);
    assert(!luaL_dostring(host.game->lua, "assert(texture.push('arrow'))"));
    await_image(&host, s, &peer, arrow);
    await_image(&host, s, &other, arrow);
    assert(!texture_marked(&host.streams[peer.slot]->live.textures, arrow));
    lua_pushinteger(peer.game->lua, bomb);
    lua_setglobal(peer.game->lua, "bomb");
    assert(!luaL_dostring(peer.game->lua, "assert(texture.request(bomb))"));
    await_image(&host, s, &peer, bomb);
    assert(!texture_get(other.textures, bomb));
    uint64_t sent = host.bytes, received = peer.bytes;
    assert(net_push_texture(&host, peer.slot, bomb));
    assert(!luaL_dostring(peer.game->lua, "assert(texture.request(bomb))"));
    assert(net_pump(&host, s) && net_pump(&peer, NULL));
    assert(host.bytes == sent && peer.bytes == received);

    // Both viewers get the same leading ID and batch length. Only the
    // complete ID list determines whether a compressed frame can be reused.
    assert(net_push_texture(&host, 0, barrel));
    assert(net_push_texture(&host, peer.slot, fir));
    assert(net_push_texture(&host, other.slot, bomb));
    assert(net_pump(&host, s));
    assert(host.delivery[peer.slot].count == 1 && host.delivery[other.slot].count == 1);
    await_image(&host, s, &peer, barrel);
    await_image(&host, s, &other, barrel);
    assert(texture_get(peer.textures, fir) && !texture_get(other.textures, fir));
    assert(texture_get(other.textures, bomb));
    close_peer(&other);
    while (host.streams[2])
        assert(net_pump(&host, s));

    // Keep the demo boat's first appearance out of the ACK count below.
    TextureId grain = texture_find(host.textures, "grain");
    assert(net_push_texture(&host, peer.slot, grain));
    await_image(&host, s, &peer, grain);

    // Publish a prop before the host has generated its image. Normal view
    // acknowledgments and paint continue without a round trip for the image.
    enum { ID = 12345, X = 400, Y = SURFACE_Y + 220 };
    World *w = &s->world;
    assert(rigid_spawn(w, (Input){X, Y, SPAWN_BARREL(8), 8, 1, 0}));
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece) && piece.texture == barrel);
    assert(!rigid_set_texture(w, piece.id, 0));
    assert(rigid_set_texture(w, piece.id, ID));
    assert(rigid_paint(w, X + 1, Y, BRUSH_INK));
    const StreamTile *tile = &peer.view->tiles[stream_index(X / TILE, Y / TILE)];
    int k = sim_index(X, Y);
    uint64_t before = peer.bytes;
    for (int i = 0; i < 2; ++i) {
        assert(session_seal(s) && session_seal(s));
        net_broadcast(&host, s);
        follow(&host, s, &peer);
        assert(tile->cells[k] == WOOD && texture_id(stream_texel(tile, k)) == ID);
        assert(!texture_resolve(peer.textures, stream_texel(tile, k)));
        assert(texture_resolve(peer.textures, stream_texel(tile, k + 1)) == BRUSH_INK);
    }
    assert(texture_marked(&host.streams[peer.slot]->live.textures, ID));
    assert(peer.bytes == before + 2 * VIEW_ACK_BYTES);
    uint8_t pixels[120];
    memset(pixels, 'g', sizeof pixels);
    pixels[65] = 'J';
    assert(texture_register(host.textures, ID, "pine-barrel", 10, 12, pixels, sizeof pixels));
    uint64_t tick = peer.view->state.frame.tick;
    await_image(&host, s, &peer, ID);
    assert(peer.view->state.frame.tick == tick);
    assert(texture_resolve(peer.textures, stream_texel(tile, k)) == 'J');
    assert(!luaL_dostring(peer.game->lua, "assert(texture.find('pine-barrel') == 12345 and "
                                          "texture.get(12345):sub(66,66) == 'J')"));
    assert(texture_resolve(peer.textures, stream_texel(tile, k + 1)) == BRUSH_INK);
    check_view(peer.view, session_view(s, UINT64_MAX), peer.slot);

    // Retire the scene art before the next view reaches this viewer. The
    // confirmed tile is still the XOR baseline, including the paint override.
    assert(rigid_set_texture(w, piece.id, barrel));
    assert(texture_retire(host.textures, ID));
    before = peer.bytes;
    while (texture_get(peer.textures, ID) || host.delivery[peer.slot].count)
        assert(net_pump(&host, s) && net_pump(&peer, NULL));
    assert(peer.bytes == before + 3); // Only the retirement ACK.
    assert(!luaL_dostring(peer.game->lua,
                          "assert(not texture.get(12345) and not texture.request(12345))"));
    assert(peer.view->state.frame.tick == tick);
    assert(texture_id(stream_texel(tile, k)) == ID);
    assert(!texture_resolve(peer.textures, stream_texel(tile, k)));
    assert(texture_resolve(peer.textures, stream_texel(tile, k + 1)) == BRUSH_INK);
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    follow(&host, s, &peer);
    assert(texture_id(stream_texel(tile, k)) == barrel);
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

static void texture_window(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    assert(game_start_world(host.game, s->world.seeds.game));
    TextureId barrel = texture_find(host.textures, "barrel");
    s->world.textures = host.textures;
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SPRAY));
    TextureWindow *window = &host.delivery[peer.slot];

    // The late registration must jump ahead of speculative sky preloads.
    enum { REQUESTED = 40000, LARGE = REQUESTED + 1 };
    assert(net_request_texture(&peer, REQUESTED));
    while (!texture_marked(&window->requested, REQUESTED))
        assert(net_pump(&peer, NULL) && net_pump(&host, s));
    for (int i = 0; i < TEXTURE_WINDOW + 2; ++i)
        assert(net_push_texture(&host, peer.slot, texture_binding(host.textures, TEXTURE_SKY + i)));
    assert(texture_register(host.textures, REQUESTED, "late", 1, 1, (uint8_t[]){'J'}, 1));
    assert(net_pump(&host, s));
    assert(window->count == TEXTURE_WINDOW && window->pending[0].id == REQUESTED);
    size_t bytes = 0;
    for (unsigned i = 0; i < window->count; ++i)
        bytes += window->pending[i].bytes;
    assert(bytes == window->bytes && bytes <= TEXTURE_WINDOW_BYTES);
    uint64_t sent = host.bytes;
    assert(net_pump(&host, s) && host.bytes == sent);
    await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SKY + TEXTURE_WINDOW + 1));
    assert(texture_get(peer.textures, REQUESTED) && !window->bytes);

    // Two noisy, maximum-size images exhaust the byte budget before the count limit.
    // A small image behind them should fit alongside the first one.
    assert(net_request_texture(&peer, LARGE) && net_request_texture(&peer, LARGE + 1));
    assert(net_request_texture(&peer, UINT16_MAX));
    while (!texture_marked(&window->requested, UINT16_MAX))
        assert(net_pump(&peer, NULL) && net_pump(&host, s));
    static const uint8_t inks[] = "#BwbrRoahYGpstlmdvVgSMDWPLXCNfJKk";
    uint8_t *pixels = malloc(TEXTURE_PIXELS);
    assert(pixels);
    for (int i = 0; i < TEXTURE_PIXELS; ++i)
        pixels[i] = inks[seed_xy(0, i, 17) % (sizeof inks - 1)];
    for (int i = 0; i < 2; ++i)
        assert(texture_register(host.textures, LARGE + i, i ? "second" : "first", 256, 256, pixels,
                                TEXTURE_PIXELS));
    free(pixels);
    assert(texture_register(host.textures, UINT16_MAX, "tiny", 1, 1, (uint8_t[]){'P'}, 1));
    assert(net_push_texture(&host, peer.slot, barrel));
    assert(net_pump(&host, s));
    assert(window->count == 2 && window->pending[0].id == LARGE);
    assert(window->pending[1].id == UINT16_MAX);
    assert(window->pending[0].bytes > TEXTURE_WINDOW_BYTES / 2);
    assert(window->bytes <= TEXTURE_WINDOW_BYTES);
    sent = host.bytes;
    assert(net_pump(&host, s) && host.bytes == sent);

    // A queued view promotes this preload while the second large request
    // waits for space. The client has yet to acknowledge either packet.
    assert(rigid_spawn(&s->world, (Input){400, SURFACE_Y + 220, SPAWN_BARREL(8), 8, 1, 0}));
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    assert(texture_marked(&host.streams[peer.slot]->live.textures, barrel));
    assert(net_pump(&host, s));
    assert(window->count == 3 && window->pending[2].id == barrel);
    assert(window->bytes <= TEXTURE_WINDOW_BYTES);
    await_image(&host, s, &peer, LARGE + 1);
    assert(texture_get(peer.textures, LARGE) && texture_get(peer.textures, UINT16_MAX));
    assert(texture_get(peer.textures, barrel) && !window->bytes);

    // A pair that fills the batch exactly, then a pair one byte too long.
    // Each one-letter name adds eight bytes including the image header.
    enum { FIRST = 4095, WIDTH = TEXTURE_BATCH_BYTES - 8 - 9 };
    const uint16_t widths[] = {WIDTH, 1, WIDTH + 1, 1};
    uint8_t *row = calloc(WIDTH + 1, 1);
    assert(row);
    for (int i = 0; i < 4; ++i) {
        char name[] = {'a' + i, 0};
        row[widths[i] - 1] = 'J';
        assert(texture_register(host.textures, FIRST + i, name, widths[i], 1, row, widths[i]));
        assert(net_push_texture(&host, peer.slot, FIRST + i));
    }
    free(row);
    // Reserve all but one tagged batch. The raw fallback guarantees the
    // first pair fits even without space for Zstandard frame overhead.
    size_t reserved = TEXTURE_WINDOW_BYTES - (1 + TEXTURE_BATCH_BYTES);
    window->bytes = reserved;
    assert(net_pump(&host, s));
    assert(window->count == 3 && window->bytes <= TEXTURE_WINDOW_BYTES);
    window->bytes -= reserved;
    assert(window->pending[0].id == FIRST);
    assert(window->pending[1].id == FIRST + 2 && window->pending[2].id == FIRST + 3);
    await_image(&host, s, &peer, FIRST + 3);
    for (int i = 0; i < 4; ++i)
        assert(texture_resolve(peer.textures, texture_ref(FIRST + i, widths[i] - 1)) == 'J');
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

// Explicit pulls survive a change of scene. Cache demand alone expires
// as soon as the last reference leaves the viewer's queued baseline.
static void changing_view(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    TextureId arrow = texture_find(host.textures, "arrow");
    enum { BOMB = 60000 };
    assert(texture_register(host.textures, BOMB, "new-bomb", 1, 1, (uint8_t[]){'P'}, 1));
    PropDef def = {.width = 1, .height = 1, .mask = texture_get(host.textures, BOMB)};
    assert(prop_bind(host.textures, PLACEMENT_LAST, &def));
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SPRAY));
    TextureWindow *window = &host.delivery[peer.slot];
    enum { OLD = 200, EVICTED = 201, CURRENT = UINT16_MAX, X = 400, Y = SURFACE_Y + 220 };
    assert(rigid_spawn(&s->world, (Input){X, Y, SPAWN_BOX(1), 1, 1, 0}));
    PieceInfo piece;
    assert(rigid_piece(&s->world, 0, &piece));
    const TextureId ids[] = {OLD, EVICTED, CURRENT};
    for (int i = 0; i < 3; ++i) {
        assert(rigid_set_texture(&s->world, piece.id, ids[i]));
        assert(session_seal(s) && session_seal(s));
        net_broadcast(&host, s);
        follow(&host, s, &peer);
        assert(texture_marked(&host.streams[peer.slot]->live.textures, ids[i]));
        assert(!texture_marked(&window->requested, ids[i]));
        if (!i) {
            assert(net_request_texture(&peer, OLD));
            while (!texture_marked(&window->requested, OLD))
                assert(net_pump(&host, s) && net_pump(&peer, NULL));
        }
    }
    assert(!texture_marked(&host.streams[peer.slot]->live.textures, OLD));
    assert(texture_register(host.textures, OLD, "old", 1, 1, (uint8_t[]){'J'}, 1));
    assert(texture_register(host.textures, EVICTED, "gone", 1, 1, (uint8_t[]){'J'}, 1));
    assert(texture_register(host.textures, CURRENT, "new", 1, 1, (uint8_t[]){'P'}, 1));
    assert(net_push_texture(&host, peer.slot, arrow));
    // Operation masks are requested outside the tile stream. They should not
    // wait behind a scene's worth of visible runtime images.
    assert(net_request_texture(&peer, BOMB) && net_pump(&peer, NULL));
    assert(net_pump(&host, s));
    assert(window->count == 4 && window->pending[0].id == BOMB);
    assert(window->pending[1].id == CURRENT && window->pending[2].id == OLD);
    assert(window->pending[3].id == arrow);
    await_image(&host, s, &peer, arrow);
    assert(texture_get(peer.textures, OLD) && texture_get(peer.textures, CURRENT));
    assert(!texture_get(peer.textures, EVICTED));

    // Bring a resident image back into view. Leave the client completely
    // stalled until the host has sent both the new view and the image.
    assert(rigid_set_texture(&s->world, piece.id, EVICTED));
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    assert(net_pump(&host, s));
    assert(host.outstanding[peer.slot] == 1 && window->count == 1);
    assert(window->pending[0].id == EVICTED);
    uint64_t before = peer.bytes;
    follow(&host, s, &peer);
    await_image(&host, s, &peer, EVICTED);
    assert(peer.bytes == before + VIEW_ACK_BYTES + 3); // One view ACK and one asset ACK.
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

// Fill one viewer's entire window from new wall references alone. Replace
// the last reference while the viewer is stalled, before it can be sent.
static void wall_images(Session *s) {
    Net host, near, far;
    assert(demo_room(s, ROOM_SEED, false, RESIDENT, true));
    World *w = &s->world;
    w->players[2] =
        (Player){.x = 2820 * SUBCELL, .y = 320 * SUBCELL, .spawned = true, .flying = true};
    session_start(s);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    TextureId spray = texture_binding(host.textures, TEXTURE_SPRAY);
    uint16_t port = host.host->address.port;
    assert(open_peer(&near, "127.0.0.1", port, INTERACTIVE));
    follow(&host, s, &near);
    await_image(&host, s, &near, spray);
    assert(open_peer(&far, "127.0.0.1", port, INTERACTIVE));
    follow(&host, s, &far);
    await_image(&host, s, &far, spray);

    enum { FULL = TEXTURE_WINDOW * TEXTURE_BATCH, FIRST = UINT16_MAX - FULL - 1 };
    int t = sim_tile(128, SURFACE_Y + 64);
    Texel *wall = art_edit(&w->wall, t);
    for (int i = 0; i <= FULL + 1; ++i) {
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "wall-%d", i);
        assert(texture_register(host.textures, FIRST + i, name, 1, 1, (uint8_t[]){'J'}, 1));
        if (i <= FULL) {
            sim_write(w, 128 + i % TILE, SURFACE_Y + 64 + i / TILE, ROCK);
            wall[i] = texture_ref(FIRST + i, 0);
        }
    }
    sim_mark(&w->redraw, t);
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    assert(net_pump(&host, s));
    assert(host.delivery[near.slot].count == TEXTURE_WINDOW);
    assert(!texture_marked(&host.sent[near.slot], UINT16_MAX - 1));
    follow(&host, s, &far);
    assert(!host.delivery[far.slot].count && !texture_get(far.textures, FIRST));

    wall[FULL] = texture_ref(UINT16_MAX, 0);
    sim_mark(&w->redraw, t);
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    follow(&host, s, &far);
    uint64_t before = near.bytes;
    follow(&host, s, &near);
    await_image(&host, s, &near, UINT16_MAX);
    assert(near.bytes == before + 2 * VIEW_ACK_BYTES + 3 * (TEXTURE_WINDOW + 1));
    for (int id = FIRST; id <= UINT16_MAX; ++id) {
        assert((texture_get(near.textures, id) != NULL) == (id != UINT16_MAX - 1));
        assert(!texture_get(far.textures, id));
    }
    // Rejoin with the busy wall in the sleeping ring and one of its
    // images also in the live area. Both that image and the guaranteed
    // stencil preload must precede the backlog of lower-numbered IDs.
    int slot = near.slot;
    close_peer(&near);
    while (host.streams[slot])
        assert(net_pump(&host, s));
    int left = (t % COLS + STREAM_MARGIN + 1) * TILE;
    w->players[slot] = (Player){.x = (left + VIEW_W / 2 - PLAYER_W / 2) * SUBCELL,
                                .y = (SURFACE_Y + 100) * SUBCELL,
                                .spawned = true,
                                .flying = true};
    sim_write(w, left, SURFACE_Y + 64, ROCK);
    art_edit(&w->wall, sim_tile(left, SURFACE_Y + 64))[0] = texture_ref(UINT16_MAX, 0);
    session_start(s);
    assert(open_peer(&near, "127.0.0.1", port, INTERACTIVE));
    while (!host.streams[slot])
        assert(net_pump(&near, NULL) && net_pump(&host, s));
    const StreamState *state = &host.streams[slot]->view.state;
    assert(state->cached.left == t % COLS && state->live.left == t % COLS + 1);
    assert(host.delivery[slot].count == TEXTURE_WINDOW);
    assert(texture_marked(&host.sent[slot], spray));
    assert(texture_marked(&host.sent[slot], UINT16_MAX));
    assert(!texture_marked(&host.sent[slot], UINT16_MAX - 2));
    await_image(&host, s, &near, UINT16_MAX - 2);
    assert(texture_get(near.textures, spray));
    assert(texture_get(near.textures, UINT16_MAX));
    close_peer(&far);
    close_peer(&near);
    close_peer(&host);
    session_close(s);
}

// Each compressed image message carries one frame. A second, empty frame
// produces identical decompressed bytes but is not part of the image.
static void extra_frame(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    TextureId arrow = texture_find(host.textures, "arrow");
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SPRAY));
    enum { ASSETS = 2, TEXTURE_DATA = 6 };
    uint8_t raw[128], packet[256] = {TEXTURE_DATA};
    size_t n = texture_encode(texture_get(host.textures, arrow), raw, sizeof raw);
    assert(n && !texture_get(peer.textures, arrow));
    size_t image = ZSTD_compress(packet + 1, sizeof packet - 1, raw, n, 1);
    assert(!ZSTD_isError(image));
    size_t extra = ZSTD_compress(packet + 1 + image, sizeof packet - 1 - image, "", 0, 1);
    assert(!ZSTD_isError(extra));
    ENetPacket *p = enet_packet_create(packet, 1 + image + extra, ENET_PACKET_FLAG_RELIABLE);
    assert(p && !enet_peer_send(&host.host->peers[peer.slot - 1], ASSETS, p));
    enet_host_flush(host.host);
    unsigned revision = texture_revision(peer.textures);
    uint64_t sent = peer.bytes;
    while (net_pump(&peer, NULL))
        assert(texture_revision(peer.textures) == revision);
    assert(texture_revision(peer.textures) == revision && peer.bytes == sent);
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

static void texture_pulls(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SPRAY));
    TextureWindow *window = &host.delivery[peer.slot];
    enum { FIRST = UINT16_MAX - TEXTURE_PULL };
    uint64_t before = peer.bytes;
    for (int id = UINT16_MAX; id >= FIRST; --id)
        assert(net_request_texture(&peer, id) && net_request_texture(&peer, id));
    assert(net_pump(&peer, NULL) && peer.bytes == before + 5);
    while (!texture_marked(&window->requested, UINT16_MAX - 1))
        assert(net_pump(&host, s));
    assert(!texture_marked(&window->requested, UINT16_MAX));
    assert(net_pump(&peer, NULL) && peer.bytes == before + 5 + 3);
    while (!texture_marked(&window->requested, UINT16_MAX))
        assert(net_pump(&host, s));
    before = peer.bytes;
    for (int id = FIRST; id <= UINT16_MAX; ++id) {
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "tile-%d", id);
        assert(texture_register(host.textures, id, name, 1, 1, (uint8_t[]){'J'}, 1));
        assert(net_push_texture(&host, 0, id));
    }
    assert(net_pump(&host, s) && window->count == 2 && window->pending[0].id == FIRST);
    assert(window->pending[1].id == UINT16_MAX);
    // The full batch compresses, while the last image goes out as one raw record.
    size_t record = texture_encoded_size(texture_get(host.textures, UINT16_MAX));
    assert(window->pending[0].bytes < 1 + TEXTURE_BATCH * record);
    assert(window->pending[1].bytes == 1 + record);
    await_image(&host, s, &peer, UINT16_MAX);
    for (int id = FIRST; id <= UINT16_MAX; ++id) {
        assert(texture_resolve(peer.textures, texture_ref(id, 0)) == 'J');
        assert(texture_marked(&host.sent[peer.slot], id) && texture_marked(&peer.sent[0], id));
        assert(!texture_marked(&host.wanted[peer.slot], id));
        assert(!texture_marked(&window->requested, id));
    }
    assert(peer.bytes == before + 6 && !window->bytes);

    // A gap in the list must leave the intervening image alone. The final
    // contiguous range includes the largest ID and must stop there.
    for (int i = 0; i < 3; ++i)
        assert(texture_retire(host.textures, FIRST + i * 2));
    assert(net_pump(&host, s) && window->count == 1 && window->bytes == 7);
    while (window->count)
        assert(net_pump(&peer, NULL) && net_pump(&host, s));
    for (int i = 0; i < 5; ++i)
        assert(texture_marked(texture_retired(peer.textures), FIRST + i) == !(i % 2));
    for (int id = UINT16_MAX - 2; id <= UINT16_MAX; ++id)
        assert(texture_retire(host.textures, id));
    assert(net_pump(&host, s) && window->count == 1 && window->bytes == 5);
    while (window->count)
        assert(net_pump(&peer, NULL) && net_pump(&host, s));
    for (int id = UINT16_MAX - 2; id <= UINT16_MAX; ++id)
        assert(texture_marked(texture_retired(peer.textures), id));

    // Retirement must find both kinds of unsent demand even in words
    // where the host has never delivered an image to this viewer.
    enum { PULL = 4095, PUSH = 4096 };
    assert(net_request_texture(&peer, PULL) && net_push_texture(&host, peer.slot, PUSH));
    while (!texture_marked(&window->requested, PULL))
        assert(net_pump(&peer, NULL) && net_pump(&host, s));
    for (int id = PULL; id <= PUSH; ++id) {
        assert(texture_register(host.textures, id, "short", 1, 1, (uint8_t[]){'P'}, 1));
        assert(texture_retire(host.textures, id));
    }
    before = host.bytes;
    assert(net_pump(&host, s) && host.bytes == before);
    assert(!texture_marked(&window->requested, PULL));
    assert(!texture_marked(&host.wanted[peer.slot], PUSH));
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

// Reject incorrect list lengths, duplicate IDs and an ACK for the second
// image instead of the first. Each fresh connection reuses the same slot.
static void invalid_assets(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    TextureId barrel = texture_find(host.textures, "barrel");
    TextureId fir = texture_find(host.textures, "fir");
    enum { ASSETS = 2, TEXTURE_REQUEST = 5, TEXTURE_ACK = 7, REQUEST_RANGE = 11 };
    uint8_t request[1 + 2 * (TEXTURE_PULL + 1)] = {TEXTURE_REQUEST};
    for (int i = 0; i <= TEXTURE_PULL; ++i)
        frame_put(request + 1 + i * 2, i + 1, 2);
    const uint8_t backwards[] = {REQUEST_RANGE, 10, 0, 5, 0};
    const uint8_t excess[] = {REQUEST_RANGE, 1, 0, TEXTURE_PULL + 1, 0};
    const uint8_t duplicate[] = {TEXTURE_REQUEST, 30, 0, 30, 0};
    uint8_t reserved[] = {TEXTURE_REQUEST, 0, 0};
    frame_put(reserved + 1, TEXTURE_DYNAMIC_FIRST, 2);
    uint8_t ack[] = {TEXTURE_ACK, 0, 0};
    frame_put(ack + 1, fir > barrel ? fir : barrel, 2);
    const struct {
        const uint8_t *data;
        size_t size;
    } invalid[] = {{request, 1},
                   {request, 4},
                   {request, sizeof request},
                   {backwards, sizeof backwards},
                   {excess, sizeof excess},
                   {duplicate, sizeof duplicate},
                   {reserved, sizeof reserved},
                   {ack, sizeof ack}};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
        follow(&host, s, &peer);
        await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SPRAY));
        assert(net_push_texture(&host, peer.slot, barrel));
        assert(net_push_texture(&host, peer.slot, fir));
        assert(net_pump(&host, s) && host.delivery[peer.slot].count == 1);
        ENetPacket *p =
            enet_packet_create(invalid[i].data, invalid[i].size, ENET_PACKET_FLAG_RELIABLE);
        assert(p && !enet_peer_send(peer.server, ASSETS, p));
        enet_host_flush(peer.host);
        while (host.streams[peer.slot])
            assert(net_pump(&host, s));
        assert(!host.delivery[peer.slot].count && !host.delivery[peer.slot].bytes);
        close_peer(&peer);
    }
    close_peer(&host);
    session_close(s);
}

static void scene_textures(Session *s) {
    Net host, peer, stalled;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    TextureId spray = texture_binding(host.textures, TEXTURE_SPRAY);
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, spray);
    assert(open_peer(&stalled, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &stalled);
    await_image(&host, s, &stalled, spray);

    // Leave one viewer on the first delivery window through all scene changes.
    TextureWindow *window = &host.delivery[peer.slot];
    enum { FIRST = 1000, ACTIVE = 2000, SCENES = 30, END = FIRST + SCENES * ACTIVE };
    for (int scene = 0; scene < SCENES; ++scene) {
        int start = FIRST + scene * ACTIVE;
        uint8_t ink = scene % 2 ? 'P' : 'J';
        for (int i = 0; i < ACTIVE; ++i) {
            char name[TEXTURE_NAME + 1];
            snprintf(name, sizeof name, "scene-%d", i);
            if (scene)
                assert(texture_retire(host.textures, start + i - ACTIVE));
            assert(texture_register(host.textures, start + i, name, 1, 1, &ink, 1));
            assert(net_push_texture(&host, 0, start + i));
        }
        assert(net_pump(&host, s));
        assert(window->count == TEXTURE_WINDOW && window->bytes <= TEXTURE_WINDOW_BYTES);
        if (scene) {
            assert(!window->pending[0].id && window->pending[0].bytes == 5);
            assert(!net_push_texture(&host, 0, start - 1));
        } else {
            // A full asset window must leave room for input and the
            // resulting view before the scene finishes downloading.
            assert(net_input(&peer, (Input){.op = TOGGLE_FLIGHT, .radius = 1, .action = 1}, NULL));
            while (!host.samples[peer.slot])
                assert(net_pump(&host, s));
            assert(window->count == TEXTURE_WINDOW);
            assert(session_seal(s) && session_seal(s)); // Publish to both viewers at 30 Hz.
            net_broadcast(&host, s);
            follow(&host, s, &peer);
            assert(peer.view->state.accepted == 1);
            assert(!texture_get(peer.textures, start + ACTIVE - 1));
        }
        await_image(&host, s, &peer, start + ACTIVE - 1);
        for (int i = 0; i < ACTIVE; ++i) {
            assert(texture_resolve(peer.textures, texture_ref(start + i, 0)) == ink);
            if (scene)
                assert(!texture_get(peer.textures, start + i - ACTIVE));
        }
        assert(!window->bytes && texture_find(peer.textures, "scene-0") == start);
        assert(host.delivery[stalled.slot].count == TEXTURE_WINDOW);
    }
    await_image(&host, s, &stalled, END - 1);
    follow(&host, s, &stalled);
    for (int id = FIRST; id < END; ++id)
        assert((texture_get(stalled.textures, id) != NULL) == (id >= END - ACTIVE));
    close_peer(&stalled);

    // Retire an entire queue while its first four batches are in flight.
    // The viewer must release every member, including non-leading IDs.
    enum { IN_FLIGHT = TEXTURE_WINDOW * TEXTURE_BATCH, FIRST_TEMP = UINT16_MAX - IN_FLIGHT };
    for (int i = 0; i <= IN_FLIGHT; ++i) {
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "effect-%d", i);
        assert(texture_register(host.textures, FIRST_TEMP + i, name, 1, 1, (uint8_t[]){'P'}, 1));
        assert(net_push_texture(&host, 0, FIRST_TEMP + i));
    }
    assert(net_pump(&host, s) && window->count == TEXTURE_WINDOW);
    for (int i = 0; i < TEXTURE_WINDOW; ++i)
        assert(window->pending[i].id == FIRST_TEMP + i * TEXTURE_BATCH);
    assert(texture_marked(&host.wanted[peer.slot], UINT16_MAX));
    for (int i = 0; i <= IN_FLIGHT; ++i)
        assert(texture_retire(host.textures, FIRST_TEMP + i));
    assert(net_request_texture(&peer, UINT16_MAX));
    assert(texture_register(host.textures, END, "effect-0", 1, 1, (uint8_t[]){'J'}, 1));
    assert(net_push_texture(&host, 0, END));
    await_image(&host, s, &peer, END);
    assert(!net_request_texture(&peer, FIRST_TEMP));
    assert(!texture_marked(texture_retired(peer.textures), UINT16_MAX));
    assert(!texture_marked(&host.wanted[peer.slot], UINT16_MAX));
    assert(!texture_marked(&window->requested, UINT16_MAX));
    for (int i = 0; i < IN_FLIGHT; ++i)
        assert(texture_marked(texture_retired(peer.textures), FIRST_TEMP + i));
    for (int i = 0; i <= IN_FLIGHT; ++i)
        assert(!texture_get(peer.textures, FIRST_TEMP + i));
    assert(texture_get(peer.textures, spray));
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

// Two nearby clients can join with different shapes and resize independently.
// A request made while a view is in flight only affects subsequent updates.
static void resize_views(Session *s) {
    Net host, tall, wide;
    assert(demo_room(s, ROOM_SEED, false, RESIDENT, true));
    s->workers = workers_open(2);
    assert(s->workers);
    for (int i = 0; i < 3; ++i)
        s->world.players[i] = (Player){
            .spawned = true, .flying = true, .x = (1550 + 24 * i) * SUBCELL, .y = 576 * SUBCELL};
    session_start(s);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    host.widths[0] = 512;
    uint16_t port = host.host->address.port;
    assert(open_peer(&tall, "127.0.0.1", port, INTERACTIVE));
    tall.widths[0] = VIEW_MIN_W;
    assert(!luaL_dostring(tall.game->lua, "window.camera.follow = 0"));
    follow(&host, s, &tall);
    assert(open_peer(&wide, "127.0.0.1", port, INTERACTIVE));
    wide.widths[0] = VIEW_MAX_W;
    follow(&host, s, &wide);
    const StreamState *a = &tall.view->state, *b = &wide.view->state;
    assert(a->camera.mode == 1 && !b->camera.mode);
    assert(a->widths[tall.slot] == VIEW_MIN_W && b->widths[wide.slot] == VIEW_MAX_W);
    assert(b->widths[0] == 512 && b->widths[tall.slot] == VIEW_MIN_W);
    assert(a->live.bottom - a->live.top > b->live.bottom - b->live.top);
    assert(a->live.right - a->live.left < b->live.right - b->live.left);

    for (int i = 0; i < 2; ++i) {
        assert(session_seal(s) && session_seal(s));
        net_broadcast(&host, s);
        tall.widths[0] = VIEW_MAX_W;
        follow(&host, s, &tall);
        follow(&host, s, &wide);
        assert(a->widths[tall.slot] == (i ? VIEW_MAX_W : VIEW_MIN_W));
        assert(a->widths[wide.slot] == VIEW_MAX_W && b->widths[wide.slot] == VIEW_MAX_W);
        assert(b->widths[tall.slot] == a->widths[tall.slot]);
    }
    // Each acknowledgment changes only its own next crop.
    assert(!luaL_dostring(tall.game->lua, "window.camera.x, window.camera.y = -40, 128"));
    assert(!luaL_dostring(wide.game->lua, "window.camera.follow = 1"));
    for (int i = 0; i < 2; ++i) {
        assert(session_seal(s) && session_seal(s));
        net_broadcast(&host, s);
        follow(&host, s, &tall);
        follow(&host, s, &wide);
        assert(a->camera.mode == (i ? CAMERA_FREE : 1));
        assert(b->camera.mode == (i ? 2 : 0));
    }
    assert(a->camera.center.x == -40 && !a->live.left && b->live.left > 0);
    // Reject the first encoder's inconsistent baseline. The second view
    // must still reach its viewer, including the next delta with reused scratch.
    host.streams[tall.slot]->view.state.sample = UINT32_MAX;
    for (int i = 0; i < 2; ++i) {
        assert(session_seal(s) && session_seal(s));
        net_broadcast(&host, s);
        assert(!host.streams[tall.slot] && host.outstanding[wide.slot] == 1);
        follow(&host, s, &wide);
    }
    close_peer(&wide);
    close_peer(&tall);
    close_peer(&host);
    session_close(s);
}

// Hold back the client's view pump while the server accepts the grab.
// Retries must move the original grip without firing another press.
static void delayed_grab(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    assert(game_start_world(host.game, ROOM_SEED));
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    follow(&host, s, &peer);
    int slot = peer.slot;
    Input place = {430, SURFACE_Y + 222, SPAWN_BEAM(8), 8, 1, 0};
    Input grab = {454, SURFACE_Y + 222, GRAB, 1, 2, WALK_LEFT};
    Origin target = {455, SURFACE_Y + 202};
    assert(!net_input(&peer, place, &target));
    assert(net_input(&peer, place, NULL));
    while (!host.samples[slot])
        assert(net_pump(&host, s));
    assert(session_seal(s));
    net_broadcast(&host, s);
    follow(&host, s, &peer);
    // Two samples arrive before pickup, then the next sample goes missing.
    // Pick at the original point and use the newest target on the next tick.
    for (unsigned sample = 2; sample <= 3; ++sample) {
        target.y -= 5;
        assert(net_input(&peer, grab, &target));
        while (host.samples[slot] < sample)
            assert(net_pump(&host, s) && host.streams[slot]);
    }
    for (int tick = 0; tick < 3; ++tick) {
        if (tick == 2) {
            // Confirmation is still in flight. A retry can now steer directly.
            target.x += 8;
            assert(net_input(&peer, grab, &target));
            while (host.samples[slot] < 4)
                assert(net_pump(&host, s) && host.streams[slot]);
        }
        assert(session_seal(s));
        net_broadcast(&host, s);
        Input sealed = session_view(s, UINT64_MAX)->frame.slots[slot];
        assert(peer.view->state.accepted == 1 && s->controls[slot].accepted == 2);
        if (!tick)
            assert(sealed.op == GRAB && sealed.action == 2 && sealed.x == grab.x &&
                   sealed.y == grab.y);
        else
            assert(sealed.op == DRAG && !sealed.action && sealed.x == target.x &&
                   sealed.y == target.y);
    }
    follow(&host, s, &peer);
    assert(peer.view->state.accepted == 2 && peer.view->state.grips[slot].id);

    // A burst preserves both the grip and steady steering. Once released,
    // even a fresh sample carrying the old press must leave the grip empty.
    for (int i = 0; i < 6; ++i)
        assert(session_seal(s));
    assert(s->controls[slot].latest.controls == WALK_LEFT);
    assert(rigid_holding(rigid_grip(&s->world, slot)));
    target.y -= 10;
    for (unsigned sample = 5; sample <= 7; ++sample) {
        bool release = sample == 6;
        Input in = release ? (Input){.radius = 1} : grab;
        assert(net_input(&peer, in, release ? NULL : &target));
        while (host.samples[slot] < sample)
            assert(net_pump(&host, s) && host.streams[slot]);
        assert(session_seal(s));
        Input sealed = session_view(s, UINT64_MAX)->frame.slots[slot];
        assert(!sealed.action && s->controls[slot].accepted == 2);
        if (sample == 5)
            assert(sealed.op == DRAG && sealed.y == target.y && sealed.controls == WALK_LEFT);
        else
            assert(sealed.op == IDLE);
        if (release)
            assert(!sealed.controls);
        assert(rigid_holding(rigid_grip(&s->world, slot)) == (sample == 5));
    }
    net_broadcast(&host, s);
    follow(&host, s, &peer);
    assert(!peer.view->state.grips[slot].id);
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

// Grips and their pixels must survive two consecutive updates in one client pump.
// Only presentation can lag. Both input samples are already acknowledged.
static void dragging(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    assert(game_start_world(host.game, ROOM_SEED));
    assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
    peer.view->history = calloc(1, sizeof *peer.view->history);
    assert(peer.view->history);
    follow(&host, s, &peer);
    const Input inputs[] = {{430, SURFACE_Y + 222, SPAWN_BEAM(8), 8, 1, 0},
                            {454, SURFACE_Y + 222, GRAB, 1, 2, 0},
                            {454, SURFACE_Y + 214, DRAG, 1, 0, 0},
                            {454, SURFACE_Y + 200, DRAG, 1, 0, 0}};
    for (unsigned i = 0; i < sizeof inputs / sizeof *inputs; ++i) {
        assert(net_input(&peer, inputs[i], NULL));
        while (host.samples[peer.slot] < i + 1)
            assert(net_pump(&host, s) && host.streams[peer.slot]);
        assert(session_seal(s));
        net_broadcast(&host, s);
        assert(host.streams[peer.slot]->view.state.frame.tick == s->verified);
        if (i != 2)
            follow(&host, s, &peer);
    }
    assert(peer.view->state.sample == 4 && peer.view->state.accepted == 2);
    const StreamView *third = stream_display(peer.view, 2);
    check_view(third, session_view(s, s->verified + 1), peer.slot);
    assert(third->state.grips[peer.slot].id && third->state.sample == 3);
    assert(third->state.grips[peer.slot].y > peer.view->state.grips[peer.slot].y);
    peer.view->history->latest_only = true;
    assert(stream_display(peer.view, 2) == peer.view);
    peer.view->history->latest_only = false;
    assert(stream_display(peer.view, 3) == peer.view);
    assert(stream_display(peer.view, 4) == peer.view);
    assert(stream_display(peer.view, 1) == peer.view);
    assert(stream_display(peer.view, UINT64_MAX) == peer.view);
    // The sender coalesced a tick. Never replay an already displayed pose.
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    follow(&host, s, &peer);
    assert(stream_display(peer.view, 4) == peer.view);

    // Fill the queue during motion and let the peer drain all three updates.
    StreamSender *sender = host.streams[peer.slot];
    for (int i = 0; i < 4; ++i) {
        assert(session_seal(s));
        net_broadcast(&host, s);
    }
    assert(host.outstanding[peer.slot] == 3 && sender->view.state.frame.tick == s->verified - 1);
    assert(sender->paced && sender->motion);
    while (host.outstanding[peer.slot])
        assert(net_pump(&host, s) && net_pump(&peer, NULL));

    // While any view remains in flight, pace ordinary updates to every
    // other tick. An accepted action bypasses that interval.
    for (int i = 0; i < 3; ++i) {
        assert(session_seal(s));
        net_broadcast(&host, s);
        assert(host.outstanding[peer.slot] == (i == 2 ? 2u : 1u));
    }
    assert(net_input(&peer, (Input){454, SURFACE_Y + 200, JUMP, 1, 3, 0}, NULL));
    while (host.samples[peer.slot] < 5)
        assert(net_pump(&host, s) && host.streams[peer.slot]);
    assert(session_seal(s));
    net_broadcast(&host, s);
    assert(host.outstanding[peer.slot] == 3 && sender->view.state.accepted == 3);
    follow(&host, s, &peer);
    // A drained peer gets the very next motion tick, even during recovery.
    assert(session_seal(s));
    net_broadcast(&host, s);
    assert(sender->paced && sender->view.state.frame.tick == s->verified);
    follow(&host, s, &peer);
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

static void stalled_viewer(Session *s) {
    Net host, observer, stalled = {0};
    demo_session(s, ROOM_SEED);
    assert(session_beam(s));
    assert(open_peer(&host, NULL, 0, BEAM_SCRIPT));
    uint16_t port = host.host->address.port;
    assert(port && open_peer(&observer, "127.0.0.1", port, BEAM_SCRIPT));
    follow(&host, s, &observer);
    assert(observer.slot == 1 && !net_input(&observer, (Input){.radius = 1}, NULL));
    for (int i = 1; i <= 120; ++i) {
        assert(session_beam_demo(s) && session_seal(s));
        net_broadcast(&host, s);
        if (host.outstanding[observer.slot])
            follow(&host, s, &observer);
        if (i == 78) {
            // Join during the burn and stop servicing this connection.
            assert(open_peer(&stalled, "127.0.0.1", port, BEAM_SCRIPT));
            follow(&host, s, &stalled);
            assert(stalled.slot == 2);
        }
    }
    assert(stalled.view && stalled.view->state.frame.tick == 78);
    // Three consecutive motion updates fill the queue. A stalled peer gets no more.
    assert(host.outstanding[2] == 3 && host.streams[2]->view.state.frame.tick == 81);
    assert(!observer.view->state.accepted && s->controls[1].accepted == 2);
    // Force the final view through a full queue on an odd tick.
    assert(session_beam_demo(s) && session_seal(s) && net_finish(&host, s));
    while (!observer.ending || !stalled.ending) {
        assert(net_pump(&host, s));
        assert(net_pump(&observer, NULL) && net_pump(&stalled, NULL));
    }
    check_view(observer.view, session_view(s, UINT64_MAX), 1);
    check_view(stalled.view, session_view(s, UINT64_MAX), 2);
    close_peer(&stalled);
    close_peer(&observer);
    close_peer(&host);
    session_close(s);
}

static void reconnect(Session *s) {
    Net host, peer;
    demo_session(s, ROOM_SEED);
    assert(frontier_open(s));
    // Keep the host far enough east to give the client a separate solver.
    s->world.players[0] =
        (Player){.spawned = true, .flying = true, .x = 3000 * SUBCELL, .y = 500 * SUBCELL};
    assert(session_input(s, 0, (Input){.radius = 1}) && session_seal(s));
    assert(open_peer(&host, NULL, 0, INTERACTIVE));
    for (int i = 0; i < 2; ++i) {
        assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
        if (i) {
            // Complete the handshake while the old avatar is still in the last view.
            while (!host.streams[1])
                assert(net_pump(&host, s) && net_pump(&peer, NULL));
            assert(!host.outstanding[1]);
            assert(session_seal(s));
            assert(frontier_world(s, 1) == &s->world);
            assert(!frontier_view(s, 0)->players[1].spawned);
            net_broadcast(&host, s);
        }
        follow(&host, s, &peer);
        assert(peer.slot == 1 && !peer.view->state.accepted);
        assert(!peer.view->state.players[1].spawned);
        await_image(&host, s, &peer, texture_binding(host.textures, TEXTURE_SPRAY));
        Input toggle = {.radius = 1, .op = TOGGLE_FLIGHT, .action = 1};
        assert(net_input(&peer, toggle, NULL));
        while (!host.samples[1])
            assert(net_pump(&host, s));
        assert(session_seal(s));
        net_broadcast(&host, s);
        follow(&host, s, &peer);
        assert(peer.view->state.accepted == 1);
        assert(peer.view->state.players[1].flying);
        World *remote = frontier_world(s, 1);
        assert(remote != &s->world);
        if (!i) {
            // Send a signed stamp over ENet once the western sky is installed.
            for (int t = 0; t < LOAD_TICKS; ++t)
                assert(session_seal(s));
            assert(net_input(&peer, (Input){-32, 390, BUILD_ROCK, 3, 2, 0}, NULL));
            while (host.samples[1] < 2)
                assert(net_pump(&host, s));
            assert(session_seal(s));
            net_broadcast(&host, s);
            follow(&host, s, &peer);
            assert(peer.view->state.accepted == 2);
        }
        // The next connection reuses the slot and gets the edited tile.
        int x = -32 - remote->origin.x, y = 390 - remote->origin.y;
        assert(!remote->activity.wait[sim_tile(x, y)] && sim_at(remote, x, y) == ROCK);
        const StreamView *view = peer.view;
        assert(stream_contains(view->state.live, x / TILE, y / TILE));
        assert(view->tiles[stream_index(x / TILE, y / TILE)].cells[sim_index(x, y)] == ROCK);
        if (!i) {
            ENetPeer *remote_peer = &host.host->peers[0];
            while (enet_peer_has_outgoing_commands(remote_peer) ||
                   enet_peer_has_outgoing_commands(peer.server))
                assert(net_pump(&host, s) && net_pump(&peer, NULL));
            // Drop the socket without sending a disconnect, then let ENet
            // advance through its ping and retry schedule on an idle host.
            enet_host_destroy(peer.host);
            peer.host = NULL;
            close_peer(&peer);
            assert(remote_peer->pingInterval == 1000);
            enet_uint32 now = enet_time_get();
            for (unsigned ms = 100; ms <= 40000 && host.streams[1]; ms += 100) {
                enet_time_set(now + ms);
                assert(net_pump(&host, s));
                if (ms <= 10000)
                    assert(host.streams[1]);
            }
            assert(!host.streams[1] && !host.host->connectedPeers);

            // A replacement cannot start on the old avatar's final tick.
            assert(open_peer(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE));
            peer.join_limit = s->verified;
            while (net_pump(&peer, NULL))
                assert(net_pump(&host, s));
            assert(!peer.slot && !host.streams[1]);
            close_peer(&peer);
        } else {
            close_peer(&peer);
            while (host.streams[1])
                assert(net_pump(&host, s));
        }
        assert(!host.samples[1] && !s->controls[1].accepted && !s->controls[1].latest.radius);
        if (i) {
            assert(session_seal(s));
            assert(frontier_world(s, 1) == &s->world);
            assert(!frontier_view(s, 0)->players[1].spawned);
        }
    }
    close_peer(&host);
    session_close(s);
}

static void check_script(Net *net, const char *code) {
    int status = luaL_dostring(net->game->lua, code);
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(net->game->lua, -1));
    assert(!status);
}

// Two clients issue requests without player input. A timer delays replies
// by one view interval. Skipped views must preserve all events.
static void messaging(Session *s) {
    Net host, peer, late;
    const char *dir = "tests/messaging";
    FILE *file = tmpfile();
    assert(file);
    assert(open_game(&host, NULL, 0, INTERACTIVE, dir));
    assert(game_start_world(host.game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, host.textures));
    s->workers = workers_open(2);
    assert(s->workers);
    game_play_attach(host.game, s);
    assert(frontier_open(s) && session_header(s, file, true));
    uint16_t port = host.host->address.port;
    assert(open_game(&peer, "127.0.0.1", port, INTERACTIVE, dir));
    peer.view->history = calloc(1, sizeof *peer.view->history);
    assert(peer.view->history);
    follow(&host, s, &peer);
    assert(s->script_state->incoming[1].count == 2);
    for (int tick = 1; tick <= 4; ++tick) {
        assert(session_record(s, file));
        net_broadcast(&host, s);
        if (tick == 2) {
            follow(&host, s, &peer);
            assert(peer.view->history->latest_only);
            check_script(&peer, "assert(initial==nil and latest=='round\\0one') "
                                "assert(history=='/0,private1,t1,t2,/2,',history)");
            assert(open_game(&late, "127.0.0.1", port, INTERACTIVE, dir));
            follow(&host, s, &late);
            check_script(&late, "assert(initial=='round\\0one' and history=='/2,')");
        }
    }
    follow(&host, s, &peer);
    follow(&host, s, &late);
    check_script(&peer, "assert(history=='/0,private1,t1,t2,/2,replyx\\0'..'1,t3,t4,/4,',history)");
    check_script(&late, "assert(history=='/2,private2,t3,t4,/4,',history)");

    // Queue a final event on an odd tick. The next connection cannot inherit it.
    assert(session_record(s, file));
    net_broadcast(&host, s);
    assert(host.streams[2]->messages.count == 2);
    close_peer(&late);
    while (host.streams[2])
        assert(net_pump(&host, s));
    assert(open_game(&late, "127.0.0.1", port, INTERACTIVE, dir));
    while (!host.streams[2])
        assert(net_pump(&host, s) && net_pump(&late, NULL));
    assert(!host.outstanding[2]);
    assert(session_record(s, file));
    net_broadcast(&host, s);
    follow(&host, s, &late);
    follow(&host, s, &peer);
    check_script(&late, "assert(initial==nil and history=='/6,',history)");
    check_script(&peer, "assert(latest==nil and history:sub(-9)=='t5,t6,/6,')");
    assert(s->script_state->incoming[2].count == 2);
    close_peer(&late);
    while (host.streams[2])
        assert(net_pump(&host, s));
    assert(!s->script_state->incoming[2].count);
    assert(session_record(s, file) && session_finish(file));
    net_broadcast(&host, s);
    assert(net_finish(&host, s));
    while (!peer.ending)
        assert(net_pump(&peer, NULL) && net_pump(&host, s));
    check_script(&peer, "assert(history:sub(-6)=='t7,/7,')");
    close_peer(&peer);
    session_close(s);
    close_peer(&host);

    // Playback without a transport sees the same accepted requests, timer
    // replies and lobby transitions. The discarded requests stay discarded.
    rewind(file);
    Game replay = {0};
    assert(game_load(dir, GAME_HOST, &replay) && game_start_world(&replay, ROOM_SEED));
    s->world.textures = replay.textures;
    s->headless = true;
    assert(session_header(s, file, false));
    game_play_attach(&replay, s);
    bool done;
    do {
        assert(session_load(s, file, &done));
    } while (!done);
    assert(s->verified == 7 && s->script_state->members == 3 && s->script_state->size == 6);
    session_close(s);
    game_close(&replay);
    fclose(file);
}

static bool reject_press(void *context, Input input) {
    (void)context;
    (void)input;
    return false;
}

// Exercise both compression directions at the per-destination byte limit.
// Two ticks share a view. Deleting a large topic preserves its neighbor.
static void large_messages(Session *s) {
    Net host, peer;
    const char *dir = "tests/messaging";
    assert(open_game(&host, NULL, 0, INTERACTIVE, dir));
    check_script(&host,
                 "game.on_start=nil; net.on_client_message=nil; "
                 "function game.on_tick(t) "
                 "if t=='1' then net.topic.round = {name=('r'):rep(1100000)}; "
                 "net.topic.other = 42 end "
                 "if t=='3' then net.topic.round = nil end "
                 "if t=='5' then "
                 "net.topic.other = nil; "
                 "net.topic.round = ('z'):rep(33*1024*1024-15) end "
                 "if t=='7' then net.topic.round = false; net.broadcast('null',nil) end "
                 "if tonumber(t)<=2 then for i=1,2 do net.broadcast('b',t:rep(4089)) end end end");
    assert(game_start_world(host.game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, host.textures));
    game_play_attach(host.game, s);
    assert(open_game(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE, dir));
    follow(&host, s, &peer);
    check_script(
        &peer,
        "function window.on_event() for i=1,2 do net.send_host('x',('y'):rep(4089)) end end");
    GameLocal local = {.game = peer.game, .slot = peer.slot, .press = reject_press};
    bool quit = false;
    uint64_t sent = host.bytes, replies = peer.bytes;
    for (int tick = 1; tick <= 4; ++tick) {
        assert(session_seal(s));
        net_broadcast(&host, s);
        if (tick == 1) {
            assert(game_local_event(&local, &(GameEvent){.kind = "key_down"}, &quit));
        } else if (tick == 2) {
            follow(&host, s, &peer);
            assert(host.bytes - sent < MESSAGE_BYTES && peer.bytes - replies < MESSAGE_BYTES);
            check_script(
                &peer,
                "assert(latest.name==('r'):rep(1100000) and other==42); local function events(t) "
                "return ('b'..t:rep(4089)..','):rep(2) end "
                "assert(history=='/0,'..events('1')..events('2')..'/2,')");
            MessageQueue *in = &s->script_state->incoming[peer.slot];
            assert(in->count == 2 && in->size == MESSAGE_BYTES);
            MessageSpan input = {in->data, in->size};
            for (int i = 0; i < 2; ++i) {
                MessageEvent e;
                assert(messages_next(&input, &e) && e.topic.data[0] == 'x' &&
                       e.payload.size == 4092);
                assert(e.payload.data[0] == 0xbe);
                for (size_t j = 3; j < e.payload.size; ++j)
                    assert(e.payload.data[j] == 'y');
            }
        }
    }
    follow(&host, s, &peer);
    check_script(&peer, "assert(latest==nil and other==42 and history:sub(-3)=='/4,')");

    // The five-byte topic, record header and binary header use 15 bytes.
    // The deletion makes a full snapshot cheaper. Both ends must grow their buffers.
    for (int tick = 5; tick <= 8; ++tick) {
        assert(session_seal(s));
        net_broadcast(&host, s);
        if (tick == 6) {
            follow(&host, s, &peer);
            assert(game_play_replica(peer.game)->size == 33 * 1024 * 1024);
            check_script(&peer, "assert(other==nil and latest==('z'):rep(33*1024*1024-15))");
            size_t size;
            uint8_t *checkpoint = session_checkpoint(s, &size);
            assert(checkpoint && size > 33 * 1024 * 1024);
            free(checkpoint);
        }
    }
    follow(&host, s, &peer);
    check_script(&peer, "assert(latest==false and other==nil and received_null)");
    size_t size;
    uint8_t *snapshot = session_checkpoint(s, &size);
    assert(snapshot && size);
    free(snapshot);
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

// A skipped view can hide a change and its reversal. The host can then share
// the new records with the baseline without replacing the client's records.
static void reverted_topics(Session *s) {
    Net host, peer;
    const char *dir = "tests/messaging";
    assert(open_game(&host, NULL, 0, INTERACTIVE, dir));
    check_script(&host, "game.on_start=nil; net.on_client_message=nil; "
                        "function game.on_tick(t) "
                        "if t=='1' then for i=1,256 do net.topic['item'..i]=i end end "
                        "if t=='1' or t=='4' then net.topic.other=('x'):rep(65536) end "
                        "if t=='3' then net.topic.other=false end "
                        "if t=='5' then net.topic.item150=nil; net.topic.item99=0 end end");
    assert(game_start_world(host.game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, host.textures));
    game_play_attach(host.game, s);
    assert(open_game(&peer, "127.0.0.1", host.host->address.port, INTERACTIVE, dir));
    follow(&host, s, &peer);
    MessageSpan topic = {(const uint8_t *)"other", 5};
    ReplicaEntry *held = NULL;
    for (int tick = 1; tick <= 6; ++tick) {
        assert(session_seal(s));
        net_broadcast(&host, s);
        if (tick % 2)
            continue;
        follow(&host, s, &peer);
        const Replica *current = &s->script_state->replica;
        const Replica *client = game_play_replica(peer.game);
        assert(client->count == (tick == 6 ? 256u : 257u));
        assert(replica_digest(current) == replica_digest(client));
        if (tick == 2)
            replica_hold(&held, replica_lookup(client, topic));
        assert(held && replica_lookup(client, topic) == held);
        const Replica *sent = &host.streams[peer.slot]->replica;
        assert(replica_lookup(sent, topic) == replica_lookup(current, topic));
    }
    replica_hold(&held, NULL);
    close_peer(&peer);
    session_close(s);
    close_peer(&host);
}

// A viewer with no acknowledgments exhausts only its own backlog. A malformed
// batch on a valid acknowledgment must also retire just the sending connection.
static void message_pressure(Session *s, bool final) {
    Net host, stalled, peer;
    const char *dir = "tests/messaging";
    assert(open_game(&host, NULL, 0, INTERACTIVE, dir));
    check_script(&host, "net.on_client_message=nil; function game.on_tick(t) "
                        "if world.player[1] then net.send_client(1,'a',('x'):rep(7993)) end "
                        "net.send_client(2,'ok',t) end");
    assert(game_start_world(host.game, ROOM_SEED));
    assert(session_init_assets(s, ROOM_SEED, false, ON_DEMAND, true, host.textures));
    game_play_attach(host.game, s);
    uint16_t port = host.host->address.port;
    assert(open_game(&stalled, "127.0.0.1", port, INTERACTIVE, dir));
    follow(&host, s, &stalled);
    assert(open_game(&peer, "127.0.0.1", port, INTERACTIVE, dir));
    follow(&host, s, &peer);
    for (int tick = 1; tick <= 14; ++tick) {
        assert(session_seal(s));
        net_broadcast(&host, s);
        if (!(tick % 2))
            follow(&host, s, &peer);
    }
    assert(host.streams[1] && host.streams[1]->messages.size == 8 * 8000);
    check_script(&peer, "assert(history:find('ok13,ok14,/14,',1,true))");
    assert(session_seal(s));
    if (final) {
        // The final tick can be queued directly, without a preceding broadcast.
        assert(net_finish(&host, s) && !host.streams[1]);
        while (!peer.ending)
            assert(net_pump(&peer, NULL) && net_pump(&host, s));
        check_script(&peer, "assert(history:sub(-9)=='ok15,/15,', history)");
        goto done;
    }
    net_broadcast(&host, s);
    assert(session_seal(s));
    net_broadcast(&host, s);
    assert(!host.streams[1] && host.outstanding[2] == 1);
    enum { CONTROL = 0, WINDOW_ACK = 4 };
    uint8_t ack[] = {WINDOW_ACK, 0, 0, 1, 1, 0, 't', 0xff};
    frame_put(ack + 1, VIEW_W, 2);
    ENetPacket *packet = enet_packet_create(ack, sizeof ack, ENET_PACKET_FLAG_RELIABLE);
    assert(packet && !enet_peer_send(peer.server, CONTROL, packet));
    enet_host_flush(peer.host);
    while (host.streams[2])
        assert(net_pump(&host, s));
    assert(!s->script_state->incoming[2].size);
done:
    close_peer(&peer);
    close_peer(&stalled);
    session_close(s);
    close_peer(&host);
}

// Exercise the actual transport framing, including the overlap boundary
// between skip/run pairs read forwards and literal bytes read backwards.
static void view_packets(void) {
    enum { DIRECT, SPARSE, SPARSE_ZSTD, LIMIT = 512 * 1024 };
    size_t capacity = 1 + ZSTD_compressBound(STREAM_BYTES);
    uint8_t *raw = calloc(1, STREAM_BYTES), *packet = malloc(capacity),
            *copy = malloc(STREAM_BYTES);
    assert(raw && packet && copy);
    raw[0] = 7;
    raw[256] = 3;
    raw[257] = 9;
    raw[1024] = 1;
    // The first gap is exactly 255 bytes. The second needs three extensions.
    const uint8_t expected[] = {SPARSE, 1, 4, 0, 0, 1, 255, 0, 2, 255, 255, 255, 1, 1, 1, 9, 3, 7};
    size_t n = encode_packet(raw, 1025, packet, capacity);
    assert(n == sizeof expected && !memcmp(packet, expected, n));
    assert(encode_packet(raw, 1025, packet, n) == n);
    assert(encode_space(packet, n) == 1025);
    assert(!encode_read(copy, 1024, packet, n));
    assert(encode_read(copy, 1025, packet, n) == 1025 && !memcmp(raw, copy, 1025));
    assert(!encode_packet(raw, 1025, packet, n - 1));

    const uint8_t invalid[][8] = {
        {SPARSE, 64, 0, 0, 64, 1, 5, 1}, // Skip past the last byte.
        {SPARSE, 64, 0, 0, 63, 2, 5, 1}, // Run over the end.
        {SPARSE, 64, 0, 0, 0, 3, 5, 1},  // Missing literal.
        {SPARSE, 64, 0, 0, 0, 0, 5, 1},  // Empty run.
        {SPARSE, 64, 0, 0, 0, 2, 5, 0},  // Zero literal.
        {SPARSE, 0, 0, 9, 0, 2, 5, 1},   // Excessive expansion.
        {SPARSE, 0, 8, 0, 255, 255, 255, 255}, {255},
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i)
        assert(!encode_read(copy, STREAM_BYTES, invalid[i], sizeof invalid[i]));

    // The sparse header and one skip/run pair cost five bytes. A 59-byte
    // run fits the raw cutoff exactly. One more byte warrants compression.
    for (int run = 59; run <= 60; ++run) {
        memset(raw, 0, 128);
        memset(raw, 42, run);
        n = encode_packet(raw, 128, packet, capacity);
        assert(n && packet[0] == (run == 59 ? SPARSE : SPARSE_ZSTD));
        assert(encode_read(copy, STREAM_BYTES, packet, n) == 128 && !memcmp(raw, copy, 128));
    }

    // A run longer than 255 crosses several scan blocks. The next
    // larger view bypasses the sparse trial even with identical contents.
    for (int i = 0; i < 3; ++i) {
        size_t size = LIMIT + (i == 1);
        memset(raw, i == 2 ? 1 : 0, size);
        if (i != 2)
            memset(raw + 63, 42, 513);
        n = encode_packet(raw, size, packet, capacity);
        assert(n && packet[0] == (i ? DIRECT : SPARSE_ZSTD));
        size_t space = encode_space(packet, n);
        assert(space >= size && space <= STREAM_BYTES);
        assert(!encode_read(copy, space - 1, packet, n));
        assert(encode_read(copy, space, packet, n) == size && !memcmp(raw, copy, size));
        assert(!encode_space(packet, n - 1));
        size_t extra = ZSTD_compress(packet + n, capacity - n, "", 0, 1);
        assert(!ZSTD_isError(extra) && !encode_space(packet, n + extra));
    }
    free(copy);
    free(packet);
    free(raw);
}

int main(void) {
    view_packets();
    checksums();
    Session *s = malloc(sizeof *s);
    assert(s);
    messaging(s);
    large_messages(s);
    reverted_topics(s);
    message_pressure(s, false);
    message_pressure(s, true);
    remote_previews(s);
    bound_placement(s);
    textures(s);
    texture_window(s);
    changing_view(s);
    wall_images(s);
    extra_frame(s);
    texture_pulls(s);
    invalid_assets(s);
    scene_textures(s);
    resize_views(s);
    delayed_grab(s);
    dragging(s);
    stalled_viewer(s);
    reconnect(s);
    free(s);
    return 0;
}
