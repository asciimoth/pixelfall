#ifndef PIXELFALL_STREAM_CHECK_H
#define PIXELFALL_STREAM_CHECK_H

#include "stream.h"
#include "builtin.h"
#include "player.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

// Inspect the host's original snapshot independently of a network client.
static inline uint8_t snapshot_ink(const Snapshot *s, int x, int y) {
    return builtin_texel(seed_systems(ROOM_SEED).art, session_texel(s, x, y));
}

static inline void check_tiles(const StreamView *client, const Snapshot *view) {
    const StreamState *s = &client->state;
    assert(s->frame.tick == view->frame.tick);
    assert(s->origin.x == view->origin.x && s->origin.y == view->origin.y);
    TileRect r = s->live;
    assert(r.left < r.right && r.top < r.bottom);
    assert(r.right - r.left <= STREAM_COLS && r.bottom - r.top <= STREAM_ROWS);
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            int t = y * COLS + x;
            const StreamTile *tile = &client->tiles[stream_index(x, y)];
            const RigidOverlay *o = &view->overlay;
            assert(!memcmp(tile->cells, view->cells[t], sizeof tile->cells));
            const Texel *source = art_read(&o->texel, t);
            const Texel *decoded =
                tile->art <= LOADING_INK ? o->texel.pages[tile->art] : tile->texels;
            assert(stream_texel(tile, 0) == source[0]);
            assert(!memcmp(decoded, source, sizeof(ArtTile)));
            assert(!memcmp(tile->foreground, o->foreground + t * TILE, sizeof tile->foreground));
            assert(!memcmp(tile->background, o->background + t * TILE, sizeof tile->background));
            assert(!memcmp(tile->pickable, o->pickable + t * TILE, sizeof tile->pickable));
            assert(!memcmp(tile->airborne, o->airborne + t * TILE, sizeof tile->airborne));
        }
}

// Compare the decoded presentation fields with the source at the same tick.
// Hidden cursors and out-of-view actors intentionally have no coordinates.
static inline void check_view(const StreamView *client, const Snapshot *view, int slot) {
    check_tiles(client, view);
    const StreamState *s = &client->state;
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &view->players[i];
        Input in = view->frame.slots[i];
        bool visible = i == slot ||
                       (p->spawned && p->x >= 0 && p->y >= 0 &&
                        stream_contains(s->live, p->x / (SUBCELL * TILE), p->y / (SUBCELL * TILE)));
        uint8_t a[PLAYER_BYTES], b[PLAYER_BYTES];
        assert(player_encode(a, sizeof a, visible ? p : &(Player){0}));
        assert(player_encode(b, sizeof b, &s->players[i]));
        assert(!memcmp(a, b, sizeof a));
        if (visible) {
            assert(s->kicks[i].ticks_left == view->kicks[i].ticks_left);
            assert(s->kicks[i].facing_left == view->kicks[i].facing_left);
            assert((in.controls & MOVEMENT) == (s->frame.slots[i].controls & MOVEMENT));
        }
        GripPose g = view->grips[i];
        if (rigid_holding(g) && stream_contains(s->live, g.x / TILE, g.y / TILE)) {
            assert(s->grips[i].id == (g.id != 0) && s->grips[i].player == g.player);
            assert(s->grips[i].x == g.x && s->grips[i].y == g.y);
        } else
            assert(!rigid_holding(s->grips[i]));
        if (in.radius && !(in.controls & HIDE_CURSOR) &&
            stream_contains(s->live, in.x / TILE, in.y / TILE)) {
            Input got = s->frame.slots[i];
            assert(got.x == in.x && got.y == in.y && got.radius == in.radius);
            assert(got.tool == in.tool && got.action == in.action);
        }
    }
}

typedef struct {
    StreamSender base;
    StreamView client;
    uint8_t data[STREAM_BYTES];
} TestStream;

// One input sample per tick. A fresh pair can start at any published tick.
static inline const StreamView *stream_update(TestStream *link, const Snapshot *v, int slot,
                                              uint32_t action) {
    assert(v->frame.tick <= UINT32_MAX);
    uint32_t sample = v->frame.tick;
    size_t n = stream_write(&link->base, v, slot, action, sample, link->data, sizeof link->data);
    assert(n && stream_read(&link->client, slot, (StreamLimits){0, sample, action}, link->data, n));
    assert(link->client.state.sample == sample && link->client.state.accepted == action);
    check_view(&link->client, v, slot);
    return &link->client;
}

static inline const StreamView *stream_check(TestStream *link, const Session *s, int slot) {
    return stream_update(link, session_view(s, UINT64_MAX), slot, s->controls[slot].accepted);
}

#endif
