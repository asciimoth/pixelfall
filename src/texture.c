#include "texture.h"
#include "seed.h"
#include "map_worker.h"
#include "prop.h"

#include <stdlib.h>
#include <string.h>

const uint32_t texture_palette[256] = {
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
    [SKY_HILL + 4] = 0x11192c,  [ROBE_PURPLE] = 0x814598,  [ROBE_GOLD] = 0xffbd52,
    [ROBE_WHITE] = 0xffffd9,
};

int texture_splatter(uint64_t seed, Origin origin, int x, int y, int width, int height,
                     StainPixel pixels[STAIN_PIXELS]) {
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
            if (distance2 &&
                distance2 <= 1 + seed_xy(seed, (uint32_t)origin.x + a, (uint32_t)origin.y + b) % 11)
                pixels[count++] = (StainPixel){a, b};
        }
    }
    return count;
}

// Keep the mutable name chains separate from borrowed, immutable images.
// Slots 1..count enumerate live images. Zero ends each bucket's chain.
typedef struct {
    TextureId id;
    uint16_t next;
} NameEntry;

struct TextureCatalog {
    TextureId bindings[TEXTURE_WORLD_LAST + 1];
    PropTool tools[TOOL_LAST_CUSTOM - TOOL_FIRST_CUSTOM + 1];
    PropDef projectile[2];
    WorldLayout layout;
    Presentation presentation;
    const struct MapSource *map;
    uint64_t rules;
    Texture *by_id[UINT16_MAX + 1];
    uint16_t by_name[TEXTURE_LIMIT];
    NameEntry entries[TEXTURE_LIMIT + 1];
    uint16_t count;
    unsigned revision, next_id;
    TextureSet live, retired;
    bool allowed[256]; // Image ink, including transparent pixels.
};

Texture *texture_image(uint16_t width, uint16_t height, const uint8_t *pixels, size_t count) {
    if (!pixels || !count || count > TEXTURE_PIXELS || count != (size_t)width * height)
        return NULL;
    // Accumulate the byte-sized texture_is_paint check. Early exit on
    // transparent pixels makes sparse silhouettes branch unpredictably.
    unsigned invalid = 0;
    for (size_t i = 0; i < count; ++i) {
        uint8_t ink = pixels[i];
        invalid |= (ink != 0) & ((ink <= ARROW_LAST_INK) | !texture_color(ink));
    }
    if (invalid)
        return NULL;
    Texture *image = malloc(sizeof *image + count);
    if (!image)
        return NULL;
    atomic_init(&image->owners, 1);
    image->id = 0;
    image->width = width;
    image->height = height;
    image->name_length = 0;
    image->name[0] = 0;
    memcpy(image->pixels, pixels, count);
    return image;
}

void texture_retain(const Texture *image) {
    if (image)
        atomic_fetch_add_explicit(&((Texture *)image)->owners, 1, memory_order_relaxed);
}

void texture_release(const Texture *image) {
    if (image &&
        atomic_fetch_sub_explicit(&((Texture *)image)->owners, 1, memory_order_acq_rel) == 1)
        free((Texture *)image);
}

bool texture_valid_presentation(Presentation v) {
    return (v.spray_w & 1) && (v.spray_h & 1) && v.spray_w <= 2 * MAX_RADIUS + 1 &&
           v.spray_h <= 2 * MAX_RADIUS + 1 && v.parallax_x >= 2 && v.parallax_y >= 2 &&
           v.flash_hold && v.flash_hold <= 8;
}

void texture_set_presentation(TextureCatalog *catalog, Presentation values) {
    catalog->presentation = values;
}

Presentation texture_presentation(const TextureCatalog *catalog) {
    return catalog ? catalog->presentation : (Presentation){SPRAY_W, SPRAY_H, 4, 2, FLASH_HOLD};
}

const WorldLayout *texture_layout(const TextureCatalog *c) {
    return c && c->layout.initial.width ? &c->layout : NULL;
}

void texture_set_layout(TextureCatalog *c, const WorldLayout *layout) {
    c->layout = *layout;
}

bool texture_bind(TextureCatalog *c, TextureId role, TextureId id) {
    if (!role || role > TEXTURE_WORLD_LAST || texture_dynamic(id))
        return false;
    c->bindings[role] = id;
    return true;
}

TextureId texture_binding(const TextureCatalog *c, TextureId role) {
    return c && role <= TEXTURE_WORLD_LAST ? c->bindings[role] : 0;
}

const PropTool *prop_binding(const TextureCatalog *c, Tool tool) {
    if (!c || !frame_places_prop(tool))
        return NULL;
    const PropTool *binding = &c->tools[tool - TOOL_FIRST_CUSTOM];
    return binding->count ? binding : NULL;
}

const PropDef *prop_tool_variant(const TextureCatalog *c, Tool tool, unsigned radius) {
    const PropTool *binding = prop_binding(c, tool);
    if (!binding || !radius || radius > MAX_RADIUS)
        return NULL;
    return &binding->variants[(radius > binding->count ? binding->count : radius) - 1];
}

const PropDef *prop_tool(const TextureCatalog *c, Tool tool) {
    return prop_tool_variant(c, tool, 1);
}

static void retain_prop(const PropDef *def) {
    texture_retain(def->image);
    texture_retain(def->mask);
}

static void release_prop(const PropDef *def) {
    texture_release(def->image);
    texture_release(def->mask);
}

const PropDef *prop_projectile(const TextureCatalog *c, bool burning) {
    return c && c->projectile[burning].speed ? &c->projectile[burning] : NULL;
}

bool prop_bind_projectile(TextureCatalog *c, const PropDef *def) {
    if (!def || !def->speed || prop_projectile(c, def->burning))
        return false;
    c->projectile[def->burning] = *def;
    retain_prop(def);
    return true;
}

bool prop_bind(TextureCatalog *c, Tool tool, const PropTool *binding) {
    if (!frame_places_prop(tool) || !binding->count || binding->count > MAX_RADIUS ||
        !binding->label[0] || prop_binding(c, tool))
        return false;
    c->tools[tool - TOOL_FIRST_CUSTOM] = *binding;
    for (unsigned i = 0; i < binding->count; ++i)
        retain_prop(&binding->variants[i]);
    return true;
}

bool texture_bind_tool(TextureCatalog *c, Tool tool, const PropDef *def, const char *name) {
    if (!name || !def || strlen(name) > PROP_LABEL)
        return false;
    PropTool binding = {.count = 1, .variants = {*def}};
    strcpy(binding.label, name);
    return prop_bind(c, tool, &binding);
}

const MapSource *map_source(const TextureCatalog *c) {
    return c ? c->map : NULL;
}

void texture_set_map(TextureCatalog *c, const MapSource *map) {
    c->map = map;
}

uint64_t texture_rules(const TextureCatalog *c) {
    return c ? c->rules : 0;
}
void texture_set_rules(TextureCatalog *c, uint64_t rules) {
    c->rules = rules;
}

size_t texture_count(const TextureCatalog *catalog) {
    return catalog->count;
}

TextureId texture_next_id(TextureCatalog *catalog) {
    while (catalog->next_id <= UINT16_MAX) {
        TextureId id = catalog->next_id;
        if (!texture_dynamic(id) && !texture_get(catalog, id) &&
            !texture_marked(&catalog->retired, id))
            return id;
        ++catalog->next_id;
    }
    return 0;
}

Texel texture_prop_mode(const TextureCatalog *catalog, TextureId id, int x, int y, int width,
                        int height, bool tile) {
    if (!id || texture_dynamic(id))
        return 0;
    const Texture *image = texture_get(catalog, id);
    if (!image)
        return texture_ref(id, y * width + x);
    if (tile)
        return texture_ref(id, x % image->width + y % image->height * image->width);
    return texture_ref(id, texture_offset(image->width, image->height, x, y, width, height));
}

const Texture *texture_get(const TextureCatalog *catalog, TextureId id) {
    return catalog ? catalog->by_id[id] : NULL;
}

const Texture *texture_at(const TextureCatalog *catalog, size_t index) {
    return index < catalog->count ? catalog->by_id[catalog->entries[index + 1].id] : NULL;
}

static unsigned name_bucket(const char *name) {
    uint32_t hash = 2166136261u;
    while (*name)
        hash = (hash ^ (uint8_t)*name++) * 16777619u;
    return hash % TEXTURE_LIMIT;
}

static TextureId find_in_bucket(const TextureCatalog *catalog, unsigned bucket, const char *name) {
    uint16_t slot = catalog->by_name[bucket];
    while (slot) {
        NameEntry entry = catalog->entries[slot];
        if (!strcmp(catalog->by_id[entry.id]->name, name))
            return entry.id;
        slot = entry.next;
    }
    return 0;
}

TextureId texture_find(const TextureCatalog *catalog, const char *name) {
    return find_in_bucket(catalog, name_bucket(name), name);
}

uint8_t texture_resolve(const TextureCatalog *catalog, Texel texel) {
    TextureId id = texture_id(texel);
    if (!id)
        return texel <= UINT8_MAX || texture_is_paint(texel ^ OVERLAY_INK) ? (uint8_t)texel : 0;
    const Texture *image = texture_get(catalog, id);
    unsigned offset = (uint16_t)texel;
    return image && offset < (unsigned)image->width * image->height ? image->pixels[offset] : 0;
}

bool texture_register(TextureCatalog *catalog, TextureId id, const char *name, uint16_t width,
                      uint16_t height, const uint8_t *pixels, size_t count) {
    if (!id || texture_dynamic(id) || !name || !*name || !pixels || !count ||
        count > TEXTURE_PIXELS || count != (size_t)width * height ||
        catalog->count == TEXTURE_LIMIT || texture_get(catalog, id) ||
        texture_marked(&catalog->retired, id))
        return false;
    size_t length = strlen(name);
    if (length > TEXTURE_NAME)
        return false;
    unsigned bucket = name_bucket(name);
    if (find_in_bucket(catalog, bucket, name))
        return false;
    for (size_t i = 0; i < count; ++i)
        if (!catalog->allowed[pixels[i]])
            return false;
    Texture *image = malloc(sizeof *image + count);
    if (!image)
        return false;
    atomic_init(&image->owners, 1);
    image->id = id;
    image->width = width;
    image->height = height;
    image->name_length = length;
    memcpy(image->name, name, length + 1);
    memcpy(image->pixels, pixels, count);
    uint16_t slot = ++catalog->count;
    catalog->entries[slot] = (NameEntry){id, catalog->by_name[bucket]};
    catalog->by_name[bucket] = slot;
    catalog->by_id[id] = image;
    texture_mark(&catalog->live, id);
    ++catalog->revision;
    return true;
}

// Return the link pointing to a registered image, even at the bucket head.
static uint16_t *name_link(TextureCatalog *catalog, TextureId id) {
    uint16_t *link = &catalog->by_name[name_bucket(catalog->by_id[id]->name)];
    while (catalog->entries[*link].id != id)
        link = &catalog->entries[*link].next;
    return link;
}

static void remove_image(TextureCatalog *catalog, TextureId id) {
    uint16_t *link = name_link(catalog, id);
    uint16_t slot = *link;
    *link = catalog->entries[slot].next;
    // Unlink first in case the last entry belongs to the same chain.
    if (slot != catalog->count) {
        NameEntry last = catalog->entries[catalog->count];
        *name_link(catalog, last.id) = slot;
        catalog->entries[slot] = last;
    }
    --catalog->count;
    texture_unmark(&catalog->live, id);
    texture_release(catalog->by_id[id]);
    catalog->by_id[id] = NULL;
}

bool texture_retire(TextureCatalog *catalog, TextureId id) {
    if (!texture_get(catalog, id))
        return false;
    remove_image(catalog, id);
    texture_mark(&catalog->retired, id);
    ++catalog->revision;
    return true;
}

const TextureSet *texture_live(const TextureCatalog *catalog) {
    return &catalog->live;
}

const TextureSet *texture_retired(const TextureCatalog *catalog) {
    return &catalog->retired;
}

unsigned texture_revision(const TextureCatalog *catalog) {
    return catalog->revision;
}

TextureCatalog *texture_create(void) {
    TextureCatalog *catalog = calloc(1, sizeof *catalog);
    // Use one lookup per pixel even when transparent and painted pixels
    // alternate unpredictably. Derive the table from the drawing palette.
    if (catalog) {
        catalog->next_id = 1;
        catalog->presentation = texture_presentation(NULL);
        for (unsigned i = 0; i <= UINT8_MAX; ++i)
            catalog->allowed[i] = !i || texture_is_paint(i);
    }
    return catalog;
}

void texture_destroy(TextureCatalog *catalog) {
    if (!catalog)
        return;
    for (int i = TOOL_FIRST_CUSTOM; i <= TOOL_LAST_CUSTOM; ++i) {
        const PropTool *binding = prop_binding(catalog, i);
        if (binding)
            for (unsigned j = 0; j < binding->count; ++j)
                release_prop(&binding->variants[j]);
    }
    release_prop(&catalog->projectile[0]);
    release_prop(&catalog->projectile[1]);
    for (size_t i = 1; i <= catalog->count; ++i)
        texture_release(catalog->by_id[catalog->entries[i].id]);
    free(catalog);
}

size_t texture_encode(const Texture *image, uint8_t *out, size_t capacity) {
    size_t length = image->name_length;
    size_t size = texture_encoded_size(image);
    if (capacity < size)
        return 0;
    frame_put(out, image->id, 2);
    frame_put(out + 2, image->width, 2);
    frame_put(out + 4, image->height, 2);
    out[6] = length;
    memcpy(out + 7, image->name, length);
    memcpy(out + 7 + length, image->pixels, size - 7 - length);
    return size;
}

static size_t decode_image(TextureCatalog *catalog, const uint8_t *data, size_t size,
                           TextureId previous) {
    if (size < 7)
        return 0;
    TextureId id = frame_get(data, 2);
    uint16_t width = frame_get(data + 2, 2), height = frame_get(data + 4, 2);
    size_t length = data[6], count = (size_t)width * height;
    if (id <= previous || !length || length > TEXTURE_NAME || size - 7 < length ||
        count > size - 7 - length || memchr(data + 7, 0, length))
        return 0;
    char name[TEXTURE_NAME + 1];
    memcpy(name, data + 7, length);
    name[length] = 0;
    const uint8_t *pixels = data + 7 + length;
    const Texture *old = texture_get(catalog, id);
    if (old) {
        if (width != old->width || height != old->height || strcmp(name, old->name) ||
            memcmp(pixels, old->pixels, count))
            return 0;
    } else if (!texture_register(catalog, id, name, width, height, pixels, count))
        return 0;
    return 7 + length + count;
}

size_t texture_decode(TextureCatalog *catalog, const uint8_t *data, size_t size, TextureId *ids,
                      size_t capacity) {
    if (!size || size > TEXTURE_BYTES || !ids)
        return 0;
    uint16_t initial = catalog->count;
    size_t count = 0;
    while (size) {
        size_t n =
            count < capacity ? decode_image(catalog, data, size, count ? ids[count - 1] : 0) : 0;
        if (!n) {
            // Registrations append. Undo only the new suffix, leaving
            // existing images, their order and all borrowed pointers intact.
            while (catalog->count > initial) {
                remove_image(catalog, catalog->entries[catalog->count].id);
                --catalog->revision;
            }
            return 0;
        }
        ids[count++] = frame_get(data, 2);
        data += n;
        size -= n;
    }
    return count;
}

bool texture_decode_retirements(TextureCatalog *catalog, const uint8_t *data, size_t size) {
    if (!size || size > 2 * TEXTURE_LIMIT || size % 2)
        return false;
    // Strict ordering also rules out duplicates before the first removal.
    TextureId previous = 0;
    for (size_t i = 0; i < size; i += 2) {
        TextureId id = frame_get(data + i, 2);
        if (id <= previous || !texture_get(catalog, id))
            return false;
        previous = id;
    }
    for (size_t i = 0; i < size; i += 2)
        texture_retire(catalog, frame_get(data + i, 2));
    return true;
}
