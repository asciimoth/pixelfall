#include "rigid.h"
#include "particle.h"

#include <box2d/box2d.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    SCALE = 16,
    GRAVITY = 24,
    MAX_SPEED = 80,
    SUBSTEPS = 4,
    WIDTH = 128,
    HEIGHT = 16,
    PIXELS = WIDTH * HEIGHT,
    CONTACTS = 4096
};
_Static_assert(sizeof(b2Pos) == 2 * sizeof(float), "Box2D single precision required");

typedef struct {
    b2BodyId body;
    unsigned id, revision, pixels;
    int width, height;
    uint8_t mask[PIXELS];
    // Half-open bounds of surviving pixels in the original local frame.
    int left, top, right, bottom;
    bool dirty, background;
    int draft, torque; // Support and moment at the last solve, for waking on changes.
    // Tick scratch, overwritten before each solve.
    b2WorldTransform previous;
    uint8_t surrounding; // A continuous bath can flow back into the wake.
} Piece;

typedef struct {
    unsigned id;
    int local, x, y; // durable mask pixel and last pointer target
} Grip;

// One bit per column. A grain can bear weight only through a continuous
// column down to the room floor, rock or grid wood.
_Static_assert(TILE == 64, "terrain rows fit in one word");
typedef struct {
    uint64_t fixed[TILE], sand[TILE], solid[TILE];
    b2BodyId body;
    bool dirty;
} Terrain;

typedef struct {
    Grip grips[PLAYERS];
    int count;
    unsigned next;
    Terrain terrain[TILES];
    Particles drops;
} State;

struct Rigid {
    b2WorldId solver;
    State state;
    Piece *pieces;
    int capacity;
    RigidStats stats;
    // Zero or 1 + piece index * PIXELS + local pixel. Only clear touched cells.
    int map[CELLS], touched[CELLS], used;
    int foreground; // Foreground samples precede all background samples in touched[].
    // Positive owner (index + 1) at the old pose, negative on the swept path.
    int path[CELLS];
    // First swept pixel to touch each exposed mobile cell this tick.
    int impact[CELLS], hits;
    b2ContactData contacts[CONTACTS];
};

enum { TERRAIN = 1, FOREGROUND = 2, BACKGROUND = 4 };

static void rectangle(b2BodyId body, int x, int y, int width, int height, int category) {
    b2ShapeDef def = b2DefaultShapeDef();
    def.updateBodyMass = false;
    def.filter.categoryBits = category;
    if (category == BACKGROUND)
        def.filter.maskBits = TERRAIN;
    b2Vec2 center = {(x + 0.5f * width) / SCALE, (y + 0.5f * height) / SCALE};
    b2Polygon box =
        b2MakeOffsetBox(0.5f * width / SCALE, 0.5f * height / SCALE, center, b2Rot_identity);
    b2CreatePolygonShape(body, &def, &box);
}

// Consume maximal horizontal runs, extending down through complete rows.
// Both terrain and body masks use this exact fixture creation order.
static void fit(b2BodyId body, bool *solid, int width, int height, int category) {
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            if (!solid[y * width + x])
                continue;
            int end = x + 1;
            while (end < width && solid[y * width + end])
                ++end;
            int bottom = y;
            while (bottom < height) {
                int col = x;
                while (col < end && solid[bottom * width + col])
                    ++col;
                if (col < end)
                    break;
                for (col = x; col < end; ++col)
                    solid[bottom * width + col] = false;
                ++bottom;
            }
            rectangle(body, x, y, end - x, bottom - y, category);
        }
}

static void terrain_cell(Terrain *tile, int x, int y, uint8_t cell) {
    uint64_t bit = UINT64_C(1) << x;
    tile->fixed[y] = (tile->fixed[y] & ~bit) | (cell == ROCK || cell == WOOD ? bit : 0);
    tile->sand[y] = (tile->sand[y] & ~bit) | (cell == GRAIN ? bit : 0);
}

static void init_terrain(Rigid *r, const World *w) {
    for (int t = 0; t < TILES; ++t) {
        Terrain *tile = &r->state.terrain[t];
        tile->dirty = true;
        for (int i = 0; i < TILE * TILE; ++i)
            if (w->cells[t][i])
                terrain_cell(tile, i % TILE, i / TILE, w->cells[t][i]);
    }
}

static bool compatible_solver(void) {
    b2Version v = b2GetVersion();
    return v.major == 3 && v.minor == 2 && v.revision == 0;
}

bool rigid_open(World *w) {
    if (w->rigid || !compatible_solver())
        return false;
    Rigid *r = calloc(1, sizeof *r);
    if (!r)
        return false;
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity.y = GRAVITY;
    def.workerCount = 0; // Box2D serial fallback
    def.maximumLinearSpeed = MAX_SPEED;
    r->solver = b2CreateWorld(&def);
    if (B2_IS_NULL(r->solver)) {
        free(r);
        return false;
    }
    // The grid has implicit rock beyond all four room boundaries.
    b2BodyDef wall = b2DefaultBodyDef();
    b2BodyId bounds = b2CreateBody(r->solver, &wall);
    rectangle(bounds, -1, 0, 1, ROOM_H, TERRAIN);
    rectangle(bounds, ROOM_W, 0, 1, ROOM_H, TERRAIN);
    rectangle(bounds, 0, -1, ROOM_W, 1, TERRAIN);
    rectangle(bounds, 0, ROOM_H, ROOM_W, 1, TERRAIN);
    init_terrain(r, w);
    w->rigid = r;
    return true;
}

void rigid_close(World *w) {
    if (w->rigid) {
        b2DestroyWorld(w->rigid->solver);
        free(w->rigid->pieces);
        free(w->rigid);
        w->rigid = NULL;
    }
}

static void piece_bounds(Piece *p) {
    p->left = p->width;
    p->top = p->height;
    p->right = p->bottom = 0;
    for (int i = 0; i < p->width * p->height; ++i) {
        if (!p->mask[i])
            continue;
        int x = i % p->width, y = i / p->width;
        if (x < p->left)
            p->left = x;
        if (x >= p->right)
            p->right = x + 1;
        if (y < p->top)
            p->top = y;
        p->bottom = y + 1;
    }
}

static void create(Rigid *r, Piece *p, b2WorldTransform pose, b2Vec2 v, float omega) {
    b2BodyDef def = b2DefaultBodyDef();
    def.position = pose.p;
    def.rotation = pose.q;
    def.type = b2_dynamicBody;
    p->body = b2CreateBody(r->solver, &def);
    bool solid[PIXELS];
    piece_bounds(p);
    for (int i = 0; i < p->width * p->height; ++i)
        solid[i] = p->mask[i] != AIR;
    fit(p->body, solid, p->width, p->height, p->background ? BACKGROUND : FOREGROUND);
    b2Body_UpdateMassFromShapes(p->body);
    b2Body_SetLinearVelocity(p->body, v);
    b2Body_SetAngularVelocity(p->body, omega);
    ++r->stats.builds;
}

void rigid_update_cell(World *w, int x, int y, uint8_t cell) {
    Terrain *tile = &w->rigid->state.terrain[sim_tile(x, y)];
    bool fixed = (tile->fixed[y % TILE] >> (x % TILE)) & 1;
    terrain_cell(tile, x % TILE, y % TILE, cell);
    // Falling grains only invalidate geometry when they gain or lose support.
    if (fixed == (cell == ROCK || cell == WOOD))
        return;
    // Tiles own disjoint rectangles. Invalidate the seam on both sides,
    // including the diagonal neighbor at a four-tile corner.
    for (int j = y - 1; j <= y + 1; ++j)
        for (int i = x - 1; i <= x + 1; ++i)
            if ((unsigned)i < ROOM_W && (unsigned)j < ROOM_H)
                w->rigid->state.terrain[sim_tile(i, j)].dirty = true;
}

static void sand_support(Rigid *r) {
    // Bound every possible rotation about the center of mass, plus a full
    // tick at the speed limit. Distant sand needn't create solver contacts.
    bool near[TILES] = {0};
    for (int i = 0; i < r->state.count; ++i) {
        const Piece *p = &r->pieces[i];
        b2Pos center = b2Body_GetWorldCenter(p->body);
        int x = (int)floorf(center.x * SCALE), y = (int)floorf(center.y * SCALE);
        int reach = p->width + p->height + MAX_SPEED * SCALE / HZ + 2;
        for (int j = (y - reach) / TILE; j <= (y + reach) / TILE; ++j)
            for (int k = (x - reach) / TILE; k <= (x + reach) / TILE; ++k)
                if ((unsigned)j < ROWS && (unsigned)k < COLS)
                    near[j * COLS + k] = true;
    }
    // Propagate support across vertical tile seams after the grid settles.
    // A prop's own cargo and falling sheets must never become static walls.
    uint64_t support[COLS];
    memset(support, 0xff, sizeof support);
    for (int t = TILES - 1; t >= 0; --t) {
        Terrain *tile = &r->state.terrain[t];
        uint64_t below = support[t % COLS];
        for (int y = TILE - 1; y >= 0; --y) {
            below = tile->fixed[y] | (tile->sand[y] & below);
            uint64_t solid = near[t] ? below : tile->fixed[y];
            tile->dirty |= tile->solid[y] != solid;
            tile->solid[y] = solid;
        }
        support[t % COLS] = below;
    }
}

static b2Pos tile_origin(int t) {
    return (b2Pos){t % COLS * TILE / SCALE, t / COLS * TILE / SCALE};
}

static void terrain(World *w) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    sand_support(r);
    for (int t = 0; t < TILES; ++t) {
        Terrain *tile = &s->terrain[t];
        if (!tile->dirty)
            continue;
        tile->dirty = false;
        // Destruction wakes touching islands, even on removal of the last
        // support. Refit every dirty tile before CCD, including distant ones.
        if (B2_IS_NON_NULL(tile->body))
            b2DestroyBody(tile->body);
        b2BodyDef def = b2DefaultBodyDef();
        def.position = tile_origin(t);
        tile->body = b2CreateBody(r->solver, &def);
        bool solid[TILE * TILE];
        for (int i = 0; i < TILE * TILE; ++i)
            solid[i] = (tile->solid[i / TILE] >> (i % TILE)) & 1;
        fit(tile->body, solid, TILE, TILE, TERRAIN);
        ++r->stats.builds;
    }
}

static uint8_t *pixel(Rigid *r, int pos) {
    int code = r->map[pos] - 1;
    return code < 0 ? NULL : &r->pieces[code / PIXELS].mask[code % PIXELS];
}

uint8_t rigid_at(const World *w, int x, int y) {
    const uint8_t *c = pixel(w->rigid, y * ROOM_W + x);
    return c ? *c : AIR;
}

static int foreground_code(const Rigid *r, int pos) {
    int code = r->map[pos];
    return code && r->pieces[(code - 1) / PIXELS].background ? 0 : code;
}

uint8_t rigid_foreground_at(const World *w, int x, int y) {
    const Rigid *r = w->rigid;
    int code = foreground_code(r, y * ROOM_W + x) - 1;
    return code < 0 ? AIR : r->pieces[code / PIXELS].mask[code % PIXELS];
}

bool rigid_same_piece(const World *w, int a, int b) {
    const int *map = w->rigid->map;
    return map[a] && map[b] && (map[a] - 1) / PIXELS == (map[b] - 1) / PIXELS;
}

bool rigid_blocks_wake(const World *w, int x, int y, uint8_t material) {
    const Rigid *r = w->rigid;
    int owner = r->path[y * ROOM_W + x];
    if (owner <= 0)
        return false;
    const Piece *p = &r->pieces[owner - 1];
    return p->background ? material == GRAIN : p->surrounding != material;
}

static bool taken(const State *s, unsigned id) {
    for (int i = 0; i < PLAYERS; ++i)
        if (s->grips[i].id == id)
            return true;
    return false;
}

// The grab outline and the host's hit test agree on which cells reveal a prop.
static bool visible(const Piece *p, uint8_t cell) {
    return !p->background || cell == AIR || cell == WATER;
}

void rigid_draw(const World *w, Grid cells, RigidOverlay *overlay) {
    const Rigid *r = w->rigid;
    memset(overlay, 0, sizeof *overlay);
    if (!r)
        return;
    for (int i = 0; i < r->state.drops.count; ++i) {
        const Drop *d = &r->state.drops.items[i];
        uint8_t *c = &cells[sim_tile(d->x, d->y)][sim_index(d->x, d->y)];
        if (*c == AIR && !rigid_foreground_at(w, d->x, d->y)) {
            int pos = d->y * ROOM_W + d->x;
            overlay->airborne[pos / 64] |= UINT64_C(1) << (pos % 64);
            *c = d->material;
        }
    }
    // Rasterization groups the touched cells by piece.
    unsigned previous = 0;
    bool pickable = false;
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i], x = pos % ROOM_W, y = pos / ROOM_W;
        int code = r->map[pos] - 1;
        const Piece *p = &r->pieces[code / PIXELS];
        uint8_t *cell = &cells[sim_tile(x, y)][sim_index(x, y)];
        if (!visible(p, *cell))
            continue;
        if (previous != p->id) {
            previous = p->id;
            pickable = !taken(&r->state, p->id);
        }
        if (pickable)
            overlay->pickable[pos / 64] |= UINT64_C(1) << (pos % 64);
        int local = code % PIXELS;
        if (p->background) {
            // Keep the liquid in the view grid so it can be blended over this pixel.
            overlay->background[pos / 64] |= UINT64_C(1) << (pos % 64);
            if (p->mask[local] >= FIRE)
                continue;
        } else {
            *cell = p->mask[local];
        }
        // The original mask coordinates survive both rotation and fracture.
        overlay->grain[pos] = 1 + (local % p->width) % 16 + (local / p->width) % 8 * 16;
    }
}

static void ignite(World *w, uint8_t *c) {
    if (*c == WOOD) {
        *c = NEW_FIRE;
        ++w->transfers.converted;
    }
}

void rigid_edit(World *w, int x, int y, Tool tool) {
    Rigid *r = w->rigid;
    int pos = y * ROOM_W + x;
    uint8_t *c = pixel(r, pos);
    if (!c || !*c)
        return;
    if (tool == IGNITE)
        ignite(w, c);
    else if (tool == CUT || tool == ERASE) {
        *c = AIR;
        r->pieces[(r->map[pos] - 1) / PIXELS].dirty = true;
        ++w->transfers.removed;
    }
}

// Inverse sampling can miss local pixels on a rotated mask. Also test
// forward-mapped centers for destructive brushes. Already cleared pixels
// cannot count twice and the old pose remains valid until fracture.
void rigid_cut(World *w, int x, int y, int radius) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = &r->pieces[i];
        for (int j = 0; j < p->width * p->height; ++j) {
            if (!p->mask[j])
                continue;
            b2Vec2 center = {(j % p->width + 0.5f) / SCALE, (j / p->width + 0.5f) / SCALE};
            b2Pos point = b2Body_GetWorldPoint(p->body, center);
            int dx = (int)floorf(point.x * SCALE) - x, dy = (int)floorf(point.y * SCALE) - y;
            if (dx * dx + dy * dy <= radius * radius) {
                p->mask[j] = AIR;
                p->dirty = true;
                ++w->transfers.removed;
            }
        }
    }
}

static void clear_map(Rigid *r) {
    for (int i = 0; i < r->used; ++i)
        r->map[r->touched[i]] = 0;
    r->used = 0;
    r->stats.coverage = 0;
}

// Sample the liquid before removing any of it. A gap left by the previous
// mask below a layer of water or oil is not a free surface.
static bool exposed(const World *w, int x, int y) {
    if (!y || w->cells[sim_tile(x, y - 1)][sim_index(x, y - 1)] != AIR)
        return false;
    for (int j = y - 2; j >= 0; --j) {
        uint8_t c = w->cells[sim_tile(x, j)][sim_index(x, j)];
        if (c != AIR)
            return c != WATER && c != OIL;
    }
    return true;
}

static bool terrain_at(const Rigid *r, int x, int y) {
    const Terrain *tile = &r->state.terrain[sim_tile(x, y)];
    return (tile->solid[y % TILE] >> (x % TILE)) & 1;
}

enum RasterPass { BEFORE_STEP, SWEEP, FINAL_POSE, RESTORE };

// Quantize once, then inverse-map world cell centers to half-open local
// pixels. Never rotate a raster from the preceding tick.
static void raster(World *w, int index, b2WorldTransform pose, enum RasterPass pass) {
    bool final = pass != SWEEP;
    Rigid *r = w->rigid;
    Piece *p = &r->pieces[index];
    bool sweep = !p->background && (pass == SWEEP || pass == FINAL_POSE);
    enum { Q = 256, ROT = 16384 };
    int ox = (int)roundf(pose.p.x * SCALE * Q), oy = (int)roundf(pose.p.y * SCALE * Q);
    int c = (int)roundf(pose.q.c * ROT), s = (int)roundf(pose.q.s * ROT);
    // Rotate only the occupied rectangle. A chip can be far from its
    // original origin. Double the center and extents to keep half cells.
    int cx = p->left + p->right, cy = p->top + p->bottom;
    int width = p->right - p->left, height = p->bottom - p->top;
    int center_x = ox * (2 * ROT / Q) + c * cx - s * cy;
    int center_y = oy * (2 * ROT / Q) + s * cx + c * cy;
    int extent_x = abs(c) * width + abs(s) * height;
    int extent_y = abs(s) * width + abs(c) * height;
    int left = (center_x - extent_x) / (2 * ROT) - 2;
    int top = (center_y - extent_y) / (2 * ROT) - 2;
    int right = (center_x + extent_x) / (2 * ROT) + 2;
    int bottom = (center_y + extent_y) / (2 * ROT) + 2;
    for (int y = top < 0 ? 0 : top; y <= bottom && y < ROOM_H; ++y)
        for (int x = left < 0 ? 0 : left; x <= right && x < ROOM_W; ++x) {
            int dx = x * Q + Q / 2 - ox, dy = y * Q + Q / 2 - oy;
            int u = c * dx + s * dy, v = c * dy - s * dx;
            if (u < 0 || u >= p->width * ROT * Q || v < 0 || v >= p->height * ROT * Q)
                continue;
            int local = v / (ROT * Q) * p->width + u / (ROT * Q);
            if (!p->mask[local])
                continue;
            int pos = y * ROOM_W + x;
            uint8_t cell = w->cells[sim_tile(x, y)][sim_index(x, y)];
            // After the solve, heat_grid can turn overlapping wood into fire.
            // Restore its original priority until the next terrain refit.
            if (cell == ROCK || cell == WOOD || (cell == FUSE && !p->background) || r->map[pos] ||
                ((cell == GRAIN || pass == RESTORE) && terrain_at(r, x, y))) {
                // Overlap between layers or two background props is intentional.
                r->stats.overlaps += final && !(p->background && r->map[pos]);
                continue;
            }
            int code = 1 + index * PIXELS + local;
            if (!final) {
                // A foreground sweep can carry liquid through an old background pose.
                int old = r->path[pos];
                if (!old || (old > 0 && !p->background && r->pieces[old - 1].background))
                    r->path[pos] = -(index + 1);
            }
            if (sweep && cell && cell != GRAIN) {
                if (cell == WATER || cell == OIL) {
                    if (!r->impact[pos] && exposed(w, x, y)) {
                        r->impact[pos] = code;
                        w->component[r->hits++] = pos;
                    }
                } else {
                    if (cell == EMBER || cell >= FIRE)
                        ignite(w, &p->mask[local]);
                    sim_write(w, x, y, AIR);
                    ++w->transfers.removed;
                }
            }
            if (final) {
                r->map[pos] = code;
                r->touched[r->used++] = pos;
                r->stats.coverage = sim_mix(sim_mix(r->stats.coverage, pos), r->map[pos]);
            }
        }
}

static void sweep_piece(World *w, int i, b2WorldTransform b) {
    const Piece *p = &w->rigid->pieces[i];
    b2WorldTransform a = p->previous;
    // Background sweeps only need the path for lifting loose sand.
    if (p->background && b.p.y >= a.p.y && a.q.s == b.q.s && a.q.c == b.q.c)
        return;
    // In addition to solver CCD against solid fixtures, sample the
    // moving mask along its translation and rotation for loose matter.
    float travel = b2Distance(a.p, b.p) * SCALE;
    float turn = fabsf(a.q.c - b.q.c) + fabsf(a.q.s - b.q.s);
    int steps = 1 + (int)(2 * travel + 4 * turn * (p->width + p->height));
    for (int k = 1; k < steps; ++k) {
        float t = (float)k / steps;
        b2WorldTransform pose = {b2LerpPos(a.p, b.p, t), b2NLerp(a.q, b.q, t)};
        raster(w, i, pose, SWEEP);
    }
}

static void stamp(World *w, enum RasterPass pass) {
    Rigid *r = w->rigid;
    clear_map(r);
    // One map serves both layers. Foreground wins even when spawned later.
    for (int layer = 0; layer < 2; ++layer) {
        for (int i = 0; i < r->state.count; ++i) {
            Piece *p = &r->pieces[i];
            if (p->background != layer)
                continue;
            b2WorldTransform pose = b2Body_GetTransform(p->body);
            if (pass == FINAL_POSE)
                sweep_piece(w, i, pose);
            raster(w, i, pose, pass);
        }
        if (!layer)
            r->foreground = r->used;
    }
}

PropShape rigid_shape(Input input) {
    int radius = input.radius;
    int rim = input.tool == SPAWN_BOAT ? (radius + 1) / 2 : 0;
    int width = input.tool == SPAWN_BOX ? radius : 8 * radius;
    int height = rim ? 2 * rim : radius;
    return (PropShape){{input.x - width / 2, input.y - height / 2, width, height},
                       (input.controls & BACKGROUND_PROP) != 0,
                       rim};
}

static bool fits(const World *w, PropShape shape) {
    PropRect b = shape.bounds;
    if (b.width <= 0 || b.width > WIDTH || b.height <= 0 || b.height > HEIGHT || b.x < 0 ||
        b.x > ROOM_W - b.width || b.y < 0 || b.y > ROOM_H - b.height)
        return false;
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            if (!rigid_filled(shape, x, y))
                continue;
            int col = b.x + x, row = b.y + y;
            uint8_t cell = shape.background ? w->cells[sim_tile(col, row)][sim_index(col, row)]
                                            : sim_at(w, col, row);
            if (!rigid_can_place(shape, cell))
                return false;
        }
    return true;
}

// Reserve the whole batch before assigning IDs or mutating the solver.
// The coverage map stores 1 + index * PIXELS + local in a signed int.
static bool reserve_pieces(Rigid *r, int extra) {
    if (extra > INT_MAX / PIXELS - r->state.count || (unsigned)extra > UINT_MAX - r->state.next) {
        fprintf(stderr, "Rigid piece index or ID range exhausted\n");
        return false;
    }
    int needed = r->state.count + extra;
    if (needed <= r->capacity)
        return true;
    int capacity = r->capacity ? 2 * r->capacity : 16;
    if (capacity < needed)
        capacity = needed;
    if (capacity > INT_MAX / PIXELS)
        capacity = INT_MAX / PIXELS;
    if ((size_t)capacity > SIZE_MAX / sizeof(Piece)) {
        fprintf(stderr, "Rigid piece allocation exceeds address space\n");
        return false;
    }
    Piece *pieces = realloc(r->pieces, (size_t)capacity * sizeof *pieces);
    if (!pieces) {
        fprintf(stderr, "Cannot allocate storage for %d rigid pieces\n", capacity);
        return false;
    }
    r->pieces = pieces;
    r->capacity = capacity;
    return true;
}

static Piece *add(World *w, PropShape shape, float vy, float omega) {
    Rigid *r = w->rigid;
    if (!reserve_pieces(r, 1))
        return NULL;
    PropRect b = shape.bounds;
    Piece *p = &r->pieces[r->state.count++];
    *p = (Piece){.width = b.width,
                 .height = b.height,
                 .id = ++r->state.next,
                 .background = shape.background};
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x)
            if (rigid_filled(shape, x, y)) {
                p->mask[y * b.width + x] = WOOD;
                ++p->pixels;
            }
    b2WorldTransform pose = {{(float)b.x / SCALE, (float)b.y / SCALE}, b2Rot_identity};
    create(r, p, pose, (b2Vec2){0, vy}, omega);
    stamp(w, BEFORE_STEP);
    return p;
}

bool rigid_spawn(World *w, Input input) {
    PropShape shape = rigid_shape(input);
    if (!fits(w, shape))
        return true;
    if (!w->rigid && !rigid_open(w))
        return false;
    uint64_t start = b2GetTicks();
    const Piece *piece = add(w, shape, 0, 0);
    if (!piece)
        return false;
    w->rigid->stats.build_ms += b2GetMilliseconds(start);
    w->transfers.added += piece->pixels;
    return true;
}

bool rigid_add(World *w, int x, int y, int width, int height, float vy, float omega) {
    PropShape shape = {.bounds = {x, y, width, height}};
    if (!w->rigid || w->tick || !fits(w, shape) || !(fabsf(vy) <= MAX_SPEED && fabsf(omega) <= 20))
        return false;
    if (!add(w, shape, vy, omega))
        return false;
    sim_commit(w, false);
    return true;
}

// Shared by heat and fracture. Out-of-range indices mark missing neighbors.
static void neighbors(int k, int width, int near[4]) {
    near[0] = k - width;
    near[1] = k % width ? k - 1 : -1;
    near[2] = (k + 1) % width ? k + 1 : -1;
    near[3] = k + width;
}

// Label in first-pixel order. A tie for largest keeps the first component.
// Retain the local coordinate system across splits, including empty margins.
static bool fracture(Rigid *r, int index) {
    Piece *p = &r->pieces[index];
    int label[PIXELS] = {0}, queue[PIXELS], sizes[PIXELS + 1] = {0};
    int n = 0, largest = 0, area = p->width * p->height;
    for (int start = 0; start < area; ++start) {
        if (!p->mask[start] || label[start])
            continue;
        label[start] = ++n;
        queue[0] = start;
        int tail = 1;
        for (int head = 0; head < tail; ++head) {
            int near[4];
            neighbors(queue[head], p->width, near);
            for (int j = 0; j < 4; ++j) {
                int q = near[j];
                if (q >= 0 && q < area && p->mask[q] && !label[q]) {
                    label[q] = n;
                    queue[tail++] = q;
                }
            }
        }
        sizes[n] = tail;
        if (tail > sizes[largest])
            largest = n;
    }
    State *s = &r->state;
    if (n > 1 && !reserve_pieces(r, n - 1))
        return false;
    p = &r->pieces[index]; // Growth may have moved every piece.
    // Local pixel indices survive fracture, even on the smaller child.
    for (int i = 0; i < PLAYERS; ++i)
        if (s->grips[i].id == p->id && !label[s->grips[i].local])
            s->grips[i] = (Grip){0};
    Piece parent = *p;
    b2WorldTransform pose = b2Body_GetTransform(parent.body);
    float omega = b2Body_GetAngularVelocity(parent.body);
    p->pixels = 0;
    for (int k = 1; k <= n; ++k) {
        Piece *child = k == largest ? p : &r->pieces[s->count++];
        *child = (Piece){.width = parent.width,
                         .height = parent.height,
                         .background = parent.background,
                         .pixels = sizes[k],
                         .id = k == largest ? parent.id : ++s->next,
                         .revision = parent.revision + 1};
        for (int i = 0; i < area; ++i)
            if (label[i] == k)
                child->mask[i] = parent.mask[i];
        for (int i = 0; i < PLAYERS; ++i)
            if (s->grips[i].id == parent.id && label[s->grips[i].local] == k)
                s->grips[i].id = child->id;
        create(r, child, pose, b2Vec2_zero, omega);
        // Sample v + omega cross offset at the new center of mass.
        b2Pos center = b2Body_GetWorldCenter(child->body);
        b2Body_SetLinearVelocity(child->body, b2Body_GetWorldPointVelocity(parent.body, center));
    }
    b2DestroyBody(parent.body);
    return true;
}

static void quench(World *w) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i];
        uint8_t *c = pixel(r, pos);
        if (*c < FIRE)
            continue;
        int x = pos % ROOM_W, y = pos / ROOM_W;
        if (sim_at(w, x - 1, y) == WATER || sim_at(w, x + 1, y) == WATER ||
            sim_at(w, x, y - 1) == WATER || sim_at(w, x, y + 1) == WATER) {
            *c = WOOD;
            ++w->transfers.converted;
        }
    }
}

// Use the final pose after quenching every sample of each local pixel.
// Fresh ignitions are either unaged (sweep) or aged once (brush or spread).
// The grid heat pass is over, so newly lit wood can't relay heat this tick.
static void heat_grid(World *w) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i];
        uint8_t c = *pixel(r, pos);
        if (c < FIRE || c >= NEW_FIRE - 1)
            continue;
        int near[4];
        neighbors(pos, ROOM_W, near);
        for (int d = 0; d < 4; ++d) {
            int q = near[d];
            if ((unsigned)q >= CELLS)
                continue;
            int x = q % ROOM_W, y = q / ROOM_W;
            uint8_t fuel = sim_at(w, x, y);
            if (fuel == OIL || fuel == WOOD) {
                sim_write(w, x, y, fuel == OIL ? FUSE : NEW_FIRE);
                ++w->transfers.converted;
            }
        }
    }
}

// Transfer heat across touching bodies in world space. Within a body,
// only local edges conduct, even if rotation changes raster adjacency.
static void spread_fire(World *w) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i];
        uint8_t c = *pixel(r, pos);
        if (c < FIRE || c == NEW_FIRE)
            continue;
        int near[4];
        neighbors(pos, ROOM_W, near);
        int body = (r->map[pos] - 1) / PIXELS;
        for (int d = 0; d < 4; ++d) {
            int q = near[d];
            if ((unsigned)q >= CELLS || !r->map[q])
                continue;
            if ((r->map[q] - 1) / PIXELS != body)
                ignite(w, pixel(r, q));
        }
    }
    // Fresh ignitions have age zero. Finish spreading before aging any
    // timers so a new pixel cannot light the rest of its row in one tick.
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = &r->pieces[i];
        int area = p->width * p->height;
        for (int k = 0; k < area; ++k) {
            uint8_t c = p->mask[k];
            if (c < FIRE || c == NEW_FIRE || (NEW_FIRE - c) % 6)
                continue;
            int near[4];
            neighbors(k, p->width, near);
            for (int d = 0; d < 4; ++d)
                if (near[d] >= 0 && near[d] < area)
                    ignite(w, &p->mask[near[d]]);
        }
    }
}

// Water has priority over spread and expiry. Age each local pixel once,
// even if rotation covers two world cells.
static void burn(World *w) {
    Rigid *r = w->rigid;
    quench(w);
    spread_fire(w);
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = &r->pieces[i];
        for (int k = 0; k < p->width * p->height; ++k) {
            if (p->mask[k] == FIRE) {
                p->mask[k] = AIR;
                ++w->transfers.removed;
                p->dirty = true;
            } else if (p->mask[k] > FIRE)
                --p->mask[k];
        }
    }
}

static const Piece *held_piece(const Rigid *r, Grip g) {
    for (int i = 0; g.id && i < r->state.count; ++i)
        if (r->pieces[i].id == g.id)
            return &r->pieces[i];
    return NULL;
}

static b2Vec2 local_center(const Piece *p, int local) {
    return (b2Vec2){(local % p->width + 0.5f) / SCALE, (local / p->width + 0.5f) / SCALE};
}

static b2Pos anchor(const Piece *p, int local) {
    return b2Body_GetWorldPoint(p->body, local_center(p, local));
}

unsigned rigid_grip(const World *w, int slot, int *x, int *y) {
    if (!w->rigid || (unsigned)slot >= PLAYERS)
        return 0;
    Grip g = w->rigid->state.grips[slot];
    const Piece *p = held_piece(w->rigid, g);
    if (!p)
        return 0;
    b2Pos point = anchor(p, g.local);
    *x = (int)floorf(point.x * SCALE);
    *y = (int)floorf(point.y * SCALE);
    return g.id;
}

bool rigid_resume_drag(const World *w, int slot, Input *input) {
    if (!w->rigid || (unsigned)slot >= PLAYERS)
        return false;
    Grip g = w->rigid->state.grips[slot];
    if (!g.id)
        return false;
    input->tool = DRAG;
    input->x = g.x;
    input->y = g.y;
    return true;
}

// Drive the picked point toward the cursor. Limit the target speed even
// for a one-tick flick across the screen. Correct the tangential impulse
// for rotation about the center so a long lever cannot amplify the pull.
static void pull(const Piece *p, Grip g) {
    b2BodyId body = p->body;
    b2Pos point = anchor(p, g.local);
    b2Pos target = {(g.x + 0.5f) / SCALE, (g.y + 0.5f) / SCALE};
    b2Vec2 desired = b2MulSV(20, b2Sub(target, point));
    float speed = b2Length(desired);
    if (speed > 32)
        desired = b2MulSV(32 / speed, desired);
    b2Vec2 delta = b2Sub(desired, b2Body_GetWorldPointVelocity(body, point));
    b2Vec2 tangent = b2LeftPerp(b2Sub(point, b2Body_GetWorldCenter(body)));
    float mass = b2Body_GetMass(body);
    float denom = b2Body_GetRotationalInertia(body) / mass + b2LengthSquared(tangent);
    if (denom > 0)
        delta = b2MulSub(delta, b2Dot(delta, tangent) / denom, tangent);
    b2Body_ApplyLinearImpulse(body, b2MulSV(0.5f * mass, delta), point, true);
}

static void manipulate(World *w, const Frame *frame) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    // Release before picking. A numbered release can include a final flick
    // even when SDL delivered both button events in the same poll.
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        Grip *g = &s->grips[i];
        if (!g->id || in.tool == JUMP || in.tool == TOGGLE_FLIGHT || in.tool == CUT ||
            in.tool == DIG || in.tool == KICK)
            continue;
        if (in.tool == DRAG || (in.tool == TOSS && (in.x != g->x || in.y != g->y))) {
            g->x = in.x;
            g->y = in.y;
            pull(held_piece(r, *g), *g);
        }
        if (in.tool != DRAG)
            *g = (Grip){0};
    }
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (in.tool != GRAB)
            continue;
        int code = r->map[in.y * ROOM_W + in.x] - 1;
        if (code < 0)
            continue;
        const Piece *p = &r->pieces[code / PIXELS];
        uint8_t cell = w->cells[sim_tile(in.x, in.y)][sim_index(in.x, in.y)];
        if (visible(p, cell) && !taken(s, p->id)) {
            s->grips[i] = (Grip){p->id, code % PIXELS, in.x, in.y};
            pull(p, s->grips[i]);
        }
    }
}

void rigid_begin(World *w) {
    w->rigid->stats = (RigidStats){0};
}

bool rigid_prepare(World *w, const Frame *frame) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    burn(w);
    uint64_t start = b2GetTicks();
    int original = s->count;
    for (int i = 0; i < original; ++i)
        if (r->pieces[i].dirty && !fracture(r, i))
            return false;
    int kept = 0;
    for (int i = 0; i < s->count; ++i)
        if (r->pieces[i].pixels) {
            if (i != kept)
                r->pieces[kept] = r->pieces[i];
            ++kept;
        }
    s->count = kept;
    r->stats.build_ms += b2GetMilliseconds(start);
    stamp(w, BEFORE_STEP);
    manipulate(w, frame);
    return true;
}

static void kick_piece(const World *w, const Piece *p, int slot, int side) {
    // Reference the default box mass and cap the speed gain for small fragments.
    float area = DEFAULT_RADIUS * DEFAULT_RADIUS;
    float reference_mass = b2Body_GetMass(p->body) * area / fmaxf(p->pixels, area / 2);
    b2Body_ApplyLinearImpulseToCenter(
        p->body, (b2Vec2){14 * side * reference_mass, -6 * reference_mass}, true);

    uint64_t key = ((uint64_t)p->id << 32) | (unsigned)slot;
    uint64_t sample = sim_mix(sim_mix(w->seed, w->tick), key) * UINT64_C(11400714819323198485);
    unsigned choice = sample >> 60;
    float spin = (0.75f + (choice & 7) * 0.125f) * fminf(1, DEFAULT_RADIUS / sqrtf(p->pixels));
    if (choice & 8)
        spin = -spin;
    b2Body_SetAngularVelocity(p->body, b2Body_GetAngularVelocity(p->body) + spin);
}

bool rigid_kick(World *w, int slot, bool facing_left) {
    enum {
        REACH = 7,
        ABOVE_FEET = 7,
        BELOW_FEET = 2,
        KICK_ROWS = ABOVE_FEET + BELOW_FEET + 1,
        SPRAY = 3
    };
    typedef struct {
        int x, y;
        Drop launch;
    } KickSpray;
    const Player *p = &w->players[slot];
    int side = facing_left ? -1 : 1;
    int edge = facing_left ? p->x / SUBCELL - 1 : (p->x + SUBCELL - 1) / SUBCELL + PLAYER_W;
    int feet = (p->y + PLAYER_H * SUBCELL - 1) / SUBCELL;
    KickSpray loose[SPRAY];
    int count = 0;
    bool blocked[KICK_ROWS] = {0};
    // Search nearest columns first, starting just below the feet. Terrain blocks its row.
    // A prop takes priority over spray even if loose material lies in front of it.
    for (int d = 0; d < REACH; ++d) {
        int x = edge + d * side;
        if ((unsigned)x >= ROOM_W)
            break;
        int lowest = feet;
        // Reach down over an open ledge, keeping the floor between the foot and any cell below it.
        for (; lowest < feet + BELOW_FEET; ++lowest) {
            uint8_t cell = sim_at(w, x, lowest);
            if (cell == ROCK || cell == WOOD)
                break;
        }
        for (int row = 0; row < KICK_ROWS; ++row) {
            int y = feet + BELOW_FEET - row;
            if ((unsigned)y >= ROOM_H || blocked[row])
                continue;
            int pos = y * ROOM_W + x;
            uint8_t cell = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if (cell == ROCK || cell == WOOD) {
                blocked[row] = true;
                continue;
            }
            if (y > lowest)
                continue;
            if (w->rigid && w->rigid->map[pos]) {
                kick_piece(w, &w->rigid->pieces[(w->rigid->map[pos] - 1) / PIXELS], slot, side);
                return true;
            }
            if (count == SPRAY || (cell != GRAIN && cell != WATER && cell != OIL))
                continue;
            Drop launch = {.x = x, .y = y - 1, .vx = side, .vy = -1};
            if (sim_at_for(w, x, y - 1, cell) != AIR) {
                // A steep sand face can shed grains into the air in front of it.
                if (cell != GRAIN || sim_at_for(w, x - side, y, cell) != AIR)
                    continue;
                launch = (Drop){.x = x - side, .y = y, .vy = -1};
            } else if (sim_at_for(w, x + side, y - 1, cell) != AIR ||
                       sim_at_for(w, x + side, y - 2, cell) != AIR) {
                // A rising surface blocks a diagonal launch at the first corner.
                launch.vx = 0;
            }
            loose[count++] = (KickSpray){x, y, launch};
        }
    }
    if (!count)
        return true;
    if (!w->rigid && !rigid_open(w))
        return false;
    for (int i = 0; i < count; ++i) {
        KickSpray spray = loose[i];
        if (!particle_eject(w, &w->rigid->state.drops, spray.x, spray.y, spray.launch)) {
            fprintf(stderr, "Cannot kick loose material into the particle queue\n");
            return false;
        }
    }
    return true;
}

static uint64_t bits(float value) {
    uint32_t raw;
    memcpy(&raw, &value, sizeof raw);
    return raw;
}

// The stored IDs include a process-local world slot. Exclude that slot
// while retaining the solver index and generation.
static uint64_t body_key(b2BodyId body) {
    return b2StoreBodyId(body) & ~UINT64_C(0xffff0000);
}

static uint64_t shape_key(b2ShapeId shape) {
    return b2StoreShapeId(shape) & ~UINT64_C(0xffff0000);
}

static bool contacts(Rigid *r) {
    RigidStats *out = &r->stats;
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = &r->pieces[i];
        if (b2Body_GetContactCapacity(p->body) > CONTACTS) {
            fprintf(stderr, "Rigid piece %u exceeded %d contact candidates\n", p->id, CONTACTS);
            return false;
        }
        int n = b2Body_GetContactData(p->body, r->contacts, CONTACTS);
        for (int j = 0; j < n; ++j) {
            const b2ContactData *c = &r->contacts[j];
            const b2Manifold *m = &c->manifold;
            uint64_t h = sim_mix(out->contacts, p->id);
            h = sim_mix(h, shape_key(c->shapeIdA));
            h = sim_mix(h, shape_key(c->shapeIdB));
            h = sim_mix(h, bits(m->normal.x));
            h = sim_mix(h, bits(m->normal.y));
            h = sim_mix(h, m->pointCount);
            for (int k = 0; k < m->pointCount; ++k) {
                const b2ManifoldPoint *pt = &m->points[k];
                h = sim_mix(h, pt->id);
                h = sim_mix(h, bits(pt->separation));
                h = sim_mix(h, bits(pt->anchorA.x));
                h = sim_mix(h, bits(pt->anchorA.y));
                h = sim_mix(h, bits(pt->anchorB.x));
                h = sim_mix(h, bits(pt->anchorB.y));
                out->impulses = sim_mix(out->impulses, bits(pt->normalImpulse));
                out->impulses = sim_mix(out->impulses, bits(pt->tangentImpulse));
                out->impulses = sim_mix(out->impulses, bits(pt->totalNormalImpulse));
                ++out->points;
            }
            out->contacts = h;
        }
    }
    return true;
}

// A submerged sand bed blocks a sample just like a tank wall. Grains
// resting on the prop itself still contribute to its load.
static uint8_t support_at(const World *w, int x, int y) {
    uint8_t cell = sim_at(w, x, y);
    return cell == GRAIN && terrain_at(w->rigid, x, y) ? ROCK : cell;
}

// The mask displaces the liquid inside it. Estimate immersion from the
// water at both ends of each horizontal run. A wall hides one sample.
static int water_sides(uint8_t left, uint8_t right) {
    if (left == ROCK || left == WOOD)
        left = right;
    if (right == ROCK || right == WOOD)
        right = left;
    return (left == WATER) + (right == WATER);
}

static bool covers(const Rigid *r, int index, int pos) {
    return pos < CELLS && r->map[pos] && (r->map[pos] - 1) / PIXELS == index;
}

// Treat a gap between runs as displaced volume only where this piece
// also has a floor beneath it. Each vertical stack bears on one face.
typedef struct {
    int left, right, water;
    bool oil;
} Span;

typedef struct {
    int area, volume, wet, load;
    int moment, wet_moment, load_moment;
    int bottom, supported, oil_above, water_above, water_below, clearance;
    int oil_sides;
} Support;

// A one-row change in draft raises the free surface much farther in a
// narrow tank. Estimate the available width beside the waterline.
static int clearance(const World *w, int x, int y, int step) {
    int n = 0;
    for (; n < WIDTH; ++n) {
        uint8_t c = support_at(w, x + n * step, y);
        if (c == ROCK || c == WOOD)
            break;
    }
    return n;
}

static void column(const World *w, Support *s, const Span rows[], int top, int x, int y) {
    for (int j = y - 1; j >= 0; --j) {
        uint8_t c = sim_at(w, x, j);
        bool enclosed = j >= top && x > rows[j].left && x < rows[j].right;
        if (!enclosed && c != GRAIN) {
            s->oil_above += c == OIL;
            s->water_above += c == WATER;
            break;
        }
        if (c != AIR && c != GRAIN && c != WATER && c != OIL)
            break;
        if (enclosed) {
            ++s->volume;
            s->wet += rows[j].water;
            s->wet_moment += rows[j].water * (2 * x + 1);
        }
        // Tenths of a water cell. Oil follows the grid density ratio.
        int load = c == GRAIN ? 15 : c == WATER ? 10 : c == OIL && !rows[j].oil ? 8 : 0;
        s->load += load;
        s->load_moment += load * (2 * x + 1);
    }
}

static Support measure_support(const World *w, int index, int start, int end) {
    const Rigid *r = w->rigid;
    Span rows[ROOM_H] = {0};
    int top = r->touched[start] / ROOM_W;
    Support s = {.area = end - start, .volume = end - start};
    // Coverage is in row order. Sample outside the two outer edges so
    // liquid carried inside a recess cannot be mistaken for the pool.
    while (start < end) {
        int y = r->touched[start] / ROOM_W, next = start + 1;
        while (next < end && r->touched[next] / ROOM_W == y)
            ++next;
        int left = r->touched[start] % ROOM_W, right = r->touched[next - 1] % ROOM_W;
        uint8_t a = support_at(w, left - 1, y), b = support_at(w, right + 1, y);
        int water = 5 * water_sides(a, b);
        if (water && !s.clearance)
            s.clearance = clearance(w, left - 1, y, -1) + clearance(w, right + 1, y, 1);
        rows[y] = (Span){left, right, water, a == OIL || b == OIL};
        if (a == OIL && b == OIL)
            s.oil_sides += next - start;
        for (; start < next; ++start) {
            int pos = r->touched[start], x = pos % ROOM_W;
            s.moment += 2 * x + 1;
            s.wet += water;
            s.wet_moment += water * (2 * x + 1);
            if (y && !covers(r, index, pos - ROOM_W))
                column(w, &s, rows, top, x, y);
            if (!covers(r, index, pos + ROOM_W)) {
                ++s.bottom;
                uint8_t c = support_at(w, x, y + 1);
                s.water_below += c == WATER;
                s.supported += c == WATER || c == ROCK || c == WOOD ||
                               (c == AIR && sim_at(w, x, y + 2) == WATER);
            }
        }
    }
    return s;
}

static void water_force(const World *w) {
    Rigid *r = w->rigid;
    int next = 0;
    while (next < r->foreground) {
        int start = next++;
        int i = (r->map[r->touched[start]] - 1) / PIXELS;
        while (next < r->foreground && covers(r, i, r->touched[next]))
            ++next;
        Support s = measure_support(w, i, start, next);
        // A receding pool can still coat both ends of a rising piece.
        int limit = 10 * s.volume * s.supported / s.bottom;
        int wet = s.wet < limit ? s.wet : limit;
        int net = wet - s.load;
        int weight = (20 * s.area + 1) / 3;
        bool supported = s.water_below * 2 > s.bottom;
        bool surface = supported && s.water_above * 2 < s.bottom;
        bool interface = supported && s.oil_above && s.wet < 10 * s.volume;
        // The waterline is only resolved to one row. Within that precision,
        // cancel gravity and damp residual motion instead of alternating
        // between two raster poses on successive solves.
        int tolerance = 8 * s.bottom;
        if (s.clearance)
            tolerance += 5 * s.bottom * s.bottom / s.clearance;
        bool floating = interface || (surface && abs(net - weight) <= tolerance);
        int draft = floating ? weight : net;
        int torque =
            s.wet_moment - s.load_moment - (int)((int64_t)(s.wet - s.load) * s.moment / s.area);
        if (floating && abs(torque) <= 2 * s.bottom * s.bottom)
            torque = 0;
        Piece *p = &r->pieces[i];
        p->surrounding = AIR;
        if (s.wet == 10 * s.volume && s.water_above == s.bottom)
            p->surrounding = WATER;
        else if (s.oil_sides == s.area && s.oil_above == s.bottom)
            p->surrounding = OIL;
        b2BodyId body = p->body;
        if (draft != p->draft || torque != p->torque) {
            b2Body_SetAwake(body, true);
            p->draft = draft;
            p->torque = torque;
        }
        if ((!wet && !floating) || !b2Body_IsAwake(body))
            continue;
        float mass = b2Body_GetMass(body);
        float fraction = fminf(1, wet / (10.0f * s.area));
        float lift = floating ? GRAVITY * mass : 1.5f * GRAVITY * mass * net / (10 * s.area);
        float drag = (4.0f + 6.0f * s.bottom / s.area) * fraction * (2.0f - fraction);
        if (surface || s.oil_above)
            drag += 20.0f;
        b2Vec2 v = b2Body_GetLinearVelocity(body);
        b2Vec2 force = b2MulSV(-drag * mass, v);
        force.y -= lift;
        b2Body_ApplyForceToCenter(body, force, false);
        float spin = b2Body_GetAngularVelocity(body) * b2Body_GetRotationalInertia(body);
        float twist = 1.5f * GRAVITY * mass * torque / (20 * SCALE * s.area);
        b2Body_ApplyTorque(body, -twist - drag * spin, false);
    }
}

// Measure travel of the actual striking pixel in cells per tick. This
// includes rotation and survives the body coming to rest later in the sweep.
static bool splash(World *w, int pos, int code) {
    Rigid *r = w->rigid;
    const Piece *p = &r->pieces[code / PIXELS];
    b2Vec2 local = local_center(p, code % PIXELS);
    b2Pos from = b2TransformWorldPoint(p->previous, local);
    b2Pos to = b2Body_GetWorldPoint(p->body, local);
    b2Vec2 v = b2MulSV(SCALE, b2Sub(to, from));
    if (b2LengthSquared(v) < 1.25f * 1.25f)
        return true;

    // A vertical impact fans out from the center. A glancing blow carries
    // the spray along with the leading edge.
    int side = to.x < b2Body_GetWorldCenter(p->body).x ? -1 : 1;
    if (fabsf(v.x) > 0.5f * fabsf(v.y))
        side = v.x < 0 ? -1 : 1;
    // Vary the fraction of motion transferred across a flat face so a fast
    // plank doesn't throw two straight lines of identical droplets.
    uint64_t sample = sim_mix(sim_mix(w->seed, w->tick), pos) * UINT64_C(11400714819323198485);
    float transfer = 0.7f + 0.1f * (float)(sample >> 62);
    float push = transfer * (0.7f * v.x + side * 0.5f * fabsf(v.y));
    float lift = transfer * (fabsf(v.y) + 0.5f * fabsf(v.x));
    int vx = side * (int)roundf(b2ClampFloat(fabsf(push), 1, 6));
    int vy = -(int)roundf(fminf(7, 1 + lift));
    int x = pos % ROOM_W, y = pos / ROOM_W;
    // Look just outside the new silhouette, never across another body or
    // terrain. Reserve each launch site once, even on a broad flat impact.
    for (int offset = 0; offset <= abs(vx) + 1; ++offset) {
        int a = x + side * offset, b = y - 1;
        if ((unsigned)a >= ROOM_W || w->cells[sim_tile(a, b)][sim_index(a, b)] != AIR)
            break;
        int owner = foreground_code(r, b * ROOM_W + a);
        if (owner && (owner - 1) / PIXELS != code / PIXELS)
            break;
        if (owner || offset < abs(vx) / 2)
            continue;
        if (w->visited[b * ROOM_W + a])
            break;
        w->visited[b * ROOM_W + a] = 1;
        Drop d = {.x = a, .y = b, .vx = vx, .vy = vy};
        return particle_eject(w, &r->state.drops, x, y, d);
    }
    return true;
}

// If a thin floor rises farther than its thickness, cargo can end up
// entirely behind it. Follow the swept column back to the same floor.
// Lift a free stack in order, leaving confined material to pressure.
static void lift_stack(World *w, int pos) {
    Rigid *r = w->rigid;
    int owner = 1 + (r->map[pos] - 1) / PIXELS;
    int old = pos + ROOM_W;
    if (old >= CELLS || r->path[old] != -owner)
        return;
    const Piece *p = &r->pieces[owner - 1];
    while (old < CELLS && r->path[old] == -owner) {
        if (p->background ? r->map[old] : foreground_code(r, old))
            return;
        old += ROOM_W;
    }
    if (old >= CELLS || r->path[old] != owner)
        return;
    while (pos >= ROOM_W && covers(r, owner - 1, pos - ROOM_W))
        pos -= ROOM_W;
    int x = pos % ROOM_W, floor = pos / ROOM_W, from = old / ROOM_W;
    // Liquid surrounding a submerged body can circulate into its wake.
    // Lifting it as cargo would raise the entire column to the surface.
    int top = from;
    while (top > 0) {
        uint8_t c = w->cells[sim_tile(x, top - 1)][sim_index(x, top - 1)];
        if (top <= floor && rigid_at_for(w, x, top - 1, c))
            break;
        bool liquid = c == WATER || c == OIL;
        if (c == p->surrounding || (c != GRAIN && (!liquid || p->background)))
            break;
        --top;
    }
    if (top == from)
        return;
    int rise = from - floor;
    for (int y = top - rise; y < top && y < floor; ++y) {
        uint8_t cargo = w->cells[sim_tile(x, y + rise)][sim_index(x, y + rise)];
        if (sim_at_for(w, x, y, cargo) != AIR)
            return;
    }
    for (int y = top; y < from; ++y) {
        uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
        r->impact[y * ROOM_W + x] = 0;
        sim_write(w, x, y - rise, c);
        sim_write(w, x, y, AIR);
    }
}

static bool displace(World *w) {
    Rigid *r = w->rigid;
    Particles *drops = &r->state.drops;
    int start = drops->count;
    for (int i = 0; i < r->used; ++i)
        lift_stack(w, r->touched[i]);
    if (r->hits) {
        memset(w->visited, 0, sizeof w->visited);
        for (int i = 0; i < r->hits; ++i) {
            int pos = w->component[i];
            if (r->impact[pos] && !splash(w, pos, r->impact[pos] - 1))
                return false;
            r->impact[pos] = 0;
        }
        r->hits = 0;
    }
    int end = drops->count;
    // Only the final mask needs space. The rest of a submerged sweep
    // leaves liquid in place. Relocation can now reuse the impact scratch.
    memset(w->visited, 0, sizeof w->visited);
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i], x = pos % ROOM_W, y = pos / ROOM_W;
        uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
        if ((c == GRAIN || (i < r->foreground && (c == WATER || c == OIL))) &&
            !particle_displace(w, drops, x, y))
            return false;
    }
    // Displacement can raise the waterline around the impact. Follow only
    // that new rise, with lift bounded by the speed of this splash.
    for (int i = start; i < end; ++i) {
        Drop *d = &drops->items[i];
        int limit = d->y + d->vy;
        while (d->y > limit && sim_at(w, d->x, d->y) == d->material) {
            uint8_t above = sim_at(w, d->x, d->y - 1);
            if (above != AIR && above != d->material)
                break;
            --d->y;
        }
        if (d->y > limit && sim_at(w, d->x, d->y - 1) == AIR)
            --d->y;
    }
    return true;
}

bool rigid_step(World *w) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    int existing = s->drops.count;
    uint64_t start = b2GetTicks();
    terrain(w);
    r->stats.build_ms += b2GetMilliseconds(start);
    water_force(w);
    for (int i = 0; i < s->count; ++i)
        r->pieces[i].previous = b2Body_GetTransform(r->pieces[i].body);
    start = b2GetTicks();
    b2World_Step(r->solver, 1.0f / HZ, SUBSTEPS);
    r->stats.step_ms = b2GetMilliseconds(start);
    if (!contacts(r))
        return false;
    memset(r->path, 0, sizeof r->path);
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i];
        r->path[pos] = 1 + (r->map[pos] - 1) / PIXELS;
    }
    stamp(w, FINAL_POSE);
    if (!displace(w)) {
        fprintf(stderr, "Cannot displace material with %d airborne particles\n", s->drops.count);
        return false;
    }
    particle_step(w, &s->drops, existing);
    // Grid reactions and the sweep can ignite wood after the first quench.
    // Use the final waterline after displacement for these contacts.
    quench(w);
    heat_grid(w);
    return true;
}

bool rigid_piece(const World *w, int index, PieceInfo *info) {
    if (!w->rigid || index < 0 || index >= w->rigid->state.count)
        return false;
    const Piece *p = &w->rigid->pieces[index];
    b2WorldTransform pose = b2Body_GetTransform(p->body);
    b2Vec2 v = b2Body_GetLinearVelocity(p->body);
    *info = (PieceInfo){p->id,
                        p->pixels,
                        p->revision,
                        pose.p.x * SCALE,
                        pose.p.y * SCALE,
                        pose.q.s,
                        v.x,
                        v.y,
                        b2Body_GetAngularVelocity(p->body),
                        b2Body_IsAwake(p->body),
                        p->background};
    return true;
}

void rigid_accumulate(const World *w, RigidProfile *profile) {
    const RigidStats *stats = &w->rigid->stats;
    profile->builds += stats->builds;
    profile->build_ms += stats->build_ms;
    profile->step_ms += stats->step_ms;
}

RigidStats rigid_stats(const World *w) {
    const Rigid *r = w->rigid;
    const State *s = &r->state;
    RigidStats stats = r->stats;
    stats.solver = b2World_GetStateHash(r->solver);
    stats.awake = b2World_GetAwakeBodyCount(r->solver);
    stats.bodies = s->count;
    stats.airborne = s->drops.count;
    stats.particles = particle_digest(&s->drops);
    uint64_t hash = sim_mix(s->next, s->count);
    for (int i = 0; i < s->count; ++i) {
        const Piece *p = &r->pieces[i];
        hash = sim_mix(hash, p->id);
        hash = sim_mix(hash, body_key(p->body));
        hash = sim_mix(hash, p->revision);
        hash = sim_mix(hash, p->width);
        hash = sim_mix(hash, p->height);
        hash = sim_mix(hash, p->background);
        hash = sim_mix(hash, p->draft);
        hash = sim_mix(hash, p->torque);
        for (int j = 0; j < p->width * p->height; ++j) {
            hash = sim_mix(hash, p->mask[j]);
            stats.burning += p->mask[j] >= FIRE;
        }
    }
    stats.masks = hash;
    return stats;
}

uint64_t rigid_digest(const World *w) {
    RigidStats s = rigid_stats(w);
    // Rules tag includes the scalar, single-precision Box2D 3.2.0 build.
    uint64_t h = sim_mix(UINT64_C(0x0302002001), SCALE);
    h = sim_mix(sim_mix(h, SUBSTEPS), s.solver);
    h = sim_mix(h, s.masks);
    h = sim_mix(h, s.contacts);
    h = sim_mix(h, s.impulses);
    h = sim_mix(h, s.particles);
    h = sim_mix(h, s.coverage);
    for (int i = 0; i < PLAYERS; ++i) {
        Grip g = w->rigid->state.grips[i];
        if (g.id) {
            h = sim_mix(sim_mix(h, i), g.id);
            h = sim_mix(sim_mix(sim_mix(h, g.local), g.x), g.y);
        }
    }
    // The last solved rows can differ from the grid after displacement.
    // They determine which solver bodies survive the next terrain pass.
    for (int i = 0; i < TILES; ++i) {
        const Terrain *tile = &w->rigid->state.terrain[i];
        h = sim_mix(h, body_key(tile->body));
        h = sim_mix(h, tile->dirty);
        for (int y = 0; y < TILE; ++y)
            h = sim_mix(h, tile->solid[y]);
    }
    return h;
}

struct RigidSave {
    uint64_t seed, tick, digest;
    Grid cells;
    Player players[PLAYERS];
    Transfers transfers;
    State state;
    b2WorldId solver;
    int bytes;
    uint8_t image[]; // Solver bytes followed by a copy of the live pieces.
};

RigidSave *rigid_save(const World *w) {
    const Rigid *r = w->rigid;
    if (!r)
        return NULL;
    int bytes = b2World_GetSnapshot(r->solver, NULL, 0);
    if (bytes <= 0 || (size_t)bytes > SIZE_MAX - sizeof(RigidSave))
        return NULL;
    size_t base = sizeof(RigidSave) + (size_t)bytes;
    if ((size_t)r->state.count > (SIZE_MAX - base) / sizeof(Piece))
        return NULL;
    size_t size = (size_t)r->state.count * sizeof(Piece);
    RigidSave *save = malloc(base + size);
    if (!save)
        return NULL;
    if (b2World_GetSnapshot(r->solver, save->image, bytes) != bytes) {
        free(save);
        return NULL;
    }
    save->solver = r->solver;
    save->bytes = bytes;
    save->seed = w->seed;
    save->tick = w->tick;
    save->digest = w->digest;
    memcpy(save->cells, w->cells, sizeof w->cells);
    memcpy(save->players, w->players, sizeof w->players);
    save->transfers = w->transfers;
    save->state = r->state;
    if (size)
        memcpy(save->image + bytes, r->pieces, size);
    return save;
}

bool rigid_restore(World *w, const RigidSave *save) {
    Rigid *r = w->rigid;
    // Capacity never shrinks during the lifetime of this solver.
    if (!save || !r || save->state.count > r->capacity ||
        b2StoreWorldId(r->solver) != b2StoreWorldId(save->solver) ||
        !b2World_RestoreFromSnapshot(r->solver, save->image, save->bytes))
        return false;
    memcpy(w->cells, save->cells, sizeof w->cells);
    memcpy(w->players, save->players, sizeof w->players);
    bool ok = sim_restore(w, save->seed, save->tick);
    w->rigid = r;
    if (!ok)
        return false;
    w->transfers = save->transfers;
    r->state = save->state;
    if (r->state.count)
        memcpy(r->pieces, save->image + save->bytes, (size_t)r->state.count * sizeof(Piece));
    r->stats = (RigidStats){0};
    stamp(w, RESTORE);
    if (!contacts(r))
        return false;
    sim_commit(w, true);
    return w->digest == save->digest;
}

// The solver image has its own version and layout checks. Encode the Pixelfall
// fields separately, excluding handles' process-local world slots and scratch.
// Only the last solved collision rows must survive. Fixed and sand rows follow
// the grid, which may already have changed during displacement.
enum {
    STATE_HEADER = 44,
    TILE_BYTES = 9 + TILE * 8,
    GRIP_BYTES = 10,
    DROP_BYTES = 16,
    PIECE_BYTES = 27 + PIXELS,
    STATE_BYTES = STATE_HEADER + PLAYERS * GRIP_BYTES + TILES * TILE_BYTES
};

static size_t state_size(uint64_t pieces, uint64_t drops) {
    if (drops > DROPS || pieces > INT_MAX / PIXELS)
        return 0;
    size_t base = STATE_BYTES + drops * DROP_BYTES;
    return pieces > (SIZE_MAX - base) / PIECE_BYTES ? 0 : base + pieces * PIECE_BYTES;
}

size_t rigid_checkpoint_size(const World *w) {
    const Rigid *r = w->rigid;
    if (!r || !w->tick)
        return 0;
    size_t size = state_size(r->state.count, r->state.drops.count);
    int bytes = b2World_GetSnapshot(r->solver, NULL, 0);
    return size && bytes > 0 && size <= SIZE_MAX - bytes ? size + bytes : 0;
}

bool rigid_encode(const World *w, uint8_t *data, size_t size) {
    if (!w->rigid || !w->tick)
        return false;
    const State *s = &w->rigid->state;
    size_t base = state_size(s->count, s->drops.count);
    if (!base || size <= base || size - base > INT_MAX)
        return false;
    int bytes = (int)(size - base);
    if (b2World_GetSnapshot(w->rigid->solver, data + base, bytes) != bytes)
        return false;
    frame_put(data, s->count, 4);
    frame_put(data + 4, s->next, 4);
    frame_put(data + 8, s->drops.count, 4);
    frame_put(data + 12, s->drops.next, 8);
    Transfers a = w->transfers;
    frame_put(data + 20, a.added, 4);
    frame_put(data + 24, a.converted, 4);
    frame_put(data + 28, a.removed, 4);
    frame_put(data + 32, a.ejected, 4);
    frame_put(data + 36, a.landed, 4);
    frame_put(data + 40, a.spills, 4);
    data += STATE_HEADER;
    for (int i = 0; i < PLAYERS; ++i, data += GRIP_BYTES) {
        Grip g = s->grips[i];
        frame_put(data, g.id, 4);
        frame_put(data + 4, g.local, 2);
        frame_put(data + 6, g.x, 2);
        frame_put(data + 8, g.y, 2);
    }
    for (int i = 0; i < TILES; ++i, data += TILE_BYTES) {
        const Terrain *t = &s->terrain[i];
        frame_put(data, body_key(t->body), 8);
        data[8] = t->dirty;
        for (int j = 0; j < TILE; ++j)
            frame_put(data + 9 + j * 8, t->solid[j], 8);
    }
    for (int i = 0; i < s->drops.count; ++i, data += DROP_BYTES) {
        Drop d = s->drops.items[i];
        frame_put(data, d.id, 8);
        frame_put(data + 8, d.x, 2);
        frame_put(data + 10, d.y, 2);
        data[12] = d.vx + 8;
        data[13] = d.vy + 8;
        data[14] = d.material;
        data[15] = d.retries;
    }
    for (int i = 0; i < s->count; ++i, data += PIECE_BYTES) {
        const Piece *p = &w->rigid->pieces[i];
        frame_put(data, body_key(p->body), 8);
        frame_put(data + 8, p->id, 4);
        frame_put(data + 12, p->revision, 4);
        frame_put(data + 16, (int64_t)p->draft - INT32_MIN, 4);
        frame_put(data + 20, (int64_t)p->torque - INT32_MIN, 4);
        data[24] = p->width;
        data[25] = p->height;
        data[26] = p->background;
        memcpy(data + 27, p->mask, PIXELS);
    }
    return true;
}

// Box2D 3.2 packs the zero-based world slot in bits 16..31 of a body ID.
// A new solver retains each body's index and generation, but owns a new slot.
static bool decode_body(b2BodyId *body, b2WorldId solver, const uint8_t *data, b2BodyType type) {
    uint64_t key = frame_get(data, 8);
    uint64_t slot = (b2StoreWorldId(solver) >> 16) - 1;
    // The first body is always the room boundary. It shares tile zero's
    // origin and must never be destroyed by a terrain refit.
    if ((key & UINT64_C(0xffff0000)) || (key >> 32) <= 1 || (key >> 32) > INT32_MAX)
        return false;
    *body = b2LoadBodyId(key | (slot << 16));
    return b2Body_IsValid(*body) && b2Body_GetType(*body) == type;
}

static bool decode_piece(Piece *p, const uint8_t *data, b2WorldId solver, unsigned previous,
                         unsigned last) {
    *p = (Piece){.id = frame_get(data + 8, 4),
                 .revision = frame_get(data + 12, 4),
                 .draft = (int64_t)frame_get(data + 16, 4) + INT32_MIN,
                 .torque = (int64_t)frame_get(data + 20, 4) + INT32_MIN,
                 .width = data[24],
                 .height = data[25],
                 .background = data[26]};
    if (p->id <= previous || p->id > last || !p->width || p->width > WIDTH || !p->height ||
        p->height > HEIGHT || data[26] > 1 || !decode_body(&p->body, solver, data, b2_dynamicBody))
        return false;
    memcpy(p->mask, data + 27, PIXELS);
    for (int j = 0; j < PIXELS; ++j) {
        uint8_t c = p->mask[j];
        if (!c)
            continue;
        if (j >= p->width * p->height || (c != WOOD && (c < FIRE || c > NEW_FIRE)))
            return false;
        ++p->pixels;
    }
    if (!p->pixels)
        return false;
    piece_bounds(p);
    return true;
}

static bool decode_state(World *w, const uint8_t *data, int count, int drops) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    if (b2World_GetCounters(r->solver).bodyCount != count + TILES + 1 || !reserve_pieces(r, count))
        return false;
    s->count = count;
    s->next = frame_get(data + 4, 4);
    s->drops.count = drops;
    s->drops.next = frame_get(data + 12, 8);
    data += STATE_HEADER;
    for (int i = 0; i < PLAYERS; ++i, data += GRIP_BYTES)
        s->grips[i] = (Grip){frame_get(data, 4), frame_get(data + 4, 2), frame_get(data + 6, 2),
                             frame_get(data + 8, 2)};
    init_terrain(r, w);
    for (int i = 0; i < TILES; ++i, data += TILE_BYTES) {
        Terrain *t = &s->terrain[i];
        if (data[8] > 1 || !decode_body(&t->body, r->solver, data, b2_staticBody))
            return false;
        b2Pos origin = tile_origin(i), pos = b2Body_GetPosition(t->body);
        if (pos.x != origin.x || pos.y != origin.y)
            return false;
        t->dirty = data[8];
        for (int j = 0; j < TILE; ++j)
            t->solid[j] = frame_get(data + 9 + j * 8, 8);
    }
    uint64_t previous = 0;
    for (int i = 0; i < drops; ++i, data += DROP_BYTES) {
        Drop d = {frame_get(data, 8),
                  frame_get(data + 8, 2),
                  frame_get(data + 10, 2),
                  data[12] - 8,
                  data[13] - 8,
                  data[14],
                  data[15]};
        if (d.id <= previous || d.id > s->drops.next || d.x >= ROOM_W || d.y >= ROOM_H ||
            d.vx > 8 || d.vy > 8 || (d.retries > 2 && d.retries != UINT8_MAX) ||
            (d.material != GRAIN && d.material != WATER && d.material != OIL))
            return false;
        previous = d.id;
        s->drops.items[i] = d;
    }
    unsigned previous_id = 0;
    for (int i = 0; i < count; ++i, data += PIECE_BYTES) {
        Piece *p = &r->pieces[i];
        if (!decode_piece(p, data, r->solver, previous_id, s->next))
            return false;
        previous_id = p->id;
        // Box2D clears user data on load. Mark each body during this pass
        // so two pieces cannot claim it, even when their poses coincide.
        if (b2Body_GetUserData(p->body))
            return false;
        b2Body_SetUserData(p->body, p);
    }
    for (int i = 0; i < count; ++i)
        b2Body_SetUserData(r->pieces[i].body, NULL);
    for (int i = 0; i < PLAYERS; ++i) {
        Grip g = s->grips[i];
        if (!g.id) {
            if (g.local || g.x || g.y)
                return false;
            continue;
        }
        const Piece *p = held_piece(r, g);
        if (!p || g.local >= PIXELS || !p->mask[g.local] || g.x >= ROOM_W || g.y >= ROOM_H)
            return false;
        for (int j = 0; j < i; ++j)
            if (s->grips[j].id == g.id)
                return false;
    }
    stamp(w, RESTORE);
    return contacts(r);
}

bool rigid_decode(World *w, const uint8_t *data, size_t size) {
    if (!w->tick || w->rigid || size <= STATE_BYTES || !compatible_solver())
        return false;
    uint64_t count = frame_get(data, 4), drops = frame_get(data + 8, 4);
    size_t base = state_size(count, drops);
    if (!base || base >= size || size - base > INT_MAX)
        return false;
    Rigid *r = calloc(1, sizeof *r);
    if (!r)
        return false;
    r->solver = b2CreateWorldFromSnapshot(data + base, (int)(size - base), 0);
    if (B2_IS_NULL(r->solver)) {
        free(r);
        return false;
    }
    w->rigid = r;
    if (!decode_state(w, data, count, drops)) {
        rigid_close(w);
        return false;
    }
    w->transfers =
        (Transfers){frame_get(data + 20, 4), frame_get(data + 24, 4), frame_get(data + 28, 4),
                    frame_get(data + 32, 4), frame_get(data + 36, 4), frame_get(data + 40, 4)};
    sim_commit(w, false);
    return true;
}
