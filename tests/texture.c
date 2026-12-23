#include "texture.h"
#include "demo.h"
#include "seed.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void sparse_ids(void) {
    TextureSet set = {0};
    texture_mark(&set, 0);
    assert(texture_next_word(&set, 0) == TEXTURE_WORDS);
    // Exercise both ends of a word, a group boundary and the last ID.
    const TextureId ids[] = {UINT16_MAX, 4096, 4095, 64, 63, 1, 64};
    for (size_t i = 0; i < sizeof ids / sizeof *ids; ++i)
        texture_mark(&set, ids[i]);
    assert(texture_next_word(&set, 0) == 0);
    texture_unmark(&set, 1);
    assert(texture_next_word(&set, 0) == 0 && texture_marked(&set, 63));
    texture_unmark(&set, 63);
    assert(texture_next_word(&set, 0) == 1);
    texture_remove_bits(&set, 1, UINT64_MAX);
    assert(texture_next_word(&set, 0) == 63 && texture_next_word(&set, 64) == 64);
    texture_unmark(&set, 4095);
    texture_unmark(&set, 4096);
    assert(texture_next_word(&set, 0) == TEXTURE_WORDS - 1);
    assert(texture_next_word(&set, TEXTURE_WORDS) == TEXTURE_WORDS);
    texture_unmark(&set, UINT16_MAX);
    assert(texture_next_word(&set, 0) == TEXTURE_WORDS);
}

static void flash(void) {
    const TextureCatalog *catalog = demo_textures();
    int center = FLASH_RADIUS * FLASH_SIDE + FLASH_RADIUS;
    assert(texture_resolve(catalog, texture_ref(demo_id(TEXTURE_FLASH), center)) == FLASH_WHITE);
    assert(texture_resolve(catalog, texture_ref(demo_id(TEXTURE_FLASH + 5), center)) == FLASH_GOLD);
    assert(texture_resolve(catalog, texture_ref(demo_id(TEXTURE_FLASH + 6), center)) ==
           FLASH_ORANGE);
    assert(!texture_resolve(catalog, texture_ref(demo_id(TEXTURE_FLASH + FLASH_CELS - 1), center)));
    for (int i = 0; i < FLASH_CELS; ++i) {
        const Texture *frame = texture_get(catalog, demo_id(TEXTURE_FLASH + i));
        assert(frame && frame->width == FLASH_SIDE && frame->height == FLASH_SIDE);
        for (int k = 0; k < FLASH_SIDE * FLASH_SIDE; ++k) {
            uint8_t ink = frame->pixels[k];
            assert(!ink || (ink >= FLASH_DARK && ink <= FLASH_WHITE && texture_color(ink)));
        }
    }
}

static void splatter(void) {
    enum { WIDTH = 9, HEIGHT = 7 };
    const StainPixel hits[] = {
        {0, 0}, {WIDTH - 1, 0}, {0, HEIGHT - 1}, {WIDTH - 1, HEIGHT - 1}, {WIDTH / 2, HEIGHT / 2}};
    StainPixel pixels[STAIN_PIXELS];
    assert(texture_splatter(0, (Origin){0}, 0, 0, 1, 1, pixels) == 0);
    for (size_t i = 0; i < sizeof hits / sizeof hits[0]; ++i) {
        StainPixel hit = hits[i];
        int count = texture_splatter(0, (Origin){0}, hit.x, hit.y, WIDTH, HEIGHT, pixels);
        assert(count > 0 && count <= STAIN_PIXELS);
        bool marked[HEIGHT][WIDTH] = {0};
        for (int k = 0; k < count; ++k) {
            StainPixel p = pixels[k];
            assert(p.x >= 0 && p.x < WIDTH && p.y >= 0 && p.y < HEIGHT);
            assert(abs(p.x - hit.x) <= STAIN_RADIUS && abs(p.y - hit.y) <= STAIN_RADIUS);
            assert(!marked[p.y][p.x]);
            marked[p.y][p.x] = true;
        }
        assert(!marked[hit.y][hit.x]);
        // Every adjacent cell is within even the shortest reach.
        if (hit.x > 0)
            assert(marked[hit.y][hit.x - 1]);
        if (hit.x + 1 < WIDTH)
            assert(marked[hit.y][hit.x + 1]);
        if (hit.y > 0)
            assert(marked[hit.y - 1][hit.x]);
        if (hit.y + 1 < HEIGHT)
            assert(marked[hit.y + 1][hit.x]);
    }
}

// Moving the solver changes local coordinates, but the same wall impact
// at world cell (-8, -56) must stain the same neighboring world cells.
static void shifted_splatter(void) {
    StainPixel a[STAIN_PIXELS], b[STAIN_PIXELS];
    uint64_t seed = seed_systems(123).splatter;
    int n = texture_splatter(seed, (Origin){-64, -64}, 56, 8, 128, 128, a);
    assert(n > 0 && n == texture_splatter(seed, (Origin){-128, -128}, 120, 72, 128, 128, b));
    for (int i = 0; i < n; ++i) {
        assert(a[i].x + 64 == b[i].x);
        assert(a[i].y + 64 == b[i].y);
    }
}

static void generated_images(void) {
    Game first = {0}, again = {0}, other = {0};
    assert(game_load("demos/default", GAME_HOST, &first));
    assert(texture_count(first.textures) == 7);
    assert(!texture_find(first.textures, "grain"));
    assert(!texture_binding(first.textures, TEXTURE_SKY));
    assert(game_load("demos/default", GAME_HOST, &again) &&
           game_load("demos/default", GAME_HOST, &other));
    // These seeds differ below the precision of Lua numbers.
    assert(game_start_world(&first, UINT64_MAX));
    assert(game_start_world(&again, UINT64_MAX));
    assert(game_start_world(&other, UINT64_MAX - 1));
    for (TextureId id = 1; id <= TEXTURE_WORLD_LAST; ++id) {
        const Texture *a = texture_get(first.textures, texture_binding(first.textures, id));
        const Texture *b = texture_get(again.textures, texture_binding(again.textures, id));
        const Texture *c = texture_get(other.textures, texture_binding(other.textures, id));
        assert(a && b && c && a->width == b->width && a->height == b->height);
        assert(a->width == c->width && a->height == c->height);
        size_t count = a->width * a->height;
        assert(!memcmp(a->pixels, b->pixels, count));
        bool procedural = (id >= TEXTURE_SKY && id <= TEXTURE_SKY_LAST) || id >= TEXTURE_FLASH;
        assert((memcmp(a->pixels, c->pixels, count) != 0) == procedural);
    }
    // The top tile row contains only stars. Check the child seed and signed
    // panorama coordinates on both sides of every tile boundary.
    uint64_t stars = seed_word(seed_word(seed_word(UINT64_MAX, 4), 0), 4);
    for (int col = 0; col < SKY_COLS; ++col) {
        const Texture *tile =
            texture_get(first.textures, texture_binding(first.textures, TEXTURE_SKY + col));
        assert(tile->width == SKY_TILE && tile->height == SKY_TILE);
        for (int y = 0; y < SKY_TILE; ++y)
            for (int x = 0; x < SKY_TILE; ++x) {
                uint64_t draw = seed_xy(stars, col * SKY_TILE + x, y - SKY_ORIGIN);
                assert(tile->pixels[y * SKY_TILE + x] == (draw % 367 ? 0 : SKY_STAR));
            }
    }
    game_close(&other);
    game_close(&again);
    game_close(&first);
}

static void stencils(void) {
    assert(!texture_resolve(demo_textures(), texture_ref(demo_id(TEXTURE_HOUSE), 0)) &&
           !demo_spray(0, 0));
    assert(texture_resolve(demo_textures(), texture_ref(demo_id(TEXTURE_HOUSE), 19)) == '#' &&
           demo_spray(1, 0) == 'P');
    for (int y = 0; y < HOUSE_H; ++y)
        for (int x = 0; x < HOUSE_W; ++x) {
            uint8_t ink = texture_resolve(demo_textures(),
                                          texture_ref(demo_id(TEXTURE_HOUSE), y * HOUSE_W + x));
            assert(!ink || texture_color(ink));
        }
    for (int y = 0; y < SPRAY_H; ++y)
        for (int x = 0; x < SPRAY_W; ++x) {
            uint8_t ink = demo_spray(x, y);
            assert(!ink || texture_color(ink));
        }
}

static void image_ink(void) {
    // Address the last pixel of a maximum-size private image without allocating it.
    assert(texture_offset(65535, 65535, 65534, 65534, 65535, 65535) == (size_t)65535 * 65535 - 1);
    TextureCatalog *catalog = texture_create();
    assert(catalog);
    for (unsigned i = 0; i <= UINT8_MAX; ++i) {
        TextureId id = TEXTURE_WORLD_LAST + 1 + i;
        const uint8_t pixels[] = {0, 'J', 0, i};
        bool allowed = !i || (i > ARROW_LAST_INK && texture_color(i));
        Texture *private_image = texture_image(2, 2, pixels, sizeof pixels);
        assert((private_image != NULL) == allowed);
        texture_release(private_image);
        assert(texture_register(catalog, id, "ink", 2, 2, pixels, sizeof pixels) == allowed);
        if (allowed) {
            assert(texture_resolve(catalog, texture_ref(id, 3)) == i);
            assert(texture_retire(catalog, id));
        } else {
            assert(!texture_get(catalog, id) && !texture_find(catalog, "ink"));
        }
    }
    texture_destroy(catalog);
}

static void catalog(void) {
    TextureId decoded;
    Game game = {0};
    assert(game_load("demos/default", GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    TextureCatalog *host = game.textures, *client = texture_create();
    assert(host && client && !texture_at(client, 0));
    assert(!texture_find(client, "fir") && texture_find(host, "fir") == demo_id(TEXTURE_FIR));
    assert(!texture_find(host, "Fir") && !texture_get(host, 0));
    assert(texture_resolve(client, BRUSH_INK) == BRUSH_INK);
    assert(!texture_resolve(client, texture_ref(demo_id(TEXTURE_FIR), 12)));
    uint8_t *data = malloc(TEXTURE_BYTES);
    assert(data);
    for (size_t j = 0; j < texture_count(host); ++j) {
        const Texture *image = texture_at(host, j);
        TextureId id = image->id;
        assert(image);
        assert(texture_find(host, image->name) == id);
        size_t n = texture_encode(image, data, TEXTURE_BYTES);
        assert(n && n == texture_encoded_size(image) && !texture_encode(image, data, n - 1));
        assert(texture_decode(client, data, n, &decoded, 1) &&
               texture_decode(client, data, n, &decoded, 1));
        assert(decoded == id && texture_find(client, image->name) == id);
        for (int i = 0; i < image->width * image->height; ++i) {
            Texel ref = texture_ref(id, i);
            assert(texture_id(ref) == id);
            assert(texture_resolve(client, ref) == image->pixels[i]);
        }
        assert(!texture_resolve(client, texture_ref(id, UINT16_MAX)));
    }
    assert(texture_resolve(client, texture_ref(demo_id(TEXTURE_GRAIN), 0)) == GRAIN_EDGE);
    assert(texture_resolve(client, texture_ref(demo_id(TEXTURE_GRAIN), 2 * 16 + 2)) == GRAIN_LIGHT);
    const Texture *robe = texture_get(client, demo_id(TEXTURE_ROBE));
    assert(robe && robe->width == 11 && robe->height == 12);
    assert(!robe->pixels[0] && robe->pixels[2] == '#' && robe->pixels[13] == 'C');
    assert(robe->pixels[24] == ROBE_GOLD && robe->pixels[29] == 'S');
    const Texture *sun = texture_get(client, demo_id(TEXTURE_SKY + SKY_COLS + 1));
    assert(sun && sun->width == SKY_TILE && sun->height == SKY_TILE);
    assert(sun->pixels[(SKY_ORIGIN + 160 - SKY_TILE) * SKY_TILE + 429 - SKY_TILE] == SKY_SUN);
    // Images other than the repeating grain scale to the original mask.
    assert(texture_prop_mode(demo_textures(), sun->id, 1, 1, 2, 2, false) ==
           texture_ref(sun->id, 180 * SKY_TILE + 180));
    assert(texture_prop_mode(demo_textures(), UINT16_MAX, 1, 1, 2, 2, false) ==
           texture_ref(UINT16_MAX, 3));
    assert(texture_resolve(client, texture_ref(demo_id(TEXTURE_FIR), 12)) == 'g');
    assert(texture_resolve(client, texture_ref(demo_id(TEXTURE_HOUSE), 19)) == '#');

    // Sparse, server-assigned ID. Source storage may be reused immediately.
    TextureId id = 12345;
    uint8_t source[] = {'J', 0, 'b', 'W'};
    assert(!texture_register(host, 0, "zero", 2, 2, source, 4));
    assert(!texture_register(host, id, "fir", 2, 2, source, 4));
    assert(!texture_register(host, id, "", 2, 2, source, 4));
    assert(!texture_register(host, id, "small", 2, 2, source, 3));
    assert(!texture_register(host, id, "overflow", UINT16_MAX, UINT16_MAX, source, 4));
    assert(texture_register(host, id, "moss", 2, 2, source, 4));
    assert(!texture_register(host, id, "other", 2, 2, source, 4));
    source[3] = 0;
    const Texture *image = texture_get(host, id);
    size_t size = texture_encode(image, data, TEXTURE_BYTES);
    assert(size == 15 && data[0] == 0x39 && data[1] == 0x30);
    assert(data[2] == 2 && !data[3] && data[4] == 2 && !data[5] && data[6] == 4);
    for (size_t n = 0; n < size; ++n)
        assert(!texture_decode(client, data, n, &decoded, 1));
    assert(!texture_decode(client, data, size + 1, &decoded, 1));
    const struct {
        int offset;
        uint8_t byte;
    } corrupt[] = {{2, 0}, {5, 255}, {6, 64}, {7, 0}, {11, LOADING_INK}, {14, '.'}};
    for (size_t i = 0; i < sizeof corrupt / sizeof corrupt[0]; ++i) {
        uint8_t *at = data + corrupt[i].offset;
        uint8_t saved = *at;
        *at = corrupt[i].byte;
        assert(!texture_decode(client, data, size, &decoded, 1));
        assert(!texture_get(client, id) && !texture_find(client, "moss"));
        *at = saved;
    }
    assert(texture_decode(client, data, size, &decoded, 1));
    data[size - 1] = 'b';
    assert(!texture_decode(client, data, size, &decoded, 1));
    assert(texture_find(client, "moss") == id);
    assert(texture_resolve(client, texture_ref(id, 3)) == 'W');
    assert(!texture_resolve(client, texture_ref(id, 4)));
    texture_destroy(client);
    game_close(&game);
    free(data);
}

// A bad suffix must roll back even a fixed slot, without retiring its ID
// or removing a pre-existing image encountered in the middle of the batch.
static void batches(void) {
    TextureCatalog *catalog = texture_create();
    const uint8_t ink = 'P';
    assert(catalog && texture_register(catalog, 101, "scene-24", 1, 1, &ink, 1));
    const Texture *prior = texture_get(catalog, 101);
    unsigned revision = texture_revision(catalog);
    // clang-format off
    uint8_t data[] = {
        TEXTURE_FIR, 0, 1, 0, 1, 0, 3, 'f', 'i', 'r', 'g',
        101, 0, 1, 0, 1, 0, 8, 's', 'c', 'e', 'n', 'e', '-', '2', '4', 'P',
        102, 0, 1, 0, 1, 0, 9, 's', 'c', 'e', 'n', 'e', '-', '2', '2', '2', 'J',
        255, 255, 1, 0, 1, 0, 3, 'e', 'n', 'd', 'b',
    };
    // clang-format on
    TextureId ids[4];
    enum { LAST = sizeof data - 11 };
    assert(!texture_decode(catalog, data, sizeof data, ids, 3));
    assert(!texture_decode(catalog, data, sizeof data - 1, ids, 4));
    data[sizeof data - 1] = LOADING_INK;
    assert(!texture_decode(catalog, data, sizeof data, ids, 4));
    data[sizeof data - 1] = 'b';
    data[LAST + 1] = 0;
    for (int id = 101; id <= 102; ++id) {
        data[LAST] = id;
        assert(!texture_decode(catalog, data, sizeof data, ids, 4));
    }
    data[LAST] = data[LAST + 1] = 255;
    memcpy(data + LAST + 7, "fir", 3);
    assert(!texture_decode(catalog, data, sizeof data, ids, 4));
    assert(texture_revision(catalog) == revision);
    assert(texture_at(catalog, 0) == prior && !texture_at(catalog, 1));
    assert(texture_find(catalog, "scene-24") == 101 && !texture_find(catalog, "scene-222"));
    assert(!texture_marked(texture_live(catalog), TEXTURE_FIR));
    assert(texture_next_word(texture_live(catalog), 0) == 101 / 64);
    assert(texture_next_word(texture_live(catalog), 2) == TEXTURE_WORDS);
    assert(!texture_marked(texture_retired(catalog), 102));
    memcpy(data + LAST + 7, "end", 3);
    for (int i = 0; i < 2; ++i) {
        assert(texture_decode(catalog, data, sizeof data, ids, 4) == 4);
        assert(ids[0] == TEXTURE_FIR && ids[1] == 101 && ids[2] == 102 && ids[3] == UINT16_MAX);
        assert(texture_revision(catalog) == revision + 3 && texture_get(catalog, 101) == prior);
        for (int j = 0; j < 4; ++j)
            assert(texture_marked(texture_live(catalog), ids[j]));
    }
    assert(texture_retire(catalog, 102) && !texture_marked(texture_live(catalog), 102));
    assert(!texture_decode(catalog, data, sizeof data, ids, 4));
    texture_destroy(catalog);
}

static void retirements(void) {
    Game game = {0};
    assert(game_load("demos/default", GAME_HOST, &game));
    TextureCatalog *catalog = game.textures;
    assert(catalog);
    const uint8_t ink = 'J';
    assert(texture_register(catalog, 257, "first", 1, 1, &ink, 1));
    assert(texture_register(catalog, UINT16_MAX, "last", 1, 1, &ink, 1));
    unsigned revision = texture_revision(catalog);
    const uint8_t valid[] = {1, 1, 255, 255};
    assert(!texture_decode_retirements(catalog, valid, 0));
    assert(!texture_decode_retirements(catalog, valid, 3));
    const uint8_t invalid[][4] = {
        {0, 0, 1, 1}, {TEXTURE_HOUSE, 0, 0, 1}, {1, 1, 1, 1}, {255, 255, 1, 1}, {1, 1, 2, 1}};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        assert(!texture_decode_retirements(catalog, invalid[i], sizeof invalid[i]));
        assert(texture_revision(catalog) == revision);
        assert(texture_get(catalog, 257) && texture_get(catalog, UINT16_MAX));
    }
    assert(texture_decode_retirements(catalog, valid, sizeof valid));
    assert(!texture_find(catalog, "first") && !texture_find(catalog, "last"));
    assert(texture_get(catalog, demo_id(TEXTURE_HOUSE)));
    const uint8_t house[] = {demo_id(TEXTURE_HOUSE), 0};
    assert(texture_decode_retirements(catalog, house, sizeof house));
    assert(!texture_get(catalog, demo_id(TEXTURE_HOUSE)));
    game_close(&game);
}

static void limits(void) {
    TextureId decoded;
    TextureCatalog *catalog = texture_create();
    uint8_t *pixels = calloc(TEXTURE_PIXELS, 1), *data = malloc(TEXTURE_BYTES);
    assert(catalog && pixels && data);
    pixels[UINT16_MAX] = 'g';
    char name[TEXTURE_NAME + 2];
    memset(name, 'a', sizeof name);
    name[TEXTURE_NAME + 1] = 0;
    assert(!texture_register(catalog, UINT16_MAX, name, 256, 256, pixels, TEXTURE_PIXELS));
    name[TEXTURE_NAME] = 0;
    assert(texture_register(catalog, UINT16_MAX, name, 256, 256, pixels, TEXTURE_PIXELS));
    const Texture *last = texture_get(catalog, UINT16_MAX);
    assert(texture_encoded_size(last) == TEXTURE_BYTES);
    assert(texture_encode(last, data, TEXTURE_BYTES) == TEXTURE_BYTES);
    assert(texture_decode(catalog, data, TEXTURE_BYTES, &decoded, 1));
    assert(texture_resolve(catalog, UINT32_MAX) == 'g');
    for (int i = 1; i < TEXTURE_LIMIT; ++i) {
        snprintf(name, sizeof name, "image-%d", i);
        assert(texture_register(catalog, i, name, 1, 1, pixels, 1));
    }
    assert(!texture_register(catalog, TEXTURE_LIMIT, "full", 1, 1, pixels, 1));
    assert(texture_get(catalog, UINT16_MAX) == last);
    assert(texture_retire(catalog, UINT16_MAX));
    assert(!texture_get(catalog, UINT16_MAX) && !texture_resolve(catalog, UINT32_MAX));
    assert(!texture_decode(catalog, data, TEXTURE_BYTES, &decoded, 1));
    // One free slot cannot accommodate a pair. The first ID remains reusable.
    const uint8_t pair[] = {0, 16, 1, 0, 1, 0, 1, 'x', 'P', 1, 16, 1, 0, 1, 0, 1, 'y', 'J'};
    TextureId ids[2];
    assert(!texture_decode(catalog, pair, sizeof pair, ids, 2));
    assert(!texture_find(catalog, "x") && !texture_marked(texture_live(catalog), TEXTURE_LIMIT));
    assert(texture_register(catalog, TEXTURE_LIMIT, "full", 1, 1, pixels, 1));
    assert(texture_at(catalog, TEXTURE_LIMIT - 1)->id == TEXTURE_LIMIT);
    texture_destroy(catalog);
    free(pixels);
    free(data);
}

// These names share a hash bucket. Retire the middle entry, then the
// head, while holding a reference to the image that moves into the gap.
static void collisions(void) {
    TextureCatalog *catalog = texture_create();
    assert(catalog);
    const uint8_t pixel = 'J';
    assert(texture_register(catalog, 101, "scene-24", 1, 1, &pixel, 1));
    assert(texture_register(catalog, 102, "scene-222", 1, 1, &pixel, 1));
    assert(texture_register(catalog, 103, "scene-378", 1, 1, &pixel, 1));
    const Texture *last = texture_get(catalog, 103);
    assert(last && texture_retire(catalog, 102));
    assert(!texture_find(catalog, "scene-222"));
    assert(texture_find(catalog, "scene-378") == 103 && texture_at(catalog, 1) == last);
    assert(texture_find(catalog, "scene-24") == 101);
    assert(texture_retire(catalog, 103));
    assert(texture_find(catalog, "scene-24") == 101);
    assert(texture_register(catalog, 104, "scene-222", 1, 1, &pixel, 1));
    assert(texture_retire(catalog, 101));
    assert(texture_find(catalog, "scene-222") == 104);
    assert(!texture_at(catalog, 1));
    texture_destroy(catalog);
}

// Replace a scene a few images at a time. Each new scene reuses names, and
// delayed references to an earlier scene must never pick up its replacement.
static void scenes(void) {
    enum { ACTIVE = 2000 };
    Game game = {0};
    assert(game_load("demos/default", GAME_HOST, &game));
    assert(game_start_world(&game, ROOM_SEED));
    TextureCatalog *catalog = game.textures;
    assert(catalog);
    const Texture *house = texture_get(catalog, demo_id(TEXTURE_HOUSE));
    assert(house);
    assert(!texture_retire(catalog, 0) && !texture_retire(catalog, UINT16_MAX));
    int initial = texture_count(catalog);
    TextureId live[ACTIVE] = {0};
    for (int i = 0; i < UINT16_MAX - initial - TEXTURE_DYNAMIC_COUNT; ++i) {
        int slot = i % ACTIVE;
        TextureId id = texture_next_id(catalog);
        assert(id && !texture_dynamic(id));
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "scene-%d", slot);
        const uint8_t ink = id % 3 ? 'J' : 'P';
        TextureId old = live[slot];
        if (old) {
            assert(texture_find(catalog, name) == old);
            assert(!texture_register(catalog, id, name, 1, 1, &ink, 1));
            assert(texture_retire(catalog, old) && !texture_retire(catalog, old));
            assert(!texture_find(catalog, name) && !texture_get(catalog, old));
            assert(!texture_register(catalog, old, name, 1, 1, &ink, 1));
        }
        assert(texture_register(catalog, id, name, 1, 1, &ink, 1));
        live[slot] = id;
        assert(texture_find(catalog, name) == id);
        assert(texture_resolve(catalog, texture_ref(id, 0)) == ink);
        if (old)
            assert(!texture_resolve(catalog, texture_ref(old, 0)));
    }
    for (int i = 0; i < initial + ACTIVE; ++i) {
        const Texture *image = texture_at(catalog, i);
        assert(image && texture_get(catalog, image->id) == image);
        assert(texture_find(catalog, image->name) == image->id);
    }
    assert(!texture_at(catalog, initial + ACTIVE));
    for (int i = 0; i < ACTIVE; ++i)
        assert(texture_retire(catalog, live[i]));
    assert(!texture_at(catalog, initial));
    assert(texture_get(catalog, demo_id(TEXTURE_HOUSE)) == house);
    assert(!texture_next_id(catalog));
    game_close(&game);
}

int main(void) {
    generated_images();
    sparse_ids();
    image_ink();
    catalog();
    batches();
    retirements();
    limits();
    collisions();
    scenes();
    flash();
    splatter();
    shifted_splatter();
    stencils();
    return 0;
}
