#include "stream.h"
#include "player.h"
#include "prop.h"

#include <assert.h>
#include <string.h>

enum {
    HEADER = 8 + 8 + 4 + 4 + 8 + 1,
    ACTOR = PLAYER_BYTES + INPUT_BYTES + 1 + 1 + 2 + 2 + 2,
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

void stream_manifest(StreamManifest *manifest, const TextureCatalog *catalog) {
    *manifest = (StreamManifest){.presentation = texture_presentation(catalog)};
    for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role)
        manifest->bindings[role] = texture_binding(catalog, role);
    for (int key = TOOL_FIRST_CUSTOM; key <= TOOL_LAST_CUSTOM; ++key) {
        const PropTool *binding = prop_binding(catalog, key);
        if (!binding)
            continue;
        StreamTool *tool = &manifest->tools[key];
        tool->count = binding->count;
        tool->color = binding->color;
        tool->position = binding->position;
        tool->alternate = binding->alternate;
        tool->allow_background = binding->variants[0].allow_background;
        memcpy(tool->label, binding->label, sizeof tool->label);
        for (int i = 0; i < tool->count; ++i) {
            const PropDef *def = &binding->variants[i];
            tool->variants[stream_variant(tool, i + 1)] =
                (StreamVariant){.mask = def->mask ? def->mask->id : 0,
                                .width = def->width,
                                .height = def->height,
                                .bottom = def->bottom,
                                .background = def->background};
        }
    }
}

PropShape stream_shape(const StreamManifest *manifest, Input input, TextureId *mask) {
    *mask = 0;
    if (!frame_places_prop(input.tool))
        return (PropShape){0};
    const StreamTool *tool = &manifest->tools[input.tool];
    const StreamVariant *v = &tool->variants[stream_variant(tool, input.radius)];
    PropDef def = {.width = v->width,
                   .height = v->height,
                   .bottom = v->bottom,
                   .background = v->background,
                   .allow_background = tool->allow_background};
    PropShape shape = rigid_tool_shape(input, &def);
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
    for (int key = TOOL_FIRST_CUSTOM; key <= TOOL_LAST_CUSTOM; ++key) {
        const StreamTool *tool = &manifest->tools[key];
        if (!tool->count)
            continue;
        ++*count;
        p[0] = key;
        p[1] = tool->count;
        p[2] = tool->position;
        p[3] = tool->alternate;
        p[4] = tool->allow_background;
        frame_put(p + 5, tool->color, 3);
        size_t n = strlen(tool->label);
        p[8] = n;
        memcpy(p + STREAM_TOOL_HEADER, tool->label, n);
        p += STREAM_TOOL_HEADER + n;
        for (int i = 1; i <= tool->count; ++i) {
            const StreamVariant *v = &tool->variants[stream_variant(tool, i)];
            p[0] = v->width;
            p[1] = v->height;
            p[2] = v->bottom | v->background << 1;
            frame_put(p + 3, v->mask, 2);
            p += STREAM_VARIANT_BYTES;
        }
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
        if (size - used < STREAM_TOOL_HEADER)
            return 0;
        const uint8_t *p = data + used;
        unsigned key = p[0], variants = p[1], n = p[8];
        if (key <= previous || !frame_places_prop(key) || !variants || variants > MAX_RADIUS ||
            !n || n > STREAM_LABEL || p[4] > 1 ||
            (p[3] && (!frame_places_prop(p[3]) || p[3] == key)) ||
            STREAM_TOOL_HEADER + n + STREAM_VARIANT_BYTES * variants > size - used)
            return 0;
        StreamTool *tool = &next.tools[key];
        tool->count = variants;
        tool->position = p[2];
        tool->alternate = p[3];
        tool->allow_background = p[4];
        tool->color = frame_get(p + 5, 3);
        for (unsigned i = 0; i < n; ++i) {
            uint8_t c = p[STREAM_TOOL_HEADER + i];
            if (c < ' ' || c > '~')
                return 0;
            tool->label[i] = c;
        }
        used += STREAM_TOOL_HEADER + n;
        for (unsigned i = 1; i <= variants; ++i) {
            p = data + used;
            StreamVariant *v = &tool->variants[stream_variant(tool, i)];
            v->width = p[0];
            v->height = p[1];
            v->bottom = p[2] & 1;
            v->background = p[2] & 2;
            v->mask = frame_get(p + 3, 2);
            if (p[2] > 3 || (v->background && tool->allow_background) || texture_dynamic(v->mask) ||
                !rigid_valid_prop(&(PropDef){.width = v->width, .height = v->height}))
                return 0;
            used += STREAM_VARIANT_BYTES;
        }
        previous = key;
    }
    for (int key = TOOL_FIRST_CUSTOM; key <= TOOL_LAST_CUSTOM; ++key)
        if (next.tools[key].alternate && !next.tools[next.tools[key].alternate].count)
            return 0;
    *manifest = next;
    return used;
}

static TileRect area(const StreamView *base, const Player *player, int width, int tiles) {
    if (base->station)
        return (TileRect){0, 0, VIEW_W / TILE, VIEW_H / TILE};
    Viewport size = session_viewport(width);
    Camera c = session_reframe(session_follow(player), size);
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
                     uint8_t *data) {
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

// Only changed planes occupy space before compression. XOR keeps unchanged
// pixels zero even when the underlying texture or terrain is noisy.
static size_t write_tile(StreamTile *old, const Snapshot *v, int t, uint8_t *out, uint64_t ticks,
                         StreamDemand *demand, WorkSet *image_rows, const Texel *frozen) {
    *out = 0;
    size_t n = 1;
    if (memcmp(old->cells, v->cells[t], PIXELS)) {
        *out |= 1;
        predict_cells(old->cells, ticks);
        for (int j = 0; j < PIXELS; ++j)
            out[n++] = old->cells[j] ^ v->cells[t][j];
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
    TileRect live = area(&base->view, &view->players[slot], widths[slot], STREAM_MARGIN);
    TileRect cached = area(&base->view, &view->players[slot], widths[slot], STREAM_MARGIN + 1);
    frame_put(data, baseline(s), 8);
    frame_put(data + 8, view->frame.tick, 8);
    frame_put(data + 16, accepted, 4);
    frame_put(data + 20, sample, 4);
    frame_put(data + 24, view->origin.x, 4);
    frame_put(data + 28, view->origin.y, 4);
    size_t used = actors(view, slot, live, widths, data);
    if (!used)
        return 0;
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
            used += write_tile(old, view, t, data + used, view->frame.tick - s->frame.tick,
                               active ? &base->live : &base->prefetch, &base->image_rows[index],
                               freeze ? frozen : NULL);
        }
    size_t skin_bytes = write_skins(base, &view->overlay.skins, data + used);
    if (skin_bytes) {
        data[HEADER - 1] |= SKIN_UPDATES;
        used += skin_bytes;
    }
    s->frame.tick = view->frame.tick;
    memcpy(s->widths, widths, sizeof widths);
    s->live = live;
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
                if (ink > ARROW_LAST_INK && ink != BARE_INK && ink != BARE_ROCK_INK &&
                    !texture_is_paint(ink & ~OVERLAY_INK))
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

static void apply_tile(StreamTile *tile, const uint8_t *data, uint64_t ticks) {
    uint8_t flags = *data++;
    if (flags & 1) {
        predict_cells(tile->cells, ticks);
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
    unsigned mask = data[HEADER - 1] & ~SKIN_UPDATES;
    bool skins = data[HEADER - 1] & SKIN_UPDATES;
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
    next.live = area(base, &next.players[slot], next.widths[slot], STREAM_MARGIN);
    next.cached = area(base, &next.players[slot], next.widths[slot], STREAM_MARGIN + 1);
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
            used += work_count((flags & 63) >> 2) * MASK;
            if (used > size)
                return false;
        }
    if (used != size)
        return false;
    for (int y = next.cached.top; y < next.cached.bottom; ++y)
        for (int x = next.cached.left; x < next.cached.right; ++x) {
            int index = stream_index(x, y);
            StreamTile *tile = &base->tiles[index];
            if (!updates[index]) {
                if (tile->has_skin) {
                    skin_bake(&base->skins, tile->texels, tile->texels);
                    tile->has_skin = false;
                }
                continue;
            }
            if (!stream_contains(prior, x, y))
                memset(tile, 0, offsetof(StreamTile, texels));
            tile->has_skin |= has_skin[index];
            apply_tile(tile, updates[index], next.frame.tick - s->frame.tick);
        }
    if (skins)
        for (unsigned i = 0; i < TEXTURE_DYNAMIC_COUNT; ++i)
            if (changes.pixels[i])
                replace_skin(base, i, changes.pixels[i], changes.length[i]);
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
