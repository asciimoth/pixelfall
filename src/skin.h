#ifndef PIXELFALL_SKIN_H
#define PIXELFALL_SKIN_H

#include "art.h"

enum { SKIN_PIXELS = 2048 };

// Owned by a single snapshot or stream baseline. Each entry contains the
// local pixels of a prop before rotation, damage and paint. No game handles.
typedef struct {
    uint16_t length[TEXTURE_DYNAMIC_COUNT];
    uint8_t pixels[TEXTURE_DYNAMIC_COUNT][SKIN_PIXELS];
    unsigned count;
} SkinCache;

// Start a fresh snapshot. During assembly add returns an existing ID for
// identical pixels, or zero to keep the prop inline when full or unsuitable.
void skin_reset(SkinCache *cache);
TextureId skin_add(SkinCache *cache, const uint8_t *pixels, unsigned length);
bool skin_equal(const SkinCache *a, const SkinCache *b);

// Interpret IDs only against the cache published with this frame.
static inline uint8_t skin_resolve(const SkinCache *cache, const TextureCatalog *textures,
                                   Texel texel) {
    TextureId id = texture_id(texel);
    if (!texture_dynamic(id))
        return texture_resolve(textures, texel);
    unsigned slot = id - TEXTURE_DYNAMIC_FIRST, offset = (uint16_t)texel;
    return offset < SKIN_PIXELS && offset < cache->length[slot] ? cache->pixels[slot][offset] : 0;
}

// Detach a tile from the source snapshot before copying it to another
// region or retaining it in the sleeping ring. Source and destination may alias.
void skin_bake(const SkinCache *cache, Texel *dst, const Texel *src);
void skin_copy_tile(ArtGrid *dst, int t, const ArtGrid *src, int from, const SkinCache *cache);

#endif
