#include "stream.h"
#include "player.h"

#include <assert.h>
#include <string.h>

enum {
    HEADER = 8 + 8 + 4 + 4 + 8 + 1,
    ACTOR = PLAYER_BYTES + INPUT_BYTES + 1 + 1 + 2 + 2,
    PIXELS = TILE * TILE,
    ART_ROW = TILE * sizeof(Texel),
    ART_CHANGED = 2,
    ART_PLAIN = 64,
    ART_LOADING = 128,
    ART_UNIFORM = ART_PLAIN | ART_LOADING,
    ART_MIXED = 2,
    MASK = TILE * 8
};
_Static_assert(TILE == 64 && sizeof(Texel) == 4, "one mask bit per row and four byte planes");
_Static_assert(HEADER + PLAYERS * ACTOR <= 256, "stream header allowance");

static TileRect area(const StreamView *base, const Player *player, int tiles) {
    if (base->station)
        return (TileRect){0, 0, VIEW_W / TILE, VIEW_H / TILE};
    Camera c = session_follow(player);
    int margin = tiles * TILE;
    return sim_rect(c.left - margin, c.top - margin, c.left + VIEW_W + margin - 1,
                    c.top + VIEW_H + margin - 1);
}

static uint64_t baseline(const StreamState *s) {
    return s->cached.right ? s->frame.tick : UINT64_MAX;
}

static bool nearby(TileRect rect, int x, int y) {
    return x >= 0 && y >= 0 && stream_contains(rect, x / TILE, y / TILE);
}

// Avatar and cursor can be in different places. Never include a distant
// player's position just because they made a visible edit.
static size_t actors(const Snapshot *v, int slot, TileRect live, uint8_t *data) {
    size_t used = HEADER;
    data[HEADER - 1] = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &v->players[i];
        Input in = v->frame.slots[i];
        // A neutral slot still has a solid body that can be pushed or kicked.
        bool avatar = i == slot || (p->spawned && p->x >= 0 && p->y >= 0 &&
                                    nearby(live, p->x / SUBCELL, p->y / SUBCELL));
        bool cursor = in.radius && !(in.controls & HIDE_CURSOR) && nearby(live, in.x, in.y);
        GripPose grip = v->grips[i];
        if (!rigid_holding(grip) || !nearby(live, grip.x, grip.y))
            grip = (GripPose){0};
        if (!avatar && !cursor && !rigid_holding(grip))
            continue;
        if (!cursor)
            in = (Input){.radius = in.radius != 0,
                         .controls = (in.controls & MOVEMENT) | HIDE_CURSOR};
        if (!avatar)
            in.controls &= ~MOVEMENT;
        data[HEADER - 1] |= 1u << i;
        uint8_t *out = data + used;
        if (!player_encode(out, PLAYER_BYTES, avatar ? p : &(Player){0}))
            return 0;
        out += PLAYER_BYTES;
        if (!in.radius)
            memset(out, 0, INPUT_BYTES);
        else if (!frame_write_input(out, INPUT_BYTES, in))
            return 0;
        out += INPUT_BYTES;
        KickPose kick = avatar ? v->kicks[i] : (KickPose){0};
        out[0] = kick.ticks_left | (kick.facing_left << 7);
        // Zero means empty, one means a prop, and higher values identify the held player.
        out[1] = grip.player ? grip.player + 1 : grip.id != 0;
        frame_put(out + 2, grip.x, 2);
        frame_put(out + 4, grip.y, 2);
        used += ACTOR;
    }
    return used;
}

static bool read_actor(StreamState *s, int i, const uint8_t *data) {
    if (!player_decode(&s->players[i], data, PLAYER_BYTES))
        return false;
    data += PLAYER_BYTES;
    if (memcmp(data, (uint8_t[INPUT_BYTES]){0}, INPUT_BYTES) &&
        !frame_read_input(&s->frame.slots[i], data, INPUT_BYTES))
        return false;
    data += INPUT_BYTES;
    s->kicks[i] = (KickPose){data[0] & 127, data[0] >> 7};
    s->grips[i] = (GripPose){.x = frame_get(data + 2, 2),
                             .y = frame_get(data + 4, 2),
                             .id = data[1] == 1,
                             .player = data[1] > 1 ? data[1] - 1 : 0};
    return s->kicks[i].ticks_left <= KICK_POSE_TICKS && data[1] <= PLAYERS + 1 &&
           s->grips[i].player != (unsigned)i + 1 && s->grips[i].x < ROOM_W &&
           s->grips[i].y < ROOM_H;
}

// Predict short-lived materials from the previous tile alone. Fire usually
// ages in place and smoke rises one row per tick. Walk top to bottom so the
// source row is still intact. XOR corrects every miss, including tile edges,
// obstructions and old sleeping tiles. No simulation state is needed.
static void predict_cells(uint8_t *cells, uint64_t ticks) {
    if (!ticks || ticks > NEW_SMOKE - SMOKE)
        return;
    int dt = (int)ticks;
    for (int j = 0; j < PIXELS; ++j) {
        int c = cells[j];
        if (c >= FIRE + dt)
            c -= dt;
        else if (c >= SMOKE && c <= NEW_SMOKE)
            c = AIR;
        if (j + dt * TILE < PIXELS) {
            int below = cells[j + dt * TILE];
            if (below >= SMOKE + dt && below <= NEW_SMOKE)
                c = below - dt;
        }
        cells[j] = c;
    }
}

// Track demand alongside the XOR baseline. Moving within an image or
// changing inline ink leaves the reference counts alone.
static void change_image(StreamView *view, TextureId before, TextureId after) {
    if (before == after)
        return;
    if (before) {
        assert(view->references[before]);
        if (--view->references[before] == 0)
            texture_unmark(&view->textures, before);
    }
    if (after && ++view->references[after] == 1)
        texture_mark(&view->textures, after);
}

static void discard_art(StreamView *view, const StreamTile *tile) {
    if (tile->art == ART_MIXED)
        for (int i = 0; i < PIXELS; ++i)
            change_image(view, texture_id(tile->texels[i]), 0);
}

// Release departing tiles before their ring slots can be overwritten.
static void evict(StreamView *view, TileRect cached, bool moved_origin) {
    TileRect old = view->state.cached;
    if (moved_origin) {
        memset(view->references, 0, sizeof view->references);
        view->textures = (TextureSet){0};
        return;
    }
    if (cached.left == old.left && cached.top == old.top && cached.right == old.right &&
        cached.bottom == old.bottom)
        return;
    for (int y = old.top; y < old.bottom; ++y)
        for (int x = old.left; x < old.right; ++x)
            if (!stream_contains(cached, x, y))
                discard_art(view, &view->tiles[stream_index(x, y)]);
}

// Send a constant tile in the flag byte alone. Mixed tiles carry a row mask
// and four byte planes across the selected rows, low byte first. Compare against this
// peer's actual baseline, including when a sleeping tile becomes live again.
static size_t write_art(StreamTile *old, const ArtGrid *grid, int t, uint8_t *flags, uint8_t *out,
                        StreamView *view) {
    unsigned slot = grid->slot[t];
    if (slot <= LOADING_INK) {
        if (old->art != slot) {
            *flags |= ART_CHANGED | (slot ? ART_LOADING : ART_PLAIN);
            discard_art(view, old);
            old->art = slot;
        }
        return 0;
    }
    const Texel *art = art_read(grid, t);
    const Texel *base = old->art == ART_MIXED ? old->texels : grid->pages[old->art];
    if (!memcmp(base, art, sizeof(ArtTile)))
        return 0;
    *flags |= ART_CHANGED;
    WorkSet rows = 0;
    for (int y = 0; y < TILE; ++y)
        if (memcmp(base + y * TILE, art + y * TILE, ART_ROW))
            work_add(&rows, y);
    frame_put(out, rows, 8);
    unsigned plane = work_count(rows) * TILE;
    size_t n = 8;
    while (rows) {
        int start = work_pop(&rows) * TILE;
        for (int x = 0; x < TILE; ++x) {
            Texel diff = base[start + x] ^ art[start + x];
            out[n + x] = diff;
            out[n + plane + x] = diff >> 8;
            out[n + 2 * plane + x] = diff >> 16;
            out[n + 3 * plane + x] = diff >> 24;
            change_image(view, texture_id(base[start + x]), texture_id(art[start + x]));
        }
        if (old->art == ART_MIXED)
            memcpy(old->texels + start, art + start, ART_ROW);
        n += TILE;
    }
    if (old->art != ART_MIXED)
        memcpy(old->texels, art, sizeof(ArtTile));
    old->art = ART_MIXED;
    return 8 + sizeof(Texel) * plane;
}

// Only changed planes occupy space before compression. XOR keeps unchanged
// pixels zero even when the underlying texture or terrain is noisy.
static size_t write_tile(StreamTile *old, const Snapshot *v, int t, uint8_t *out, uint64_t ticks,
                         StreamView *view) {
    *out = 0;
    size_t n = 1;
    if (memcmp(old->cells, v->cells[t], PIXELS)) {
        *out |= 1;
        predict_cells(old->cells, ticks);
        for (int j = 0; j < PIXELS; ++j)
            out[n++] = old->cells[j] ^ v->cells[t][j];
        memcpy(old->cells, v->cells[t], PIXELS);
    }
    n += write_art(old, &v->overlay.texel, t, out, out + n, view);
    const uint64_t *masks[] = {v->overlay.pickable, v->overlay.airborne, v->overlay.foreground,
                               v->overlay.background};
    uint64_t *prior[] = {old->pickable, old->airborne, old->foreground, old->background};
    for (int i = 0; i < 4; ++i) {
        const uint64_t *rows = masks[i] + t * TILE;
        if (!memcmp(prior[i], rows, MASK))
            continue;
        *out |= 4u << i;
        for (int j = 0; j < TILE; ++j)
            frame_put(out + n + j * 8, rows[j] ^ prior[i][j], 8);
        memcpy(prior[i], rows, MASK);
        n += MASK;
    }
    return n;
}

size_t stream_write(StreamView *base, const Snapshot *view, int slot, uint32_t accepted,
                    uint32_t sample, uint8_t *data, size_t capacity) {
    StreamState *s = &base->state;
    if ((unsigned)slot >= PLAYERS || capacity < STREAM_BYTES ||
        (s->cached.right && view->frame.tick <= s->frame.tick) || sample < s->sample ||
        accepted < s->accepted || accepted > sample)
        return 0;
    TileRect live = area(base, &view->players[slot], STREAM_MARGIN);
    TileRect cached = area(base, &view->players[slot], STREAM_MARGIN + 1);
    frame_put(data, baseline(s), 8);
    frame_put(data + 8, view->frame.tick, 8);
    frame_put(data + 16, accepted, 4);
    frame_put(data + 20, sample, 4);
    frame_put(data + 24, view->origin.x, 4);
    frame_put(data + 28, view->origin.y, 4);
    size_t used = actors(view, slot, live, data);
    if (!used)
        return 0;
    bool moved = s->origin.x != view->origin.x || s->origin.y != view->origin.y;
    evict(base, cached, moved);
    if (moved)
        s->cached = (TileRect){0};
    s->origin = view->origin;
    for (int y = cached.top; y < cached.bottom; ++y)
        for (int x = cached.left; x < cached.right; ++x) {
            StreamTile *old = &base->tiles[stream_index(x, y)];
            if (!stream_contains(s->cached, x, y))
                memset(old, 0, offsetof(StreamTile, texels));
            else if (!stream_contains(live, x, y))
                continue; // Sleeping cache entries retain their exact old baseline.
            used += write_tile(old, view, y * COLS + x, data + used,
                               view->frame.tick - s->frame.tick, base);
        }
    s->frame.tick = view->frame.tick;
    s->cached = cached;
    s->accepted = accepted;
    s->sample = sample;
    return used;
}

// A row stores an XOR of the low half (offset or ink) and the high half
// (image ID), each split into two byte planes.
static uint16_t art_half(const uint8_t *data, unsigned plane) {
    return data[0] | (uint16_t)data[plane] << 8;
}

// A new tile has a zero baseline even if its ring slot still contains art.
// Image references may precede their downloads. Inline ink is fully known.
static bool valid_art(const StreamTile *prior, const uint8_t *data, WorkSet rows) {
    unsigned plane = work_count(rows) * TILE;
    const Texel *mixed = prior && prior->art == ART_MIXED ? prior->texels : NULL;
    Texel fill = prior ? prior->art : 0;
    while (rows) {
        int start = work_pop(&rows) * TILE;
        for (int x = 0; x < TILE; ++x) {
            Texel base = mixed ? mixed[start + x] : fill;
            // Only a zero ID after XOR denotes inline ink.
            if (texture_id(base) != art_half(data + 2 * plane + x, plane))
                continue;
            Texel ink = (uint16_t)base ^ art_half(data + x, plane);
            if (ink > ARROW_LAST_INK && !texture_is_paint(ink))
                return false;
        }
        data += TILE;
    }
    return true;
}

static void apply_tile(StreamTile *tile, const uint8_t *data, uint64_t ticks, StreamView *view) {
    uint8_t flags = *data++;
    if (flags & 1) {
        predict_cells(tile->cells, ticks);
        for (int j = 0; j < PIXELS; ++j)
            tile->cells[j] ^= *data++;
    }
    if (flags & ART_UNIFORM) {
        discard_art(view, tile);
        tile->art = (flags & ART_LOADING) ? LOADING_INK : 0;
    } else if (flags & ART_CHANGED) {
        WorkSet rows = frame_get(data, 8);
        data += 8;
        unsigned plane = work_count(rows) * TILE;
        if (tile->art != ART_MIXED) {
            for (int i = 0; i < PIXELS; ++i)
                tile->texels[i] = tile->art;
            tile->art = ART_MIXED;
        }
        while (rows) {
            Texel *row = tile->texels + work_pop(&rows) * TILE;
            for (int x = 0; x < TILE; ++x)
                row[x] ^= art_half(data + x, plane);
            // Offset changes and inline edits leave both ID planes zero.
            static const uint8_t zero[TILE] = {0};
            const uint8_t *ids = data + 2 * plane;
            if (memcmp(ids, zero, TILE) || memcmp(ids + plane, zero, TILE)) {
                for (int x = 0; x < TILE; ++x) {
                    TextureId before = texture_id(row[x]);
                    row[x] ^= (Texel)art_half(ids + x, plane) << 16;
                    change_image(view, before, texture_id(row[x]));
                }
            }
            data += TILE;
        }
        data += (sizeof(Texel) - 1) * plane;
    }
    uint64_t *masks[] = {tile->pickable, tile->airborne, tile->foreground, tile->background};
    for (int i = 0; i < 4; ++i)
        if (flags & (4u << i))
            for (int j = 0; j < TILE; ++j, data += 8)
                masks[i][j] ^= frame_get(data, 8);
}

bool stream_read(StreamView *base, int slot, StreamLimits limits, const uint8_t *data,
                 size_t size) {
    StreamState *s = &base->state;
    if ((unsigned)slot >= PLAYERS || size < HEADER || size > STREAM_BYTES ||
        frame_get(data, 8) != baseline(s))
        return false;
    StreamState next = {.frame.tick = frame_get(data + 8, 8),
                        .accepted = frame_get(data + 16, 4),
                        .sample = frame_get(data + 20, 4)};
    next.origin = (Origin){frame_coord(data + 24), frame_coord(data + 28)};
    if (next.origin.x % TILE || next.origin.y % TILE || next.origin.x > INT32_MAX - (ROOM_W - 1) ||
        next.origin.y > INT32_MAX - (ROOM_H - 1))
        return false;
    TileRect prior = s->cached;
    bool moved = s->origin.x != next.origin.x || s->origin.y != next.origin.y;
    if (moved)
        prior = (TileRect){0};
    unsigned mask = data[HEADER - 1];
    if (mask >= 1u << PLAYERS || !(mask & (1u << slot)) ||
        (s->cached.right && next.frame.tick <= s->frame.tick) ||
        (limits.stop && next.frame.tick > limits.stop) || next.accepted > next.sample ||
        next.accepted < s->accepted || next.accepted > limits.action || next.sample < s->sample ||
        next.sample > limits.sample)
        return false;
    size_t used = HEADER;
    for (int i = 0; i < PLAYERS; ++i)
        if (mask & (1u << i)) {
            if (size - used < ACTOR || !read_actor(&next, i, data + used))
                return false;
            used += ACTOR;
        }

    // Validate plane lengths and ink before changing even the first cache slot.
    next.live = area(base, &next.players[slot], STREAM_MARGIN);
    next.cached = area(base, &next.players[slot], STREAM_MARGIN + 1);
    const uint8_t *updates[STREAM_TILES] = {0};
    for (int y = next.cached.top; y < next.cached.bottom; ++y)
        for (int x = next.cached.left; x < next.cached.right; ++x) {
            bool cached = stream_contains(prior, x, y);
            if (cached && !stream_contains(next.live, x, y))
                continue;
            if (used == size)
                return false;
            int index = stream_index(x, y);
            updates[index] = data + used;
            unsigned flags = data[used++];
            if (flags & 1)
                used += PIXELS;
            if (flags & ART_UNIFORM) {
                if (!(flags & ART_CHANGED) || (flags & ART_UNIFORM) == ART_UNIFORM)
                    return false;
            } else if (flags & ART_CHANGED) {
                if (used + 8 > size)
                    return false;
                WorkSet rows = frame_get(data + used, 8);
                size_t bytes = work_count(rows) * ART_ROW;
                if (!rows || used + 8 + bytes > size ||
                    !valid_art(cached ? &base->tiles[index] : NULL, data + used + 8, rows))
                    return false;
                used += 8 + bytes;
            }
            used += work_count((flags & 63) >> 2) * MASK;
            if (used > size)
                return false;
        }
    if (used != size)
        return false;
    evict(base, next.cached, moved);
    for (int y = next.cached.top; y < next.cached.bottom; ++y)
        for (int x = next.cached.left; x < next.cached.right; ++x) {
            int index = stream_index(x, y);
            if (!updates[index])
                continue;
            StreamTile *tile = &base->tiles[index];
            if (!stream_contains(prior, x, y))
                memset(tile, 0, offsetof(StreamTile, texels));
            apply_tile(tile, updates[index], next.frame.tick - s->frame.tick, base);
        }
    *s = next;
    return true;
}

static uint8_t collision(const void *context, int x, int y) {
    const StreamView *v = context;
    if (!stream_contains(v->state.live, x / TILE, y / TILE))
        return ROCK;
    const StreamTile *tile = &v->tiles[stream_index(x / TILE, y / TILE)];
    uint64_t bit = UINT64_C(1) << (x % TILE);
    if (tile->foreground[y % TILE] & bit)
        return GRAIN;
    if (tile->airborne[y % TILE] & bit)
        return AIR;
    return tile->cells[sim_index(x, y)];
}

StreamPreview stream_predict(const StreamView *view, int slot, const Prediction *pending) {
    const StreamState *s = &view->state;
    StreamPreview preview = {.player = s->players[slot], .kick = s->kicks[slot]};
    if (pending->sent <= s->sample)
        return preview;
    preview.unconfirmed = pending->sent - s->sample;
    if (!preview.player.spawned || preview.unconfirmed > STREAM_HISTORY)
        return preview;
    PlayerField field = {view, collision};
    uint32_t action = s->accepted;
    while (preview.count < preview.unconfirmed && preview.count < STREAM_LEAD) {
        uint32_t seq = s->sample + preview.count + 1;
        Input in = pending->inputs[seq % STREAM_HISTORY];
        if (in.action && in.action <= action)
            in.tool = IDLE;
        else if (in.tool == RETURN_TO_SPAWN)
            break; // The destination can be outside the streamed collision field.
        else if (in.action)
            action = in.action;
        int64_t x = (int64_t)in.x - s->origin.x, y = (int64_t)in.y - s->origin.y;
        in.x = x >= 0 && x < ROOM_W ? (int)x : -TILE;
        in.y = y >= 0 && y < ROOM_H ? (int)y : -TILE;
        preview.inputs[preview.count++] = in;
        player_predict(&preview.player, field, in);
        preview.kick = session_kick(preview.kick, in, preview.player.facing_left);
    }
    return preview;
}
