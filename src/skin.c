#include "skin.h"

#include <string.h>

void skin_reset(SkinCache *cache) {
    cache->count = 0;
    memset(cache->length, 0, sizeof cache->length);
}

TextureId skin_add(SkinCache *cache, const uint8_t *pixels, unsigned length) {
    if (!pixels || length < 64 || length > SKIN_PIXELS)
        return 0;
    // Several fragments often use the same private art. Probe until the first
    // empty slot or a full turn, including matches in a full cache.
    unsigned hash = length;
    for (unsigned i = 0; i < 8; ++i)
        hash = hash * 31 + pixels[i * length / 8];
    for (unsigned i = 0; i < TEXTURE_DYNAMIC_COUNT; ++i) {
        unsigned slot = (hash + i) % TEXTURE_DYNAMIC_COUNT;
        if (!cache->length[slot]) {
            memcpy(cache->pixels[slot], pixels, length);
            cache->length[slot] = length;
            ++cache->count;
            return TEXTURE_DYNAMIC_FIRST + slot;
        }
        if (cache->length[slot] == length && !memcmp(cache->pixels[slot], pixels, length))
            return TEXTURE_DYNAMIC_FIRST + slot;
    }
    return 0;
}

bool skin_equal(const SkinCache *a, const SkinCache *b) {
    if (a->count != b->count || memcmp(a->length, b->length, sizeof a->length))
        return false;
    for (unsigned i = 0; i < TEXTURE_DYNAMIC_COUNT; ++i)
        if (a->length[i] && memcmp(a->pixels[i], b->pixels[i], a->length[i]))
            return false;
    return true;
}

void skin_bake(const SkinCache *cache, Texel *dst, const Texel *src) {
    for (int i = 0; i < TILE * TILE; ++i) {
        Texel value = src[i];
        if (texture_dynamic(texture_id(value))) {
            value = skin_resolve(cache, NULL, value);
            if (!value)
                value = BARE_INK;
        }
        dst[i] = value;
    }
}

void skin_copy_tile(ArtGrid *dst, int t, const ArtGrid *src, int from, const SkinCache *cache) {
    if (!cache->count || src->slot[from] <= LOADING_INK)
        art_copy(dst, t, src, from);
    else
        skin_bake(cache, art_edit(dst, t), art_read(src, from));
}
