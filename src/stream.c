#include "stream.h"
#include "player.h"
#include "prop.h"

#include <assert.h>
#include <string.h>

enum {
    HEADER = STREAM_HEADER,
    CROP = 24,
    ACTORS = 32,
    SPAWNED = 33,
    COASTING = 32, // Rider and motion flags share the spawned player mask.
    MOTION_PRESENT = 64,
    CAMERA = 34,
    MOVING_SUPPORT = 32, // Optional motor speed for the receiving player.
    REMOTE_VIEWER = 64,  // Viewer pose is relative to a separate grid origin.
    ORIGIN_BYTES = 8,
    SUPPORT_BYTES = 2,
    ACTOR = PLAYER_BYTES + INPUT_BYTES + 1 + 1 + 2 + 2 + 2,
    PIXELS = TILE * TILE,
    ART_ROW = TILE * sizeof(Texel),
    ART_CHANGED = 2,
    ART_PLAIN = 64,
    ART_LOADING = 128,
    ART_UNIFORM = ART_PLAIN | ART_LOADING,
    ART_MIXED = 2,
    MASK_FLAGS = 0x3c, // Pickable, airborne, foreground and background.
    MASK = TILE * 8
};
_Static_assert(TILE == 64 && sizeof(Texel) == 4, "one mask bit per row and four byte planes");
_Static_assert(HEADER + PLAYERS * ACTOR + ORIGIN_BYTES + SUPPORT_BYTES <= STREAM_ACTOR_BYTES,
               "stream header allowance");
_Static_assert((1u << PLAYERS) <= MOVING_SUPPORT, "actor bits must fit below stream flags");

void stream_manifest(StreamManifest *manifest, const TextureCatalog *catalog) {
    *manifest = (StreamManifest){.presentation = texture_presentation(catalog)};
    for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role)
        manifest->bindings[role] = texture_binding(catalog, role);
    for (int id = PLACEMENT_FIRST; id <= PLACEMENT_LAST; ++id) {
        const PropDef *def = prop_placement(catalog, id);
        if (def)
            manifest->placements[id] = (StreamPlacement){.mask = def->mask ? def->mask->id : 0,
                                                         .width = def->width,
                                                         .height = def->height,
                                                         .bottom = def->bottom,
                                                         .background = def->background,
                                                         .allow_background = def->allow_background};
    }
}

const StreamPlacement *stream_placement(const StreamManifest *manifest, Input input) {
    if (!frame_places_prop(input.op))
        return NULL;
    const StreamPlacement *v = &manifest->placements[input.op];
    if (!v->width || ((input.controls & BACKGROUND_PROP) && !v->allow_background))
        return NULL;
    return v;
}

PropShape stream_shape(const StreamManifest *manifest, Input input, TextureId *mask) {
    *mask = 0;
    const StreamPlacement *v = stream_placement(manifest, input);
    if (!v)
        return (PropShape){0};
    PropDef def = {.width = v->width,
                   .height = v->height,
                   .bottom = v->bottom,
                   .background = v->background,
                   .allow_background = v->allow_background};
    PropShape shape = rigid_prop_shape(input, &def);
    shape.masked = v->mask != 0;
    *mask = v->mask;
    return shape;
}

size_t stream_manifest_write(const StreamManifest *manifest, uint8_t *data) {
    for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role)
        frame_put(data + 2 * (role - 1), manifest->bindings[role], 2);
    const Presentation *settings = &manifest->presentation;
    uint8_t *options = data + 2 * TEXTURE_WORLD_LAST;
    options[0] = settings->spray_w;
    options[1] = settings->spray_h;
    options[2] = settings->parallax_x;
    options[3] = settings->parallax_y;
    options[4] = settings->flash_hold;
    uint8_t *count = options + STREAM_PRESENTATION_BYTES;
    *count = 0;
    uint8_t *p = count + 1;
    for (int id = PLACEMENT_FIRST; id <= PLACEMENT_LAST; ++id) {
        const StreamPlacement *v = &manifest->placements[id];
        if (!v->width)
            continue;
        ++*count;
        p[0] = id;
        p[1] = v->width;
        p[2] = v->height;
        p[3] = v->bottom | v->background << 1 | v->allow_background << 2;
        frame_put(p + 4, v->mask, 2);
        p += STREAM_PLACEMENT_BYTES;
    }
    return p - data;
}

size_t stream_manifest_read(StreamManifest *manifest, const uint8_t *data, size_t size) {
    size_t used = 2 * TEXTURE_WORLD_LAST + STREAM_PRESENTATION_BYTES + 1;
    if (size < used)
        return 0;
    const uint8_t *options = data + 2 * TEXTURE_WORLD_LAST;
    StreamManifest next = {
        .presentation = {options[0], options[1], options[2], options[3], options[4]}};
    if (!texture_valid_presentation(next.presentation))
        return 0;
    for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role) {
        next.bindings[role] = frame_get(data + 2 * (role - 1), 2);
        if (texture_dynamic(next.bindings[role]))
            return 0;
    }
    unsigned previous = 0;
    for (unsigned count = data[used - 1]; count; --count) {
        if (size - used < STREAM_PLACEMENT_BYTES)
            return 0;
        const uint8_t *p = data + used;
        unsigned id = p[0];
        if (id <= previous || !frame_places_prop(id) || p[3] > 5)
            return 0;
        StreamPlacement *v = &next.placements[id];
        v->width = p[1];
        v->height = p[2];
        v->bottom = p[3] & 1;
        v->background = p[3] & 2;
        v->allow_background = p[3] & 4;
        v->mask = frame_get(p + 4, 2);
        if (texture_dynamic(v->mask) ||
            !rigid_valid_prop(&(PropDef){.width = v->width, .height = v->height}))
            return 0;
        used += STREAM_PLACEMENT_BYTES;
        previous = id;
    }
    *manifest = next;
    return used;
}

void stream_camera_write(uint8_t data[STREAM_CAMERA_BYTES], CameraRequest request) {
    data[0] = request.mode;
    frame_put(data + 1, request.center.x, 4);
    frame_put(data + 5, request.center.y, 4);
}

bool stream_camera_read(const uint8_t data[STREAM_CAMERA_BYTES], CameraRequest *request) {
    if (data[0] > CAMERA_FREE)
        return false;
    *request = (CameraRequest){data[0], {frame_coord(data + 1), frame_coord(data + 5)}};
    return true;
}

static Camera crop(CameraRequest request, Origin origin, const Player players[PLAYERS], int slot) {
    if (request.mode == CAMERA_FREE)
        return session_free_camera(origin, request.center);
    if (request.mode)
        slot = request.mode - 1;
    return session_follow(&players[slot]);
}

static TileRect area(const StreamView *base, Camera camera, int width, int tiles) {
    if (base->station)
        return (TileRect){0, 0, VIEW_W / TILE, VIEW_H / TILE};
    Viewport size = session_viewport(width);
    Camera c = session_reframe(camera, size);
    int margin = tiles * TILE;
    return sim_rect(c.left - margin, c.top - margin, c.left + size.width + margin - 1,
                    c.top + size.height + margin - 1);
}

static uint64_t baseline(const StreamState *s) {
    return s->cached.right ? s->frame.tick : UINT64_MAX;
}

static bool nearby(TileRect rect, int x, int y) {
    return x >= 0 && y >= 0 && stream_contains(rect, x / TILE, y / TILE);
}

// Avatar and cursor can be in different places. Never include a distant
// player's position just because they made a visible edit.
static size_t actors(const Snapshot *v, int slot, TileRect live, const int widths[PLAYERS],
                     uint8_t *data, bool *motion) {
    size_t used = HEADER;
    data[ACTORS] = 0;
    if (v->supports[slot].moving) {
        data[ACTORS] |= MOVING_SUPPORT;
        frame_put(data + used, v->supports[slot].vx + PLAYER_MAX_SPEED, SUPPORT_BYTES);
        used += SUPPORT_BYTES;
    }
    const PlayerLocation *remote = &v->remote[slot];
    if (remote->player.spawned) {
        data[ACTORS] |= REMOTE_VIEWER;
        frame_put(data + used, remote->origin.x, 4);
        frame_put(data + used + 4, remote->origin.y, 4);
        used += ORIGIN_BYTES;
    }
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = i == slot && remote->player.spawned ? &remote->player : &v->players[i];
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
        if ((avatar && (p->vx || p->vy)) || rigid_holding(grip))
            *motion = true;
        if (!cursor)
            in = (Input){.radius = in.radius != 0,
                         .controls = (in.controls & MOVEMENT) | HIDE_CURSOR};
        if (!avatar)
            in.controls &= ~MOVEMENT;
        data[ACTORS] |= 1u << i;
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
        frame_put(out + 6, widths[i], 2);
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
    s->widths[i] = frame_get(data + 6, 2);
    return session_valid_width(s->widths[i]) && s->kicks[i].ticks_left <= KICK_POSE_TICKS &&
           data[1] <= PLAYERS + 1 && s->grips[i].player != (unsigned)i + 1 &&
           s->grips[i].x < ROOM_W && s->grips[i].y < ROOM_H;
}

enum { SKIN_UPDATES = 128 }; // High bit of the actor mask.
_Static_assert(PLAYERS < 8, "actor mask leaves room for the skin update flag");

static void release_image(StreamDemand *demand, TextureId id, unsigned count) {
    assert(demand->references[id] >= count);
    demand->references[id] -= count;
    if (!demand->references[id]) {
        texture_unmark(&demand->textures, id);
        demand->changed = true;
    }
}

static void add_image(StreamDemand *demand, TextureId id, unsigned count) {
    if (!demand->references[id]) {
        texture_mark(&demand->textures, id);
        demand->changed = true;
    }
    demand->references[id] += count;
}

// Tiles crossing a cache boundary often contain long spans of the same
// image or inline ink. Move each run at once. A NULL destination evicts it.
static WorkSet move_art(StreamTile *tile, WorkSet rows, StreamDemand *from, StreamDemand *to,
                        const SkinCache *freeze) {
    WorkSet retained = 0;
    while (rows) {
        unsigned y = work_pop(&rows);
        Texel *row = tile->texels + y * TILE;
        for (int start = 0, end; start < TILE; start = end) {
            TextureId id = texture_id(row[start]);
            end = start + 1;
            while (end < TILE && texture_id(row[end]) == id)
                ++end;
            if (id) {
                release_image(from, id, end - start);
                if (freeze && texture_dynamic(id)) {
                    for (int x = start; x < end; ++x) {
                        uint8_t ink = skin_resolve(freeze, NULL, row[x]);
                        row[x] = ink ? ink : BARE_INK;
                    }
                } else if (to) {
                    add_image(to, id, end - start);
                    work_add(&retained, y);
                }
            }
        }
    }
    if (freeze)
        tile->has_skin = false;
    return retained;
}

static bool same_area(TileRect a, TileRect b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// Transfer the queued pixels before writing any deltas or reusing ring
// slots. A tile can change priority even if its contents never change.
static void move_cache(StreamSender *sender, TileRect live, TileRect cached, bool moved_origin) {
    const StreamState *old = &sender->view.state;
    if (moved_origin) {
        memset(&sender->live, 0, sizeof sender->live);
        memset(&sender->prefetch, 0, sizeof sender->prefetch);
        sender->live.changed = sender->prefetch.changed = true;
        return;
    }
    sender->live.changed = sender->prefetch.changed = false;
    if (same_area(cached, old->cached) && same_area(live, old->live))
        return;
    for (int y = old->cached.top; y < old->cached.bottom; ++y)
        for (int x = old->cached.left; x < old->cached.right; ++x) {
            int index = stream_index(x, y);
            WorkSet rows = sender->image_rows[index];
            if (!rows)
                continue;
            StreamTile *tile = &sender->view.tiles[index];
            bool was_live = stream_contains(old->live, x, y);
            StreamDemand *from = was_live ? &sender->live : &sender->prefetch;
            if (!stream_contains(cached, x, y))
                move_art(tile, rows, from, NULL, NULL);
            else if (was_live != stream_contains(live, x, y)) {
                // Both endpoints detach sleeping pixels before reusing an alias.
                StreamDemand *to = was_live ? &sender->prefetch : &sender->live;
                const SkinCache *freeze = was_live && tile->has_skin ? &sender->view.skins : NULL;
                sender->image_rows[index] = move_art(tile, rows, from, to, freeze);
            }
        }
}

// Send a constant tile in the flag byte alone. Mixed tiles carry a row mask
// and four byte planes across the selected rows, low byte first. Compare against this
// peer's actual baseline, including when a sleeping tile becomes live again.
static size_t write_art(StreamTile *old, const ArtGrid *grid, int t, uint8_t *flags, uint8_t *out,
                        StreamDemand *demand, WorkSet *image_rows, const Texel *frozen) {
    unsigned slot = grid->slot[t];
    if (slot <= LOADING_INK) {
        if (old->art != slot) {
            *flags |= ART_CHANGED | (slot ? ART_LOADING : ART_PLAIN);
            move_art(old, *image_rows, demand, NULL, NULL);
            old->has_skin = false;
            *image_rows = 0;
            old->art = slot;
        }
        return 0;
    }
    const Texel *art = frozen ? frozen : art_read(grid, t);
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
    *image_rows &= ~rows;
    while (rows) {
        int y = work_pop(&rows);
        int start = y * TILE;
        Texel combined = 0;
        for (int x = 0; x < TILE; ++x) {
            Texel diff = base[start + x] ^ art[start + x];
            combined |= art[start + x];
            out[n + x] = diff;
            out[n + plane + x] = diff >> 8;
            out[n + 2 * plane + x] = diff >> 16;
            out[n + 3 * plane + x] = diff >> 24;
            if (texture_id(diff)) {
                TextureId before = texture_id(base[start + x]), after = texture_id(art[start + x]);
                if (before)
                    release_image(demand, before, 1);
                if (after) {
                    add_image(demand, after, 1);
                    old->has_skin |= texture_dynamic(after);
                }
            }
        }
        if (texture_id(combined))
            work_add(image_rows, y);
        if (old->art == ART_MIXED)
            memcpy(old->texels + start, art + start, ART_ROW);
        n += TILE;
    }
    if (old->art != ART_MIXED)
        memcpy(old->texels, art, sizeof(ArtTile));
    old->art = ART_MIXED;
    return 8 + sizeof(Texel) * plane;
}

static void xor_cells(uint8_t *restrict out, const uint8_t *old, const uint8_t *current) {
    for (int j = 0; j < PIXELS; ++j)
        out[j] = old[j] ^ current[j];
}

// Only changed planes occupy space before compression. XOR keeps unchanged
// pixels zero even when the underlying texture or terrain is noisy.
static size_t write_tile(StreamTile *old, const Snapshot *v, int t, uint8_t *out,
                         StreamDemand *demand, WorkSet *image_rows, const Texel *frozen) {
    *out = 0;
    size_t n = 1;
    if (memcmp(old->cells, v->cells[t], PIXELS)) {
        *out |= 1;
        xor_cells(out + n, old->cells, v->cells[t]);
        n += PIXELS;
        memcpy(old->cells, v->cells[t], PIXELS);
    }
    n += write_art(old, &v->overlay.texel, t, out, out + n, demand, image_rows, frozen);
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

// The view and its dictionary share one ordered channel and one baseline
// tick. A version replaces its predecessor atomically. Length zero retires
// the alias. An image outside this peer's live tiles incurs no wire cost.
static void replace_skin(StreamView *view, unsigned i, const uint8_t *pixels, unsigned length) {
    SkinCache *cache = &view->skins;
    if (cache->length[i])
        --cache->count;
    cache->length[i] = length;
    if (length) {
        memcpy(cache->pixels[i], pixels, length);
        ++cache->count;
    }
    ++view->versions[i];
}

static size_t write_skins(StreamSender *base, const SkinCache *next, uint8_t *out) {
    StreamView *view = &base->view;
    const SkinCache *old = &view->skins;
    if (!next->count && !old->count)
        return 0;
    size_t used = 0;
    for (unsigned i = 0; i < TEXTURE_DYNAMIC_COUNT; ++i) {
        unsigned n = base->live.references[TEXTURE_DYNAMIC_FIRST + i] ? next->length[i] : 0;
        if (n == old->length[i] && (!n || !memcmp(old->pixels[i], next->pixels[i], n)))
            continue;
        replace_skin(view, i, next->pixels[i], n);
        out[used] = i;
        frame_put(out + used + 1, view->versions[i], 4);
        frame_put(out + used + 5, n, 2);
        memcpy(out + used + 7, next->pixels[i], n);
        used += 7 + n;
    }
    if (!used)
        return 0;
    frame_put(out + used, used, 4);
    return used + 4;
}

// A tight bounding box usually identifies all the pixels. Include a local
// mask only when other pieces occupy the same box, e.g. a collapsing stack.
enum { MOTION_HEADER = 11, EXPLICIT_ROWS = 128 };

static bool shared_box(const RigidOverlay *o, const PropMotion *m) {
    PropRect b = m->bounds;
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x)
            if (!(m->rows[y] >> x & 1) && rigid_marked(o->foreground, b.x + x, b.y + y))
                return true;
    return false;
}

// Keep the body at the local grab point ahead of debris, then prefer the
// center of the viewport. Resolve ties in the solver's raster order.
static size_t write_motions(const RigidOverlay *o, TileRect live, Camera camera, GripPose grip,
                            Input cursor, bool forecast, uint8_t *data) {
    size_t used = 1;
    unsigned count = 0;
    for (int pass = 0; pass < (forecast ? 3 : 1); ++pass)
        for (unsigned i = 0; i < o->motion_count && count < STREAM_MOTIONS; ++i) {
            const PropMotion *m = &o->motions[i];
            PropRect b = m->bounds;
            if (!nearby(live, b.x, b.y) || !nearby(live, b.x + b.width - 1, b.y + b.height - 1))
                continue;
            bool close = b.x + b.width > camera.left + VIEW_W / 2 - 128 &&
                         b.x < camera.left + VIEW_W / 2 + 128 &&
                         b.y + b.height > camera.top + VIEW_H / 2 - 128 &&
                         b.y < camera.top + VIEW_H / 2 + 128;
            bool local = grip.id ? rigid_motion_at(m, grip.x, grip.y)
                                 : cursor.radius && !(cursor.controls & HIDE_CURSOR) &&
                                       rigid_motion_at(m, cursor.x, cursor.y);
            if ((!local && !rigid_motion_moving(m)) || pass != (local ? 0 : close ? 1 : 2))
                continue;
            int stride = shared_box(o, m) ? (b.width + 7) / 8 : 0;
            size_t n = MOTION_HEADER + stride * b.height;
            if (used + n > STREAM_MOTION_BYTES)
                continue;
            uint8_t *out = data + used;
            frame_put(out, b.x, 2);
            frame_put(out + 2, b.y, 2);
            out[4] = b.width | (stride ? EXPLICIT_ROWS : 0);
            out[5] = b.height;
            frame_put(out + 6, m->vx + PLAYER_MAX_SPEED, 2);
            frame_put(out + 8, m->vy + PLAYER_MAX_SPEED, 2);
            out[10] = m->spin + 127;
            if (stride)
                for (int y = 0; y < b.height; ++y)
                    frame_put(out + MOTION_HEADER + y * stride, m->rows[y], stride);
            used += n;
            ++count;
        }
    data[0] = count;
    return count ? used : 0;
}

static size_t read_motions(StreamState *s, const uint8_t *data, size_t size) {
    if (!size || !data[0] || data[0] > STREAM_MOTIONS)
        return 0;
    s->motion_count = data[0];
    size_t used = 1;
    for (unsigned i = 0; i < s->motion_count; ++i) {
        if (size - used < MOTION_HEADER)
            return 0;
        const uint8_t *in = data + used;
        PropRect b = {frame_get(in, 2), frame_get(in + 2, 2), in[4] & ~EXPLICIT_ROWS, in[5]};
        int vx = frame_get(in + 6, 2), vy = frame_get(in + 8, 2);
        if (!b.width || b.width > MOTION_SIDE || !b.height || b.height > MOTION_SIDE ||
            !nearby(s->live, b.x, b.y) || !nearby(s->live, b.x + b.width - 1, b.y + b.height - 1) ||
            vx > 2 * PLAYER_MAX_SPEED || vy > 2 * PLAYER_MAX_SPEED || in[10] == 255)
            return 0;
        int stride = in[4] & EXPLICIT_ROWS ? (b.width + 7) / 8 : 0;
        used += MOTION_HEADER + stride * b.height;
        if (used > size || used > STREAM_MOTION_BYTES)
            return 0;
        PropMotion *m = &s->motions[i];
        m->bounds = b;
        m->vx = vx - PLAYER_MAX_SPEED;
        m->vy = vy - PLAYER_MAX_SPEED;
        m->spin = in[10] - 127;
        uint64_t bits = UINT64_MAX >> (64 - b.width);
        for (int y = 0; y < b.height; ++y) {
            m->rows[y] = stride ? frame_get(in + MOTION_HEADER + y * stride, stride) : bits;
            if (m->rows[y] & ~bits)
                return 0;
        }
    }
    return used;
}

size_t stream_write(StreamSender *base, const Snapshot *view, int slot, uint32_t accepted,
                    uint32_t sample, uint8_t *data, size_t capacity) {
    StreamState *s = &base->view.state;
    if ((unsigned)slot >= PLAYERS || capacity < STREAM_BYTES ||
        (s->cached.right && view->frame.tick <= s->frame.tick) || sample < s->sample ||
        accepted < s->accepted || accepted > sample)
        return 0;
    int widths[PLAYERS];
    for (int i = 0; i < PLAYERS; ++i) {
        widths[i] = base->widths[i] && !base->view.station ? base->widths[i] : VIEW_W;
        if (!session_valid_width(widths[i]))
            return 0;
    }
    CameraRequest request = base->camera;
    if (request.mode > CAMERA_FREE)
        return 0;
    if (base->view.station ||
        (request.mode && request.mode != CAMERA_FREE && !view->players[request.mode - 1].spawned))
        request = (CameraRequest){0};
    Camera camera = crop(request, view->origin, view->players, slot);
    TileRect live = area(&base->view, camera, widths[slot], STREAM_MARGIN);
    TileRect cached = area(&base->view, camera, widths[slot], STREAM_MARGIN + 1);
    frame_put(data, baseline(s), 8);
    frame_put(data + 8, view->frame.tick, 8);
    frame_put(data + 16, accepted, 4);
    frame_put(data + 20, sample, 4);
    frame_put(data + CROP, view->origin.x, 4);
    frame_put(data + CROP + 4, view->origin.y, 4);
    data[SPAWNED] = session_spawned(view);
    if (view->coasting[slot])
        data[SPAWNED] |= COASTING;
    stream_camera_write(data + CAMERA, request);
    bool motion = false;
    size_t used = actors(view, slot, live, widths, data, &motion);
    if (!used)
        return 0;
    // Compare canonical visible fields, including origin, camera, widths
    // and remote poses. A repeat is independent of hidden simulation state.
    size_t bytes = used - CROP;
    bool repeat = base->actor_bytes == bytes && !memcmp(base->actors, data + CROP, bytes);
    if (!repeat) {
        memcpy(base->actors, data + CROP, bytes);
        base->actor_bytes = bytes;
    }
    if (view->overlay.motion_count) {
        size_t n = write_motions(&view->overlay, live, camera, view->grips[slot],
                                 view->frame.slots[slot], base->forecast, data + used);
        if (n) {
            repeat = false;
            data[SPAWNED] |= MOTION_PRESENT;
            used += n;
        }
    }
    bool moved = s->origin.x != view->origin.x || s->origin.y != view->origin.y;
    move_cache(base, live, cached, moved);
    if (moved)
        s->cached = (TileRect){0};
    s->origin = view->origin;
    ArtTile frozen;
    for (int y = cached.top; y < cached.bottom; ++y)
        for (int x = cached.left; x < cached.right; ++x) {
            int index = stream_index(x, y);
            StreamTile *old = &base->view.tiles[index];
            bool active = stream_contains(live, x, y);
            if (!stream_contains(s->cached, x, y)) {
                memset(old, 0, offsetof(StreamTile, texels));
                base->image_rows[index] = 0;
            } else if (!active)
                continue; // Sleeping cache entries retain their exact old baseline.
            int t = y * COLS + x;
            bool freeze =
                !active && view->overlay.skins.count && view->overlay.texel.slot[t] > LOADING_INK;
            if (freeze)
                skin_bake(&view->overlay.skins, frozen, art_read(&view->overlay.texel, t));
            uint8_t *flags = data + used;
            used += write_tile(old, view, t, flags, active ? &base->live : &base->prefetch,
                               &base->image_rows[index], freeze ? frozen : NULL);
            if (*flags)
                repeat = false;
            // A changed mask includes moving props and airborne debris, even without a grip.
            if (active && (*flags & MASK_FLAGS))
                motion = true;
        }
    size_t skin_bytes = write_skins(base, &view->overlay.skins, data + used);
    if (skin_bytes) {
        data[ACTORS] |= SKIN_UPDATES;
        used += skin_bytes;
    }
    // Bridge brief pauses and turns where a subcell step leaves the same pixels covered.
    if (motion)
        base->motion = HZ / 4;
    else if (base->motion)
        --base->motion;
    s->frame.tick = view->frame.tick;
    memcpy(s->widths, widths, sizeof widths);
    s->camera = request;
    s->spawned = data[SPAWNED] & ~(MOTION_PRESENT | COASTING);
    s->live = live;
    s->cached = cached;
    s->accepted = accepted;
    s->sample = sample;
    if (repeat && !skin_bytes) {
        // An empty actor mask is reserved for a clock-only update.
        memset(data + CROP, 0, HEADER - CROP);
        return HEADER;
    }
    return used;
}

// A row stores an XOR of the low half (offset or ink) and the high half
// (image ID), each split into two byte planes.
static uint16_t art_half(const uint8_t *data, unsigned plane) {
    return data[0] | (uint16_t)data[plane] << 8;
}

// A new tile has a zero baseline even if its ring slot still contains art.
// Image references may precede their downloads. Inline ink is fully known.
static bool valid_art(const StreamTile *prior, const uint8_t *data, WorkSet rows,
                      const uint16_t *length, bool *has_skin) {
    unsigned plane = work_count(rows) * TILE;
    const Texel *mixed = prior && prior->art == ART_MIXED ? prior->texels : NULL;
    Texel fill = prior ? prior->art : 0;
    while (rows) {
        int start = work_pop(&rows) * TILE;
        for (int x = 0; x < TILE; ++x) {
            Texel base = mixed ? mixed[start + x] : fill;
            TextureId id = texture_id(base) ^ art_half(data + 2 * plane + x, plane);
            if (!id) {
                Texel ink = (uint16_t)base ^ art_half(data + x, plane);
                if (ink > ARROW_LAST_INK && (ink < BARE_INK || ink >= BARE_INK + PROP_STEP) &&
                    !texture_cut(ink) && !texture_is_paint(ink & ~OVERLAY_INK))
                    return false;
            } else if (texture_dynamic(id)) {
                unsigned offset = (uint16_t)base ^ art_half(data + x, plane);
                if (!length || offset >= length[id - TEXTURE_DYNAMIC_FIRST])
                    return false;
                *has_skin = true;
            }
        }
        data += TILE;
    }
    return true;
}

static void apply_tile(StreamTile *tile, const uint8_t *data) {
    uint8_t flags = *data++;
    if (flags & 1) {
        for (int j = 0; j < PIXELS; ++j)
            tile->cells[j] ^= *data++;
    }
    if (flags & ART_UNIFORM) {
        tile->art = (flags & ART_LOADING) ? LOADING_INK : 0;
        tile->has_skin = false;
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
            const uint8_t *ids = data + 2 * plane;
            for (int x = 0; x < TILE; ++x)
                row[x] ^= texture_ref(art_half(ids + x, plane), art_half(data + x, plane));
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

typedef struct {
    uint16_t length[TEXTURE_DYNAMIC_COUNT];
    const uint8_t *pixels[TEXTURE_DYNAMIC_COUNT];
    bool shrank;
} SkinChanges;

// Stage pointers into the packet until every tile and record validates.
static bool read_skins(SkinChanges *changes, const StreamView *base, const uint8_t *data,
                       size_t n) {
    int last = -1;
    while (n) {
        if (n < 7)
            return false;
        int i = data[0];
        unsigned size = frame_get(data + 5, 2);
        if (i <= last || i >= TEXTURE_DYNAMIC_COUNT || size > SKIN_PIXELS || size > n - 7 ||
            frame_get(data + 1, 4) != base->versions[i] + 1u || (!size && !base->skins.length[i]))
            return false;
        for (unsigned j = 0; j < size; ++j)
            if (data[7 + j] && !texture_is_paint(data[7 + j]))
                return false;
        changes->shrank |= size < changes->length[i];
        changes->length[i] = size;
        changes->pixels[i] = data + 7;
        data += 7 + size;
        n -= 7 + size;
        last = i;
    }
    return last >= 0;
}

// A shorter replacement must also cover offsets in unchanged live rows.
static bool retained_art(const StreamTile *tile, WorkSet rows, const uint16_t *length) {
    while (rows) {
        const Texel *row = tile->texels + work_pop(&rows) * TILE;
        for (int i = 0; i < TILE; ++i) {
            TextureId id = texture_id(row[i]);
            if (texture_dynamic(id) && (uint16_t)row[i] >= length[id - TEXTURE_DYNAMIC_FIRST])
                return false;
        }
    }
    return true;
}

static bool read_origin(Origin *origin, const uint8_t *data) {
    *origin = (Origin){frame_coord(data), frame_coord(data + 4)};
    return !(origin->x % TILE) && !(origin->y % TILE) && origin->x <= INT32_MAX - (ROOM_W - 1) &&
           origin->y <= INT32_MAX - (ROOM_H - 1);
}

static void remember_view(const StreamView *view, StreamHistory *history) {
    StreamView *prev = &history->previous;
    prev->state = view->state;
    prev->station = view->station;
    prev->manifest = view->manifest;
    if (memcmp(prev->versions, view->versions, sizeof prev->versions)) {
        memcpy(prev->versions, view->versions, sizeof prev->versions);
        prev->skins = view->skins;
    }
    for (int i = 0; i < STREAM_TILES; ++i)
        if (history->dirty[i]) {
            prev->tiles[i] = view->tiles[i];
            history->dirty[i] = false;
        }
}

const StreamView *stream_display(const StreamView *latest, uint64_t displayed) {
    uint64_t tick = latest->state.frame.tick;
    if (!latest->history || latest->history->latest_only || tick <= displayed ||
        tick - displayed != 2)
        return latest;
    const StreamView *prev = &latest->history->previous;
    return prev->state.frame.tick == tick - 1 ? prev : latest;
}

// A timeout clears the host's input without advancing the acknowledgment.
// Stop counting there, but don't replay the steps already taken.
static void track_held(StreamState *next, const StreamState *s, int slot, Input input) {
    uint8_t movement = input.controls & MOVEMENT;
    if (!s->sample || next->sample != s->sample) {
        next->held_movement = movement;
        return;
    }
    next->held = s->held;
    next->held_movement = s->held_movement;
    if (movement && movement == s->held_movement &&
        movement == (s->frame.slots[slot].controls & MOVEMENT))
        next->held += next->frame.tick - s->frame.tick;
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
    if ((s->cached.right && next.frame.tick <= s->frame.tick) ||
        (limits.stop && next.frame.tick > limits.stop) || next.accepted > next.sample ||
        next.accepted < s->accepted || next.accepted > limits.action || next.sample < s->sample ||
        next.sample > limits.sample)
        return false;
    if (!data[ACTORS]) {
        if (!s->cached.right || !s->widths[slot] || size != HEADER ||
            memcmp(data + CROP, (uint8_t[HEADER - CROP]){0}, HEADER - CROP))
            return false;
        if (base->history)
            remember_view(base, base->history);
        track_held(&next, s, slot, s->frame.slots[slot]);
        s->frame.tick = next.frame.tick;
        s->accepted = next.accepted;
        s->sample = next.sample;
        s->held = next.held;
        s->held_movement = next.held_movement;
        s->motion_count = 0; // Forecasts are per update, never carried forward.
        return true;
    }
    if (!read_origin(&next.origin, data + CROP))
        return false;
    TileRect prior = s->cached;
    bool moved = s->origin.x != next.origin.x || s->origin.y != next.origin.y;
    if (moved)
        prior = (TileRect){0};
    unsigned mask = data[ACTORS] & ~(SKIN_UPDATES | REMOTE_VIEWER | MOVING_SUPPORT);
    bool skins = data[ACTORS] & SKIN_UPDATES;
    SkinChanges changes;
    const uint16_t *length = base->skins.length;
    if (skins) {
        size_t bytes = frame_get(data + size - 4, 4);
        if (size < HEADER + 4 || bytes > size - HEADER - 4)
            return false;
        size -= bytes + 4;
        changes = (SkinChanges){0};
        memcpy(changes.length, length, sizeof changes.length);
        if (!read_skins(&changes, base, data + size, bytes))
            return false;
        length = changes.length;
    }
    if (mask >= 1u << PLAYERS || !(mask & (1u << slot)))
        return false;
    next.spawned = data[SPAWNED] & ~(MOTION_PRESENT | COASTING);
    if (next.spawned >= 1u << PLAYERS || !stream_camera_read(data + CAMERA, &next.camera))
        return false;
    size_t used = HEADER;
    if (data[ACTORS] & MOVING_SUPPORT) {
        if (size - used < SUPPORT_BYTES)
            return false;
        int speed = frame_get(data + used, SUPPORT_BYTES);
        if (speed > 2 * PLAYER_MAX_SPEED)
            return false;
        next.support = (SupportMotion){true, speed - PLAYER_MAX_SPEED};
        used += SUPPORT_BYTES;
    }
    bool remote = data[ACTORS] & REMOTE_VIEWER;
    if (remote) {
        if (size - used < ORIGIN_BYTES || !read_origin(&next.remote.origin, data + used))
            return false;
        used += ORIGIN_BYTES;
    }
    for (int i = 0; i < PLAYERS; ++i)
        if (mask & (1u << i)) {
            if (size - used < ACTOR || !read_actor(&next, i, data + used))
                return false;
            if (next.players[i].spawned && !(next.spawned & (1u << i)))
                return false;
            used += ACTOR;
        }
    if (next.players[slot].spawned != !!(next.spawned & (1u << slot)))
        return false;
    if (remote) {
        if (!next.players[slot].spawned)
            return false;
        next.remote.player = next.players[slot];
        next.players[slot] = session_project_player(next.remote, next.origin);
    }
    const Player *p = &next.players[slot];
    if (next.support.moving && (!p->spawned || !p->grounded || p->flying))
        return false;
    bool coasting = data[SPAWNED] & COASTING;
    if (coasting && (next.support.moving || !p->spawned || p->flying || p->swimming))
        return false;
    next.carried = next.support.moving || coasting;
    unsigned mode = next.camera.mode;
    if (mode && (base->station || (mode != CAMERA_FREE && !next.players[mode - 1].spawned)))
        return false;
    Camera camera = crop(next.camera, next.origin, next.players, slot);

    // Validate plane lengths and ink before changing even the first cache slot.
    next.live = area(base, camera, next.widths[slot], STREAM_MARGIN);
    next.cached = area(base, camera, next.widths[slot], STREAM_MARGIN + 1);
    if (data[SPAWNED] & MOTION_PRESENT) {
        size_t n = read_motions(&next, data + used, size - used);
        if (!n)
            return false;
        used += n;
    }
    const uint8_t *updates[STREAM_TILES] = {0};
    bool has_skin[STREAM_TILES] = {0};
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
            WorkSet retained = UINT64_MAX;
            if (flags & 1)
                used += PIXELS;
            if (flags & ART_UNIFORM) {
                if (!(flags & ART_CHANGED) || (flags & ART_UNIFORM) == ART_UNIFORM)
                    return false;
            } else if (flags & ART_CHANGED) {
                if (used + 8 > size)
                    return false;
                WorkSet rows = frame_get(data + used, 8);
                retained = ~rows;
                size_t bytes = work_count(rows) * ART_ROW;
                if (!rows || used + 8 + bytes > size ||
                    !valid_art(cached ? &base->tiles[index] : NULL, data + used + 8, rows,
                               stream_contains(next.live, x, y) ? length : NULL, &has_skin[index]))
                    return false;
                used += 8 + bytes;
            }
            if (skins && changes.shrank && cached && !(flags & ART_UNIFORM) &&
                base->tiles[index].has_skin && !retained_art(&base->tiles[index], retained, length))
                return false;
            used += work_count((flags & MASK_FLAGS) >> 2) * MASK;
            if (used > size)
                return false;
        }
    if (used != size)
        return false;
    // Preserve the last complete picture only after the entire delta validates.
    StreamHistory *history = base->history;
    if (history)
        remember_view(base, history);
    for (int y = next.cached.top; y < next.cached.bottom; ++y)
        for (int x = next.cached.left; x < next.cached.right; ++x) {
            int index = stream_index(x, y);
            StreamTile *tile = &base->tiles[index];
            bool fresh = !stream_contains(prior, x, y);
            if (history)
                history->dirty[index] =
                    fresh || (updates[index] ? *updates[index] : tile->has_skin);
            if (!updates[index]) {
                if (tile->has_skin) {
                    skin_bake(&base->skins, tile->texels, tile->texels);
                    tile->has_skin = false;
                }
                continue;
            }
            if (fresh)
                memset(tile, 0, offsetof(StreamTile, texels));
            tile->has_skin |= has_skin[index];
            apply_tile(tile, updates[index]);
        }
    if (skins)
        for (unsigned i = 0; i < TEXTURE_DYNAMIC_COUNT; ++i)
            if (changes.pixels[i])
                replace_skin(base, i, changes.pixels[i], changes.length[i]);
    track_held(&next, s, slot, next.frame.slots[slot]);
    *s = next;
    return true;
}

static uint8_t collision(const void *context, int x, int y) {
    const StreamView *v = context;
    if (!stream_contains(v->state.live, x / TILE, y / TILE))
        return BARRIER;
    const StreamTile *tile = &v->tiles[stream_index(x / TILE, y / TILE)];
    uint64_t bit = UINT64_C(1) << (x % TILE);
    if (tile->foreground[y % TILE] & bit)
        return PROP_STEP;
    if (tile->airborne[y % TILE] & bit)
        return AIR;
    return tile->cells[sim_index(x, y)];
}

uint8_t stream_collision(const StreamView *view, int x, int y) {
    return collision(view, x, y);
}

void stream_record(Prediction *pending, uint32_t sample, Input in, const Origin *drag) {
    unsigned i = sample % STREAM_HISTORY;
    pending->sent = sample;
    pending->inputs[i] = in;
    pending->dragging[i] = drag != NULL;
    if (drag)
        pending->targets[i] = *drag;
}

// A retry carries the latest steering but still names the oldest tap. Replay
// the next queued tap at its first local opportunity, even before the retry
// is acknowledged. If the host has since passed that sample, start at the
// first outstanding one. The action number prevents a second application.
static Input local_input(const Prediction *pending, uint32_t seq, uint32_t action) {
    unsigned i = seq % STREAM_HISTORY;
    Input in = pending->inputs[i];
    if (in.action && in.action <= action) {
        in = frame_idle(in);
        if (pending->dragging[i]) {
            in.op = DRAG;
            in.x = pending->targets[i].x;
            in.y = pending->targets[i].y;
        }
    }
    const StreamPress *next = &pending->presses[action % STREAM_PRESSES];
    if (!in.action && action < UINT32_MAX && next->input.action == action + 1 && next->after < seq)
        return frame_steer(next->input, in.controls);
    return in;
}

// Close a quarter of the gap per input, at most one cell. A correction
// after a stall should not reverse a full-speed walk.
static int remaining(int offset) {
    if (offset > 4 * SUBCELL)
        return offset - SUBCELL;
    if (offset < -4 * SUBCELL)
        return offset + SUBCELL;
    return offset * 3 / 4;
}

// Compare two poses for the same input sequence. Only the discrepancy
// decays. The newest command contributes its entire displacement immediately.
static void reconcile(StreamCorrection *last, const Prediction *pending, PlayerField field,
                      Origin origin, int slot, const Player *before, Player *p) {
    int64_t x = (int64_t)origin.x * SUBCELL, y = (int64_t)origin.y * SUBCELL;
    int raw_x = p->x, raw_y = p->y;
    if (last->valid && last->slot == slot && last->discarded == pending->discarded &&
        last->sample <= pending->sent && pending->sent - last->sample <= 1) {
        bool advance = before && last->sample < pending->sent;
        const Player *same = advance ? before : p;
        int64_t dx = last->x - x - same->x, dy = last->y - y - same->y;
        // A host catching up after a stall can acknowledge the entire
        // preview in one tick, then take the remaining steps in a burst.
        enum { LIMIT = STREAM_LEAD * PLAYER_SPEED };
        if (dx >= -LIMIT && dx <= LIMIT && dy >= -LIMIT && dy <= LIMIT) {
            // At the lead limit a new command replaces an old step. Keep
            // the existing offset without inventing another step or
            // snapping back to the raw endpoint.
            if (!before) {
                dx = last->offset_x;
                dy = last->offset_y;
            } else if (advance) {
                dx = remaining((int)dx);
                dy = remaining((int)dy);
            }
            player_offset(p, field, (int)dx, p->grounded ? 0 : (int)dy);
        }
    }
    *last = (StreamCorrection){.x = x + p->x,
                               .y = y + p->y,
                               .offset_x = p->x - raw_x,
                               .offset_y = p->y - raw_y,
                               .sample = pending->sent,
                               .discarded = pending->discarded,
                               .slot = slot,
                               .valid = true};
}

StreamPreview stream_predict(const Materials *m, const StreamView *view, int slot,
                             const Prediction *pending, StreamCorrection *correction) {
    const StreamState *s = &view->state;
    StreamPreview preview = {.player = s->players[slot], .kick = s->kicks[slot]};
    preview.unconfirmed = stream_unconfirmed(pending, s->sample);
    bool replay = preview.unconfirmed && preview.unconfirmed <= STREAM_HISTORY &&
                  preview.player.spawned &&
                  nearby(s->live, preview.player.x / SUBCELL, preview.player.y / SUBCELL);
    if (correction && (!replay || s->carried))
        correction->valid = false;
    if (!replay)
        return preview;
    PlayerField field = {m, view, collision};
    Player before = preview.player;
    bool carried = s->carried;
    uint8_t movement = s->held_movement;
    uint64_t held = movement && !carried && s->sample > pending->discarded ? s->held : 0;
    uint64_t tick = s->frame.tick;
    uint32_t action = s->accepted;
    for (unsigned left = preview.unconfirmed; left && preview.count < STREAM_LEAD; --left) {
        uint32_t seq = pending->sent - left + 1;
        Input in = local_input(pending, seq, action);
        if (in.action)
            action = in.action;
        // Keep the start of the path fixed during a stall. Sliding the
        // whole window would undo a step of walking for each new idle
        // sample. Reserve the last two slots for presses and fresh steering.
        unsigned room = STREAM_LEAD - preview.count;
        if (!in.action && room <= 2 && left > room)
            continue;
        if (room == 1 && left > 1) {
            // A second press filled the last slot. As on the host, keep
            // the press target but let the latest sample steer it.
            in = frame_steer(in, pending->inputs[pending->sent % STREAM_HISTORY].controls);
        }
        // Movement prediction only reads controls and operations. Leave the
        // target in world space even when the confirmed grid has moved.
        preview.retries[preview.count] =
            in.op == IDLE && pending->inputs[seq % STREAM_HISTORY].action;
        preview.inputs[preview.count++] = in;
        // The confirmed pose already includes these steps. Keep the samples
        // for edit previews, but replay movement only from the first change.
        // Always apply the newest command and never skip a queued press.
        if (held && left > 1 && !in.action && (in.controls & MOVEMENT) == movement) {
            --held;
            continue;
        }
        held = 0;
        before = preview.player;
        ++tick;
        // The input pass works in the confirmed deck frame. The optional
        // Box2D forecast adds passive motion to both the rider and the deck.
        if (carried &&
            ((in.controls & (WALK_LEFT | WALK_RIGHT)) || in.op == JUMP || in.op == TOGGLE_FLIGHT)) {
            preview.player.vx = s->support.moving ? preview.player.vx - s->support.vx : 0;
            preview.player.vy = 0;
            carried = false;
        }
        if (!carried)
            player_predict(&preview.player, field, slot, in, tick);
        preview.kick = session_kick(preview.kick, in, preview.player.facing_left);
    }
    if (correction && !s->carried) {
        const Player *previous = preview.unconfirmed > STREAM_LEAD ? NULL : &before;
        reconcile(correction, pending, field, s->origin, slot, previous, &preview.player);
    }
    return preview;
}
