#include "checkpoint.h"
#include "player.h"
#include "rigid.h"
#include "texture.h"

#include <stdlib.h>
#include <string.h>

enum {
    WALL_ROW = TILE * sizeof(Texel),
    ACTIVITY_OFFSET = 16 + PLAYERS * PLAYER_BYTES,
    LOAD_OFFSET = ACTIVITY_OFFSET + 1 + TILES,
    ROW_MASKS = LOAD_OFFSET + 1 + TILES,
    ROW_DATA = ROW_MASKS + 3 * TILES * 8
};
_Static_assert(TILE == 64, "one mask bit per tile row");

// Check the complete byte stream before passing an opaque image to Box2D.
// This detects accidental corruption. It does not authenticate the host.
uint64_t checkpoint_checksum(const uint8_t *data, size_t size) {
    uint64_t hash = size;
    while (size >= 8) {
        uint64_t word;
        memcpy(&word, data, 8);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
        word = __builtin_bswap64(word);
#endif
        hash = sim_mix(hash, word);
        data += 8;
        size -= 8;
    }
    return size ? sim_mix(hash, frame_get(data, size)) : hash;
}

static const uint8_t *grid_tile(const void *grid, size_t stride, int t) {
    if (stride == WALL_ROW) {
        const ArtGrid *wall = grid;
        return wall->slot[t] ? (const uint8_t *)art_read(wall, t) : NULL;
    }
    return (const uint8_t *)grid + t * TILE * stride;
}

// Each tile starts with an implicit blank row. Only store rows that
// differ from their predecessor, including transitions back to blank.
static size_t measure_grid(const void *grid, size_t stride, WorkSet rows[TILES]) {
    static const uint8_t blank[TILE * WALL_ROW] = {0};
    size_t size = 0;
    for (int t = 0; t < TILES; ++t) {
        const uint8_t *tile = grid_tile(grid, stride, t);
        rows[t] = 0;
        if (!tile || !memcmp(tile, blank, TILE * stride))
            continue;
        for (int y = 0; y < TILE; ++y) {
            const uint8_t *row = tile + y * stride;
            if (memcmp(row, y ? row - stride : blank, stride))
                work_add(&rows[t], y);
        }
        size += work_count(rows[t]) * stride;
    }
    return size;
}

// The same conversion handles native -> little endian and the inverse.
static void copy_row(uint8_t *dst, const uint8_t *src, size_t stride) {
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    if (stride == WALL_ROW) {
        for (size_t i = 0; i < stride; i += sizeof(Texel)) {
            Texel value;
            memcpy(&value, src + i, sizeof value);
            value = __builtin_bswap32(value);
            memcpy(dst + i, &value, sizeof value);
        }
        return;
    }
#endif
    memcpy(dst, src, stride);
}

static uint8_t *write_grid(const void *grid, size_t stride, const WorkSet rows[TILES],
                           uint8_t *masks, uint8_t *out) {
    for (int t = 0; t < TILES; ++t) {
        WorkSet pending = rows[t];
        frame_put(masks + t * 8, pending, 8);
        if (!pending)
            continue;
        const uint8_t *tile = grid_tile(grid, stride, t);
        while (pending) {
            copy_row(out, tile + work_pop(&pending) * stride, stride);
            out += stride;
        }
    }
    return out;
}

// The caller checks the total payload against all three masks before decoding.
// The destination is zeroed, including the implicit leading rows.
static const uint8_t *read_grid(void *grid, size_t stride, const uint8_t *masks,
                                const uint8_t *in) {
    for (int t = 0; t < TILES; ++t) {
        WorkSet rows = frame_get(masks + t * 8, 8);
        if (!rows)
            continue;
        uint8_t *tile =
            stride == WALL_ROW ? (uint8_t *)art_edit(grid, t) : (uint8_t *)grid + t * TILE * stride;
        for (int y = 0; y < TILE; ++y) {
            uint8_t *row = tile + y * stride;
            if ((rows >> y) & 1) {
                copy_row(row, in, stride);
                in += stride;
            } else if (y)
                memcpy(row, row - stride, stride);
        }
    }
    return in;
}

// Only recurring shared images need a manifest. Private art is part of the
// piece or wall bytes. A restored game can assign different presentation IDs.
enum { MANIFEST_HEADER = 10, IMAGE_HEADER = 11 };

static uint64_t image_digest(const Texture *image) {
    size_t n = (size_t)image->width * image->height;
    return sim_mix(checkpoint_checksum(image->pixels, n), image->width);
}

static size_t image_manifest(const World *w, uint8_t *out) {
    TextureSet used = {0};
    rigid_collect_textures(w, &used);
    for (int t = 0; t < TILES; ++t) {
        if (!w->wall.slot[t])
            continue;
        const Texel *pixels = art_read(&w->wall, t);
        for (int i = 0; i < TILE * TILE; ++i)
            texture_mark(&used, texture_id(pixels[i]));
    }
    size_t size = MANIFEST_HEADER;
    unsigned count = 0;
    for (unsigned word = texture_next_word(&used, 0); word < TEXTURE_WORDS;
         word = texture_next_word(&used, word + 1)) {
        WorkSet ids = used.words[word];
        while (ids) {
            TextureId id = word * 64 + work_pop(&ids);
            const Texture *image = texture_get(w->textures, id);
            if (!image)
                return 0;
            if (out) {
                frame_put(out + size, id, 2);
                frame_put(out + size + 2, image_digest(image), 8);
                out[size + 10] = image->name_length;
                memcpy(out + size + IMAGE_HEADER, image->name, image->name_length);
            }
            size += IMAGE_HEADER + image->name_length;
            ++count;
        }
    }
    if (out) {
        frame_put(out, texture_rules(w->textures), 8);
        frame_put(out + 8, count, 2);
    }
    return size;
}

static size_t restore_manifest(const uint8_t *data, size_t size, const TextureCatalog *textures,
                               TextureId *remap) {
    if (size < MANIFEST_HEADER || frame_get(data, 8) != texture_rules(textures))
        return 0;
    unsigned previous = 0;
    size_t used = MANIFEST_HEADER;
    unsigned count = frame_get(data + 8, 2);
    if (count > TEXTURE_LIMIT)
        return 0;
    for (unsigned i = 0; i < count; ++i) {
        if (size - used < IMAGE_HEADER)
            return 0;
        const uint8_t *entry = data + used;
        TextureId id = frame_get(entry, 2);
        unsigned length = entry[10];
        if (!textures || id <= previous || texture_dynamic(id) || !length ||
            length > TEXTURE_NAME || length > size - used - IMAGE_HEADER ||
            memchr(entry + IMAGE_HEADER, 0, length))
            return 0;
        char name[TEXTURE_NAME + 1];
        memcpy(name, entry + IMAGE_HEADER, length);
        name[length] = 0;
        TextureId target = texture_find(textures, name);
        const Texture *image = texture_get(textures, target);
        if (!image || image_digest(image) != frame_get(entry + 2, 8))
            return 0;
        remap[id] = target;
        previous = id;
        used += IMAGE_HEADER + length;
    }
    return used;
}

uint8_t *checkpoint_encode(const World *w, size_t limit, size_t *size) {
    *size = 0;
    if (w->endless || !w->hash_state)
        return NULL;
    Frame completed = {.tick = w->tick};
    memcpy(completed.slots, w->previous, sizeof completed.slots);
    uint8_t frame[FRAME_BYTES];
    size_t n = frame_encode(frame, sizeof frame, &completed);
    WorkSet cells[TILES], ages[TILES], wall[TILES];
    size_t manifest = image_manifest(w, NULL);
    size_t base = ROW_DATA + 1 + n + manifest + measure_grid(&w->cells, TILE, cells) +
                  measure_grid(&w->ages, TILE, ages) + measure_grid(&w->wall, WALL_ROW, wall);
    size_t pending = base <= limit ? rigid_encode_pending(w, NULL, limit - base) : 0;
    if (!pending)
        return NULL;
    base += pending;
    size_t extra = rigid_checkpoint_size(w);
    if (!manifest || !n || (w->rigid && !extra) || extra > limit - base)
        return NULL;
    uint8_t *data = malloc(base + extra);
    if (!data)
        return NULL;
    frame_put(data + 8, w->digest, 8);
    for (int i = 0; i < PLAYERS; ++i)
        player_encode(data + 16 + i * PLAYER_BYTES, PLAYER_BYTES, &w->players[i]);
    data[ACTIVITY_OFFSET] = w->activity.limited;
    memcpy(data + ACTIVITY_OFFSET + 1, w->activity.remaining, TILES);
    data[LOAD_OFFSET] = w->activity.mode;
    memcpy(data + LOAD_OFFSET + 1, w->activity.wait, TILES);
    uint8_t *out = write_grid(&w->cells, TILE, cells, data + ROW_MASKS, data + ROW_DATA);
    out = write_grid(&w->ages, TILE, ages, data + ROW_MASKS + TILES * 8, out);
    out = write_grid(&w->wall, WALL_ROW, wall, data + ROW_MASKS + 2 * TILES * 8, out);
    *out = n;
    memcpy(out + 1, frame, n);
    if (image_manifest(w, out + 1 + n) != manifest ||
        rigid_encode_pending(w, data + base - pending, pending) != pending ||
        (extra && !rigid_encode(w, data + base, extra))) {
        free(data);
        return NULL;
    }
    *size = base + extra;
    frame_put(data, checkpoint_checksum(data + 8, *size - 8), 8);
    return data;
}

World *checkpoint_decode(const uint8_t *data, size_t size, uint64_t seed, uint64_t first_tick,
                         bool require_solver, const TextureCatalog *textures) {
    if (size <= ROW_DATA || frame_get(data, 8) != checkpoint_checksum(data + 8, size - 8))
        return NULL;
    size_t offset = ROW_DATA;
    for (int i = 0; i < 3 * TILES; ++i)
        offset +=
            work_count(frame_get(data + ROW_MASKS + i * 8, 8)) * (i < 2 * TILES ? TILE : WALL_ROW);
    if (offset >= size)
        return NULL;
    Frame frame;
    size_t n = data[offset], base = offset + 1 + n;
    if (base > size || !frame_decode(&frame, data + offset + 1, n) || frame.tick < first_tick ||
        (require_solver && size == base))
        return NULL;
    for (int i = 0; i < PLAYERS; ++i)
        if (!frame_local_slot(frame.slots[i]) || frame.slots[i].op == DESPAWN ||
            (frame_fills(frame.slots[i].op) &&
             frame_material(frame.slots[i].op) > material_catalog(textures)->count))
            return NULL;
    TextureId *remap = calloc(UINT16_MAX + 1, sizeof *remap);
    if (!remap)
        return NULL;
    size_t manifest = restore_manifest(data + base, size - base, textures, remap);
    base += manifest;
    if (!manifest) {
        free(remap);
        return NULL;
    }
    World *staged = calloc(1, sizeof *staged);
    if (!staged) {
        free(remap);
        return NULL;
    }
    for (int i = 0; i < PLAYERS; ++i)
        if (!player_decode(&staged->players[i], data + 16 + i * PLAYER_BYTES, PLAYER_BYTES))
            goto fail;
    const uint8_t *ages = read_grid(&staged->cells, TILE, data + ROW_MASKS, data + ROW_DATA);
    const uint8_t *wall = read_grid(&staged->ages, TILE, data + ROW_MASKS + TILES * 8, ages);
    if (data[ACTIVITY_OFFSET] > 1)
        goto fail;
    Activity area = {.limited = data[ACTIVITY_OFFSET], .mode = data[LOAD_OFFSET]};
    memcpy(area.wait, data + LOAD_OFFSET + 1, TILES);
    memcpy(area.remaining, data + ACTIVITY_OFFSET + 1, TILES);
    if (!sim_restore_assets(staged, seed, frame.tick, area, textures))
        goto fail;
    size_t pending = rigid_decode_pending(staged, data + base, size - base, remap);
    base += pending;
    if (!pending || (require_solver && size == base))
        goto fail;
    if (size == base)
        sim_commit(staged, false);
    if ((size > base && !rigid_decode(staged, data + base, size - base)) ||
        !rigid_remap_textures(staged, remap) || staged->digest != frame_get(data + 8, 8))
        goto fail;
    read_grid(&staged->wall, WALL_ROW, data + ROW_MASKS + 2 * TILES * 8, wall);
    for (int i = 0; i < TILES; ++i) {
        if (!frame_get(data + ROW_MASKS + (2 * TILES + i) * 8, 8))
            continue;
        for (int j = 0; j < TILE * TILE; ++j) {
            Texel texel = art_read(&staged->wall, i)[j];
            if (!texel)
                continue;
            TextureId id = texture_id(texel);
            if (!material_solid(staged->mat, staged->cells[i][j]) ||
                (id ? !remap[id] : !texture_is_paint(texel)))
                goto fail;
            if (id) {
                const Texture *image = texture_get(textures, remap[id]);
                if ((uint16_t)texel >= (size_t)image->width * image->height)
                    goto fail;
                art_edit(&staged->wall, i)[j] = texture_ref(remap[id], (uint16_t)texel);
            }
        }
    }
    memcpy(staged->previous, frame.slots, sizeof staged->previous);
    free(remap);
    return staged;
fail:
    free(remap);
    sim_close(staged);
    free(staged);
    return NULL;
}
