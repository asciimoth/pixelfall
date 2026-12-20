#include "texture.h"
#include "frame.h"

#include <stdlib.h>
#include <string.h>

static const uint32_t palette[256] = {
    ['#'] = 0x211c33,           ['B'] = 0x46283c,          ['w'] = 0x824038,
    ['b'] = 0xc36a40,           ['r'] = 0x7e293d,          ['R'] = 0xa4373e,
    ['o'] = 0xde5140,           ['a'] = 0xff824a,          ['h'] = 0xffbd68,
    ['Y'] = 0xfff6b0,           ['G'] = 0xffb338,          ['p'] = 0xf6cd96,
    ['s'] = 0xc3866c,           ['t'] = 0xffe5ac,          ['l'] = 0xadb6cc,
    ['m'] = 0x717697,           ['d'] = 0x444263,          ['v'] = 0x235454,
    ['V'] = 0x428269,           ['g'] = 0x96c766,          ['S'] = 0xe1faff,
    ['M'] = 0x85acc9,           ['D'] = 0x475775,          ['W'] = 0xe99542,
    ['P'] = 0xff2685,           ['L'] = 0xff9aca,          ['X'] = 0xc90869,
    [BRUSH_INK] = BRUSH_RGB,    ['N'] = 0x162f42,          ['f'] = 0x50b580,
    ['J'] = 0x89df91,           [BLOOD_INK] = 0xb01031,    [BLOOD_EDGE] = 0x790e29,
    [FLASH_DARK] = 0x48314c,    [FLASH_SMOKE] = 0x86516a,  [FLASH_RED] = 0xe13436,
    [FLASH_ORANGE] = 0xff7021,  [FLASH_GOLD] = 0xffcf39,   [FLASH_WHITE] = 0xfffee1,
    [ARROW_FEATHER] = 0xffe5ac, [ARROW_SHAFT] = 0xc36a40,  [ARROW_EDGE] = 0xadb6cc,
    [ARROW_POINT] = 0xe1faff,   [ARROW_FLAME] = 0xff7823,  [GRAIN_EDGE] = 0x864134,
    [GRAIN_LIGHT] = 0xffdf96,   [GRAIN_DARK] = 0xc76a39,   [GRAIN_GOLD] = 0xe68a48,
    [SKY_STAR] = 0xd4c4db,      [SKY_SUN] = 0xffdfa1,      [SKY_HILL] = 0x655479,
    [SKY_HILL + 1] = 0x3e4266,  [SKY_HILL + 2] = 0x222e50, [SKY_HILL + 3] = 0x18213b,
    [SKY_HILL + 4] = 0x11192c,
};

uint32_t texture_color(uint8_t texel) {
    return palette[texel];
}

uint8_t texture_flash(int x, int y, int age) {
    // Hold each cel for two ticks. A bright core breaks into a ring of
    // individually cooling puffs, leaving the crater visible through the gaps.
    int t = age / 2, d2 = x * x + y * y;
    unsigned noise = texture_noise((x + FLASH_RADIUS) / 2, (y + FLASH_RADIUS) / 2);
    int edge = d2 + (int)(noise % 85) - 42;
    int radius = t < 3 ? 11 + 6 * t : 35 - 4 * t;
    if (radius > 0 && edge < radius * radius)
        return edge < radius * radius / 2 && t < 5 ? FLASH_WHITE
               : t < 6                             ? FLASH_GOLD
                                                   : FLASH_ORANGE;
    int wave = 15 + t * 4;
    if (t < 8 && d2 >= wave * wave && d2 < (wave + 2) * (wave + 2) && noise % 8 >= (unsigned)t)
        return t < 4 ? FLASH_WHITE : FLASH_GOLD;

    static const int rays[][2] = {{10, 0},  {9, 4},  {7, 7},   {4, 9},   {0, 10},  {-4, 9},
                                  {-7, 7},  {-9, 4}, {-10, 0}, {-9, -4}, {-7, -7}, {-4, -9},
                                  {0, -10}, {4, -9}, {7, -7},  {9, -4}};
    uint8_t ink = 0;
    for (int i = 0; i < 16; ++i) {
        int a = rays[i][0], b = rays[i][1];
        int along = (a * x + b * y) / 10, across = (a * y - b * x) / 10;
        int reach = 10 + 5 * t + i * 7 % 11;
        if (t < 8 && along > reach - 12 && along <= reach && across * across <= (reach - along) / 4)
            return t < 3 ? FLASH_WHITE : FLASH_GOLD;
        int phase = t + (i * 7 % 5);
        int r = (t < 3 ? 4 + 3 * t : 15 - phase) + (i % 3);
        if (r <= 0)
            continue;
        int distance = (t < 4 ? 7 + t * 4 : 21 + t / 2) + i * 3 % 7;
        int u = x - a * distance / 10, v = y - b * distance / 10 + t * t / 16;
        int q = u * u + v * v + (int)(noise % 13) - 6;
        if (q >= r * r)
            continue;
        bool hot = q * 2 < r * r;
        uint8_t color = phase < 7    ? (hot ? FLASH_GOLD : FLASH_ORANGE)
                        : phase < 11 ? (hot ? FLASH_ORANGE : FLASH_RED)
                                     : (hot ? FLASH_SMOKE : FLASH_DARK);
        if (color > ink)
            ink = color;
    }
    return ink;
}

int texture_splatter(int x, int y, int width, int height, StainPixel pixels[STAIN_PIXELS]) {
    int count = 0;
    for (int b = y - STAIN_RADIUS; b <= y + STAIN_RADIUS; ++b) {
        if (b < 0 || b >= height)
            continue;
        for (int a = x - STAIN_RADIUS; a <= x + STAIN_RADIUS; ++a) {
            if (a < 0 || a >= width)
                continue;
            // Give each target pixel a fixed reach. Even overlapping hits
            // along a flat wall leave a ragged edge.
            unsigned distance2 = (a - x) * (a - x) + (b - y) * (b - y);
            if (distance2 && distance2 <= 1 + texture_noise(a, b) % 11)
                pixels[count++] = (StainPixel){a, b};
        }
    }
    return count;
}

// The direct index covers sparse 16-bit IDs. The dense list bounds both
// allocations and the cost of occasional name searches and enumeration.
struct TextureCatalog {
    Texture *by_id[UINT16_MAX + 1];
    Texture *images[TEXTURE_LIMIT];
    size_t count;
};

const Texture *texture_get(const TextureCatalog *catalog, TextureId id) {
    return catalog->by_id[id];
}

const Texture *texture_at(const TextureCatalog *catalog, size_t index) {
    return index < catalog->count ? catalog->images[index] : NULL;
}

TextureId texture_find(const TextureCatalog *catalog, const char *name) {
    for (size_t i = 0; i < catalog->count; ++i)
        if (!strcmp(catalog->images[i]->name, name))
            return catalog->images[i]->id;
    return 0;
}

uint8_t texture_resolve(const TextureCatalog *catalog, Texel texel) {
    TextureId id = texture_id(texel);
    if (!id)
        return texel <= UINT8_MAX ? texel : 0;
    const Texture *image = texture_get(catalog, id);
    unsigned offset = (uint16_t)texel;
    return image && offset < (unsigned)image->width * image->height ? image->pixels[offset] : 0;
}

bool texture_register(TextureCatalog *catalog, TextureId id, const char *name, uint16_t width,
                      uint16_t height, const uint8_t *pixels, size_t count) {
    if (!id || !name || !*name || strlen(name) > TEXTURE_NAME || !pixels || !count ||
        count > TEXTURE_PIXELS || count != (size_t)width * height ||
        catalog->count == TEXTURE_LIMIT || texture_get(catalog, id) || texture_find(catalog, name))
        return false;
    for (size_t i = 0; i < count; ++i) {
        uint8_t ink = pixels[i];
        if (ink && (ink <= ARROW_LAST_INK || !texture_color(ink)))
            return false;
    }
    Texture *image = malloc(sizeof *image + count);
    if (!image)
        return false;
    image->id = id;
    image->width = width;
    image->height = height;
    memcpy(image->name, name, strlen(name) + 1);
    memcpy(image->pixels, pixels, count);
    catalog->by_id[id] = image;
    catalog->images[catalog->count++] = image;
    return true;
}

TextureCatalog *texture_create(void) {
    return calloc(1, sizeof(TextureCatalog));
}

void texture_destroy(TextureCatalog *catalog) {
    if (catalog)
        for (size_t i = 0; i < catalog->count; ++i)
            free(catalog->images[i]);
    free(catalog);
}

size_t texture_encode(const Texture *image, uint8_t *out, size_t capacity) {
    size_t length = strlen(image->name);
    size_t count = (size_t)image->width * image->height;
    size_t size = 7 + length + count;
    if (capacity < size)
        return 0;
    frame_put(out, image->id, 2);
    frame_put(out + 2, image->width, 2);
    frame_put(out + 4, image->height, 2);
    out[6] = length;
    memcpy(out + 7, image->name, length);
    memcpy(out + 7 + length, image->pixels, count);
    return size;
}

bool texture_decode(TextureCatalog *catalog, const uint8_t *data, size_t size) {
    if (size < 7 || size > TEXTURE_BYTES)
        return false;
    TextureId id = frame_get(data, 2);
    uint16_t width = frame_get(data + 2, 2), height = frame_get(data + 4, 2);
    size_t length = data[6], count = (size_t)width * height;
    if (!length || length > TEXTURE_NAME || size - 7 < length || count != size - 7 - length ||
        memchr(data + 7, 0, length))
        return false;
    char name[TEXTURE_NAME + 1];
    memcpy(name, data + 7, length);
    name[length] = 0;
    const uint8_t *pixels = data + 7 + length;
    const Texture *old = texture_get(catalog, id);
    if (old)
        return width == old->width && height == old->height && !strcmp(name, old->name) &&
               !memcmp(pixels, old->pixels, count);
    return texture_register(catalog, id, name, width, height, pixels, count);
}
