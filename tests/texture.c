#include "texture.h"
#include "builtin.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void ridge(void) {
    // A ridge slopes at most two cells per column, plus up to three cells
    // of surface noise. The last and first columns are neighbors too.
    for (int layer = 0; layer < SKY_LAYERS; ++layer) {
        int previous = builtin_ridge(SKY_W - 1, layer);
        for (int x = 0; x < SKY_W; ++x) {
            int height = builtin_ridge(x, layer);
            assert(abs(height - previous) <= 5);
            previous = height;
        }
    }
}

static void flash(void) {
    assert(texture_flash(0, 0, 0) == FLASH_WHITE);
    assert(texture_flash(0, 0, 10) == FLASH_GOLD);
    assert(texture_flash(0, 0, 12) == FLASH_ORANGE);
    assert(!texture_flash(0, 0, FLASH_TICKS - 1));

    for (int age = 0; age < FLASH_TICKS; age += 2)
        for (int y = -FLASH_RADIUS; y <= FLASH_RADIUS; ++y)
            for (int x = -FLASH_RADIUS; x <= FLASH_RADIUS; ++x) {
                uint8_t ink = texture_flash(x, y, age);
                assert(ink == texture_flash(x, y, age + 1));
                assert(!ink || (ink >= FLASH_DARK && ink <= FLASH_WHITE && texture_color(ink)));
            }
}

static void splatter(void) {
    enum { WIDTH = 9, HEIGHT = 7 };
    const StainPixel hits[] = {
        {0, 0}, {WIDTH - 1, 0}, {0, HEIGHT - 1}, {WIDTH - 1, HEIGHT - 1}, {WIDTH / 2, HEIGHT / 2}};
    StainPixel pixels[STAIN_PIXELS];
    assert(texture_splatter(0, 0, 1, 1, pixels) == 0);
    for (size_t i = 0; i < sizeof hits / sizeof hits[0]; ++i) {
        StainPixel hit = hits[i];
        int count = texture_splatter(hit.x, hit.y, WIDTH, HEIGHT, pixels);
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

static void stencils(void) {
    assert(!builtin_texel(texture_ref(TEXTURE_HOUSE, 0)) && !builtin_spray(0, 0));
    assert(builtin_texel(texture_ref(TEXTURE_HOUSE, 19)) == '#' && builtin_spray(1, 0) == 'P');
    for (int y = 0; y < HOUSE_H; ++y)
        for (int x = 0; x < HOUSE_W; ++x) {
            uint8_t ink = builtin_texel(texture_ref(TEXTURE_HOUSE, y * HOUSE_W + x));
            assert(!ink || texture_color(ink));
        }
    for (int y = 0; y < SPRAY_H; ++y)
        for (int x = 0; x < SPRAY_W; ++x) {
            uint8_t ink = builtin_spray(x, y);
            assert(!ink || texture_color(ink));
        }
}

static void catalog(void) {
    TextureCatalog *host = builtin_catalog(), *client = texture_create();
    assert(host && client && !texture_at(client, 0));
    assert(!texture_find(client, "fir") && texture_find(host, "fir") == TEXTURE_FIR);
    assert(!texture_find(host, "Fir") && !texture_get(host, 0));
    assert(texture_resolve(client, BRUSH_INK) == BRUSH_INK);
    assert(!texture_resolve(client, texture_ref(TEXTURE_FIR, 12)));
    uint8_t *data = malloc(TEXTURE_BYTES);
    assert(data);
    for (TextureId id = 1; id <= TEXTURE_BUILTINS; ++id) {
        const Texture *image = texture_get(host, id);
        assert(image && texture_at(host, id - 1) == image);
        assert(texture_find(host, image->name) == id);
        size_t n = texture_encode(image, data, TEXTURE_BYTES);
        assert(n && !texture_encode(image, data, n - 1));
        assert(texture_decode(client, data, n) && texture_decode(client, data, n));
        assert(texture_find(client, image->name) == id);
        for (int i = 0; i < image->width * image->height; ++i) {
            Texel ref = texture_ref(id, i);
            assert(texture_id(ref) == id);
            assert(texture_resolve(client, ref) == image->pixels[i]);
            if (id < TEXTURE_SKY)
                assert(image->pixels[i] == builtin_texel(ref));
        }
        assert(!texture_resolve(client, texture_ref(id, UINT16_MAX)));
    }
    assert(texture_resolve(client, texture_ref(TEXTURE_GRAIN, 0)) == GRAIN_EDGE);
    assert(texture_resolve(client, texture_ref(TEXTURE_GRAIN, 2 * 16 + 2)) == GRAIN_LIGHT);
    const Texture *sun = texture_get(client, TEXTURE_SKY + SKY_COLS + 1);
    assert(sun && sun->width == SKY_TILE && sun->height == SKY_TILE);
    assert(sun->pixels[(SKY_ORIGIN + 160 - SKY_TILE) * SKY_TILE + 429 - SKY_TILE] == SKY_SUN);
    // All built-ins except the repeating grain scale to the original mask.
    assert(builtin_prop(sun->id, 1, 1, 2, 2) == texture_ref(sun->id, 180 * SKY_TILE + 180));
    assert(builtin_prop(TEXTURE_BUILTINS + 1, 1, 1, 2, 2) == texture_ref(TEXTURE_BUILTINS + 1, 3));
    assert(texture_resolve(client, texture_ref(TEXTURE_FIR, 12)) == 'g');
    assert(texture_resolve(client, texture_ref(TEXTURE_HOUSE, 19)) == '#');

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
        assert(!texture_decode(client, data, n));
    assert(!texture_decode(client, data, size + 1));
    const struct {
        int offset;
        uint8_t byte;
    } corrupt[] = {{2, 0}, {5, 255}, {6, 64}, {7, 0}, {11, LOADING_INK}, {14, '.'}};
    for (size_t i = 0; i < sizeof corrupt / sizeof corrupt[0]; ++i) {
        uint8_t *at = data + corrupt[i].offset;
        uint8_t saved = *at;
        *at = corrupt[i].byte;
        assert(!texture_decode(client, data, size));
        assert(!texture_get(client, id) && !texture_find(client, "moss"));
        *at = saved;
    }
    assert(texture_decode(client, data, size));
    data[size - 1] = 'b';
    assert(!texture_decode(client, data, size));
    assert(texture_find(client, "moss") == id);
    assert(texture_resolve(client, texture_ref(id, 3)) == 'W');
    assert(!texture_resolve(client, texture_ref(id, 4)));
    texture_destroy(client);
    texture_destroy(host);
    free(data);
}

static void retirements(void) {
    TextureCatalog *catalog = builtin_catalog();
    assert(catalog);
    const uint8_t ink = 'J';
    assert(texture_register(catalog, 257, "first", 1, 1, &ink, 1));
    assert(texture_register(catalog, UINT16_MAX, "last", 1, 1, &ink, 1));
    unsigned revision = texture_revision(catalog);
    const uint8_t valid[] = {1, 1, 255, 255};
    assert(!texture_decode_retirements(catalog, valid, 0));
    assert(!texture_decode_retirements(catalog, valid, 3));
    const uint8_t invalid[][4] = {
        {0, 0, 1, 1}, {TEXTURE_HOUSE, 0, 1, 1}, {1, 1, 1, 1}, {255, 255, 1, 1}, {1, 1, 2, 1}};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        assert(!texture_decode_retirements(catalog, invalid[i], sizeof invalid[i]));
        assert(texture_revision(catalog) == revision);
        assert(texture_get(catalog, 257) && texture_get(catalog, UINT16_MAX));
    }
    assert(texture_decode_retirements(catalog, valid, sizeof valid));
    assert(!texture_find(catalog, "first") && !texture_find(catalog, "last"));
    assert(texture_get(catalog, TEXTURE_HOUSE));
    texture_destroy(catalog);
}

static void limits(void) {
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
    assert(texture_encode(last, data, TEXTURE_BYTES) == TEXTURE_BYTES);
    assert(texture_decode(catalog, data, TEXTURE_BYTES));
    assert(texture_resolve(catalog, UINT32_MAX) == 'g');
    for (int i = 1; i < TEXTURE_LIMIT; ++i) {
        snprintf(name, sizeof name, "image-%d", i);
        assert(texture_register(catalog, i, name, 1, 1, pixels, 1));
    }
    assert(!texture_register(catalog, TEXTURE_LIMIT, "full", 1, 1, pixels, 1));
    assert(texture_get(catalog, UINT16_MAX) == last);
    assert(texture_retire(catalog, UINT16_MAX));
    assert(!texture_get(catalog, UINT16_MAX) && !texture_resolve(catalog, UINT32_MAX));
    assert(!texture_decode(catalog, data, TEXTURE_BYTES));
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
    TextureCatalog *catalog = builtin_catalog();
    assert(catalog);
    const Texture *house = texture_get(catalog, TEXTURE_HOUSE);
    assert(house && !texture_retire(catalog, TEXTURE_HOUSE));
    assert(!texture_retire(catalog, 0) && !texture_retire(catalog, UINT16_MAX));
    for (int id = TEXTURE_BUILTINS + 1; id <= UINT16_MAX; ++id) {
        int slot = (id - TEXTURE_BUILTINS - 1) % ACTIVE;
        char name[TEXTURE_NAME + 1];
        snprintf(name, sizeof name, "scene-%d", slot);
        const uint8_t ink = id % 3 ? 'J' : 'P';
        if (id > TEXTURE_BUILTINS + ACTIVE) {
            TextureId old = id - ACTIVE;
            assert(texture_find(catalog, name) == old);
            assert(!texture_register(catalog, id, name, 1, 1, &ink, 1));
            assert(texture_retire(catalog, old) && !texture_retire(catalog, old));
            assert(!texture_find(catalog, name) && !texture_get(catalog, old));
            assert(!texture_register(catalog, old, name, 1, 1, &ink, 1));
        }
        assert(texture_register(catalog, id, name, 1, 1, &ink, 1));
        assert(texture_find(catalog, name) == id);
        assert(texture_resolve(catalog, texture_ref(id, 0)) == ink);
        if (id > TEXTURE_BUILTINS + ACTIVE)
            assert(!texture_resolve(catalog, texture_ref(id - ACTIVE, 0)));
    }
    for (int i = 0; i < TEXTURE_BUILTINS + ACTIVE; ++i) {
        const Texture *image = texture_at(catalog, i);
        assert(image && texture_get(catalog, image->id) == image);
        assert(texture_find(catalog, image->name) == image->id);
    }
    assert(!texture_at(catalog, TEXTURE_BUILTINS + ACTIVE));
    for (int id = UINT16_MAX; id > UINT16_MAX - ACTIVE; --id)
        assert(texture_retire(catalog, id));
    assert(!texture_at(catalog, TEXTURE_BUILTINS));
    assert(texture_get(catalog, TEXTURE_HOUSE) == house);
    texture_destroy(catalog);
}

int main(void) {
    catalog();
    retirements();
    limits();
    collisions();
    scenes();
    ridge();
    flash();
    splatter();
    stencils();
    return 0;
}
