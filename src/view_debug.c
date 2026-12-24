#include "view_debug.h"
#include "frontier.h"
#include "regions.h"

#include <box2d/box2d.h>
#include <inttypes.h>
#include <math.h>

enum { SHAPE = 0x51ffae, CONTACT = 0xffdc52, NORMAL = 0xff476b, GRID = 0x65caff };

static bool ink(SDL_Renderer *r, uint32_t rgb) {
    return SDL_SetRenderDrawColor(r, rgb >> 16, rgb >> 8, rgb, 255);
}

typedef struct {
    SDL_Renderer *renderer;
    SDL_FRect room;
    float x, y; // Grid origin on the logical canvas.
    int shapes, points;
    bool ok;
} Overlay;

static SDL_FPoint project(const Overlay *o, b2Pos p) {
    return (SDL_FPoint){o->x + p.x * RIGID_CELLS_PER_METER, o->y + p.y * RIGID_CELLS_PER_METER};
}

static void outline(Overlay *o, SDL_FPoint *points, int count) {
    points[count] = points[0];
    ++o->shapes;
    o->ok = o->ok && ink(o->renderer, SHAPE) && SDL_RenderLines(o->renderer, points, count + 1);
}

static void polygon(b2WorldTransform pose, const b2Vec2 *vertices, int count, float radius,
                    b2HexColor color, void *context) {
    (void)color;
    Overlay *o = context;
    SDL_FPoint path[3 * B2_MAX_POLYGON_VERTICES + 1];
    int n = 0;
    for (int i = 0; i < count; ++i) {
        b2Vec2 v = vertices[i];
        if (!radius) {
            path[n++] = project(o, b2TransformWorldPoint(pose, v));
            continue;
        }
        // Box2D supplies the inner box of a rounded character. Trace the rim
        // between each pair of outward edge normals, including the feet.
        b2Vec2 prev = vertices[(i + count - 1) % count], next = vertices[(i + 1) % count];
        b2Vec2 a = b2Normalize(b2RightPerp(b2Sub(v, prev)));
        b2Vec2 b = b2Normalize(b2RightPerp(b2Sub(next, v)));
        b2Vec2 arc[] = {a, b2Normalize(b2Add(a, b)), b};
        for (int k = 0; k < 3; ++k)
            path[n++] = project(o, b2TransformWorldPoint(pose, b2MulAdd(v, radius, arc[k])));
    }
    outline(o, path, n);
}

static void circle(b2WorldTransform pose, b2Vec2 center, float radius, b2HexColor color,
                   void *context) {
    (void)color;
    Overlay *o = context;
    enum { STEPS = 32 };
    SDL_FPoint path[STEPS + 1];
    SDL_FPoint p = project(o, b2TransformWorldPoint(pose, center));
    for (int i = 0; i < STEPS; ++i) {
        float angle = 2 * SDL_PI_F * i / STEPS;
        path[i] = (SDL_FPoint){p.x + radius * RIGID_CELLS_PER_METER * cosf(angle),
                               p.y + radius * RIGID_CELLS_PER_METER * sinf(angle)};
    }
    outline(o, path, STEPS);
}

static void contact(b2Pos position, float size, b2HexColor color, void *context) {
    (void)size;
    (void)color;
    Overlay *o = context;
    SDL_FPoint p = project(o, position);
    ++o->points;
    o->ok = o->ok && ink(o->renderer, CONTACT) &&
            SDL_RenderFillRect(o->renderer, &(SDL_FRect){p.x - 1, p.y - 1, 3, 3});
}

static void normal(b2Pos start, b2Pos end, b2HexColor color, void *context) {
    (void)color;
    Overlay *o = context;
    SDL_FPoint a = project(o, start), b = project(o, end);
    o->ok = o->ok && ink(o->renderer, NORMAL) && SDL_RenderLine(o->renderer, a.x, a.y, b.x, b.y);
}

static void solver(void *context, const World *world, Camera camera) {
    Overlay *o = context;
    SDL_FRect room = o->room;
    o->x = room.x - camera.left;
    o->y = room.y - camera.top;
    const float scale = 1.f / RIGID_CELLS_PER_METER;
    b2DebugDraw draw = b2DefaultDebugDraw();
    draw.drawingBounds = (b2AABB){{camera.left * scale, camera.top * scale},
                                  {(camera.left + room.w) * scale, (camera.top + room.h) * scale}};
    draw.context = o;
    draw.drawShapes = draw.drawContacts = draw.drawContactNormals = true;
    draw.DrawSolidPolygonFcn = polygon;
    draw.DrawSolidCircleFcn = circle;
    draw.DrawPointFcn = contact;
    draw.DrawLineFcn = normal;
    rigid_debug_draw(world, &draw);
}

static bool chunks(SDL_Renderer *r, SDL_FRect room, Camera camera, const Snapshot *s,
                   const StreamView *stream) {
    TileRect visible = sim_rect(camera.left, camera.top, camera.left + (int)room.w - 1,
                                camera.top + (int)room.h - 1);
    for (int y = visible.top; y < visible.bottom; ++y)
        for (int x = visible.left; x < visible.right; ++x) {
            bool active = stream ? stream_contains(stream->state.live, x, y)
                                 : sim_marked(&s->active_tiles, y * COLS + x);
            float left = room.x + x * TILE - camera.left, top = room.y + y * TILE - camera.top;
            SDL_FPoint dots[TILE / 2];
            int n = 0;
            for (int i = 0; i < TILE; i += 4) {
                dots[n++] = (SDL_FPoint){left + i, top};
                dots[n++] = (SDL_FPoint){left, top + i};
            }
            if (!ink(r, active ? GRID : 0x9493ad) || !SDL_RenderPoints(r, dots, n) ||
                !SDL_RenderLine(r, left - 2, top, left + 2, top) ||
                !SDL_RenderLine(r, left, top - 2, left, top + 2))
                return false;
        }
    return true;
}

// A joining player has the prediction field, without Box2D bodies or manifolds.
// Mark transitions between blocked and passable cells in one scan of the crop.
static bool prediction(SDL_Renderer *r, SDL_FRect room, Camera camera, const StreamView *stream,
                       const Player *players) {
    bool above[VIEW_MAX_W] = {0};
    if (!ink(r, SHAPE))
        return false;
    for (int row = 0; row < room.h; ++row) {
        SDL_FPoint edge[VIEW_MAX_W];
        int n = 0;
        bool left = false;
        for (int col = 0; col < room.w; ++col) {
            int x = camera.left + col, y = camera.top + row;
            bool blocked = (unsigned)x < ROOM_W && (unsigned)y < ROOM_H &&
                           sim_blocks_player(stream_collision(stream, x, y));
            if ((col && blocked != left) || (row && blocked != above[col]))
                edge[n++] = (SDL_FPoint){room.x + col, room.y + row};
            above[col] = left = blocked;
        }
        if (n && !SDL_RenderPoints(r, edge, n))
            return false;
    }
    for (int slot = 0; slot < PLAYERS; ++slot) {
        const Player *p = &players[slot];
        if (!p->spawned)
            continue;
        SDL_FRect box = {room.x + p->x / (float)SUBCELL - camera.left,
                         room.y + p->y / (float)SUBCELL - camera.top, PLAYER_W, PLAYER_H};
        if (!ink(r, p->grounded ? CONTACT : NORMAL) || !SDL_RenderRect(r, &box))
            return false;
    }
    return true;
}

bool view_debug_draw(SDL_Renderer *r, SDL_FRect room, Camera camera, const Stats *stats,
                     const Snapshot *s, const StreamView *stream, const Player *players) {
    const Session *host = stats->host;
    // A preview callback can turn the overlay on after a delayed frame was selected.
    if (host && s->frame.tick != host->verified)
        return true;
    if (!chunks(r, room, camera, s, stream))
        return false;
    Origin origin = stream ? stream->state.origin : s->origin;
    Overlay o = {.renderer = r, .room = room, .ok = true};
    if (stream) {
        if (!prediction(r, room, camera, stream, players))
            return false;
    } else if (host->regions) {
        origin = regions_visit_view(host, 0, solver, &o);
    } else {
        const World *world = &host->world;
        if (host->frontier && s != session_view(host, UINT64_MAX))
            for (int i = 0; i < PLAYERS; ++i)
                if (s == frontier_view(host, i)) {
                    world = frontier_world(host, i);
                    break;
                }
        solver(&o, world, camera);
    }
    int64_t x = (int64_t)origin.x + camera.left + (int)room.w / 2;
    int64_t y = (int64_t)origin.y + camera.top + (int)room.h / 2;
    float left = room.x + 6, top = room.y + 6;
    if (!o.ok || !ink(r, 0x101728) || !SDL_RenderFillRect(r, &(SDL_FRect){left, top, 304, 41}) ||
        !ink(r, GRID) || !SDL_RenderFillRect(r, &(SDL_FRect){left, top, 2, 41}) ||
        !SDL_RenderDebugTextFormat(r, left + 8, top + 5, "CENTER  %" PRId64 ", %" PRId64, x, y))
        return false;
    if (stream)
        return ink(r, SHAPE) &&
               SDL_RenderDebugText(r, left + 8, top + 17, "PREDICTION   BLOCKING EDGES") &&
               ink(r, 0xeaf1ff) &&
               SDL_RenderDebugTextFormat(r, left + 8, top + 29, "TICK %" PRIu64 "   RTT %u ms",
                                         stats->verified, stats->rtt);
    return ink(r, SHAPE) &&
           SDL_RenderDebugTextFormat(r, left + 8, top + 17, "BOX2D  %d SHAPES  %d CONTACT PTS",
                                     o.shapes, o.points) &&
           ink(r, 0xeaf1ff) &&
           SDL_RenderDebugTextFormat(r, left + 8, top + 29, "ACTIVE %u CHUNKS   STEP %u us",
                                     host->regions ? stats->footprint : sim_count(&s->active_tiles),
                                     stats->step_us);
}
