#include "forecast.h"
#include "player.h"

#include <box2d/box2d.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { SCALE = RIGID_CELLS_PER_METER, SHAPES = 1024 };

// Copy on first write. Neither of the two ordered delta baselines can be
// modified, even briefly, by a speculative draw.
static StreamTile *edit(Forecast *f, const StreamView *v, int x, int y) {
    int i = stream_index(x / TILE, y / TILE);
    if (!f->changed[i]) {
        if (f->count == FORECAST_TILES)
            return NULL;
        StreamTile *t = &f->tiles[f->count++];
        f->changed[i] = t;
        *t = v->tiles[i];
        if (t->art <= LOADING_INK) {
            for (int j = 0; j < TILE * TILE; ++j)
                t->texels[j] = t->art;
            t->art = LOADING_INK + 1;
        }
    }
    return f->changed[i];
}

// An implicit mask is the intersection of the box and confirmed foreground.
// Discard missing pixels, never clear a background or terrain cell.
static bool lift(Forecast *f, const StreamView *v, const PropMotion *m,
                 uint64_t rows[MOTION_SIDE]) {
    PropRect b = m->bounds;
    bool any = false;
    for (int j = 0; j < b.height; ++j) {
        int y = b.y + j;
        uint64_t row = m->rows[j];
        while (row) {
            int k = work_pop(&row), x = b.x + k;
            StreamTile *t = edit(f, v, x, y);
            if (!t)
                return false;
            uint64_t bit = UINT64_C(1) << (x % TILE);
            if (!(t->foreground[y % TILE] & bit))
                continue;
            any = true;
            work_add(&rows[j], k);
            t->foreground[y % TILE] &= ~bit;
            t->pickable[y % TILE] &= ~bit;
            t->cells[sim_index(x, y)] = AIR;
            t->texels[sim_index(x, y)] = 0;
        }
    }
    return any;
}

// Merge identical horizontal spans into boxes. The global budget also
// bounds work on noisy terrain and fragmented or malformed masks.
static bool boxes(b2BodyId body, uint64_t rows[TILE], int height, float left, float top,
                  int *budget) {
    b2ShapeDef shape = b2DefaultShapeDef();
    shape.updateBodyMass = false;
    for (int y = 0; y < height; ++y)
        while (rows[y]) {
            if (!*budget)
                return false;
            --*budget;
            int x = __builtin_ctzll(rows[y]);
            uint64_t rest = ~(rows[y] >> x);
            int width = rest ? __builtin_ctzll(rest) : 64;
            uint64_t mask = (UINT64_MAX >> (64 - width)) << x;
            int end = y;
            do
                rows[end++] &= ~mask;
            while (end < height && (rows[end] & mask) == mask);
            b2Vec2 c = {(left + x + 0.5f * width) / SCALE, (top + y + 0.5f * (end - y)) / SCALE};
            b2Polygon box =
                b2MakeOffsetBox(0.5f * width / SCALE, 0.5f * (end - y) / SCALE, c, b2Rot_identity);
            b2CreatePolygonShape(body, &shape, &box);
        }
    return true;
}

static bool terrain(Forecast *f, const StreamView *v, const Materials *mat, b2WorldId world,
                    int *budget) {
    b2BodyDef def = b2DefaultBodyDef();
    b2BodyId ground = b2CreateBody(world, &def);
    bool visited[STREAM_TILES] = {0};
    TileRect live = v->state.live;
    for (unsigned i = 0; i < v->state.motion_count; ++i) {
        const PropMotion *m = &v->state.motions[i];
        PropRect b = m->bounds;
        int pad = 4 + f->lead * (abs(m->vx) + abs(m->vy)) / SUBCELL;
        for (int ty = (b.y - pad) / TILE; ty <= (b.y + b.height + pad) / TILE; ++ty)
            for (int tx = (b.x - pad) / TILE; tx <= (b.x + b.width + pad) / TILE; ++tx) {
                if (!stream_contains(live, tx, ty))
                    continue;
                int index = stream_index(tx, ty);
                if (visited[index])
                    continue;
                visited[index] = true;
                const StreamTile *t = forecast_tile(f, v, index);
                uint64_t rows[TILE];
                for (int j = 0; j < TILE; ++j) {
                    rows[j] = t->foreground[j];
                    for (int k = 0; k < TILE; ++k)
                        if (material_solid(mat, t->cells[j * TILE + k]))
                            work_add(&rows[j], k);
                }
                if (!boxes(ground, rows, TILE, tx * TILE, ty * TILE, budget))
                    return false;
            }
    }
    return true;
}

static bool stamp(Forecast *f, const StreamView *v, const Materials *mat, const PropMotion *m,
                  b2BodyId body) {
    PropRect b = m->bounds;
    b2WorldTransform pose = b2Body_GetTransform(body);
    float cx = pose.p.x * SCALE, cy = pose.p.y * SCALE;
    float c = pose.q.c, s = pose.q.s;
    float hw = 0.5f * b.width, hh = 0.5f * b.height;
    float dx = fabsf(c) * hw + fabsf(s) * hh, dy = fabsf(s) * hw + fabsf(c) * hh;
    // Inverse sampling avoids holes when an arm or a wheel rotates.
    for (int y = (int)floorf(cy - dy); y < cy + dy; ++y)
        for (int x = (int)floorf(cx - dx); x < cx + dx; ++x) {
            float u = x + 0.5f - cx, w = y + 0.5f - cy;
            int a = (int)floorf(hw + c * u + s * w), j = (int)floorf(hh - s * u + c * w);
            if ((unsigned)a >= (unsigned)b.width || (unsigned)j >= (unsigned)b.height ||
                !(m->rows[j] >> a & 1) || x < 0 || y < 0 ||
                !stream_contains(v->state.live, x / TILE, y / TILE))
                continue;
            int sx = b.x + a, sy = b.y + j;
            const StreamTile *src = &v->tiles[stream_index(sx / TILE, sy / TILE)];
            if (!(src->foreground[sy % TILE] >> (sx % TILE) & 1))
                continue;
            if (v->tiles[stream_index(x / TILE, y / TILE)].art == LOADING_INK)
                continue;
            StreamTile *t = edit(f, v, x, y);
            if (!t)
                return false;
            int k = sim_index(x, y), from = sim_index(sx, sy);
            // The foreground covers fluid, drops and background props. Hide
            // their picking and layer flags only in this presentation copy.
            uint64_t bit = UINT64_C(1) << (x % TILE);
            uint8_t cell = t->cells[k];
            if ((t->foreground[y % TILE] & bit) ||
                (cell != AIR && !material_liquid(mat, cell) && mat->cells[cell].kind != GAS &&
                 !(t->airborne[y % TILE] & bit)))
                continue;
            t->background[y % TILE] &= ~bit;
            t->airborne[y % TILE] &= ~bit;
            t->pickable[y % TILE] &= ~bit;
            t->cells[k] = src->cells[from];
            t->texels[k] = stream_texel(src, from);
            work_add(&t->foreground[y % TILE], x % TILE);
            if (src->pickable[sy % TILE] >> (sx % TILE) & 1)
                work_add(&t->pickable[y % TILE], x % TILE);
        }
    for (int i = 0; i < PLAYERS; ++i) {
        GripPose g = v->state.grips[i];
        int a = g.x - b.x, j = g.y - b.y;
        if (!g.id || (unsigned)a >= (unsigned)b.width || (unsigned)j >= (unsigned)b.height ||
            !(m->rows[j] >> a & 1))
            continue;
        float u = a + 0.5f - hw, w = j + 0.5f - hh;
        f->grips[i].x = (int)floorf(cx + c * u - s * w);
        f->grips[i].y = (int)floorf(cy + s * u + c * w);
    }
    return true;
}

static bool project(Forecast *f, const StreamView *v, const Materials *mat, int slot,
                    b2WorldId world) {
    const StreamState *s = &v->state;
    b2BodyId bodies[STREAM_MOTIONS];
    int budget = SHAPES;
    float unit = (float)HZ / (SUBCELL * SCALE);
    for (unsigned i = 0; i < s->motion_count; ++i) {
        const PropMotion *m = &s->motions[i];
        PropRect b = m->bounds;
        uint64_t rows[TILE] = {0};
        if (!lift(f, v, m, rows))
            return false;
        b2BodyDef def = b2DefaultBodyDef();
        def.type = b2_dynamicBody;
        def.position = (b2Pos){(b.x + 0.5f * b.width) / SCALE, (b.y + 0.5f * b.height) / SCALE};
        def.linearVelocity = (b2Vec2){m->vx * unit, m->vy * unit};
        def.angularVelocity = m->spin * (HZ / 256.f);
        bodies[i] = b2CreateBody(world, &def);
        if (!boxes(bodies[i], rows, b.height, -0.5f * b.width, -0.5f * b.height, &budget))
            return false;
        b2Body_UpdateMassFromShapes(bodies[i]);
    }
    if (!terrain(f, v, mat, world, &budget))
        return false;
    Player p = s->players[slot];
    b2BodyId rider = b2_nullBodyId;
    if (s->carried && p.spawned) {
        b2BodyDef def = b2DefaultBodyDef();
        def.type = b2_dynamicBody;
        def.position = (b2Pos){(p.x / (float)SUBCELL + 0.5f * PLAYER_W) / SCALE,
                               (p.y / (float)SUBCELL + 0.5f * PLAYER_H) / SCALE};
        // stream_predict already contributes walking relative to the deck.
        int vx = s->support.moving ? s->support.vx : p.vx;
        def.linearVelocity = (b2Vec2){vx * unit, p.vy * unit};
        def.motionLocks.angularZ = true;
        def.gravityScale = PLAYER_GRAVITY * unit * HZ / 24;
        rider = b2CreateBody(world, &def);
        float radius = (float)PLAYER_RADIUS / (SCALE * SUBCELL);
        b2Polygon box = b2MakeRoundedBox(0.5f * PLAYER_W / SCALE - radius,
                                         0.5f * PLAYER_H / SCALE - radius, radius);
        b2ShapeDef shape = b2DefaultShapeDef();
        shape.material.friction = 0;
        b2CreatePolygonShape(rider, &shape, &box);
    }
    for (unsigned step = 0; step < f->lead; ++step)
        b2World_Step(world, 1.f / HZ, 4);
    for (unsigned i = 0; i < s->motion_count; ++i)
        if (!stamp(f, v, mat, &s->motions[i], bodies[i]))
            return false;
    if (B2_IS_NON_NULL(rider)) {
        b2Pos at = b2Body_GetPosition(rider);
        f->rider_dx = (int)roundf((at.x * SCALE - 0.5f * PLAYER_W) * SUBCELL) - p.x;
        f->rider_dy = (int)roundf((at.y * SCALE - 0.5f * PLAYER_H) * SUBCELL) - p.y;
    }
    return true;
}

static void reset(Forecast *f, const StreamState *s) {
    memset(f->changed, 0, sizeof f->changed);
    memcpy(f->grips, s->grips, sizeof f->grips);
    f->count = 0;
    f->rider_dx = f->rider_dy = 0;
}

void forecast_update(Forecast *f, const StreamView *v, const Materials *mat, int slot,
                     StreamPreview *preview) {
    const StreamState *s = &v->state;
    unsigned pending = preview->unconfirmed;
    // The sample acknowledgment includes both directions of the trip.
    // Ignore a normal one or two samples on loopback. When the same
    // picture stays on screen, advance once per new input and hold at the cap.
    unsigned lead = pending > 2 ? pending / 2 : 0;
    bool same = v == f->source && s->frame.tick == f->tick;
    if (same && f->attempted && pending >= f->pending)
        lead = f->attempted + (pending - f->pending);
    // Input history can end early at an unresolved Lua action.
    if (lead > preview->count)
        lead = preview->count;
    if (!s->motion_count)
        lead = 0;
    f->source = v;
    f->tick = s->frame.tick;
    f->pending = pending;
    if (!same || lead != f->attempted) {
        reset(f, s);
        f->attempted = f->lead = lead;
        if (lead) {
            b2WorldDef def = b2DefaultWorldDef();
            def.gravity.y = 24;
            def.maximumLinearSpeed = 80;
            b2WorldId world = b2CreateWorld(&def);
            if (B2_IS_NULL(world)) {
                f->attempted = f->lead = 0;
                return;
            }
            if (!project(f, v, mat, slot, world)) {
                reset(f, s);
                f->lead = 0;
            }
            b2DestroyWorld(world);
        }
    }
    int x = preview->player.x + f->rider_dx;
    int y = preview->player.y + f->rider_dy;
    if ((unsigned)x <= (ROOM_W - PLAYER_W) * SUBCELL &&
        (unsigned)y <= (ROOM_H - PLAYER_H) * SUBCELL) {
        preview->player.x = x;
        preview->player.y = y;
    }
}
