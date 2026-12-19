#include "stream.h"
#include "player.h"

#include <string.h>

enum {
    HEADER = 8 + 8 + 4 + 4 + 8 + 1,
    ACTOR = PLAYER_BYTES + INPUT_BYTES + 1 + 1 + 2 + 2,
    PIXELS = TILE * TILE,
    MASK = TILE * 8
};
_Static_assert(sizeof(StreamTile) == 2 * PIXELS + 4 * MASK, "packed tile planes");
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

// Only changed planes occupy space before compression. XOR keeps unchanged
// pixels zero even when the underlying texture or terrain is noisy.
static size_t delta(uint8_t *out, uint8_t *base, const uint8_t *now, uint8_t *flags, int bit,
                    uint64_t ticks) {
    if (!memcmp(now, base, PIXELS))
        return 0;
    *flags |= 1u << bit;
    if (bit == 0)
        predict_cells(base, ticks);
    for (int j = 0; j < PIXELS; ++j)
        out[j] = now[j] ^ base[j];
    memcpy(base, now, PIXELS);
    return PIXELS;
}

static size_t write_tile(StreamTile *old, const Snapshot *v, int t, uint8_t *out, uint64_t ticks) {
    *out = 0;
    size_t n = 1;
    n += delta(out + n, old->cells, v->cells[t], out, 0, ticks);
    n += delta(out + n, old->texels, v->overlay.texel[t], out, 1, 0);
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
    if (s->origin.x != view->origin.x || s->origin.y != view->origin.y)
        s->cached = (TileRect){0};
    s->origin = view->origin;
    for (int y = cached.top; y < cached.bottom; ++y)
        for (int x = cached.left; x < cached.right; ++x) {
            StreamTile *old = &base->tiles[stream_index(x, y)];
            if (!stream_contains(s->cached, x, y))
                memset(old, 0, sizeof *old);
            else if (!stream_contains(live, x, y))
                continue; // Sleeping cache entries retain their exact old baseline.
            used +=
                write_tile(old, view, y * COLS + x, data + used, view->frame.tick - s->frame.tick);
        }
    s->frame.tick = view->frame.tick;
    s->cached = cached;
    s->live = live;
    s->accepted = accepted;
    s->sample = sample;
    return used;
}

static void apply_tile(StreamTile *tile, const uint8_t *data, uint64_t ticks) {
    uint8_t flags = *data++;
    if (flags & 1)
        predict_cells(tile->cells, ticks);
    uint8_t *planes[] = {tile->cells, tile->texels};
    for (int i = 0; i < 2; ++i)
        if (flags & (1u << i))
            for (int j = 0; j < PIXELS; ++j)
                planes[i][j] ^= *data++;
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
    if (s->origin.x != next.origin.x || s->origin.y != next.origin.y)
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

    // Validate all plane lengths before changing even the first cache slot.
    next.live = area(base, &next.players[slot], STREAM_MARGIN);
    next.cached = area(base, &next.players[slot], STREAM_MARGIN + 1);
    const uint8_t *updates[STREAM_TILES] = {0};
    for (int y = next.cached.top; y < next.cached.bottom; ++y)
        for (int x = next.cached.left; x < next.cached.right; ++x) {
            if (stream_contains(prior, x, y) && !stream_contains(next.live, x, y))
                continue;
            if (used == size || data[used] >= 64)
                return false;
            updates[stream_index(x, y)] = data + used;
            unsigned flags = data[used++];
            used += work_count(flags & 3) * PIXELS + work_count(flags >> 2) * MASK;
            if (used > size)
                return false;
        }
    if (used != size)
        return false;
    for (int y = next.cached.top; y < next.cached.bottom; ++y)
        for (int x = next.cached.left; x < next.cached.right; ++x) {
            int index = stream_index(x, y);
            if (!updates[index])
                continue;
            StreamTile *tile = &base->tiles[index];
            if (!stream_contains(prior, x, y))
                memset(tile, 0, sizeof *tile);
            apply_tile(tile, updates[index], next.frame.tick - s->frame.tick);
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
