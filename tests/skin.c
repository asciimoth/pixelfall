#include "stream_check.h"

static void storage(void) {
    SkinCache *cache = malloc(sizeof *cache);
    assert(cache);
    skin_reset(cache);
    uint8_t pixels[SKIN_PIXELS] = {0};
    assert(!skin_add(cache, pixels, 63));
    assert(!skin_add(cache, pixels, SKIN_PIXELS + 1));
    // The hash samples eight positions. Distinct images that collide must
    // compare in full and can use every slot, including across wraparound.
    pixels[0] = 'P';
    for (int i = 0; i < TEXTURE_DYNAMIC_COUNT; ++i) {
        for (int bit = 0; bit < 8; ++bit)
            pixels[1 + bit] = (i & (1 << bit)) ? 'B' : 'R';
        TextureId id = skin_add(cache, pixels, SKIN_PIXELS);
        assert(texture_dynamic(id) && skin_add(cache, pixels, SKIN_PIXELS) == id);
        assert(cache->count == (unsigned)i + 1);
        assert(skin_resolve(cache, NULL, texture_ref(id, 1)) == pixels[1]);
        assert(!skin_resolve(cache, NULL, texture_ref(id, SKIN_PIXELS)));
    }
    pixels[1] = 'P';
    assert(!skin_add(cache, pixels, SKIN_PIXELS));
    skin_reset(cache);
    assert(!cache->count && skin_add(cache, pixels, SKIN_PIXELS));
    TextureSet wanted = {0};
    assert(!stream_texture(NULL, &wanted, TEXTURE_DYNAMIC_FIRST));
    assert(!texture_marked(&wanted, TEXTURE_DYNAMIC_FIRST));
    free(cache);
}

static size_t encode(TestStream *link, Snapshot *v) {
    ++v->frame.tick;
    size_t n = stream_write(&link->base, v, 0, 0, 0, link->data, sizeof link->data);
    assert(n);
    return n;
}

static void decode(TestStream *link, const Snapshot *v, size_t n) {
    assert(stream_read(&link->client, 0, (StreamLimits){0}, link->data, n));
    assert(skin_equal(&link->base.view.skins, &link->client.skins));
    assert(!memcmp(link->client.versions, link->base.view.versions, sizeof link->client.versions));
    check_tiles(&link->client, v);
}

static void stream(void) {
    TestStream *link = calloc(1, sizeof *link);
    Snapshot *v = calloc(1, sizeof *v);
    assert(link && v);
    StreamView *client = &link->client;
    StreamHistory *history = client->history = calloc(1, sizeof *history);
    assert(history);
    SkinCache *cache = &v->overlay.skins;
    uint8_t pixels[64];
    memset(pixels, 'J', sizeof pixels);
    pixels[2] = 0;
    TextureId id = skin_add(cache, pixels, sizeof pixels);
    unsigned slot = id - TEXTURE_DYNAMIC_FIRST;
    enum { EDGE = 12, ROW = 8 };
    v->players[0] = (Player){.x = 318 * SUBCELL, .y = 571 * SUBCELL, .spawned = true};
    art_reset(&v->overlay.texel);
    Texel *edge = art_edit(&v->overlay.texel, ROW * COLS + EDGE);
    Texel *live = art_edit(&v->overlay.texel, ROW * COLS + EDGE - 1);
    edge[0] = live[0] = texture_ref(id, 1);
    edge[1] = texture_ref(id, 2);
    edge[2] = texture_ref(UINT16_MAX, 1);
    live[3] = texture_ref(id, 63);
    size_t n = encode(link, v);
    uint8_t *data = link->data;
    assert(frame_get(data + n - 4, 4) == 7 + sizeof pixels);
    uint8_t *record = data + n - 4 - 7 - sizeof pixels;
    // A bad version, truncated record, invalid palette byte or missing
    // definition must leave even the first view wholly unpublished.
    const struct {
        unsigned offset;
        uint8_t value;
    } bad[] = {{0, TEXTURE_DYNAMIC_COUNT}, {1, 2}, {5, 65}, {7, 1}};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        uint8_t *field = record + bad[i].offset, saved = *field;
        *field = bad[i].value;
        assert(!stream_read(client, 0, (StreamLimits){0}, data, n));
        *field = saved;
    }
    data[32] ^= 128;
    assert(!stream_read(client, 0, (StreamLimits){0}, data, record - data));
    data[32] ^= 128;
    assert(!client->state.cached.right && !client->skins.count);
    decode(link, v, n);
    assert(client->versions[slot] == 1);
    // Changing the placement alone must reuse the previous definition.
    live[4] = live[0];
    live[0] = 0;
    n = encode(link, v);
    assert(!(data[32] & 128));
    decode(link, v, n);
    assert(client->versions[slot] == 1);

    // Reuse an identical numeric ID on the tick that the edge tile goes
    // to sleep. Its cached art must still resolve to the old colors.
    v->players[0].x -= SUBCELL;
    pixels[1] = 'P';
    skin_reset(cache);
    assert(skin_add(cache, pixels, sizeof pixels) == id);
    n = encode(link, v);
    assert(frame_get(data + n - 4, 4) == 7 + sizeof pixels);
    record = data + n - 4 - 7 - sizeof pixels;
    // A syntactically valid shorter skin still fails when it invalidates
    // an old offset in a live row that hasn't changed.
    record[5] = 63;
    frame_put(data + n - 5, 7 + 63, 4);
    assert(!stream_read(client, 0, (StreamLimits){0}, data, n - 1));
    assert(history->previous.state.frame.tick == 1);
    assert(client->versions[slot] == 1 && skin_resolve(&client->skins, NULL, live[4]) == 'J');
    record[5] = 64;
    record[7 + 63] = 'J';
    frame_put(data + n - 4, 7 + 64, 4);
    decode(link, v, n);
    const StreamView *prev = stream_display(client, 1);
    assert(prev->state.frame.tick == 2 && prev->state.live.right > EDGE);
    assert(skin_resolve(&prev->skins, NULL, live[4]) == 'J');
    assert(stream_texel(&prev->tiles[stream_index(EDGE, ROW)], 0) == edge[0]);
    const StreamTile *tile = &client->tiles[stream_index(EDGE, ROW)];
    assert(client->state.live.right == EDGE && client->state.cached.right == EDGE + 1);
    assert(stream_texel(tile, 0) == 'J' && stream_texel(tile, 1) == BARE_INK);
    assert(stream_texel(tile, 2) == edge[2]);
    assert(link->base.prefetch.references[UINT16_MAX] == 1);
    assert(!link->base.prefetch.references[id]);
    assert(client->versions[slot] == 2 && skin_resolve(&client->skins, NULL, live[4]) == 'P');

    // No visible alias remains. The sleeping ring and the sender baseline
    // stay valid after retirement, then the slot may be assigned again.
    live[3] = live[4] = 0;
    decode(link, v, encode(link, v));
    assert(!client->skins.count && client->versions[slot] == 3);
    assert(history->previous.versions[slot] == 2);
    assert(stream_texel(&history->previous.tiles[stream_index(EDGE, ROW)], 0) == 'J');
    free(history);
    client->history = NULL;
    v->players[0].x += SUBCELL;
    decode(link, v, encode(link, v));
    assert(client->versions[slot] == 4 && stream_texel(tile, 0) == edge[0]);

    // A fresh connection sees just the prefetched pixel outside live tiles.
    memset(&link->base, 0, sizeof link->base);
    memset(client, 0, sizeof *client);
    v->players[0].x -= SUBCELL;
    decode(link, v, encode(link, v));
    assert(!client->skins.count && stream_texel(tile, 0) == 'P');

    // Versions are relative to a strictly ordered view tick. Crossing the
    // unsigned boundary never makes a delayed packet valid a second time.
    v->players[0].x += SUBCELL;
    link->base.view.versions[slot] = client->versions[slot] = UINT32_MAX - 1;
    for (unsigned i = 0; i < 4; ++i) {
        pixels[1] = i % 2 ? 'J' : 'P';
        skin_reset(cache);
        assert(skin_add(cache, pixels, sizeof pixels) == id);
        n = encode(link, v);
        decode(link, v, n);
        assert(client->versions[slot] == UINT32_MAX + i);
        assert(skin_resolve(&client->skins, NULL, stream_texel(tile, 0)) == pixels[1]);
        assert(!stream_read(client, 0, (StreamLimits){0}, data, n));
    }
    free(v);
    free(link);
}

int main(void) {
    storage();
    stream();
}
