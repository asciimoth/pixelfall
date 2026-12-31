#include "forecast.h"
#include "player.h"
#include "pull.h"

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

typedef struct {
    const PropMotion *motion;
    GripPose grip;
    unsigned steps, limit;
    PullProgress pull;
    Input pulls[STREAM_LEAD]; // Grid-relative. Empty steps just coast.
    bool released;
} Drag;

// Match only a visible grip, or an exact pickable hit while waiting for
// pickup. Near misses, other players and missing masks need host resolution.
static Drag local_drag(const StreamView *v, int slot, const StreamPreview *preview,
                       PullProgress previous) {
    const StreamState *s = &v->state;
    Drag d = {.grip = s->grips[slot], .pull.action = s->accepted};
    Input last = s->frame.slots[slot];
    for (unsigned i = 0; i < preview->count; ++i) {
        Input in = preview->inputs[i];
        if (in.op != DRAG || in.x != d.pull.target.x || in.y != d.pull.target.y)
            d.pull.samples = 0;
        if (preview->retries[i] || rigid_pauses_drag(in.op))
            continue;
        if (in.op != GRAB && in.op != DRAG && in.op != TOSS) {
            if (in.radius && d.grip.id) {
                d.released = true;
                break;
            }
            continue;
        }
        int64_t x = (int64_t)in.x - s->origin.x, y = (int64_t)in.y - s->origin.y;
        if (x < 0 || x >= ROOM_W || y < 0 || y >= ROOM_H)
            break;
        if (in.op == DRAG) {
            d.pull.target = (Origin){in.x, in.y};
            ++d.pull.samples;
        }
        in.x = x;
        in.y = y;
        if (in.op == GRAB) {
            if (rigid_holding(d.grip) || !stream_contains(s->live, in.x / TILE, in.y / TILE))
                break;
            const StreamTile *t = &v->tiles[stream_index(in.x / TILE, in.y / TILE)];
            if (!(t->pickable[in.y % TILE] >> (in.x % TILE) & 1))
                break;
            for (int j = 0; j < PLAYERS; ++j)
                if (j != slot && player_covers(&s->players[j], in.x, in.y))
                    return (Drag){0};
            d.pull.action = in.action;
            d.grip = (GripPose){.id = 1, .x = in.x, .y = in.y};
        }
        if (!d.grip.id)
            break;
        if (in.op != TOSS || last.x != in.x || last.y != in.y)
            d.pulls[i] = in;
        d.steps = preview->count;
        if (in.op == TOSS) {
            d.released = true;
            break;
        }
        last = in;
    }
    int x = d.grip.x, y = d.grip.y;
    if (d.steps && stream_collision(v, x, y) == PROP_STEP)
        for (unsigned i = 0; i < s->motion_count; ++i)
            if (rigid_motion_at(&s->motions[i], x, y)) {
                d.motion = &s->motions[i];
                break;
            }
    d.limit = d.steps;
    if (d.pull.samples && d.pull.action == previous.action && previous.samples > d.pull.samples &&
        previous.target.x == d.pull.target.x && previous.target.y == d.pull.target.y) {
        d.limit = b2MinInt(STREAM_LEAD, d.steps + previous.samples - d.pull.samples);
        d.pull.distance = previous.distance;
    }
    return d;
}

static unsigned horizon(const Forecast *f, const Drag *drag, const PropMotion *m) {
    if (m == drag->motion)
        return drag->limit;
    return rigid_motion_moving(m) ? f->lead : 0;
}

static bool terrain(Forecast *f, const StreamView *v, const Materials *mat, b2WorldId world,
                    int *budget, const Drag *drag) {
    b2BodyDef def = b2DefaultBodyDef();
    b2BodyId ground = b2CreateBody(world, &def);
    bool visited[STREAM_TILES] = {0};
    TileRect live = v->state.live;
    for (unsigned i = 0; i < v->state.motion_count; ++i) {
        const PropMotion *m = &v->state.motions[i];
        PropRect b = m->bounds;
        unsigned steps = horizon(f, drag, m);
        if (!steps)
            continue;
        int speed = abs(m->vx) + abs(m->vy);
        if (m == drag->motion)
            speed = b2MaxInt(speed, PULL_SPEED * SCALE * SUBCELL / HZ);
        int pad = 4 + steps * speed / SUBCELL;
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
                  b2BodyId body, const GripPose grips[PLAYERS]) {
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
        GripPose g = grips[i];
        if (!g.id || !rigid_motion_at(m, g.x, g.y))
            continue;
        float u = g.x - b.x + 0.5f - hw, w = g.y - b.y + 0.5f - hh;
        f->grips[i] = g;
        f->grips[i].x = (int)floorf(cx + c * u - s * w);
        f->grips[i].y = (int)floorf(cy + s * u + c * w);
    }
    return true;
}

static void advance(b2WorldId world, const Drag *drag, b2BodyId held, b2Vec2 anchor, unsigned start,
                    unsigned end) {
    for (unsigned step = start; step < end; ++step) {
        Input in = drag->pulls[step];
        if (B2_IS_NON_NULL(held) && in.op)
            pull_apply(held, anchor, in.x, in.y, in.op == DRAG, false);
        b2World_Step(world, 1.f / HZ, 4);
    }
}

// Acknowledging a batch of retries can shorten a steady pull before
// the host has moved the grip that far. Reuse only identical pulls
// from the last draw, stopping at the old reach or a new obstacle.
static PullProgress finish_pull(b2WorldId world, const Drag *drag, b2BodyId held, b2Vec2 anchor) {
    Input in = drag->pulls[drag->steps - 1];
    b2Pos target = {(in.x + 0.5f) / SCALE, (in.y + 0.5f) / SCALE};
    PullProgress result = drag->pull;
    for (unsigned i = drag->steps;; ++i) {
        int previous = result.distance;
        result.distance =
            (int)roundf(SCALE * b2Distance(b2Body_GetWorldPoint(held, anchor), target));
        if (i == drag->limit || result.distance <= drag->pull.distance ||
            (i > drag->steps && result.distance >= previous))
            return result;
        pull_apply(held, anchor, in.x, in.y, true, false);
        b2World_Step(world, 1.f / HZ, 4);
        ++result.samples;
    }
}

static bool project(Forecast *f, const StreamView *v, const Materials *mat, int slot,
                    b2WorldId world, const Drag *drag) {
    const StreamState *s = &v->state;
    b2BodyId bodies[STREAM_MOTIONS] = {0}, held = b2_nullBodyId;
    b2Vec2 anchor = {0};
    GripPose grips[PLAYERS];
    memcpy(grips, s->grips, sizeof grips);
    int budget = SHAPES;
    float unit = (float)HZ / (SUBCELL * SCALE);
    for (unsigned i = 0; i < s->motion_count; ++i) {
        const PropMotion *m = &s->motions[i];
        if (!horizon(f, drag, m))
            continue;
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
        if (m == drag->motion) {
            held = bodies[i];
            grips[slot] = drag->grip;
            anchor = (b2Vec2){(drag->grip.x - b.x + 0.5f - 0.5f * b.width) / SCALE,
                              (drag->grip.y - b.y + 0.5f - 0.5f * b.height) / SCALE};
        }
    }
    if (!terrain(f, v, mat, world, &budget, drag))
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
    // A local pull has known inputs for the whole round trip. Capture
    // passive motion at the one-way horizon, then finish only the held
    // prop's preview so an extra pull cannot advance the camera or debris.
    advance(world, drag, held, anchor, 0, f->lead);
    for (unsigned i = 0; i < s->motion_count; ++i)
        if (B2_IS_NON_NULL(bodies[i]) && &s->motions[i] != drag->motion &&
            !stamp(f, v, mat, &s->motions[i], bodies[i], grips))
            return false;
    if (B2_IS_NON_NULL(rider)) {
        b2Pos at = b2Body_GetPosition(rider);
        f->rider_dx = (int)roundf((at.x * SCALE - 0.5f * PLAYER_W) * SUBCELL) - p.x;
        f->rider_dy = (int)roundf((at.y * SCALE - 0.5f * PLAYER_H) * SUBCELL) - p.y;
    }
    if (drag->motion) {
        advance(world, drag, held, anchor, f->lead, drag->steps);
        if (drag->pull.samples)
            f->pull = finish_pull(world, drag, held, anchor);
        return stamp(f, v, mat, drag->motion, held, grips);
    }
    return true;
}

static void reset(Forecast *f, const StreamState *s) {
    memset(f->changed, 0, sizeof f->changed);
    memcpy(f->grips, s->grips, sizeof f->grips);
    f->count = 0;
    f->pull = (PullProgress){0};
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
    // Passive motion cannot outlast the available input preview.
    if (lead > FORECAST_PASSIVE)
        lead = FORECAST_PASSIVE;
    if (lead > preview->count)
        lead = preview->count;
    Drag drag = local_drag(v, slot, preview, f->pull);
    bool passive = false;
    for (unsigned i = 0; i < s->motion_count; ++i)
        passive |= rigid_motion_moving(&s->motions[i]);
    if (!passive)
        lead = 0;
    f->source = v;
    f->tick = s->frame.tick;
    f->pending = pending;
    if (!same || lead != f->attempted || drag.motion || f->steered || drag.released) {
        f->steered = drag.motion || drag.released;
        reset(f, s);
        f->attempted = f->lead = lead;
        if (lead || drag.motion) {
            b2WorldDef def = b2DefaultWorldDef();
            def.gravity.y = 24;
            def.maximumLinearSpeed = 80;
            b2WorldId world = b2CreateWorld(&def);
            if (B2_IS_NULL(world)) {
                f->attempted = f->lead = 0;
                return;
            }
            if (!project(f, v, mat, slot, world, &drag)) {
                reset(f, s);
                f->lead = 0;
            }
            b2DestroyWorld(world);
        }
        if (drag.released)
            f->grips[slot] = (GripPose){0};
    }
    int x = preview->player.x + f->rider_dx;
    int y = preview->player.y + f->rider_dy;
    if ((unsigned)x <= (ROOM_W - PLAYER_W) * SUBCELL &&
        (unsigned)y <= (ROOM_H - PLAYER_H) * SUBCELL) {
        preview->player.x = x;
        preview->player.y = y;
    }
}
