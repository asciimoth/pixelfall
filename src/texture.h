#ifndef PIXELFALL_TEXTURE_H
#define PIXELFALL_TEXTURE_H

#include "frame.h"
#include "material.h"
#include "work.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>

// Indexed pixel art. Zero means use the material's normal color.
enum { SPRAY_W = 13, SPRAY_H = 11 };
enum { GRAIN_EDGE = 128, GRAIN_LIGHT, GRAIN_DARK, GRAIN_GOLD };
enum { SKY_STAR = GRAIN_GOLD + 1, SKY_SUN, SKY_HILL };
enum { ROBE_PURPLE = SKY_HILL + 5, ROBE_GOLD, ROBE_WHITE };
enum { FLASH_DARK = ROBE_WHITE + 1, FLASH_SMOKE, FLASH_RED, FLASH_ORANGE, FLASH_GOLD, FLASH_WHITE };
// The parallax backdrop is tiled in row-major order. Zero shows the sky
// gradient. The top tile row also repeats above the panorama.
enum {
    SKY_TILE = 240,
    SKY_COLS = 6,
    SKY_ROWS = 3,
    SKY_TILES = SKY_COLS * SKY_ROWS,
    SKY_W = SKY_TILE * SKY_COLS,
    SKY_H = SKY_TILE * SKY_ROWS,
    SKY_ORIGIN = 288
};
enum { LOADING_INK = 1 }; // Snapshot only. Never stored on a painted wall.
// Reserved for the transient color plane.
enum {
    ARROW_FEATHER = LOADING_INK + 1,
    ARROW_SHAFT,
    ARROW_EDGE,
    ARROW_POINT,
    ARROW_FLAME,
    ARROW_LAST_INK = ARROW_FLAME,
    ARROW_W = 9,
    ARROW_H = 3,
    ARROW_TIP = ARROW_W + ARROW_W - 1
};
enum {
    FLASH_RADIUS = 48,
    FLASH_SIDE = 2 * FLASH_RADIUS + 1,
    FLASH_TICKS = 30,
    FLASH_HOLD = 2,
    FLASH_CELS = FLASH_TICKS / FLASH_HOLD
};
enum {
    STAIN_RADIUS = 3,
    STAIN_SIDE = 2 * STAIN_RADIUS + 1,
    STAIN_PIXELS = STAIN_SIDE * STAIN_SIDE
};
typedef struct {
    int x, y;
} StainPixel;
enum { BRUSH_INK = 'C', BRUSH_RGB = 0x38f5eb };
// Session-scoped immutable images. Zero is reserved for inline palette ink.
// Keep names out of simulation, snapshot and drawing loops.
typedef uint16_t TextureId;
enum { TEXTURE_WORDS = (UINT16_MAX + 1) / 64, TEXTURE_GROUPS = TEXTURE_WORDS / 64 };
typedef struct {
    WorkSet words[TEXTURE_WORDS];
    WorkSet occupied[TEXTURE_GROUPS]; // One bit per nonempty word.
} TextureSet;

static inline void texture_mark(TextureSet *set, TextureId id) {
    if (!id)
        return;
    unsigned i = id / 64;
    if (!set->words[i])
        work_add(&set->occupied[i / 64], i % 64);
    work_add(&set->words[i], id % 64);
}

// Remove a mask of IDs in word i. Keep the index valid for bulk retirement.
static inline void texture_remove_bits(TextureSet *set, unsigned i, WorkSet mask) {
    set->words[i] &= ~mask;
    if (!set->words[i])
        set->occupied[i / 64] &= ~(UINT64_C(1) << (i % 64));
}

static inline void texture_unmark(TextureSet *set, TextureId id) {
    texture_remove_bits(set, id / 64, UINT64_C(1) << (id % 64));
}

static inline bool texture_marked(const TextureSet *set, TextureId id) {
    return (set->words[id / 64] >> (id % 64)) & 1;
}

// First nonempty word at or after start, or TEXTURE_WORDS if none.
static inline unsigned texture_next_word(const TextureSet *set, unsigned start) {
    WorkSet mask = UINT64_MAX << (start % 64);
    for (unsigned i = start / 64; i < TEXTURE_GROUPS; ++i) {
        WorkSet words = set->occupied[i] & mask;
        if (words)
            return i * 64 + work_pop(&words);
        mask = UINT64_MAX;
    }
    return TEXTURE_WORDS;
}

// Keys in the game binding table. Each can refer to any streamed image.
enum {
    TEXTURE_SPRAY = 1,
    TEXTURE_SKY,
    TEXTURE_SKY_LAST = TEXTURE_SKY + SKY_TILES - 1,
    TEXTURE_ROBE,
    TEXTURE_FLASH,
    TEXTURE_WORLD_LAST = TEXTURE_FLASH + FLASH_CELS - 1
};

// Short-lived overlay pixels travel inline with the view so the first blast
// is visible even when an image transfer would arrive after the frame expires.
enum { OVERLAY_INK = 1 << 8, BARE_INK = 1 << 9 };

// A snapshot stores either inline ink (optionally flagged) or an image ID and the
// row-major source pixel. Neither depends on whether the image has arrived.
typedef uint32_t Texel;
static inline Texel texture_ref(TextureId id, uint16_t offset) {
    return (Texel)id << 16 | offset;
}

static inline TextureId texture_id(Texel texel) {
    return texel >> 16;
}

// A cut shell can carry a sampled material pattern instead of palette ink.
// Bake four noise levels or a mortar/plank line into non-paint bytes 1..5.
// On the wire, the low byte identifies the original terrain material.
enum { CUT_INK = 0x400, PATTERN_LINE = 5 };
static inline bool texture_cut(Texel value) {
    return value >= CUT_INK && value < CUT_INK + PATTERN_LINE * 256 && (uint8_t)value &&
           (uint8_t)value <= MATERIAL_LIMIT;
}

static inline uint8_t texture_pattern(uint8_t pattern, int x, int y, unsigned noise) {
    if (pattern == PATTERN_BRICK && ((x + 8LL * (y / 7 - (y % 7 < 0))) % 17 == 0 || y % 7 == 0))
        return PATTERN_LINE;
    if (pattern == PATTERN_PLANK && (x % 14 + 14) % 14 < 2)
        return PATTERN_LINE;
    return 1 + noise % 4;
}

enum {
    TEXTURE_DYNAMIC_FIRST = 0xf000,
    TEXTURE_DYNAMIC_COUNT = 128,
    TEXTURE_LIMIT = 4096,            // Simultaneously resident images.
    TEXTURE_NAME = 63,               // Bytes excluding the terminator.
    TEXTURE_PIXELS = UINT16_MAX + 1, // Shared images use 16-bit Texel offsets.
    TEXTURE_BYTES = 7 + TEXTURE_NAME + TEXTURE_PIXELS
};
static inline bool texture_dynamic(TextureId id) {
    return id >= TEXTURE_DYNAMIC_FIRST && id < TEXTURE_DYNAMIC_FIRST + TEXTURE_DYNAMIC_COUNT;
}

typedef struct {
    atomic_uint owners;
    TextureId id;
    uint16_t width, height;
    uint8_t name_length;
    char name[TEXTURE_NAME + 1];
    uint8_t pixels[];
} Texture;
typedef struct TextureCatalog TextureCatalog;

// Stencil sizes are odd and fit inside the brush guard. Parallax values
// divide camera displacement. Animation holds are measured in simulation ticks.
typedef struct {
    uint8_t spray_w, spray_h, parallax_x, parallax_y, flash_hold;
} Presentation;
bool texture_valid_presentation(Presentation values);
void texture_set_presentation(TextureCatalog *catalog, Presentation values);
Presentation texture_presentation(const TextureCatalog *catalog);

// Detached images use the full product of their 16-bit dimensions. The caller
// owns one reference. Returns NULL for invalid dimensions, ink or allocation failure.
Texture *texture_image(uint16_t width, uint16_t height, const uint8_t *pixels, size_t count);
// Share across threads. NULL is allowed. Last release frees the image.
void texture_retain(const Texture *image);
void texture_release(const Texture *image);

// Startup presentation bindings. Zero means unbound.
bool texture_bind(TextureCatalog *catalog, TextureId role, TextureId id);
TextureId texture_binding(const TextureCatalog *catalog, TextureId role);

typedef struct {
    int x, y, width, height;
} StartArea;

typedef struct {
    StartArea initial, delayed;
} WorldLayout;

const WorldLayout *texture_layout(const TextureCatalog *catalog);
void texture_set_layout(TextureCatalog *catalog, const WorldLayout *layout);
// Content fingerprint for verifying host recordings.
uint64_t texture_rules(const TextureCatalog *catalog);
void texture_set_rules(TextureCatalog *catalog, uint64_t rules);

// Create an empty catalog or return NULL on allocation failure.
// Destroy releases all registered images.
TextureCatalog *texture_create(void);
void texture_destroy(TextureCatalog *catalog);
// Copy a nonempty row-major image of ordinary palette entries. Zero leaves
// the material visible. Use a fresh session ID and a unique live name.
// False leaves the catalog unchanged.
bool texture_register(TextureCatalog *catalog, TextureId id, const char *name, uint16_t width,
                      uint16_t height, const uint8_t *pixels, size_t count);
// Remove the catalog reference and release the name. Other owners retain
// their immutable image. Stale presentation references resolve to bare material.
// False for zero or an absent ID. Call between draws and network pumps.
bool texture_retire(TextureCatalog *catalog, TextureId id);
// Next unused presentation ID, or zero when exhausted.
// The ID remains available until registered.
TextureId texture_next_id(TextureCatalog *catalog);
size_t texture_count(const TextureCatalog *catalog);
// Borrow the live and permanently retired ID sets until catalog destruction.
const TextureSet *texture_live(const TextureCatalog *catalog);
const TextureSet *texture_retired(const TextureCatalog *catalog);
// Changes after each successful registration or retirement.
unsigned texture_revision(const TextureCatalog *catalog);
// Lookups return zero or NULL when absent. Borrow until retirement or catalog
// destruction. Enumerate from zero. Retirement moves the last image into the gap.
TextureId texture_find(const TextureCatalog *catalog, const char *name);
const Texture *texture_get(const TextureCatalog *catalog, TextureId id);
const Texture *texture_at(const TextureCatalog *catalog, size_t index);
// Missing images and out-of-range pixels resolve to bare material (zero).
uint8_t texture_resolve(const TextureCatalog *catalog, Texel texel);
// Nearest source coordinate at the center of a destination cell.
static inline int texture_coordinate(int source, int x, int width) {
    return (2LL * x + 1) * source / (2LL * width);
}

// Nearest source pixel at the center of a destination cell. Dimensions must
// be positive and the source pixel count must fit in size_t.
static inline size_t texture_offset(int src_w, int src_h, int x, int y, int width, int height) {
    int u = texture_coordinate(src_w, x, width);
    int v = texture_coordinate(src_h, y, height);
    return (size_t)v * src_w + u;
}

// Sample an image inside the given uncut target bounds.
static inline uint8_t texture_sample(const Texture *image, int x, int y, int width, int height) {
    return image->pixels[texture_offset(image->width, image->height, x, y, width, height)];
}

// The binding selects tiled or stretched sampling.
Texel texture_prop_mode(const TextureCatalog *catalog, TextureId id, int x, int y, int width,
                        int height, bool tile);

// Bytes needed to encode a catalog image, including its header and name.
static inline size_t texture_encoded_size(const Texture *image) {
    return 7 + image->name_length + (size_t)image->width * image->height;
}

// Encode one catalog image or return zero on insufficient space.
size_t texture_encode(const Texture *image, uint8_t *out, size_t capacity);
// Decode consecutive images in strictly increasing ID order, at most
// TEXTURE_BYTES in total. Return the number of IDs written, including
// identical retransmissions. On any failure (including insufficient ID
// capacity), return zero, leave the catalog unchanged and discard the output.
size_t texture_decode(TextureCatalog *catalog, const uint8_t *data, size_t size, TextureId *ids,
                      size_t capacity);
// Retire a nonempty, strictly increasing list of little-endian 16-bit
// IDs. A malformed list or missing image leaves the catalog intact.
bool texture_decode_retirements(TextureCatalog *catalog, const uint8_t *data, size_t size);

// Return the number of edge pixels around an in-bounds hit, clipped to the
// room or the prop's original local bounds. Use the grid origin for walls and
// (0, 0) for props. The caller checks the material.
int texture_splatter(uint64_t seed, Origin origin, int x, int y, int width, int height,
                     StainPixel pixels[STAIN_PIXELS]);

// Share the same indexed lookup between image validation and shading.
// Return 0xRRGGBB for an art palette entry, or zero for an unknown entry.
extern const uint32_t texture_palette[256];
static inline uint32_t texture_color(uint8_t texel) {
    return texture_palette[texel];
}

// Nonzero ink allowed in images, on walls and in private prop overrides.
// Check the whole value before narrowing a decoded inline texel.
static inline bool texture_is_paint(Texel texel) {
    return texel > ARROW_LAST_INK && texel <= UINT8_MAX && texture_color(texel);
}

#endif
