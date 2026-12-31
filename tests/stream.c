#include "demo.h"
#include "stream_check.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void manifest(void) {
    TextureCatalog *catalog = texture_create();
    assert(catalog);
    texture_set_presentation(catalog, (Presentation){UINT8_MAX, 129, 6, 3, UINT8_MAX});
    assert(texture_register(catalog, UINT16_MAX, "mask", 2, 1, (uint8_t[]){'g', 0}, 2));
    assert(texture_bind(catalog, TEXTURE_SPRAY, UINT16_MAX));
    assert(texture_bind(catalog, TEXTURE_SKY + 4, 170));
    PropDef def = {.width = 16,
                   .height = 7,
                   .mask = texture_get(catalog, UINT16_MAX),
                   .bottom = true,
                   .background = true};
    assert(prop_bind(catalog, SPAWN_BOX(1), &def));
    def.width = UINT8_MAX;
    assert(prop_bind(catalog, PLACEMENT_LAST, &def));
    StreamManifest host, peer = {0};
    stream_manifest(&host, catalog);
    texture_destroy(catalog);
    uint8_t data[STREAM_MANIFEST_BYTES];
    size_t n = stream_manifest_write(&host, data);
    for (size_t i = 0; i < n; ++i) {
        assert(!stream_manifest_read(&peer, data, i));
        assert(!peer.bindings[TEXTURE_SPRAY] && !peer.placements[SPAWN_BOX(1)].width);
    }
    assert(stream_manifest_read(&peer, data, n) == n);
    assert(peer.presentation.spray_w == UINT8_MAX && peer.presentation.spray_h == 129 &&
           peer.presentation.flash_hold == UINT8_MAX && peer.presentation.parallax_x == 6 &&
           peer.presentation.parallax_y == 3);
    assert(peer.bindings[TEXTURE_SKY + 4] == 170 && !peer.bindings[TEXTURE_SKY + 3]);
    assert(peer.placements[PLACEMENT_LAST].width == UINT8_MAX);
    TextureId mask;
    Input input = {100, 42, PLACEMENT_LAST, 3, 1, 0};
    PropShape shape = stream_shape(&peer, input, &mask);
    assert(shape.masked && shape.background && mask == UINT16_MAX);
    assert(shape.bounds.x == -27 && shape.bounds.y == 36 && shape.bounds.width == UINT8_MAX &&
           shape.bounds.height == 7);
    input.controls = BACKGROUND_PROP;
    assert(!stream_shape(&peer, input, &mask).bounds.width && !mask);
    input.controls = 0;
    input.op = SPAWN_BOX(1);
    assert(stream_shape(&peer, input, &mask).masked && mask == UINT16_MAX);
    input.op = SPAWN_FIR(1);
    assert(!stream_shape(&peer, input, &mask).bounds.width && !mask);

    // Corrupt the second record after a complete valid prefix.
    uint8_t *last = data + n - STREAM_PLACEMENT_BYTES;
    const struct {
        int position;
        uint8_t value;
    } bad[] = {{0, SPAWN_BOX(1)}, {0, 255}, {0, CUT}, {1, 0}, {2, 9}, {2, 0},
               {2, 255},          {3, 6},   {3, 8}};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        uint8_t *p = &last[bad[i].position], saved = *p;
        *p = bad[i].value;
        assert(!stream_manifest_read(&peer, data, n));
        assert(peer.placements[PLACEMENT_LAST].width == UINT8_MAX);
        *p = saved;
    }
}

// Recount the decoded cache independently, including stale sleeping tiles.
static void check_demand(const StreamSender *sender, const StreamView *client) {
    StreamDemand *expected = calloc(2, sizeof *expected);
    assert(expected);
    TileRect r = client->state.cached;
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            int index = stream_index(x, y);
            StreamDemand *area = &expected[!stream_contains(client->state.live, x, y)];
            WorkSet rows = 0;
            for (int k = 0; k < TILE * TILE; ++k) {
                TextureId id = texture_id(stream_texel(&client->tiles[index], k));
                if (id) {
                    work_add(&rows, k / TILE);
                    texture_mark(&area->textures, id);
                    ++area->references[id];
                }
            }
            assert(rows == sender->image_rows[index]);
        }
    for (int i = 0; i < 2; ++i) {
        const StreamDemand *area = i ? &sender->prefetch : &sender->live;
        assert(!memcmp(&area->textures, &expected[i].textures, sizeof area->textures));
        assert(!memcmp(area->references, expected[i].references, sizeof area->references));
    }
    free(expected);
}

// Unaligned camera, all actors present and every plane nonempty, including
// the outer ring. Exercise a full baseline and the final byte check.
static void full_cache(StreamSender *base, StreamView *client, uint8_t *data) {
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    v->frame.tick = 4000;
    for (int i = 0; i < PLAYERS; ++i) {
        v->players[i] = (Player){.x = 1600 * SUBCELL, .y = 576 * SUBCELL, .spawned = true};
        v->frame.slots[i] = (Input){.radius = 1, .controls = HIDE_CURSOR};
    }
    memset(v->cells, SMOKE, sizeof v->cells);
    memset(&v->overlay, 1, offsetof(RigidOverlay, texel));
    art_reset(&v->overlay.texel);
    for (int t = 0; t < TILES; ++t)
        memset(art_edit(&v->overlay.texel, t), 1, sizeof(ArtTile));
    int slot = PLAYERS - 1;
    assert(!stream_write(base, v, slot, 0, 0, data, STREAM_BYTES - 1));
    size_t n = stream_write(base, v, slot, 0, 0, data, STREAM_BYTES);
    TileRect r = base->view.state.cached;
    int count = (r.right - r.left) * (r.bottom - r.top);
    assert(n == STREAM_HEADER + PLAYERS * (PLAYER_BYTES + INPUT_BYTES + 8) +
                    count * (1 + TILE * TILE + 4 * TILE * 8 + 8 + sizeof(ArtTile)));
    assert(!stream_read(client, slot, (StreamLimits){0}, data, n - 1));
    assert(!client->state.cached.right);
    assert(stream_read(client, slot, (StreamLimits){0}, data, n));
    assert(base->live.changed && texture_marked(&base->live.textures, 257));
    TileRect live = client->state.live;
    int active = (live.right - live.left) * (live.bottom - live.top);
    assert(base->live.references[257] == (unsigned)active * TILE * TILE);
    assert(base->prefetch.references[257] == (unsigned)(count - active) * TILE * TILE);
    assert(texture_marked(&base->prefetch.textures, 257));
    assert(r.right - r.left == 17 && r.bottom - r.top == 13);
    check_tiles(client, v);
    check_demand(base, client);
    for (int i = 0; i < STREAM_TILES; ++i)
        assert(!memcmp(&client->tiles[i], &base->view.tiles[i], sizeof(StreamTile)));

    // Resize around stationary players and return to the original crop. Check
    // every slot, including newly prefetched tiles and surviving art demand.
    base->widths[slot] = VIEW_MAX_W + 1;
    ++v->frame.tick;
    assert(!stream_write(base, v, slot, 0, 0, data, STREAM_BYTES));
    base->widths[0] = 512;
    const int widths[] = {VIEW_MIN_W, VIEW_MAX_W, VIEW_W};
    for (int i = 0; i < 3; ++i) {
        base->widths[slot] = widths[i];
        n = stream_write(base, v, slot, 0, 0, data, STREAM_BYTES);
        assert(n && stream_read(client, slot, (StreamLimits){0}, data, n));
        assert(client->state.widths[slot] == widths[i] && client->state.widths[0] == 512);
        TileRect cache = client->state.cached;
        if (i == 0)
            assert(cache.right - cache.left == 13 && cache.bottom - cache.top == STREAM_ROWS);
        if (i == 1)
            assert(cache.right - cache.left == STREAM_COLS && cache.bottom - cache.top < 13);
        check_view(client, v, slot);
        check_demand(base, client);
        ++v->frame.tick;
    }

    // Identical cache indices now refer to a completely different area.
    // Reject a misaligned or overflowing origin before retiring any old tile.
    v->frame.slots[0] = (Input){0}; // No cursor, but the body is still solid.
    v->origin = (Origin){INT32_MIN, INT32_MAX - ROOM_H + 1};
    memset(v->cells, 0, sizeof v->cells);
    memset(&v->overlay, 0, offsetof(RigidOverlay, texel));
    art_reset(&v->overlay.texel);
    n = stream_write(base, v, slot, 0, 0, data, STREAM_BYTES);
    assert(n);
    data[24] |= 1;
    assert(!stream_read(client, slot, (StreamLimits){0}, data, n));
    data[24] &= ~1u;
    frame_put(data + 28, v->origin.y + TILE, 4);
    assert(!stream_read(client, slot, (StreamLimits){0}, data, n));
    frame_put(data + 28, v->origin.y, 4);
    assert(!stream_read(client, slot, (StreamLimits){0}, data, n - 1));
    assert(client->state.frame.tick == v->frame.tick - 1 && !client->state.origin.x &&
           !client->state.origin.y);
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            const StreamTile *tile = &client->tiles[stream_index(x, y)];
            assert(tile->cells[0] == SMOKE && stream_texel(tile, 0) == 0x01010101);
        }
    assert(stream_read(client, slot, (StreamLimits){0}, data, n));
    assert(client->state.players[0].spawned && !client->state.frame.slots[0].radius);
    assert(base->live.changed && !texture_marked(&base->live.textures, 257));
    assert(base->prefetch.changed && !texture_marked(&base->prefetch.textures, 257));
    check_tiles(client, v);
    check_demand(base, client);
    for (int i = 0; i < STREAM_TILES; ++i)
        assert(!memcmp(&client->tiles[i], &base->view.tiles[i], sizeof(StreamTile)));
    free(v);
}

static void art_rows(StreamSender *base, StreamView *client, uint8_t *data) {
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    ArtGrid *grid = &v->overlay.texel;
    art_reset(grid);
    base->view.station = client->station = true;
    StreamLimits limits = {0};
    size_t empty = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(empty && stream_read(client, 0, limits, data, empty));

    // Changing the final pixel alone needs one row, even with all ID and offset bits set.
    enum { FLAGS = STREAM_HEADER + PLAYER_BYTES + INPUT_BYTES + 8, LAST = TILE * TILE - 1 };
    ++v->frame.tick;
    art_edit(grid, 0)[LAST] = texture_ref(UINT16_MAX, UINT16_MAX);
    size_t n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n == empty + 8 + TILE * sizeof(Texel));
    assert(data[FLAGS] == 2 && frame_get(data + FLAGS + 1, 8) == (UINT64_C(1) << 63));
    assert(!stream_read(client, 0, limits, data, n - 1));
    data[FLAGS + 8] = 0;
    assert(!stream_read(client, 0, limits, data, n));
    assert(!stream_texel(&client->tiles[0], LAST));
    data[FLAGS + 8] = 128;
    assert(stream_read(client, 0, limits, data, n));
    assert(base->live.changed && texture_marked(&base->live.textures, UINT16_MAX));
    check_tiles(client, v);

    // With only offset changes, the same image still has one cached pixel.
    ++v->frame.tick;
    art_edit(grid, 0)[LAST] = texture_ref(UINT16_MAX, 42);
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n));
    assert(!base->live.changed && base->live.references[UINT16_MAX] == 1);
    check_tiles(client, v);

    // Validate reconstructed ink, including the high byte of an inline
    // value. The same XOR row must still decode against the original image.
    ++v->frame.tick;
    art_edit(grid, 0)[LAST] = ARROW_FLAME;
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n == empty + 8 + TILE * sizeof(Texel));
    uint8_t *ink = data + FLAGS + 1 + 8 + TILE - 1;
    *ink ^= ARROW_FLAME ^ '.';
    assert(!stream_read(client, 0, limits, data, n));
    *ink ^= ARROW_FLAME ^ '.';
    ink[TILE] ^= 1;
    assert(!stream_read(client, 0, limits, data, n));
    ink[TILE] ^= 1;
    assert(stream_texel(&client->tiles[0], LAST) == texture_ref(UINT16_MAX, 42));
    assert(stream_read(client, 0, limits, data, n));
    check_tiles(client, v);

    // A flash uses the paint palette but draws above every material.
    ++v->frame.tick;
    art_edit(grid, 0)[LAST] = OVERLAY_INK | FLASH_GOLD;
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n));
    check_tiles(client, v);
    assert(texture_resolve(NULL, stream_texel(&client->tiles[0], LAST)) == FLASH_GOLD);

    // Bare wood in a transparent background sprite is distinct from burning wood.
    ++v->frame.tick;
    art_edit(grid, 0)[LAST] = BARE_INK;
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n));
    assert(stream_texel(&client->tiles[0], LAST) == BARE_INK);
    assert(!texture_resolve(NULL, BARE_INK));

    ++v->frame.tick;
    art_edit(grid, 0)[LAST] = (BARE_INK + ROCK);
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n));
    assert(stream_texel(&client->tiles[0], LAST) == (BARE_INK + ROCK));
    assert(!texture_resolve(NULL, (BARE_INK + ROCK)));

    ++v->frame.tick;
    art_edit(grid, 0)[LAST] = UINT32_MAX;
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n));
    ++v->frame.tick;
    art_fill(grid, 0, LOADING_INK);
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n == empty && data[FLAGS] == (2 | 128));
    data[FLAGS] |= 64;
    assert(!stream_read(client, 0, limits, data, n));
    assert(stream_texel(&client->tiles[0], LAST) == UINT32_MAX);
    data[FLAGS] &= ~64u;
    assert(stream_read(client, 0, limits, data, n));
    assert(!texture_marked(&base->live.textures, UINT16_MAX));
    assert(base->live.changed && !base->live.references[UINT16_MAX]);
    check_tiles(client, v);

    ++v->frame.tick;
    art_edit(grid, 0)[0] = BRUSH_INK;
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n == empty + 8 + TILE * sizeof(Texel) && stream_read(client, 0, limits, data, n));
    assert(stream_texel(&client->tiles[0], LAST) == LOADING_INK);
    check_tiles(client, v);
    ++v->frame.tick;
    art_fill(grid, 0, 0);
    n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n == empty && stream_read(client, 0, limits, data, n));
    check_tiles(client, v);
    free(v);
}

static void repeat_view(StreamSender *base, StreamView *client, uint8_t *data) {
    Snapshot *v = calloc(1, sizeof *v);
    StreamHistory *history = calloc(1, sizeof *history);
    assert(v && history);
    client->history = history;
    art_reset(&v->overlay.texel);
    v->players[0] = (Player){.spawned = true, .x = 100 * SUBCELL, .y = 100 * SUBCELL};
    Input right = {.radius = 1, .controls = WALK_RIGHT | HIDE_CURSOR};
    v->frame.slots[0] = right;
    v->cells[0][0] = ROCK;
    v->overlay.motion_count = 1;
    v->overlay.motions[0] = (PropMotion){.bounds = {0, 0, 1, 1}, .vx = SUBCELL, .rows = {1}};
    base->forecast = true;
    StreamLimits limits = {.sample = 4, .action = 1};
    // A repeat cannot establish a baseline, even with the join sentinel.
    memset(data, 0, STREAM_HEADER);
    frame_put(data, UINT64_MAX, 8);
    assert(!stream_read(client, 0, limits, data, STREAM_HEADER));
    size_t n = stream_write(base, v, 0, 0, 0, data, STREAM_BYTES);
    assert(n > STREAM_HEADER && stream_read(client, 0, limits, data, n));
    assert(client->state.motion_count == 1);
    v->frame.tick = 4;
    base->forecast = false;
    n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
    assert(n == STREAM_HEADER && !data[32]);
    assert(!stream_read(client, 0, (StreamLimits){0}, data, n));
    assert(!stream_read(client, 0, limits, data, n + 1));
    data[24] = TILE;
    assert(!stream_read(client, 0, limits, data, n));
    data[24] = 0;
    assert(!client->state.frame.tick && client->state.motion_count == 1);
    assert(stream_read(client, 0, limits, data, n));
    assert(client->state.frame.tick == 4 && client->state.sample == 4 &&
           client->state.accepted == 1 && !client->state.motion_count && !client->state.held);
    assert(history->previous.state.motion_count == 1 &&
           history->previous.tiles[0].cells[0] == ROCK);
    assert(!stream_read(client, 0, limits, data, n));
    check_view(client, v, 0);

    // Repeated views must advance display history even without dirty tiles.
    ++v->frame.tick;
    n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
    assert(n == STREAM_HEADER && stream_read(client, 0, limits, data, n));
    const StreamView *previous = stream_display(client, 3);
    assert(previous->state.frame.tick == 4 && !previous->state.motion_count);
    assert(!previous->state.held && client->state.held == 1);
    assert(previous->tiles[0].cells[0] == ROCK);

    // Fresh motion samples still need delivery when all pixels are identical.
    ++v->frame.tick;
    base->forecast = true;
    n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
    assert(n > STREAM_HEADER && stream_read(client, 0, limits, data, n));
    assert(client->state.motion_count == 1 && client->state.held == 2);

    // An actor-only change must still publish a fresh pose.
    base->forecast = false;
    ++v->frame.tick;
    ++v->players[0].x;
    n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
    assert(n > STREAM_HEADER && stream_read(client, 0, limits, data, n));
    check_view(client, v, 0);
    v->frame.tick += 4;
    n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n) && client->state.held == 7);

    // The host stops moving after twelve missed samples. The movement
    // already covered must stay retired through the timeout and repeats.
    v->frame.tick += 5;
    v->players[0].flying = true;
    n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n) && client->state.held == 12);
    Prediction pending = {.sent = 4};
    for (unsigned i = 0; i < STREAM_LEAD + 1; ++i)
        stream_record(&pending, pending.sent + 1, right, NULL);
    const Materials *mat = demo_materials();
    StreamPreview moving = stream_predict(mat, client, 0, &pending, NULL);
    assert(moving.player.x > v->players[0].x);
    v->frame.slots[0] = (Input){0};
    for (int i = 0; i < 2; ++i) {
        ++v->frame.tick;
        n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
        assert(n && stream_read(client, 0, limits, data, n));
        assert(stream_predict(mat, client, 0, &pending, NULL).player.x == moving.player.x);
        assert(client->state.held == 12);
    }
    ++v->frame.tick;
    ++limits.sample;
    n = stream_write(base, v, 0, 1, 5, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n) && !client->state.held);
    client->history = NULL;
    free(history);
    free(v);
}

static void cadence(StreamSender *base, uint8_t *data) {
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    art_reset(&v->overlay.texel);
    v->players[0] = (Player){.spawned = true, .x = 100 * SUBCELL, .y = 100 * SUBCELL};
    assert(stream_write(base, v, 0, 0, 0, data, STREAM_BYTES) && !base->motion);
    // A loose prop crosses a visible tile with no player input.
    v->overlay.foreground[0] = 1;
    ++v->frame.tick;
    assert(stream_write(base, v, 0, 0, 0, data, STREAM_BYTES) && base->motion);
    for (int i = 0; i < HZ / 4; ++i) {
        ++v->frame.tick;
        assert(stream_write(base, v, 0, 0, 0, data, STREAM_BYTES));
        assert(!!base->motion == (i + 1 < HZ / 4));
    }
    v->players[0].vx = PLAYER_SPEED;
    ++v->frame.tick;
    assert(stream_write(base, v, 0, 0, 0, data, STREAM_BYTES) && base->motion);
    free(v);
}

static void beam(StreamSender *base, StreamView *client, uint8_t *data) {
    Session *host = calloc(1, sizeof *host);
    assert(host);
    assert(demo_room(host, ROOM_SEED, false, ON_DEMAND, true));
    assert(session_beam(host));
    for (int i = 0; i <= 180; ++i) {
        if (i)
            assert(session_beam_demo(host) && session_seal(host));
        if ((i % 2) || (i > 76 && i < 88))
            continue; // Coalesce a whole fracture into the following view.
        const Snapshot *v = session_view(host, UINT64_MAX);
        uint32_t action = host->controls[1].accepted;
        size_t n = stream_write(base, v, 1, action, i, data, STREAM_BYTES);
        assert(n && stream_read(client, 1, (StreamLimits){0, i, action}, data, n));
        assert(client->state.accepted == action && client->state.sample == (unsigned)i);
        check_tiles(client, v);
    }
    session_close(host);
    free(host);
}

static void travel(StreamSender *base, StreamView *client, uint8_t *data) {
    StreamLimits limits = {0};
    Snapshot *v = calloc(1, sizeof *v);
    assert(v);
    art_reset(&v->overlay.texel);
    v->players[0] = (Player){.x = 3180 * SUBCELL, .y = 1120 * SUBCELL, .spawned = true};
    v->frame.slots[0] = (Input){3100, 1100, BUILD_ROCK, 5, 0, 0};
    v->players[1] = (Player){.x = 317 * SUBCELL, .y = 571 * SUBCELL, .spawned = true};
    v->frame.slots[1] = (Input){.radius = 1};
    int edge = 12, row = 8;
    int t = row * COLS + edge;
    v->cells[t][0] = ROCK;
    v->cells[t][TILE * 7] = SMOKE;
    v->cells[t][TILE * TILE - 1] = FIRE;
    v->cells[t + 1][1] = WATER;
    // Only one of the two tiles sharing an image is live. Removing its
    // reference must retain demand until the sleeping tile refreshes too.
    enum { SHARED = 12345, REPLACEMENT = 12346 };
    art_edit(&v->overlay.texel, t - 1)[2] = texture_ref(SHARED, 3);
    art_edit(&v->overlay.texel, t)[0] = texture_ref(SHARED, 5);
    for (int i = 1; i < TILE; ++i)
        art_edit(&v->overlay.texel, t)[TILE * (TILE - 1) + i] = texture_ref(50000 + i / 3, i);
    size_t n = stream_write(base, v, 1, 0, 0, data, STREAM_BYTES);
    assert(n && stream_read(client, 1, limits, data, n));
    assert(!client->state.players[0].spawned && !client->state.frame.slots[0].radius);
    assert(client->state.live.right == edge && client->state.cached.right == edge + 1);
    const StreamTile *sleeping = &client->tiles[stream_index(edge, row)];
    assert(sleeping->cells[0] == ROCK);
    assert(!base->motion);
    check_tiles(client, v);
    check_demand(base, client);

    // Changing a sleeping tile and a distant tile must have no effect on
    // the bytes sent to a stationary player.
    v->frame.tick = 1;
    art_edit(&v->overlay.texel, t - 1)[2] = texture_ref(REPLACEMENT, 3);
    v->grips[0] = (GripPose){.x = 333, .y = 550, .id = 42};
    StreamSender *copy = malloc(sizeof *copy);
    uint8_t *other = malloc(STREAM_BYTES);
    assert(copy && other);
    memcpy(copy, base, sizeof *copy);
    n = stream_write(copy, v, 1, 0, 0, other, STREAM_BYTES);
    v->cells[t][0] = WOOD;
    v->cells[t][TILE * 7] = WATER;
    v->cells[t][TILE * TILE - 1] = SMOKE;
    art_edit(&v->overlay.texel, t)[0] = BRUSH_INK;
    v->cells[TILES - 1][0] = FIRE;
    v->frame.slots[0].op = ERASE;
    assert(n == stream_write(base, v, 1, 0, 0, data, STREAM_BYTES));
    assert(!memcmp(data, other, n));
    assert(stream_read(client, 1, limits, data, n));
    assert(sleeping->cells[0] == ROCK && sleeping->cells[TILE * 7] == SMOKE);
    assert(!texture_marked(&base->live.textures, SHARED) && !base->live.references[SHARED]);
    assert(texture_marked(&base->prefetch.textures, SHARED) &&
           base->prefetch.references[SHARED] == 1);
    assert(texture_marked(&base->live.textures, REPLACEMENT));
    assert(client->state.grips[0].id && client->state.grips[0].x == 333);
    assert(base->motion); // A nearby grip counts even when its owner is outside the crop.
    assert(!client->state.players[0].spawned && !client->state.frame.slots[0].x);
    free(other);

    // Promote stale contents and prefetch a new column. Decode all lengths
    // before mutating any part of the previous image.
    v->frame.tick = 7;
    v->players[1].x += SUBCELL;
    v->frame.slots[0].x = 305;
    v->frame.slots[0].y = 560;
    n = stream_write(base, v, 1, 2, 3, data, STREAM_BYTES);
    assert(n);
    memcpy(&copy->view, client, sizeof *client);
    assert(!stream_read(client, 1, (StreamLimits){6, 3, 2}, data, n));
    assert(!stream_read(client, 1, (StreamLimits){7, 2, 2}, data, n));
    assert(!stream_read(client, 1, (StreamLimits){7, 3, 1}, data, n));
    limits = (StreamLimits){0, 3, 2};
    assert(!stream_read(client, 1, limits, data, n - 1));
    assert(!stream_read(client, 1, limits, data, n + 1));
    data[0] ^= 1;
    assert(!stream_read(client, 1, limits, data, n));
    data[0] ^= 1;
    assert(!memcmp(&copy->view, client, sizeof *client));
    assert(stream_read(client, 1, limits, data, n));
    assert(!stream_read(client, 1, limits, data, n));
    assert(client->state.frame.slots[0].x == 305 && !client->state.players[0].spawned);
    assert(sleeping->cells[0] == WOOD && stream_texel(sleeping, 0) == BRUSH_INK);
    assert(!texture_marked(&base->live.textures, SHARED) && !base->live.references[SHARED]);
    assert(!texture_marked(&base->prefetch.textures, SHARED) && !base->prefetch.references[SHARED]);
    check_tiles(client, v);

    // Cross the same boundary twice with no changes to the art. The last
    // row of the edge tile must move between priorities without a delta.
    for (int i = 0; i < 2; ++i) {
        ++v->frame.tick;
        v->players[1].x += i ? SUBCELL : -SUBCELL;
        n = stream_write(base, v, 1, 2, 3, data, STREAM_BYTES);
        assert(n && stream_read(client, 1, limits, data, n));
        assert(base->live.changed && base->prefetch.changed);
        assert(texture_marked(&base->live.textures, 50000) == (i == 1));
        assert(texture_marked(&base->prefetch.textures, 50000) == (i == 0));
        check_demand(base, client);
    }

    // Visit both clipped extremes and force reuse of the same ring slots.
    for (int i = 0; i < 5; ++i) {
        v->players[1].x = (int[]){3180, 0, 1420, 2530, 318}[i] * SUBCELL;
        v->players[1].y = (int[]){1120, 0, 580, 381, 571}[i] * SUBCELL;
        ++v->frame.tick;
        n = stream_write(base, v, 1, 2, 3, data, STREAM_BYTES);
        assert(n && stream_read(client, 1, limits, data, n));
        check_tiles(client, v);
        bool cached = stream_contains(client->state.cached, edge - 1, row);
        bool live = stream_contains(client->state.live, edge - 1, row);
        assert(texture_marked(&base->live.textures, REPLACEMENT) == live);
        assert(texture_marked(&base->prefetch.textures, REPLACEMENT) == (cached && !live));
        check_demand(base, client);
        if (!i) {
            assert(client->state.players[0].spawned);
            assert(client->state.frame.slots[0].controls & HIDE_CURSOR);
            assert(!client->state.frame.slots[0].x);
            assert(!stream_contains(client->state.cached, edge, row));
            v->cells[t][0] = OIL;
        }
    }
    assert(sleeping->cells[0] == OIL);

    // Follow a distant character, fly independently, then restore local control.
    assert(client->state.spawned == 3 && !client->state.players[0].spawned);
    CameraRequest requests[] = {{.mode = 1}, {CAMERA_FREE, {1600, 576}}, {0}};
    int centers[] = {3180, 1600, 318};
    for (int i = 0; i < 3; ++i) {
        base->camera = requests[i];
        ++v->frame.tick;
        n = stream_write(base, v, 1, 2, 3, data, STREAM_BYTES);
        assert(n && stream_read(client, 1, limits, data, n));
        assert(client->state.camera.mode == requests[i].mode);
        assert(client->state.players[1].spawned && client->state.players[0].spawned == (i == 0));
        assert(stream_contains(client->state.live, centers[i] / TILE, (i ? 576 : 1120) / TILE));
        check_tiles(client, v);
    }
    free(copy);
    free(v);
}

// Corrupt one field of a delta with a valid baseline. A rejected update
// must leave the complete cache usable for the next reliable delivery.
static void reject_delta(StreamSender *base, StreamView *client, uint8_t *data) {
    Snapshot *v = calloc(1, sizeof *v);
    StreamView *saved = malloc(sizeof *saved);
    assert(v && saved);
    art_reset(&v->overlay.texel);
    v->frame.tick = 10;
    v->players[0] = (Player){.spawned = true, .x = 100 * SUBCELL, .y = 100 * SUBCELL};
    v->frame.slots[0] = (Input){100, 100, CUT, 3, 1, 0};
    v->cells[0][0] = WOOD;
    StreamLimits limits = {.stop = 11, .sample = 5, .action = 3};
    size_t n = stream_write(base, v, 0, 1, 4, data, STREAM_BYTES);
    assert(n && stream_read(client, 0, limits, data, n));
    memcpy(saved, client, sizeof *saved);

    ++v->frame.tick;
    v->frame.slots[0].action = 2;
    v->cells[0][0] = AIR;
    assert(!stream_write(base, v, 0, 0, 5, data, STREAM_BYTES));
    assert(!stream_write(base, v, 0, 2, 3, data, STREAM_BYTES));
    assert(!stream_write(base, v, 0, 6, 5, data, STREAM_BYTES));
    n = stream_write(base, v, 0, 2, 5, data, STREAM_BYTES);
    assert(n && !stream_write(base, v, 0, 2, 5, data, STREAM_BYTES));
    data[32] |= 64;
    assert(!stream_read(client, 0, limits, data, STREAM_HEADER + 7));
    data[32] &= ~64;
    data[32] |= 32;
    assert(!stream_read(client, 0, limits, data, STREAM_HEADER + 1));
    // The player record starts with X = 1600, beyond a valid encoded support speed.
    assert(!stream_read(client, 0, limits, data, n));
    data[32] &= ~32;
    enum {
        PLAYER = STREAM_HEADER,
        INPUT = PLAYER + PLAYER_BYTES,
        KICK_POSE = INPUT + INPUT_BYTES,
        GRIP = KICK_POSE + 1,
        WIDTH = GRIP + 5,
        TILE_FLAGS = WIDTH + 2
    };
    const struct {
        size_t offset;
        uint8_t value;
    } invalid[] = {
        {8, 10},
        {16, 0},
        {20, 3}, // Repeated tick or regressing acknowledgments.
        {33, 0}, // A visible player must be in the spawned set.
        {33, 128},
        {34, 2}, // An effective follow target must be present.
        {34, CAMERA_FREE + 1},
        {32, 0},
        {32, 0x81}, // Missing local actor or unknown slot.
        {PLAYER + 8, 0x80},
        {PLAYER + 9, PLAYER_OIL_TICKS + 1},
        {INPUT + 5, 0},
        {KICK_POSE, KICK_POSE_TICKS + 1},
        {GRIP, 2},
        {GRIP, PLAYERS + 2}, // Holding yourself or an unknown player.
        {GRIP + 2, 255},
        {GRIP + 4, 255},
        {WIDTH + 1, 0},
        {WIDTH + 1, 4},
        {TILE_FLAGS, 64},
        {n - 1, 1},
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        size_t offset = invalid[i].offset;
        uint8_t original = data[offset];
        data[offset] = invalid[i].value;
        assert(!stream_read(client, 0, limits, data, n));
        assert(!memcmp(saved, client, sizeof *saved));
        data[offset] = original;
    }
    for (size_t len = 0; len < n; ++len)
        assert(!stream_read(client, 0, limits, data, len));
    assert(!memcmp(saved, client, sizeof *saved));
    assert(stream_read(client, 0, limits, data, n));
    assert(client->state.accepted == 2 && client->state.sample == 5);
    check_view(client, v, 0);
    free(saved);
    free(v);
}

static void lift(void) {
    Snapshot *v = calloc(1, sizeof *v);
    TestStream *link = calloc(1, sizeof *link);
    assert(v && link);
    art_reset(&v->overlay.texel);
    Player landed = {.spawned = true, .grounded = true, .x = 100 * SUBCELL, .y = 305 * SUBCELL};
    v->players[1] = landed;
    // A vertical lift has zero horizontal speed. A confirmed jump off it
    // must restore ordinary airborne prediction even before landing.
    ++v->frame.tick;
    v->supports[1] = (SupportMotion){.moving = true};
    v->players[1].vy = -SUBCELL;
    // A rider cannot coast and have a moving support at the same time.
    size_t n = stream_write(&link->base, v, 1, 0, 1, link->data, STREAM_BYTES);
    assert(n);
    StreamLimits limits = {.sample = 1};
    link->data[33] |= 32;
    assert(!stream_read(&link->client, 1, limits, link->data, n));
    link->data[33] &= ~32;
    assert(stream_read(&link->client, 1, limits, link->data, n));
    const StreamView *lift = &link->client;
    assert(lift->state.carried && lift->state.support.moving && !lift->state.support.vx);
    ++v->frame.tick;
    v->supports[1] = (SupportMotion){0};
    v->players[1].grounded = false;
    v->players[1].vy = -PLAYER_JUMP;
    v->frame.slots[1] = (Input){landed.x / SUBCELL, 300, JUMP, 1, 1, 0};
    const StreamView *air = stream_update(link, v, 1, 1);
    assert(!air->state.carried);
    Prediction next = {.sent = air->state.sample + 1};
    assert(stream_predict(demo_materials(), air, 1, &next, NULL).player.y < landed.y);
    free(v);
    free(link);
}

static void prediction(StreamView *client) {
    StreamState *s = &client->state;
    s->live = (TileRect){.right = 2, .bottom = 2};
    Player *p = &s->players[1];
    *p = (Player){.x = (TILE - PLAYER_W) * SUBCELL, .y = TILE * SUBCELL, .spawned = true};
    s->sample = STREAM_HISTORY - 1;
    // A repeated flight toggle still moves on every step, across the ring boundary.
    Prediction inputs = {.sent = s->sample + 2};
    enum { STALL = STREAM_LEAD + 5 };
    for (int i = 0; i < STALL; ++i)
        inputs.inputs[i] = (Input){5, 5, TOGGLE_FLIGHT, 1, 1, WALK_RIGHT};
    StreamPreview preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
    assert(preview.player.flying && preview.player.x == p->x + 28 && !p->flying);
    assert(preview.count == 2 && preview.inputs[1].op == IDLE);
    assert(frame_valid_slot(preview.inputs[1]) && !preview.inputs[1].action);
    // Demotion cancels prediction. Promotion can precede the next host view.
    Prediction promoted = inputs;
    promoted.discarded = promoted.sent;
    preview = stream_predict(demo_materials(), client, 1, &promoted, NULL);
    assert(!preview.count && !preview.unconfirmed && !preview.player.flying);
    promoted.inputs[++promoted.sent % STREAM_HISTORY] = (Input){.radius = 1, .controls = WALK_LEFT};
    preview = stream_predict(demo_materials(), client, 1, &promoted, NULL);
    assert(preview.count == 1 && preview.unconfirmed == 1 && !preview.player.flying);
    assert(preview.inputs[0].controls == WALK_LEFT);
    assert(!stream_unconfirmed(&promoted, promoted.sent));
    // A placement retry is movement only, including in Lua's pending samples.
    Prediction placement = inputs;
    placement.inputs[0] = placement.inputs[1] =
        (Input){5, 5, SPAWN_BOX(1), 1, 1, WALK_RIGHT | BACKGROUND_PROP};
    preview = stream_predict(demo_materials(), client, 1, &placement, NULL);
    assert(preview.inputs[0].action && preview.inputs[0].op == SPAWN_BOX(1));
    assert(frame_valid_slot(preview.inputs[1]) && preview.inputs[1].op == IDLE &&
           preview.inputs[1].controls == WALK_RIGHT);
    s->origin = (Origin){-2 * TILE, -3 * TILE};
    inputs.inputs[0].x = -TILE;
    inputs.inputs[0].y = -2 * TILE;
    // Lua can aim beyond the loaded grid. Keep exact world targets across a rebase.
    inputs.inputs[1].x = INT32_MIN;
    inputs.inputs[1].y = INT32_MAX;
    preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
    assert(preview.inputs[0].x == -TILE && preview.inputs[0].y == -2 * TILE);
    assert(preview.inputs[1].x == INT32_MIN && preview.inputs[1].y == INT32_MAX);
    assert(inputs.inputs[1].op == TOGGLE_FLIGHT && preview.inputs[1].op == IDLE);
    s->origin = (Origin){0};

    // A long stall bounds the preview. Rebase on confirmation
    // without toggling twice, then fall back if the history is overwritten.
    inputs.sent = s->sample + STALL;
    preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
    assert(preview.count == STREAM_LEAD && preview.unconfirmed == STALL);
    assert(preview.player.flying &&
           preview.player.x == p->x + 28 + (STREAM_LEAD - 2) * PLAYER_SPEED);
    // A direction change must reach the very next draw, even if that
    // toggle is still in flight and the movement horizon is already full.
    inputs.inputs[inputs.sent % STREAM_HISTORY].controls = WALK_LEFT;
    preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
    assert(preview.player.flying && preview.player.facing_left);
    assert(preview.player.vx == PLAYER_SPEED - PLAYER_ACCELERATION);
    assert(preview.inputs[0].action == 1 && preview.inputs[STREAM_LEAD - 1].op == IDLE);
    // With no new acknowledgment, braking cannot rewind the whole walk.
    int moving = preview.player.x;
    for (int i = 0; i < STREAM_LEAD; ++i) {
        inputs.inputs[++inputs.sent % STREAM_HISTORY] = (Input){.radius = 1};
        preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
        assert(preview.player.x >= moving - 2 * PLAYER_SPEED);
    }
    inputs.sent = s->sample + STREAM_HISTORY + 1;
    assert(!stream_predict(demo_materials(), client, 1, &inputs, NULL).player.flying);
    p->flying = true;
    ++s->sample;
    s->accepted = 1;
    inputs.sent = s->sample + 1;
    assert(stream_predict(demo_materials(), client, 1, &inputs, NULL).player.flying);

    // The next column is in another tile. A prop blocks flight even while
    // burning. An airborne grain at the same position doesn't.
    StreamTile *tile = &client->tiles[stream_index(1, 1)];
    tile->cells[0] = FIRE;
    tile->foreground[0] = 1;
    assert(stream_collision(client, TILE, TILE) == PROP_STEP);
    assert(stream_collision(client, 2 * TILE, TILE) == BARRIER);
    assert(stream_predict(demo_materials(), client, 1, &inputs, NULL).player.x == p->x);
    tile->foreground[0] = 0;
    tile->cells[0] = GRAIN;
    tile->airborne[0] = 1;
    assert(stream_collision(client, TILE, TILE) == AIR);
    assert(stream_predict(demo_materials(), client, 1, &inputs, NULL).player.x > p->x);
    tile->airborne[0] = 0;
    assert(stream_predict(demo_materials(), client, 1, &inputs, NULL).player.x == p->x);

    p->flying = false;
    tile->cells[0] = AIR;
    client->tiles[stream_index(0, 1)].cells[PLAYER_H * TILE + TILE - 1] = ROCK;
    p->oil_ticks = 2;
    p->vx = PLAYER_SPEED;
    inputs.inputs[1] = (Input){.controls = WALK_LEFT};
    preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
    assert(preview.player.oil_ticks == 1 && p->oil_ticks == 2);
    assert(preview.player.vx == PLAYER_SPEED - 1);
    inputs.inputs[1] = (Input){0};
    for (int i = 0; i < 2; ++i) {
        s->frame.tick = i;
        preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
        assert(preview.player.vx == PLAYER_SPEED - (1 - i));
    }
    p->vx = 0;
    p->oil_ticks = 0;
    inputs.inputs[1] = (Input){.op = JUMP, .action = 2};
    assert(stream_predict(demo_materials(), client, 1, &inputs, NULL).player.y < p->y);
    inputs.inputs[1] = inputs.inputs[2] = (Input){.op = KICK, .action = 2, .controls = WALK_LEFT};
    ++inputs.sent;
    preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
    assert(preview.kick.facing_left && preview.kick.ticks_left == KICK_POSE_TICKS - 1);
    assert(!s->kicks[1].ticks_left);

    // Knockback carries the preview through the confirmed player without moving them.
    *p = (Player){.x = 30 * SUBCELL, .y = 24 * SUBCELL, .spawned = true, .flying = true, .vx = 60};
    Player *other = &s->players[2];
    *other = *p;
    other->x += 9 * SUBCELL + 5;
    inputs.sent = s->sample + STREAM_LEAD;
    for (int i = 0; i < STREAM_LEAD; ++i)
        inputs.inputs[(s->sample + i + 1) % STREAM_HISTORY] =
            (Input){.radius = 1, .controls = WALK_RIGHT};
    preview = stream_predict(demo_materials(), client, 1, &inputs, NULL);
    assert(preview.player.x > other->x + PLAYER_W * SUBCELL && preview.player.vx > 0);
    assert(other->x == 39 * SUBCELL + 5 && other->vx == 60);
}

static void predict_custom(StreamView *client) {
    StreamState *s = &client->state;
    s->live = (TileRect){.right = 2, .bottom = 2};
    Prediction pending = {
        .sent = 3,
        .inputs = {[1] = {.radius = 1, .controls = WALK_RIGHT},
                   [2] = {.radius = 1, .op = CUSTOM, .action = 1, .controls = WALK_RIGHT},
                   [3] = {.radius = 1, .controls = WALK_RIGHT}},
    };
    StreamPreview preview = stream_predict(demo_materials(), client, 0, &pending, NULL);
    assert(!preview.player.spawned && preview.unconfirmed == 3 && !preview.count);

    Player *p = &s->players[0];
    *p = (Player){
        .x = 30 * SUBCELL, .y = 24 * SUBCELL, .vx = PLAYER_SPEED, .spawned = true, .flying = true};
    preview = stream_predict(demo_materials(), client, 0, &pending, NULL);
    assert(preview.unconfirmed == 3 && preview.count == 3 && preview.inputs[1].op == CUSTOM);
    assert(preview.player.x == p->x + 3 * PLAYER_SPEED);

    // The host confirmed the custom action, but its retry still carries movement.
    s->accepted = 1;
    s->sample = 1;
    p->x = 50 * SUBCELL;
    preview = stream_predict(demo_materials(), client, 0, &pending, NULL);
    assert(preview.unconfirmed == 2 && preview.count == 2 && preview.inputs[0].op == IDLE);
    assert(preview.player.x == p->x + 2 * PLAYER_SPEED);
}

static void queued_press(StreamView *client) {
    StreamState *s = &client->state;
    s->live = (TileRect){.right = 2, .bottom = 2};
    Player *p = &s->players[1];
    *p = (Player){.x = 30 * SUBCELL, .y = 24 * SUBCELL, .spawned = true};
    // The second press wraps the queue. Only the kick has gone over the wire.
    s->accepted = STREAM_PRESSES - 1;
    Input kick = {.radius = 1, .op = KICK, .action = STREAM_PRESSES};
    Input fly = {.radius = 1, .op = TOGGLE_FLIGHT, .action = STREAM_PRESSES + 1};
    Prediction pending = {0};
    stream_record(&pending, 1, kick, NULL);
    stream_record(&pending, 2, kick, NULL);
    pending.presses[0] = (StreamPress){fly, pending.sent};
    kick.controls = WALK_LEFT | MOVE_UP;
    stream_record(&pending, 3, kick, NULL);
    StreamPreview preview = stream_predict(demo_materials(), client, 1, &pending, NULL);
    assert(preview.inputs[0].op == KICK && preview.inputs[1].op == IDLE);
    assert(preview.inputs[2].op == TOGGLE_FLIGHT && preview.inputs[2].controls == kick.controls);
    assert(preview.player.flying && preview.player.facing_left && preview.player.vy < 0);
    assert(pending.inputs[3].op == KICK && !p->flying);

    // First the kick is accepted, then the actual toggle is transmitted.
    // Rebase across the predicted tap without toggling a second time.
    s->sample = 2;
    s->accepted = kick.action;
    stream_record(&pending, 4, fly, NULL);
    preview = stream_predict(demo_materials(), client, 1, &pending, NULL);
    assert(preview.inputs[0].op == TOGGLE_FLIGHT && preview.inputs[1].op == IDLE);
    assert(preview.player.flying);
    s->sample = 3;
    assert(stream_predict(demo_materials(), client, 1, &pending, NULL).player.flying);
    s->sample = 4;
    s->accepted = fly.action;
    stream_record(&pending, 5, fly, NULL);
    // A host override wins even when the toggle is still being retried.
    assert(!stream_predict(demo_materials(), client, 1, &pending, NULL).player.flying);

    // Two taps can fill the last two prediction steps during a stall.
    // Keep their order and targets, but include a subsequent turn immediately.
    pending = (Prediction){.sent = s->sample};
    for (int i = 0; i < STREAM_LEAD - 2; ++i)
        stream_record(&pending, pending.sent + 1, (Input){.radius = 1}, NULL);
    kick.action = s->accepted + 1;
    kick.controls = WALK_RIGHT;
    fly.action = kick.action + 1;
    fly.x = 123;
    pending.presses[kick.action % STREAM_PRESSES] = (StreamPress){fly, pending.sent};
    stream_record(&pending, pending.sent + 1, kick, NULL);
    stream_record(&pending, pending.sent + 1, kick, NULL);
    kick.controls = WALK_LEFT | MOVE_UP;
    stream_record(&pending, pending.sent + 1, kick, NULL);
    preview = stream_predict(demo_materials(), client, 1, &pending, NULL);
    assert(preview.count == STREAM_LEAD && preview.unconfirmed == STREAM_LEAD + 1);
    assert(preview.inputs[STREAM_LEAD - 2].op == KICK);
    Input last = preview.inputs[STREAM_LEAD - 1];
    assert(last.op == TOGGLE_FLIGHT && last.action == fly.action && last.x == fly.x);
    assert(last.controls == kick.controls);
    assert(preview.player.flying && preview.player.facing_left);
}

static void held_steering(StreamView *client) {
    StreamState *s = &client->state;
    s->live = (TileRect){.right = 4, .bottom = 2};
    Player *p = &s->players[1];
    *p = (Player){
        .x = 50 * SUBCELL, .y = 24 * SUBCELL, .spawned = true, .flying = true, .vx = PLAYER_SPEED};
    const Materials *m = demo_materials();
    Prediction pending = {0};
    Input right = {.radius = 1, .controls = WALK_RIGHT};
    s->frame.slots[1] = right;
    s->held_movement = WALK_RIGHT;
    s->sample = 1;
    for (unsigned i = 1; i <= 3; ++i)
        stream_record(&pending, i, right, NULL);
    for (unsigned i = 1; i <= 10; ++i) {
        ++s->frame.tick;
        ++s->held;
        p->x += PLAYER_SPEED;
        stream_record(&pending, 3 + i, right, NULL);
        StreamPreview preview = stream_predict(m, client, 1, &pending, NULL);
        assert(preview.count == i + 2 && preview.unconfirmed == i + 2);
        assert(preview.player.x == p->x + 2 * PLAYER_SPEED);
    }
    // Only the matching prefix is covered. A reversal or a tap still runs.
    pending.inputs[3].controls = WALK_LEFT;
    assert(stream_predict(m, client, 1, &pending, NULL).player.x > p->x + 2 * PLAYER_SPEED);
    pending.inputs[3] = right;
    pending.inputs[3].op = TOGGLE_FLIGHT;
    pending.inputs[3].action = 1;
    assert(!stream_predict(m, client, 1, &pending, NULL).player.flying);
}

static void reconciliation(StreamView *client) {
    StreamState *s = &client->state;
    s->live = (TileRect){.right = 4, .bottom = 2};
    Player *p = &s->players[1];
    *p = (Player){
        .x = 90 * SUBCELL, .y = 24 * SUBCELL, .spawned = true, .flying = true, .vx = PLAYER_SPEED};
    const Materials *m = demo_materials();
    Prediction pending = {0};
    StreamCorrection last = {0};
    Input right = {.radius = 1, .controls = WALK_RIGHT};
    stream_record(&pending, 1, right, NULL);
    StreamPreview first = stream_predict(m, client, 1, &pending, &last);
    assert(first.player.x == p->x + PLAYER_SPEED);

    // The host held the same command for one more tick, then received two
    // together. Raw replay moves twice, then freezes. Keep moving locally.
    int x = first.player.x;
    for (unsigned i = 2; i <= 24; ++i) {
        ++s->frame.tick;
        p->x += PLAYER_SPEED;
        if (i % 2)
            s->sample += 2;
        stream_record(&pending, i, right, NULL);
        StreamPreview preview = stream_predict(m, client, 1, &pending, &last);
        assert(abs(preview.player.x - x - PLAYER_SPEED) <= PLAYER_SPEED / 4);
        x = preview.player.x;
        assert(stream_predict(m, client, 1, &pending, &last).player.x == x);
    }

    // A grid change doesn't move the player. A new command gets exactly the
    // same displacement with and without the outstanding correction.
    s->origin.x = TILE;
    p->x -= TILE * SUBCELL;
    stream_record(&pending, 25, (Input){.radius = 1, .controls = WALK_LEFT | MOVE_UP}, NULL);
    StreamPreview raw = stream_predict(m, client, 1, &pending, NULL);
    StreamPreview shown = stream_predict(m, client, 1, &pending, &last);
    assert(shown.player.facing_left && shown.player.y == raw.player.y && shown.player.y < p->y);
    assert(shown.player.x != raw.player.x && shown.player.vx == raw.player.vx);
    int error = abs(shown.player.x - raw.player.x);
    for (unsigned i = 26; i <= 36; ++i) {
        stream_record(&pending, i, right, NULL);
        raw = stream_predict(m, client, 1, &pending, NULL);
        shown = stream_predict(m, client, 1, &pending, &last);
        int next = abs(shown.player.x - raw.player.x);
        assert(error ? next < error : !next);
        error = next;
    }
    assert(!error);

    // Snap on a teleport and drop all offsets when history is retired.
    p->x += 30 * SUBCELL;
    stream_record(&pending, 37, right, NULL);
    raw = stream_predict(m, client, 1, &pending, NULL);
    shown = stream_predict(m, client, 1, &pending, &last);
    assert(raw.player.x == shown.player.x);
    pending.discarded = pending.sent;
    assert(stream_predict(m, client, 1, &pending, &last).player.x == p->x && !last.valid);

    // A newly confirmed wall wins over an offset leading into it.
    s->sample = pending.sent;
    p->x = (TILE - PLAYER_W + 2) * SUBCELL;
    p->vx = 0;
    stream_record(&pending, 38, right, NULL);
    assert(stream_predict(m, client, 1, &pending, &last).player.x > p->x);
    s->sample = pending.sent;
    p->x = (TILE - PLAYER_W) * SUBCELL;
    client->tiles[stream_index(1, 0)].foreground[24] = 1;
    stream_record(&pending, 39, right, NULL);
    shown = stream_predict(m, client, 1, &pending, &last);
    assert(shown.player.x == p->x && !shown.player.vx);

    // A small contact gap at a floor seam still permits a local jump.
    s->sample = pending.sent;
    p->flying = false;
    p->y = (TILE - PLAYER_H) * SUBCELL - SUBCELL / 2;
    p->vy = 2;
    client->tiles[stream_index(0, 1)].cells[TILE - 3] = ROCK;
    stream_record(&pending, 40, (Input){.op = JUMP, .radius = 1, .action = 1}, NULL);
    shown = stream_predict(m, client, 1, &pending, &last);
    assert(shown.player.y == p->y - PLAYER_JUMP && shown.player.vy == -PLAYER_JUMP);

    // At the lead limit the preview holds. The first reply can acknowledge
    // many commands while the server has taken fewer steps than predicted.
    s->sample = pending.sent;
    *p = (Player){
        .x = 10 * SUBCELL, .y = 24 * SUBCELL, .spawned = true, .flying = true, .vx = PLAYER_SPEED};
    for (unsigned i = 1; i < STREAM_LEAD; ++i)
        stream_record(&pending, pending.sent + 1, right, NULL);
    shown = stream_predict(m, client, 1, &pending, &last);
    assert(shown.player.x == p->x + (STREAM_LEAD - 1) * PLAYER_SPEED);
    p->x -= 2 * SUBCELL;
    stream_record(&pending, pending.sent + 1, right, NULL);
    shown = stream_predict(m, client, 1, &pending, &last);
    assert(shown.player.x > p->x + STREAM_LEAD * PLAYER_SPEED);
    // Reaching sample 17 must not discard the remaining correction.
    stream_record(&pending, pending.sent + 1, right, NULL);
    assert(stream_predict(m, client, 1, &pending, &last).player.x == shown.player.x);
    stream_record(&pending, pending.sent + 1, right, NULL);
    assert(stream_predict(m, client, 1, &pending, &last).player.x == shown.player.x);
    s->sample = pending.sent - 1;
    p->x += 2 * PLAYER_SPEED;
    stream_record(&pending, pending.sent + 1, right, NULL);
    StreamPreview resumed = stream_predict(m, client, 1, &pending, &last);
    assert(resumed.player.x == shown.player.x + PLAYER_SPEED - SUBCELL);
}

int main(void) {
    lift();
    manifest();
    assert(STREAM_TILES < (int)TILES && sizeof(StreamView) < sizeof(Snapshot));
    StreamSender *base = calloc(1, sizeof *base);
    StreamView *client = calloc(1, sizeof *client);
    uint8_t *data = malloc(STREAM_BYTES);
    assert(base && client && data);
    prediction(client);
    memset(client, 0, sizeof *client);
    predict_custom(client);
    memset(client, 0, sizeof *client);
    queued_press(client);
    memset(client, 0, sizeof *client);
    held_steering(client);
    memset(client, 0, sizeof *client);
    reconciliation(client);
    memset(client, 0, sizeof *client);
    cadence(base, data);
    memset(base, 0, sizeof *base);
    repeat_view(base, client, data);
    memset(base, 0, sizeof *base);
    memset(client, 0, sizeof *client);
    art_rows(base, client, data);
    memset(base, 0, sizeof *base);
    memset(client, 0, sizeof *client);
    reject_delta(base, client, data);
    memset(base, 0, sizeof *base);
    memset(client, 0, sizeof *client);
    full_cache(base, client, data);
    memset(base, 0, sizeof *base);
    memset(client, 0, sizeof *client);
    travel(base, client, data);
    memset(base, 0, sizeof *base);
    memset(client, 0, sizeof *client);
    beam(base, client, data);
    free(data);
    free(client);
    free(base);
    return 0;
}
