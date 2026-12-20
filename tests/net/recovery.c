#include "net_enet.h"
#include "frontier.h"
#include "map_worker.h"
#include "../stream_check.h"

#include <zstd.h>

enum { VIEW_ACK_BYTES = 3 }; // Tag and requested width in cells.

// Sending uses scattered command buffers. Receiving checks the contiguous
// datagram. Both must match ENet, including its byte order.
static void checksums(void) {
    Net host;
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, 0));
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
    net_close(&host);
}

// Exercise the real compressed, ordered channel without client sessions.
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
    while (!texture_get(peer->textures, id) || host->delivery[peer->slot].count)
        assert(net_pump(host, s) && net_pump(peer, NULL));
    const Texture *a = texture_get(host->textures, id), *b = texture_get(peer->textures, id);
    assert(a && a != b && a->width == b->width && a->height == b->height);
    assert(texture_find(peer->textures, a->name) == id);
    assert(!memcmp(a->pixels, b->pixels, (size_t)a->width * a->height));
}

// Use familiar IDs with deliberately different server pixels and dimensions.
// A local source lookup would show a complete tree or a round bomb.
static void remote_previews(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    texture_destroy(host.textures);
    host.textures = texture_create();
    assert(host.textures);
    assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                    INTERACTIVE, 0));
    follow(&host, s, &peer);
    assert(!texture_at(peer.textures, 0));
    assert(texture_marked(&host.streams[peer.slot]->live.textures, TEXTURE_HOUSE));
    assert(!texture_resolve(peer.textures, texture_ref(TEXTURE_HOUSE, 19)));
    assert(!texture_resolve(peer.textures, texture_ref(TEXTURE_GRAIN, 0)));
    assert(!stream_texture(peer.textures, &peer.wanted[0], TEXTURE_SPRAY));
    const Tool tools[] = {SPAWN_FIR, SPAWN_BOMB};
    for (int i = 0; i < 2; ++i) {
        PropShape shape = rigid_shape((Input){.tool = tools[i], .radius = MAX_RADIUS});
        TextureId id = rigid_mask_id(shape);
        assert(id == (i ? TEXTURE_BOMB : TEXTURE_FIR));
        assert(!texture_marked(&host.streams[peer.slot]->live.textures, id));
        const Texture *mask = stream_texture(peer.textures, &peer.wanted[0], id);
        assert(!mask && !rigid_footprint(shape, mask, shape.bounds.width / 2, 0));
        uint64_t sent = peer.bytes;
        while (!texture_marked(&host.delivery[peer.slot].requested, id))
            assert(net_pump(&peer, NULL) && net_pump(&host, s));
        // Only the mask needs a pull. The house and stencil are covered at join.
        assert(peer.bytes == sent + 3);
        assert(!texture_marked(&host.delivery[peer.slot].requested, TEXTURE_HOUSE));
        assert(texture_marked(&host.delivery[peer.slot].requested, TEXTURE_SPRAY));
        const uint8_t pixels[] = {'P', 0, 0, 0};
        assert(
            texture_register(host.textures, id, i ? "bomb" : "fir", 2, 2, pixels, sizeof pixels));
        await_image(&host, s, &peer, id);
        mask = stream_texture(peer.textures, &peer.wanted[0], id);
        assert(mask && mask->pixels[0] == 'P');
        for (int y = 0; y < shape.bounds.height; ++y)
            for (int x = 0; x < shape.bounds.width; ++x)
                assert(rigid_footprint(shape, mask, x, y) ==
                       (x < shape.bounds.width / 2 && y < shape.bounds.height / 2));
    }
    assert(texture_register(host.textures, TEXTURE_HOUSE, "house", 1, 1, (uint8_t[]){'P'}, 1));
    await_image(&host, s, &peer, TEXTURE_HOUSE);
    uint8_t grain[] = {'P', 'J'};
    assert(texture_register(host.textures, TEXTURE_GRAIN, "grain", 2, 1, grain, sizeof grain));
    assert(net_push_texture(&host, peer.slot, TEXTURE_GRAIN));
    await_image(&host, s, &peer, TEXTURE_GRAIN);
    assert(texture_resolve(peer.textures, texture_ref(TEXTURE_GRAIN, 0)) == 'P');
    assert(!texture_resolve(peer.textures, texture_ref(TEXTURE_GRAIN, 2)));
    assert(!texture_get(peer.textures, TEXTURE_SPRAY));
    net_close(&peer);
    net_close(&host);
    session_close(s);
}

static void textures(Session *s) {
    Net host, peer, other;
    assert(session_init(s, UINT64_MAX));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    uint16_t port = host.host->address.port;
    assert(net_open(&peer, "Pixelfall", "127.0.0.1", port, false, false, INTERACTIVE, 0));
    assert(!texture_at(peer.textures, 0));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, TEXTURE_HOUSE);
    await_image(&host, s, &peer, TEXTURE_SPRAY);
    assert(!stream_texture(peer.textures, &peer.wanted[0], TEXTURE_SKY));
    await_image(&host, s, &peer, TEXTURE_SKY);
    assert(!texture_get(peer.textures, TEXTURE_SKY + 1));
    assert(!texture_get(peer.textures, TEXTURE_ARROW));
    assert(!net_push_texture(&peer, 0, TEXTURE_ARROW) &&
           !net_request_texture(&host, TEXTURE_ARROW));
    assert(!net_request_texture(&peer, 0) && !net_push_texture(&host, 1, 0));

    // Preload an image without any reference in the current view.
    assert(net_open(&other, "Pixelfall", "127.0.0.1", port, false, false, INTERACTIVE, 0));
    follow(&host, s, &other);
    assert(net_push_texture(&host, 0, TEXTURE_ARROW));
    await_image(&host, s, &peer, TEXTURE_ARROW);
    await_image(&host, s, &other, TEXTURE_ARROW);
    assert(!texture_marked(&host.streams[peer.slot]->live.textures, TEXTURE_ARROW));
    assert(net_request_texture(&peer, TEXTURE_BOMB));
    await_image(&host, s, &peer, TEXTURE_BOMB);
    assert(!texture_get(other.textures, TEXTURE_BOMB));
    uint64_t sent = host.bytes, received = peer.bytes;
    assert(net_push_texture(&host, peer.slot, TEXTURE_BOMB));
    assert(net_request_texture(&peer, TEXTURE_BOMB));
    assert(net_pump(&host, s) && net_pump(&peer, NULL));
    assert(host.bytes == sent && peer.bytes == received);

    // Both viewers get the same leading ID and batch length. Only the
    // complete ID list determines whether a compressed frame can be reused.
    assert(net_push_texture(&host, 0, TEXTURE_BARREL));
    assert(net_push_texture(&host, peer.slot, TEXTURE_FIR));
    assert(net_push_texture(&host, other.slot, TEXTURE_BOMB));
    assert(net_pump(&host, s));
    assert(host.delivery[peer.slot].count == 1 && host.delivery[other.slot].count == 1);
    await_image(&host, s, &peer, TEXTURE_BARREL);
    await_image(&host, s, &other, TEXTURE_BARREL);
    assert(texture_get(peer.textures, TEXTURE_FIR) && !texture_get(other.textures, TEXTURE_FIR));
    assert(texture_get(other.textures, TEXTURE_BOMB));
    net_close(&other);
    while (host.streams[2])
        assert(net_pump(&host, s));

    // Publish a prop before the host has generated its image. Normal view
    // acknowledgments and paint continue without a round trip for the image.
    enum { ID = 12345, X = 400, Y = SURFACE_Y + 220, WIDTH = 10, HEIGHT = 12 };
    World *w = &s->world;
    assert(rigid_spawn(w, (Input){X, Y, SPAWN_BARREL, 8, 1, 0}));
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece) && piece.texture == TEXTURE_BARREL);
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
    uint8_t pixels[WIDTH * HEIGHT];
    memset(pixels, 'g', sizeof pixels);
    pixels[HEIGHT / 2 * WIDTH + WIDTH / 2] = 'J';
    assert(
        texture_register(host.textures, ID, "pine-barrel", WIDTH, HEIGHT, pixels, sizeof pixels));
    uint64_t tick = peer.view->state.frame.tick;
    await_image(&host, s, &peer, ID);
    assert(peer.view->state.frame.tick == tick);
    assert(texture_resolve(peer.textures, stream_texel(tile, k)) == 'J');
    assert(texture_resolve(peer.textures, stream_texel(tile, k + 1)) == BRUSH_INK);
    check_view(peer.view, session_view(s, UINT64_MAX), peer.slot);

    // Retire the scene art before the next view reaches this viewer. The
    // confirmed tile is still the XOR baseline, including the paint override.
    assert(rigid_set_texture(w, piece.id, TEXTURE_BARREL));
    assert(texture_retire(host.textures, ID));
    before = peer.bytes;
    while (texture_get(peer.textures, ID) || host.delivery[peer.slot].count)
        assert(net_pump(&host, s) && net_pump(&peer, NULL));
    assert(peer.bytes == before + 3); // Only the retirement ACK.
    assert(peer.view->state.frame.tick == tick);
    assert(texture_id(stream_texel(tile, k)) == ID);
    assert(!texture_resolve(peer.textures, stream_texel(tile, k)));
    assert(texture_resolve(peer.textures, stream_texel(tile, k + 1)) == BRUSH_INK);
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    follow(&host, s, &peer);
    assert(texture_id(stream_texel(tile, k)) == TEXTURE_BARREL);
    net_close(&peer);
    net_close(&host);
    session_close(s);
}

static void texture_window(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                    INTERACTIVE, 0));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, TEXTURE_SPRAY);
    TextureWindow *window = &host.delivery[peer.slot];

    // The late registration must jump ahead of speculative sky preloads.
    enum { REQUESTED = 40000, LARGE = REQUESTED + 1 };
    assert(net_request_texture(&peer, REQUESTED));
    while (!texture_marked(&window->requested, REQUESTED))
        assert(net_pump(&peer, NULL) && net_pump(&host, s));
    for (int i = 0; i < TEXTURE_WINDOW + 2; ++i)
        assert(net_push_texture(&host, peer.slot, TEXTURE_SKY + i));
    assert(texture_register(host.textures, REQUESTED, "late", 1, 1, (uint8_t[]){'J'}, 1));
    assert(net_pump(&host, s));
    assert(window->count == TEXTURE_WINDOW && window->pending[0].id == REQUESTED);
    size_t bytes = 0;
    for (unsigned i = 0; i < window->count; ++i)
        bytes += window->pending[i].bytes;
    assert(bytes == window->bytes && bytes <= TEXTURE_WINDOW_BYTES);
    uint64_t sent = host.bytes;
    assert(net_pump(&host, s) && host.bytes == sent);
    await_image(&host, s, &peer, TEXTURE_SKY + TEXTURE_WINDOW + 1);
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
    assert(net_push_texture(&host, peer.slot, TEXTURE_BARREL));
    assert(net_pump(&host, s));
    assert(window->count == 2 && window->pending[0].id == LARGE);
    assert(window->pending[1].id == UINT16_MAX);
    assert(window->pending[0].bytes > TEXTURE_WINDOW_BYTES / 2);
    assert(window->bytes <= TEXTURE_WINDOW_BYTES);
    sent = host.bytes;
    assert(net_pump(&host, s) && host.bytes == sent);

    // A queued view promotes this preload while the second large request
    // waits for space. The client has yet to acknowledge either packet.
    assert(rigid_spawn(&s->world, (Input){400, SURFACE_Y + 220, SPAWN_BARREL, 8, 1, 0}));
    assert(session_seal(s) && session_seal(s));
    net_broadcast(&host, s);
    assert(texture_marked(&host.streams[peer.slot]->live.textures, TEXTURE_BARREL));
    assert(net_pump(&host, s));
    assert(window->count == 3 && window->pending[2].id == TEXTURE_BARREL);
    assert(window->bytes <= TEXTURE_WINDOW_BYTES);
    await_image(&host, s, &peer, LARGE + 1);
    assert(texture_get(peer.textures, LARGE) && texture_get(peer.textures, UINT16_MAX));
    assert(texture_get(peer.textures, TEXTURE_BARREL) && !window->bytes);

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
    assert(net_pump(&host, s));
    assert(window->count == 3 && window->pending[0].id == FIRST);
    assert(window->pending[1].id == FIRST + 2 && window->pending[2].id == FIRST + 3);
    await_image(&host, s, &peer, FIRST + 3);
    for (int i = 0; i < 4; ++i)
        assert(texture_resolve(peer.textures, texture_ref(FIRST + i, widths[i] - 1)) == 'J');
    net_close(&peer);
    net_close(&host);
    session_close(s);
}

// Explicit pulls survive a change of scene. Cache demand alone expires
// as soon as the last reference leaves the viewer's queued baseline.
static void changing_view(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                    INTERACTIVE, 0));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, TEXTURE_SPRAY);
    TextureWindow *window = &host.delivery[peer.slot];
    enum { OLD = 200, EVICTED = 201, CURRENT = UINT16_MAX, X = 400, Y = SURFACE_Y + 220 };
    assert(rigid_spawn(&s->world, (Input){X, Y, SPAWN_BOX, 1, 1, 0}));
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
    assert(net_push_texture(&host, peer.slot, TEXTURE_ARROW));
    // Tool masks are requested outside the tile stream. They should not
    // wait behind a scene's worth of visible runtime images.
    assert(net_request_texture(&peer, TEXTURE_BOMB) && net_pump(&peer, NULL));
    assert(net_pump(&host, s));
    assert(window->count == 4 && window->pending[0].id == TEXTURE_BOMB);
    assert(window->pending[1].id == CURRENT && window->pending[2].id == OLD);
    assert(window->pending[3].id == TEXTURE_ARROW);
    await_image(&host, s, &peer, TEXTURE_ARROW);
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
    net_close(&peer);
    net_close(&host);
    session_close(s);
}

// Fill one viewer's entire window from new wall references alone. Replace
// the last reference while the viewer is stalled, before it can be sent.
static void wall_images(Session *s) {
    Net host, near, far;
    assert(session_init_room(s, ROOM_SEED, false, RESIDENT, true));
    World *w = &s->world;
    w->players[2] =
        (Player){.x = 2820 * SUBCELL, .y = 320 * SUBCELL, .spawned = true, .flying = true};
    session_start(s);
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    uint16_t port = host.host->address.port;
    assert(net_open(&near, "Pixelfall", "127.0.0.1", port, false, false, INTERACTIVE, 0));
    follow(&host, s, &near);
    await_image(&host, s, &near, TEXTURE_SPRAY);
    assert(net_open(&far, "Pixelfall", "127.0.0.1", port, false, false, INTERACTIVE, 0));
    follow(&host, s, &far);
    await_image(&host, s, &far, TEXTURE_SPRAY);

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
    net_close(&near);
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
    assert(net_open(&near, "Pixelfall", "127.0.0.1", port, false, false, INTERACTIVE, 0));
    while (!host.streams[slot])
        assert(net_pump(&near, NULL) && net_pump(&host, s));
    const StreamState *state = &host.streams[slot]->view.state;
    assert(state->cached.left == t % COLS && state->live.left == t % COLS + 1);
    assert(host.delivery[slot].count == TEXTURE_WINDOW);
    assert(texture_marked(&host.sent[slot], TEXTURE_SPRAY));
    assert(texture_marked(&host.sent[slot], UINT16_MAX));
    assert(!texture_marked(&host.sent[slot], UINT16_MAX - 2));
    await_image(&host, s, &near, UINT16_MAX - 2);
    assert(texture_get(near.textures, TEXTURE_SPRAY));
    assert(texture_get(near.textures, UINT16_MAX));
    net_close(&far);
    net_close(&near);
    net_close(&host);
    session_close(s);
}

// Each data message carries exactly one frame. A second, empty frame
// produces identical decompressed bytes but is not part of the image.
static void extra_frame(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                    INTERACTIVE, 0));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, TEXTURE_SPRAY);
    enum { ASSETS = 2, TEXTURE_DATA = 6 };
    uint8_t raw[128], packet[256] = {TEXTURE_DATA};
    size_t n = texture_encode(texture_get(host.textures, TEXTURE_ARROW), raw, sizeof raw);
    assert(n && !texture_get(peer.textures, TEXTURE_ARROW));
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
    net_close(&peer);
    net_close(&host);
    session_close(s);
}

static void texture_pulls(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                    INTERACTIVE, 0));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, TEXTURE_SPRAY);
    TextureWindow *window = &host.delivery[peer.slot];
    enum { FIRST = UINT16_MAX - TEXTURE_PULL };
    uint64_t before = peer.bytes;
    for (int id = UINT16_MAX; id >= FIRST; --id)
        assert(net_request_texture(&peer, id) && net_request_texture(&peer, id));
    assert(net_pump(&peer, NULL) && peer.bytes == before + 1 + 2 * TEXTURE_PULL);
    while (!texture_marked(&window->requested, UINT16_MAX - 1))
        assert(net_pump(&host, s));
    assert(!texture_marked(&window->requested, UINT16_MAX));
    assert(net_pump(&peer, NULL) && peer.bytes == before + 1 + 2 * TEXTURE_PULL + 3);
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
    await_image(&host, s, &peer, UINT16_MAX);
    for (int id = FIRST; id <= UINT16_MAX; ++id) {
        assert(texture_resolve(peer.textures, texture_ref(id, 0)) == 'J');
        assert(texture_marked(&host.sent[peer.slot], id) && texture_marked(&peer.sent[0], id));
        assert(!texture_marked(&host.wanted[peer.slot], id));
        assert(!texture_marked(&window->requested, id));
    }
    assert(peer.bytes == before + 6 && !window->bytes);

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
    net_close(&peer);
    net_close(&host);
    session_close(s);
}

// Reject incorrect list lengths, duplicate IDs and an ACK for the second
// image instead of the first. Each fresh connection reuses the same slot.
static void invalid_assets(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    enum { ASSETS = 2, TEXTURE_REQUEST = 5, TEXTURE_ACK = 7 };
    uint8_t request[1 + 2 * (TEXTURE_PULL + 1)] = {TEXTURE_REQUEST};
    for (int i = 0; i <= TEXTURE_PULL; ++i)
        frame_put(request + 1 + i * 2, i + 1, 2);
    const uint8_t duplicate[] = {TEXTURE_REQUEST, 30, 0, 30, 0};
    const uint8_t ack[] = {TEXTURE_ACK, TEXTURE_FIR, 0};
    const struct {
        const uint8_t *data;
        size_t size;
    } invalid[] = {{request, 1},
                   {request, 4},
                   {request, sizeof request},
                   {duplicate, sizeof duplicate},
                   {ack, sizeof ack}};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                        INTERACTIVE, 0));
        follow(&host, s, &peer);
        await_image(&host, s, &peer, TEXTURE_SPRAY);
        assert(net_push_texture(&host, peer.slot, TEXTURE_BARREL));
        assert(net_push_texture(&host, peer.slot, TEXTURE_FIR));
        assert(net_pump(&host, s) && host.delivery[peer.slot].count == 1);
        ENetPacket *p =
            enet_packet_create(invalid[i].data, invalid[i].size, ENET_PACKET_FLAG_RELIABLE);
        assert(p && !enet_peer_send(peer.server, ASSETS, p));
        enet_host_flush(peer.host);
        while (host.streams[peer.slot])
            assert(net_pump(&host, s));
        assert(!host.delivery[peer.slot].count && !host.delivery[peer.slot].bytes);
        net_close(&peer);
    }
    net_close(&host);
    session_close(s);
}

static void scene_textures(Session *s) {
    Net host, peer, stalled;
    assert(session_init(s, ROOM_SEED));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                    INTERACTIVE, 0));
    follow(&host, s, &peer);
    await_image(&host, s, &peer, TEXTURE_SPRAY);
    assert(net_open(&stalled, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                    INTERACTIVE, 0));
    follow(&host, s, &stalled);
    await_image(&host, s, &stalled, TEXTURE_SPRAY);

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
            assert(!window->pending[0].id && window->pending[0].bytes == 1 + 2 * ACTIVE);
            assert(!net_push_texture(&host, 0, start - 1));
        } else {
            // A full asset window must leave room for input and the
            // resulting view before the scene finishes downloading.
            assert(net_input(&peer, (Input){.tool = TOGGLE_FLIGHT, .radius = 1, .action = 1}));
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
    net_close(&stalled);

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
    assert(texture_get(peer.textures, TEXTURE_SPRAY));
    net_close(&peer);
    net_close(&host);
    session_close(s);
}

// Two nearby clients can join with different shapes and resize independently.
// A request made while a view is in flight only affects subsequent updates.
static void resize_views(Session *s) {
    Net host, tall, wide;
    assert(session_init_room(s, ROOM_SEED, false, RESIDENT, true));
    for (int i = 0; i < 3; ++i)
        s->world.players[i] = (Player){
            .spawned = true, .flying = true, .x = (1550 + 24 * i) * SUBCELL, .y = 576 * SUBCELL};
    session_start(s);
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    host.widths[0] = 512;
    uint16_t port = host.host->address.port;
    assert(net_open(&tall, "Pixelfall", "127.0.0.1", port, false, false, INTERACTIVE, 0));
    tall.widths[0] = VIEW_MIN_W;
    follow(&host, s, &tall);
    assert(net_open(&wide, "Pixelfall", "127.0.0.1", port, false, false, INTERACTIVE, 0));
    wide.widths[0] = VIEW_MAX_W;
    follow(&host, s, &wide);
    const StreamState *a = &tall.view->state, *b = &wide.view->state;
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
    net_close(&wide);
    net_close(&tall);
    net_close(&host);
    session_close(s);
}

static void stalled_viewer(Session *s) {
    Net host, observer, stalled = {0};
    assert(session_init(s, ROOM_SEED));
    assert(session_beam(s));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, BEAM_SCRIPT, s->world.seeds.art));
    uint16_t port = host.host->address.port;
    assert(port &&
           net_open(&observer, "Pixelfall", "127.0.0.1", port, false, false, BEAM_SCRIPT, 0));
    follow(&host, s, &observer);
    assert(observer.slot == 1 && !net_input(&observer, (Input){.radius = 1}));
    for (int i = 1; i <= 120; ++i) {
        assert(session_beam_demo(s) && session_seal(s));
        net_broadcast(&host, s);
        if (i % 2 == 0)
            follow(&host, s, &observer);
        if (i == 78) {
            // Join during the burn and stop servicing this connection.
            assert(
                net_open(&stalled, "Pixelfall", "127.0.0.1", port, false, false, BEAM_SCRIPT, 0));
            follow(&host, s, &stalled);
            assert(stalled.slot == 2);
        }
    }
    assert(stalled.view && stalled.view->state.frame.tick == 78);
    assert(host.outstanding[2] == 3 && host.streams[2]->view.state.frame.tick == 84);
    assert(!observer.view->state.accepted && s->controls[1].accepted == 2);
    // Force the final view through a full queue on an odd tick.
    assert(session_beam_demo(s) && session_seal(s) && net_finish(&host, s));
    while (!observer.ending || !stalled.ending) {
        assert(net_pump(&host, s));
        assert(net_pump(&observer, NULL) && net_pump(&stalled, NULL));
    }
    check_view(observer.view, session_view(s, UINT64_MAX), 1);
    check_view(stalled.view, session_view(s, UINT64_MAX), 2);
    net_close(&stalled);
    net_close(&observer);
    net_close(&host);
    session_close(s);
}

static void reconnect(Session *s) {
    Net host, peer;
    assert(session_init(s, ROOM_SEED));
    assert(frontier_open(s));
    // Keep the host far enough east to give the client a separate solver.
    s->world.players[0] =
        (Player){.spawned = true, .flying = true, .x = 3000 * SUBCELL, .y = 500 * SUBCELL};
    assert(session_input(s, 0, (Input){.radius = 1}) && session_seal(s));
    assert(net_open(&host, "Pixelfall", NULL, 0, false, false, INTERACTIVE, s->world.seeds.art));
    for (int i = 0; i < 2; ++i) {
        assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                        INTERACTIVE, 0));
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
        await_image(&host, s, &peer, TEXTURE_SPRAY);
        Input toggle = {.radius = 1, .tool = TOGGLE_FLIGHT, .action = 1};
        assert(net_input(&peer, toggle));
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
            assert(net_input(&peer, (Input){-32, 390, BUILD_ROCK, 3, 2, 0}));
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
            net_close(&peer);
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
            assert(net_open(&peer, "Pixelfall", "127.0.0.1", host.host->address.port, false, false,
                            INTERACTIVE, 0));
            peer.join_limit = s->verified;
            while (net_pump(&peer, NULL))
                assert(net_pump(&host, s));
            assert(!peer.slot && !host.streams[1]);
            net_close(&peer);
        } else {
            net_close(&peer);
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
    net_close(&host);
    session_close(s);
}

int main(void) {
    checksums();
    Session *s = malloc(sizeof *s);
    assert(s);
    remote_previews(s);
    textures(s);
    texture_window(s);
    changing_view(s);
    wall_images(s);
    extra_frame(s);
    texture_pulls(s);
    invalid_assets(s);
    scene_textures(s);
    resize_views(s);
    stalled_viewer(s);
    reconnect(s);
    free(s);
    return 0;
}
