#include "rigid.h"
#include "log.h"
#include "map.h"
#include "particle.h"
#include "player.h"
#include "texture.h"

#include <assert.h>
#include <box2d/box2d.h>
#include <box2d/constants.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    SCALE = RIGID_CELLS_PER_METER,
    GRAVITY = 24,
    MAX_SPEED = 80,
    HIT_SPEED = 12, // m/s, roughly a 48-cell drop under gravity
    SUBSTEPS = 4,
    PIXELS = PROP_MAX_PIXELS,
    LEAK_LIMIT = 3,
    LEAK_INTERVAL = 6,
    CLEANUP_MAX_PIXELS = 3,
    CONTACTS = 4096
};
_Static_assert(sizeof(b2Pos) == 2 * sizeof(float), "Box2D single precision required");

typedef struct Piece {
    b2BodyId body;
    uint64_t tmp_since; // Nonzero birth tick for a temporary prop.
    unsigned id, revision, pixels;
    int width, height;
    int anchor; // Terrain's row-major cell + 1. Negative when the pixel has been replaced.
    // Half-open bounds of surviving pixels in the original local frame.
    int left, top, right, bottom;
    bool dirty, background;
    uint16_t crack;        // First qualifying local pixel + 1 until the next mask repair.
    TileRect reach, sweep; // Tiles that wake this body and those needed once awake.
    int first, end;        // Range in touched[] at the pre-solve pose.
    int draft, torque;     // Support and moment at the last solve, for waking on changes.
    // Pre-solve motion, retained while disabled for a lossless restart.
    b2WorldTransform previous;
    b2Vec2 velocity;
    float omega;
    // At most one solid contact and one new strike per player. Queue local
    // pixels until all players have moved against the same unbroken mask.
    struct {
        float impulse;
        int16_t pixel;
        uint8_t strength;
    } strikes[PLAYERS + 1];
    uint8_t surrounding;   // A continuous bath can flow back into the wake.
    bool immersed, loaded; // Recomputed before carrying loose material each tick.
    bool open_mask;        // No enclosed air found since the last mask repair.
    bool circle, spin, resistant;
    uint8_t roller_diameter;
    uint64_t tags;
    uint8_t damage_group;
    uint8_t material;
    uint8_t terrain; // Original material for baked, non-palette pattern samples.
    TextureId texture;
    bool painted, rooted, pass_through, tile, baked;
    uint8_t radius, blast_reach;
    BlastCut cut;
    uint64_t instance;    // Stable for the life of the principal fragment.
    uint8_t liquid, fuse; // Active ticks left, including the placement tick.
    uint16_t volume;
    bool cavity; // Pending placement only. Once installed, the grid owns the liquid.
    // Material mask, pixel ages, optional baked image, original footprint for
    // containers with their initial capacity, then cropped paint overrides.
    // A zero override inherits from the original image, even after a split.
    uint8_t mask[];
} Piece;

// Flames use this plane for burn age, conducting solids for stored heat.
static uint8_t *pixel_ages(Piece *p) {
    return p->mask + p->width * p->height;
}

static int art_size(const Piece *p) {
    return p->painted ? (p->right - p->left) * (p->bottom - p->top) : 0;
}

static int base_size(const Piece *p) {
    int area = p->width * p->height;
    return area * (2 + p->baked) + (p->liquid && !p->cavity ? area + 2 : 0);
}

static size_t piece_bytes(const Piece *p) {
    return sizeof(Piece) + base_size(p) + art_size(p);
}

void rigid_free_piece(Piece *piece) {
    free(piece);
}

uint64_t rigid_hash_pending(const Piece *p, uint64_t hash) {
    hash = sim_mix(hash, p->tags);
    hash = sim_mix(hash, p->background | p->rooted << 1 | p->circle << 2 | p->spin << 3 |
                             p->resistant << 4 | p->damage_group << 5 | p->pass_through << 13);
    if (p->roller_diameter)
        hash = sim_mix(hash, p->roller_diameter);
    hash = sim_mix(hash, p->fuse | p->liquid << 8 | (uint64_t)p->volume << 16 |
                             (uint64_t)p->radius << 32 | (uint64_t)p->blast_reach << 40 |
                             (uint64_t)p->cavity << 48);
    if (p->cut.radius)
        hash = sim_mix(hash, p->cut.radius | p->cut.shards << 8 | p->cut.fallback << 16);
    for (int i = 0; i < p->width * p->height; ++i)
        hash = sim_mix(hash, p->mask[i]);
    return hash;
}

static int art_index(const Piece *p, int local) {
    int x = local % p->width, y = local / p->width;
    return base_size(p) + (y - p->top) * (p->right - p->left) + x - p->left;
}

static Texel base_texel(const TextureCatalog *catalog, const Piece *p, int local) {
    if (!p->texture)
        return p->baked ? p->mask[2 * p->width * p->height + local] : 0;
    return texture_prop_mode(catalog, p->texture, local % p->width, local / p->width, p->width,
                             p->height, p->tile);
}

static uint8_t paint(const Piece *p, int local) {
    return p->painted ? p->mask[art_index(p, local)] : 0;
}

typedef struct {
    unsigned id;
    // For a prop, local is its mask pixel. With id zero, a nonzero local
    // packs the player slot and anchor pixel. An empty grip is all zero.
    int local, x, y;
} Grip;

enum { PLAYER_GRIP_PIXELS = PLAYER_W * PLAYER_H };
_Static_assert(PLAYERS *PLAYER_GRIP_PIXELS <= UINT16_MAX, "player grip must fit the checkpoint");

static int grip_player(Grip g) {
    return !g.id && g.local ? (g.local - 1) / PLAYER_GRIP_PIXELS : -1;
}

// One bit per column. Only supported grains become solver geometry.
_Static_assert(TILE == 64, "terrain rows fit in one word");
typedef struct {
    uint64_t solid[TILE];
    uint64_t cargo_hash; // Collision groups can change without changing the solid rows.
    b2BodyId body;
    bool dirty;
} Terrain;

enum { ARROW_LIMIT = PLAYERS * (ROOM_W / 6 + 2) };
typedef struct {
    b2BodyId body; // Its origin is the arrow tip.
    b2Pos previous;
    b2Vec2 velocity; // Before this tick's solve.
    uint8_t flags;   // Owner slot and optional fire.
} Arrow;

enum { ARROW_BYTES = 9, ARROW_BURNING = 128 };

typedef struct {
    Grip grips[PLAYERS];
    b2BodyId players[PLAYERS];
    int count;
    unsigned next;
    Terrain terrain[TILES];
    Particles drops;
    int arrows;
    Arrow flight[ARROW_LIMIT];
} State;

typedef struct {
    b2BodyId body;
    b2Vec2 linear;
    float angular;
} PullDelta;

typedef struct {
    int x, y;
    uint64_t tick;
} Flash;

// At most one new bomb per player per tick in normal play. If paused bombs
// expire together, replace the oldest artwork without limiting gameplay.
enum { FLASHES = PLAYERS * FLASH_TICKS };

// One entry per distinct scaling, shared by all pieces and their fragments.
// Keep this presentation cache outside solver state and saves.
enum { PROP_SCALES = 64 };
typedef struct {
    int source_width, source_height, width, height;
    bool tile;
    uint16_t offsets[PIXELS];
} PropScale;

typedef struct {
    int area, volume, wet, load;
    // Tall props can rotate into wide shelves carrying entire columns of sand.
    int64_t moment, wet_moment, load_moment;
    int bottom, supported, light_above, dense_above, dense_below, clearance;
    int light_sides;
    bool outside_liquid;
} Support;

// Below these workloads a serial step avoids the cost of waking the pool.
enum {
    PARALLEL_BODIES = 128,
    PARALLEL_SUPPORT_PIXELS = 8192,
    PARALLEL_SUPPORT_PIECES = 32,
    SUPPORT_BATCH = 512
};

struct Rigid {
    Support supports[SUPPORT_BATCH];
    PropScale scales[PROP_SCALES];
    int scale_count;
    Flash flashes[FLASHES];
    unsigned next_flash;
    b2WorldId solver;
    Workers *workers;
    WorkerJob tasks[B2_MAX_TASKS];
    unsigned task_count;
    State state;
    Piece **pieces;
    int capacity;
    RigidStats stats;
    b2Vec2 launches[PLAYERS];
    Grip pulls[PLAYERS];
    int pull_count;
    PullDelta deltas[PLAYERS];
    int delta_count;
    b2BodyId landings[PLAYERS];
    bool sliding[PLAYERS];
    // Zero or 1 + piece index * PIXELS + local pixel. Only clear touched cells.
    int map[CELLS], touched[CELLS], used;
    // Prefix lengths in touched[]. Pass-through samples are last.
    int foreground, blocking;
    TileSet anchor_tiles;
    bool release_arrows, arrow_props_added;
    // Pre-solve coverage for matching supports and keeping displacement out of the wake.
    int old_map[CELLS];
    ScratchBlocks old_blocks;
    // First swept pixel to touch each exposed mobile cell this tick.
    WorkSet impact[CELLS / 64];
    int hits;
    b2ContactData contacts[CONTACTS];
};

size_t rigid_texture_bytes(const World *w) {
    const Rigid *r = w->rigid;
    if (!r)
        return 0;
    size_t bytes = 0;
    for (int i = 0; i < r->state.count; ++i)
        bytes += art_size(r->pieces[i]);
    return bytes;
}

// Coverage and grips store indices, so growing a single piece cannot
// invalidate them. Only the first edit needs a private copy.
static bool allocate_paint(Piece **slot) {
    Piece *p = *slot;
    int area = base_size(p);
    int bytes = (p->right - p->left) * (p->bottom - p->top);
    Piece *grown = realloc(p, sizeof(Piece) + area + bytes);
    if (!grown)
        return false;
    memset(grown->mask + area, 0, bytes);
    grown->painted = true;
    *slot = grown;
    return true;
}

enum { TERRAIN = 1, FOREGROUND = 2, BACKGROUND = 4, CHARACTER = 8, SLIPPERY = 16 };

static const float sliding_friction = 0.04f;

static bool oil_at(const World *w, int x, int y) {
    if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H || sim_blocked(w, x, y))
        return false;
    uint8_t c = sim_unit(w, x, y).material;
    return material_liquid(w->mat, c) && material_slippery(w->mat, c);
}

// A foreground prop displaces the liquid from its raster. Where a floor
// is split into colliders under the prop, treat a continuous row bounded
// by oil at both ends as immersed. A dry end keeps its own grip.
static bool oil_across(const World *w, int x, int y) {
    if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H || !rigid_foreground_at(w, x, y))
        return false;
    int pos = y * ROOM_W + x;
    int left = x - 1, right = x + 1;
    while (left >= 0 && rigid_same_piece(w, pos, y * ROOM_W + left))
        --left;
    if (!oil_at(w, left, y))
        return false;
    while (right < ROOM_W && rigid_same_piece(w, pos, y * ROOM_W + right))
        ++right;
    return oil_at(w, right, y);
}

// A fitted terrain face can span several materials. Probe just inside
// the face, and on both sides of a corner for liquid at the contact.
// Read the grid directly because the prop raster hides foreground cells.
static bool slippery_point(const World *w, b2Pos point, b2Vec2 normal, bool terrain) {
    float x = point.x * SCALE, y = point.y * SCALE;
    for (int j = (int)floorf(y - 0.25f); j <= (int)floorf(y + 0.25f); ++j)
        for (int i = (int)floorf(x - 0.5f); i <= (int)floorf(x + 0.5f); ++i)
            if (oil_at(w, i, j))
                return true;
    if (!terrain)
        return false;
    int col = (int)floorf(x + 0.5f * normal.x);
    int row = (int)floorf(y + 0.5f * normal.y);
    if ((unsigned)col >= ROOM_W || (unsigned)row >= ROOM_H || sim_blocked(w, col, row))
        return false;
    uint8_t c = sim_unit(w, col, row).material;
    if (material_blocks(w->mat, c) && material_slippery(w->mat, c))
        return true;
    return normal.y > 0.99f && oil_across(w, col, row - 1);
}

static float contact_friction(float friction, uint64_t a, uint64_t b, b2Pos point, b2Vec2 normal,
                              void *context) {
    if (a & TERRAIN)
        normal = b2Neg(normal);
    if (((a | b) & SLIPPERY) || slippery_point(context, point, normal, (a | b) & TERRAIN))
        return fminf(friction, sliding_friction);
    return friction;
}

// Sleeping contacts skip the solver. Wake a resting prop if fresh oil
// or ice removes the grip holding it in place on an incline.
static void check_grip(const World *w, b2BodyId body) {
    if (!w->mat->slippery || b2Body_IsAwake(body))
        return;
    b2ContactData *contacts = w->rigid->contacts;
    int n = b2Body_GetContactData(body, contacts, CONTACTS);
    for (int i = 0; i < n; ++i) {
        const b2ContactData *c = contacts + i;
        const b2Manifold *m = &c->manifold;
        for (int j = 0; j < m->pointCount; ++j) {
            const b2ManifoldPoint *pt = m->points + j;
            if (fabsf(pt->tangentImpulse) <= (sliding_friction + 0.001f) * pt->normalImpulse)
                continue;
            uint64_t a = b2Shape_GetUserMaterial(c->shapeIdA);
            uint64_t b = b2Shape_GetUserMaterial(c->shapeIdB);
            b2Pos center = b2Body_GetWorldCenter(b2Shape_GetBody(c->shapeIdA));
            b2Pos point = b2OffsetPos(center, pt->anchorA);
            if (slippery_point(w, point, a & TERRAIN ? b2Neg(m->normal) : m->normal,
                               (a | b) & TERRAIN)) {
                b2Body_SetAwake(body, true);
                return;
            }
        }
    }
}

// Box2D 3.2 stores the positive body index in the high word. It is
// unique within the solver and survives restoration into a new world.
static int cargo_group(b2BodyId body) {
    return -(int)(b2StoreBodyId(body) >> 32);
}

static b2ShapeDef fixture(int category, int group) {
    b2ShapeDef def = b2DefaultShapeDef();
    def.updateBodyMass = false;
    def.material.userMaterialId = category;
    def.enablePreSolveEvents = category == TERRAIN;
    category &= ~SLIPPERY;
    def.filter.categoryBits = category;
    def.filter.groupIndex = group;
    def.enableHitEvents = category != TERRAIN; // Request pre-solve normal velocities.
    if (category == BACKGROUND)
        def.filter.maskBits = TERRAIN;
    return def;
}

static void rectangle(b2BodyId body, int x, int y, int width, int height, int category, int group) {
    b2ShapeDef def = fixture(category, group);
    b2Vec2 center = {(x + 0.5f * width) / SCALE, (y + 0.5f * height) / SCALE};
    b2Polygon box =
        b2MakeOffsetBox(0.5f * width / SCALE, 0.5f * height / SCALE, center, b2Rot_identity);
    b2CreatePolygonShape(body, &def, &box);
}

// Consume maximal horizontal runs, extending down through complete rows.
// Use the labeled grid for wide masks and mixed cargo groups.
// Zero is empty, one is ordinary terrain. A negative group prevents
// contact between a prop and the sand it carries.
static void fit_boxes(b2BodyId body, int *solid, int width, int height, int category) {
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            int group = solid[y * width + x];
            if (!group)
                continue;
            int end = x + 1;
            while (end < width && solid[y * width + end] == group)
                ++end;
            int bottom = y;
            while (bottom < height) {
                int col = x;
                while (col < end && solid[bottom * width + col] == group)
                    ++col;
                if (col < end)
                    break;
                for (col = x; col < end; ++col)
                    solid[bottom * width + col] = 0;
                ++bottom;
            }
            rectangle(body, x, y, end - x, bottom - y, category, group < 0 ? group : 0);
        }
}

// Maximal half-open run in a 64-bit row containing its first shared cell.
typedef struct {
    int left, right;
} Run;

static Run run_at(uint64_t row, uint64_t shared) {
    int x = __builtin_ctzll(shared);
    uint64_t before = ~row & ((UINT64_C(1) << x) - 1);
    uint64_t after = ~row & (UINT64_MAX << x);
    return (Run){before ? TILE - __builtin_clzll(before) : 0,
                 after ? __builtin_ctzll(after) : TILE};
}

static uint64_t run_bits(Run run) {
    return (UINT64_MAX << run.left) & (UINT64_MAX >> (TILE - run.right));
}

// Intersect open bounds on a straight line through the first sample.
// Measure the allowed error in quarter cells. Integer comparisons exclude
// ties and give the same segment endpoints on every replay.
typedef struct {
    int low, low_den, high, high_den;
} Slopes;

static bool constrain(Slopes *s, int offset, int distance, int tolerance) {
    int low = 4 * offset - tolerance, high = 4 * offset + tolerance, den = 4 * distance;
    if (low * s->low_den > s->low * den) {
        s->low = low;
        s->low_den = den;
    }
    if (high * s->high_den < s->high * den) {
        s->high = high;
        s->high_den = den;
    }
    return s->low * s->high_den < s->high * s->low_den;
}

static bool fits_slope(Slopes s, int offset, int distance) {
    return s.low * distance < offset * s.low_den && offset * s.high_den < s.high * distance;
}

// Follow overlapping runs. Keep the longest prefix whose two straight
// sides reproduce all runs. Keep short ledges and any remaining grain steps.
static int taper(const uint64_t *rows, const uint64_t *grains, int height, Run top, Run *bottom,
                 uint64_t *runs) {
    // Require three steps on terrain and four rows of travel on a prop.
    // Smaller changes give little savings on thin shells and branches.
    int min_dy = grains ? 3 : 4;
    runs[0] = run_bits(top);
    if (height <= min_dy || (grains && (runs[0] & grains[0])))
        return 0;
    // Limit the half-row extrapolation to less than two cells.
    Slopes left = {-4, 1, 4, 1}, right = left;
    int length = 0;
    for (int y = 1; y < height; ++y) {
        uint64_t shared = rows[y] & runs[y - 1];
        if (!shared)
            break;
        Run next = run_at(rows[y], shared);
        runs[y] = run_bits(next);
        int dl = next.left - top.left, dr = next.right - top.right;
        if ((grains && (runs[y] & grains[y])) || !constrain(&left, dl, y, 2) ||
            !constrain(&right, dr, y, 2))
            break;
        if (y >= min_dy && (abs(dl) >= 3 || abs(dr) >= 3) && fits_slope(left, dl, y) &&
            fits_slope(right, dr, y)) {
            *bottom = next;
            length = y + 1;
        }
    }
    return length;
}

// Extend each sloping side half a row beyond the first and last samples.
// At the wider end clip it vertically to the mask bounds. A point at the
// tip is valid. Revert to boxes if the sides cross or Box2D welds a corner.
static bool add_taper(b2BodyId body, int y, int height, Run top, Run bottom, int category,
                      int group) {
    float dl = 0.5f * (bottom.left - top.left) / (height - 1);
    float dr = 0.5f * (bottom.right - top.right) / (height - 1);
    float left = top.left - fminf(dl, 0), right = top.right - fmaxf(dr, 0);
    float end_left = bottom.left + fmaxf(dl, 0), end_right = bottom.right + fminf(dr, 0);
    if (left > right || end_left > end_right)
        return false;
    int end = y + height;
    b2Vec2 points[6] = {{left, y}, {right, y}, {end_right, end}, {end_left, end}};
    int count = 4;
    if (dl)
        points[count++] = dl > 0 ? (b2Vec2){top.left, y + 0.5f} : (b2Vec2){bottom.left, end - 0.5f};
    if (dr)
        points[count++] =
            dr < 0 ? (b2Vec2){top.right, y + 0.5f} : (b2Vec2){bottom.right, end - 0.5f};
    for (int i = 0; i < count; ++i)
        points[i] = b2MulSV(1.f / SCALE, points[i]);
    b2Hull hull = b2ComputeHull(points, count);
    if (hull.count != count - (left == right) - (end_left == end_right))
        return false;
    b2Polygon polygon = b2MakePolygon(&hull, 0);
    b2ShapeDef def = fixture(category, group);
    b2CreatePolygonShape(body, &def, &polygon);
    return true;
}

// Consume the scratch rows top to bottom, left to right. Report whether
// the body's mass properties need to come from the original pixels.
static bool fit_rows(b2BodyId body, uint64_t *rows, const uint64_t *grains, int height,
                     int category, int group) {
    uint64_t runs[PROP_MAX_HEIGHT];
    bool smoothed = false;
    for (int y = 0; y < height; ++y) {
        while (rows[y]) {
            Run top = run_at(rows[y], rows[y]), bottom = top;
            int length =
                taper(rows + y, grains ? grains + y : NULL, height - y, top, &bottom, runs);
            if (length && add_taper(body, y, length, top, bottom, category, group)) {
                smoothed = true;
                for (int i = 0; i < length; ++i)
                    rows[y + i] ^= runs[i];
                continue;
            }
            int end = y;
            while (end < height && (rows[end] & runs[0]) == runs[0]) {
                rows[end] ^= runs[0];
                ++end;
            }
            rectangle(body, top.left, y, top.right - top.left, end - y, category, group);
        }
    }
    return smoothed;
}

static void init_terrain(Rigid *r, const World *w) {
    for (int t = 0; t < TILES; ++t) {
        Terrain *tile = &r->state.terrain[t];
        tile->dirty = true;
        // Each missing tile is one solid rectangle until the first active
        // refit. This also stops a fast body crossing a late boundary.
        if (w->activity.wait[t])
            memset(tile->solid, 0xff, sizeof tile->solid);
    }
}

static bool compatible_solver(void) {
    b2Version v = b2GetVersion();
    return v.major == 3 && v.minor == 2 && v.revision == 0;
}

// Box2D bounds the total enqueues per step. Its own task barriers keep
// stack contexts alive and assign deterministic solver work indices.
static void *enqueue(b2TaskCallbackFcn *task, void *context, void *user) {
    Rigid *r = user;
    if (!r->workers) {
        task(context);
        return NULL;
    }
    assert(r->task_count < B2_MAX_TASKS);
    WorkerJob *job = &r->tasks[r->task_count++];
    workers_submit(r->workers, job, task, context);
    return job;
}

static void finish(void *task, void *user) {
    (void)user;
    workers_wait(task);
}

static b2WorldId create_solver(Rigid *r) {
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity.y = GRAVITY;
    def.workerCount = 1;
    def.enqueueTask = enqueue;
    def.finishTask = finish;
    def.userTaskContext = r;
    def.maximumLinearSpeed = MAX_SPEED;
    return b2CreateWorld(&def);
}

static bool open_solver(void *context) {
    World *w = context;
    Rigid *r = calloc(1, sizeof *r);
    if (!r)
        return false;
    r->solver = create_solver(r);
    if (B2_IS_NULL(r->solver)) {
        free(r);
        return false;
    }
    // The grid has implicit rock beyond all four room boundaries.
    b2BodyDef wall = b2DefaultBodyDef();
    b2BodyId bounds = b2CreateBody(r->solver, &wall);
    rectangle(bounds, -1, 0, 1, ROOM_H, TERRAIN, 0);
    rectangle(bounds, ROOM_W, 0, 1, ROOM_H, TERRAIN, 0);
    rectangle(bounds, 0, -1, ROOM_W, 1, TERRAIN, 0);
    rectangle(bounds, 0, ROOM_H, ROOM_W, 1, TERRAIN, 0);
    init_terrain(r, w);
    w->rigid = r;
    return true;
}

bool rigid_open(World *w) {
    if (w->rigid || !compatible_solver())
        return false;
    // Box2D allocates world IDs from a process-wide table.
    return workers_call(w->job, open_solver, w);
}

void rigid_close(World *w) {
    if (w->rigid) {
        b2DestroyWorld(w->rigid->solver);
        for (int i = 0; i < w->rigid->state.count; ++i)
            free(w->rigid->pieces[i]);
        free(w->rigid->pieces);
        free(w->rigid);
        w->rigid = NULL;
        w->prop_tiles = (TileSet){0};
    }
}

static void include_pixel(Piece *p, int local) {
    int x = local % p->width, y = local / p->width;
    if (!p->pixels || x < p->left)
        p->left = x;
    if (x >= p->right)
        p->right = x + 1;
    if (!p->pixels || y < p->top)
        p->top = y;
    if (y >= p->bottom)
        p->bottom = y + 1;
    ++p->pixels;
}

// Every occupied cell on the original bottom row of a rooted prop is an anchor.
// Fragments keep their local coordinates, so the surviving bounds tell us
// whether this connected component still contains any of those cells.
static bool anchored(const Piece *p) {
    return p->anchor || (p->rooted && p->bottom == p->height);
}

static bool collisionless(const Piece *p) {
    return p->pass_through && anchored(p);
}

static b2BodyType body_type(const Piece *p) {
    return anchored(p) ? b2_staticBody : b2_dynamicBody;
}

// Each occupied cell has unit area and polar moment 1/6 about its center.
// Compute in cell units, translating to the centroid before scaling to meters.
static b2MassData mask_mass(const Piece *p) {
    int sum_x = 0, sum_y = 0, squares = 0;
    for (int y = p->top; y < p->bottom; ++y)
        for (int x = p->left; x < p->right; ++x)
            if (p->mask[y * p->width + x]) {
                sum_x += x;
                sum_y += y;
                squares += x * x + y * y;
            }
    double x = (double)sum_x / p->pixels, y = (double)sum_y / p->pixels;
    double inertia = squares - x * sum_x - y * sum_y + p->pixels / 6.0;
    return (b2MassData){.mass = (float)p->pixels / (SCALE * SCALE),
                        .center = {(x + 0.5) / SCALE, (y + 0.5) / SCALE},
                        .rotationalInertia = inertia / (SCALE * SCALE * SCALE * SCALE)};
}

// Allow half a cell of rounding at the rim. Test in half-cell units so a
// damaged foot with a missing core falls back to the surviving mask.
static bool round_foot(const uint64_t *rows, int top, Run run, int diameter) {
    int inner = (diameter - 1) * (diameter - 1);
    int outer = (diameter + 1) * (diameter + 1);
    for (int y = 0; y < diameter; ++y)
        for (int x = 0; x < diameter; ++x) {
            int dx = 2 * x + 1 - diameter, dy = 2 * y + 1 - diameter;
            int distance = dx * dx + dy * dy;
            bool filled = (rows[top + y] >> (run.left + x)) & 1;
            if ((!filled && distance <= inner) || (filled && distance > outer))
                return false;
        }
    return true;
}

static bool fit_rollers(const Piece *p, uint64_t *rows, int category, int group) {
    int diameter = p->roller_diameter;
    if (!diameter || p->bottom != p->height)
        return false;
    int top = p->height - diameter;
    uint64_t middle = rows[top + diameter / 2];
    b2ShapeDef def = fixture(category, group);
    // Approximate a free-turning rim with a little rolling resistance.
    def.material.friction = 0.01f;
    float radius = diameter / (2.f * SCALE);
    bool fitted = false;
    while (middle) {
        Run run = run_at(middle, middle);
        uint64_t bits = run_bits(run);
        middle &= ~bits;
        if (run.right - run.left != diameter || !round_foot(rows, top, run, diameter))
            continue;
        b2Circle circle = {{run.left / (float)SCALE + radius, top / (float)SCALE + radius}, radius};
        b2CreateCircleShape(p->body, &def, &circle);
        for (int y = top; y < p->height; ++y)
            rows[y] &= ~bits;
        fitted = true;
    }
    return fitted;
}

static void create(World *w, Piece *p, b2WorldTransform pose, b2Vec2 v, float omega) {
    Rigid *r = w->rigid;
    b2BodyDef def = b2DefaultBodyDef();
    def.position = pose.p;
    def.rotation = pose.q;
    def.type = body_type(p);
    p->body = b2CreateBody(r->solver, &def);
    ++r->stats.builds;
    // A rooted background prop can only collide with static terrain.
    // Fracture builds the colliders as soon as a fragment loses its last root.
    if (p->background && p->rooted && anchored(p))
        return;
    int group = cargo_group(p->body);
    int category = p->background ? BACKGROUND : FOREGROUND;
    if ((p->tags & w->mat->slippery) || material_slippery(w->mat, p->material))
        category |= SLIPPERY;
    bool smoothed = false;
    if (p->circle) {
        // A continuous rim rolls over flat terrain without catching on mask corners.
        float radius = p->width / (2.f * SCALE);
        b2Circle circle = {{radius, radius}, radius};
        b2ShapeDef shape = fixture(category, group);
        b2CreateCircleShape(p->body, &shape, &circle);
    } else if (!p->roller_diameter &&
               p->pixels == (unsigned)((p->right - p->left) * (p->bottom - p->top))) {
        rectangle(p->body, p->left, p->top, p->right - p->left, p->bottom - p->top, category,
                  group);
    } else if (p->width > TILE) {
        int solid[PIXELS];
        for (int i = 0; i < p->width * p->height; ++i)
            solid[i] = p->mask[i] ? group : 0;
        fit_boxes(p->body, solid, p->width, p->height, category);
    } else {
        uint64_t rows[PROP_MAX_HEIGHT] = {0};
        for (int y = p->top; y < p->bottom; ++y)
            for (int x = p->left; x < p->right; ++x)
                if (p->mask[y * p->width + x])
                    work_add(&rows[y], x);
        smoothed = fit_rollers(p, rows, category, group);
        if (!smoothed)
            p->roller_diameter = 0;
        smoothed |= fit_rows(p->body, rows, NULL, p->bottom, category, group);
    }
    if (!anchored(p)) {
        if (smoothed)
            b2Body_SetMassData(p->body, mask_mass(p));
        else
            b2Body_UpdateMassFromShapes(p->body);
        b2Body_SetLinearVelocity(p->body, v);
        b2Body_SetAngularVelocity(p->body, omega);
    }
}

bool rigid_load_tile(World *w, int t) {
    Terrain *tile = &w->rigid->state.terrain[t];
    // Drop the placeholder from raster tests even when this prefetched tile
    // is asleep. Its solver geometry is refitted before the first active step.
    memset(tile->solid, 0, sizeof tile->solid);
    tile->dirty = true;
    return !sim_marked(&w->rigid->anchor_tiles, t);
}

void rigid_update_cell(World *w, int x, int y, uint8_t cell) {
    Rigid *r = w->rigid;
    int t = sim_tile(x, y), anchor = y * ROOM_W + x + 1;
    if (sim_marked(&r->anchor_tiles, t))
        for (int i = 0; i < r->state.count; ++i) {
            Piece *p = r->pieces[i];
            if (p->anchor == anchor) {
                p->anchor = -anchor;
                r->release_arrows = true;
            }
        }
    // Falling grains only invalidate geometry when they gain or lose support.
    if (material_solid(w->mat, w->cells[t][sim_index(x, y)]) == material_solid(w->mat, cell))
        return;
    // Tiles own disjoint colliders. Invalidate the seam on both sides,
    // including the diagonal neighbor at a four-tile corner.
    for (int j = y - 1; j <= y + 1; ++j)
        for (int i = x - 1; i <= x + 1; ++i)
            if ((unsigned)i < ROOM_W && (unsigned)j < ROOM_H)
                w->rigid->state.terrain[sim_tile(i, j)].dirty = true;
}

// Bound rotation about the center of mass plus one tick at maximum speed.
static int sweep_radius(const Piece *p) {
    return p->right - p->left + p->bottom - p->top + MAX_SPEED * SCALE / HZ + 2;
}

static bool intersects(const TileSet *tiles, TileRect rect) {
    for (int row = rect.top; row < rect.bottom; ++row)
        for (int col = rect.left; col < rect.right; ++col)
            if (sim_marked(tiles, row * COLS + col))
                return true;
    return false;
}

static TileRect swept_tiles(const Piece *p) {
    b2Pos center = b2Body_GetWorldCenter(p->body);
    int x = (int)floorf(center.x * SCALE), y = (int)floorf(center.y * SCALE);
    int reach = sweep_radius(p);
    if (p->fuse == 1 && p->blast_reach > reach)
        reach = p->blast_reach;
    return sim_rect(x - reach, y - reach, x + reach, y + reach);
}

// Each prop belongs to one solver, including when it spans two players'
// areas. Close over intersecting sweeps before enabling any bodies, so a
// fast object can never meet only half of a sleeping stack.
void rigid_activate(World *w, TileSet *active, const TileSet *cuts) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    TileSet possible_cuts = *cuts;
    for (int i = 0; i < s->count; ++i)
        if (r->pieces[i]->fuse == 1)
            sim_include(&possible_cuts, swept_tiles(r->pieces[i]));
    for (int i = 0; i < s->count; ++i) {
        Piece *p = r->pieces[i];
        p->sweep = p->reach = swept_tiles(p);
        if (p->rooted && anchored(p)) {
            // Reserve fall space only when a rooted piece can lose a pixel.
            b2Pos origin = b2Body_GetPosition(p->body);
            int x = (int)floorf(origin.x * SCALE), y = (int)floorf(origin.y * SCALE);
            p->reach = sim_rect(x + p->left, y + p->top, x + p->right - 1, y + p->bottom - 1);
            if (!intersects(&possible_cuts, p->reach) && !p->dirty && !p->tags &&
                (!w->mat->flame || !memchr(pixel_ages(p), w->mat->cells[w->mat->flame].lifetime - 1,
                                           p->width * p->height)))
                p->sweep = p->reach;
        }
        for (int j = 0; j < PLAYERS; ++j)
            if (s->grips[j].id == p->id)
                sim_include(active, p->reach);
    }
    bool grew;
    do {
        grew = false;
        for (int i = 0; i < s->count; ++i) {
            const Piece *p = r->pieces[i];
            if (intersects(active, p->reach))
                grew |= sim_include(active, p->sweep);
        }
    } while (grew);
    for (int i = 0; i < s->count; ++i) {
        Piece *p = r->pieces[i];
        bool enable = intersects(active, p->reach);
        if (enable == b2Body_IsEnabled(p->body))
            continue;
        // Disabling discards Box2D's velocity state. Keep it in the same
        // fields used for pre-step impact velocities until the body wakes.
        if (enable) {
            b2Body_Enable(p->body);
            if (!anchored(p)) {
                b2Body_SetLinearVelocity(p->body, p->velocity);
                b2Body_SetAngularVelocity(p->body, p->omega);
            }
        } else {
            p->velocity = b2Body_GetLinearVelocity(p->body);
            p->omega = b2Body_GetAngularVelocity(p->body);
            b2Body_Disable(p->body);
        }
    }
}

// A terrain refit can wake a resting prop without moving it. Use the
// solver's sleep speed, including the motion of the outermost tip.
static bool supports_sand(b2BodyId body) {
    if (!b2Body_IsEnabled(body))
        return false;
    if (!b2Body_IsAwake(body))
        return true;
    float speed = b2Length(b2Body_GetLinearVelocity(body));
    speed += fabsf(b2Body_GetAngularVelocity(body)) * b2Body_GetMaxExtent(body);
    return speed <= b2Body_GetSleepThreshold(body);
}

// The flood queue is idle between the cell passes and the sweep. Use it
// in tile order to label columns of sand with their carrier's collision
// group. The coverage map includes both layers, even across a tile seam.
static void sand_cargo(World *w, const TileSet *near, uint64_t hashes[TILES]) {
    const Rigid *r = w->rigid;
    for (int i = 0; i < r->blocking; ++i) {
        int pos = r->touched[i], x = pos % ROOM_W, y = pos / ROOM_W;
        if (!y || !material_powder(w->mat, w->cells[sim_tile(x, y - 1)][sim_index(x, y - 1)]))
            continue;
        b2BodyId body = r->pieces[(r->map[pos] - 1) / PIXELS]->body;
        if (!supports_sand(body))
            continue;
        int group = cargo_group(body);
        while (--y >= 0 && !sim_blocked(w, x, y)) {
            int t = sim_tile(x, y), k = sim_index(x, y);
            if (!material_powder(w->mat, w->cells[t][k]))
                break;
            if (!sim_marked(near, t))
                continue;
            int *groups = w->component + t * TILE * TILE;
            // A zero hash means this tile has no labels in the scratch array.
            if (!hashes[t])
                memset(groups, 0, TILE * TILE * sizeof *groups);
            groups[k] = group;
            hashes[t] = sim_mix(hashes[t], (uint64_t)-group << 32 | k) | 1;
        }
    }
}

// Follow only columns that continue through the top seam. A grain in
// the tile above may itself belong to an exposed pile.
static uint64_t powder_roof(const World *w, int t) {
    uint64_t pending = w->rows.grain[t][0], roof = 0;
    for (t -= COLS; pending && t >= 0 && !sim_marked(&w->blocked, t); t -= COLS)
        for (int y = TILE - 1; pending && y >= 0; --y) {
            roof |= pending & w->rows.solid[t][y];
            pending &= w->rows.grain[t][y];
        }
    return roof;
}

static void sand_support(World *w) {
    Rigid *r = w->rigid;
    // Bound every possible rotation about the center of mass, plus a full
    // tick at the speed limit. Omit exposed piles beyond that reach.
    TileSet near = {0};
    for (int i = 0; i < r->state.count; ++i) {
        const Piece *p = r->pieces[i];
        if (b2Body_IsEnabled(p->body))
            sim_include(&near, swept_tiles(p));
    }
    for (int i = 0; i < PLAYERS; ++i)
        if (B2_IS_NON_NULL(r->state.players[i])) {
            int x = w->players[i].x / SUBCELL, y = w->players[i].y / SUBCELL;
            int margin = MAX_SPEED * SCALE / HZ + 1;
            sim_include(&near, sim_rect(x - margin, y - margin, x + PLAYER_W + margin,
                                        y + PLAYER_H + margin));
        }
    uint64_t cargo[TILES] = {0};
    sand_cargo(w, &near, cargo);
    // Propagate support across vertical tile seams after the grid settles.
    // Falling sheets and the cargo of moving props stay mobile.
    uint64_t support[COLS];
    memset(support, 0xff, sizeof support);
    for (int t = TILES - 1; t >= 0; --t) {
        if (sim_marked(&w->blocked, t)) {
            // The closed seam supports sand just like the room floor.
            support[t % COLS] = UINT64_MAX;
            continue;
        }
        Terrain *tile = &r->state.terrain[t];
        tile->dirty |= tile->cargo_hash != cargo[t];
        tile->cargo_hash = cargo[t];
        const int *groups = w->component + t * TILE * TILE;
        // Join buried powder to the surrounding solids even outside the
        // sweep. The roof can continue from the tile above. Removing
        // support below still opens the column in the bottom-up pass.
        uint64_t covered[TILE];
        bool distant = !sim_marked(&near, t) && w->tiles[t].mobile;
        if (distant) {
            uint64_t roof = powder_roof(w, t);
            for (int y = 0; y < TILE; ++y) {
                roof = w->rows.solid[t][y] | (roof & w->rows.grain[t][y]);
                covered[y] = roof;
            }
        }
        uint64_t below = support[t % COLS];
        for (int y = TILE - 1; y >= 0; --y) {
            below = w->rows.solid[t][y] | (w->rows.grain[t][y] & below);
            uint64_t solid = distant ? below & covered[y] : below;
            if (cargo[t]) {
                WorkSet loose = w->rows.grain[t][y] & ~below;
                while (loose) {
                    unsigned x = work_pop(&loose);
                    if (groups[y * TILE + x])
                        work_add(&solid, x);
                }
            }
            tile->dirty |= tile->solid[y] != solid;
            tile->solid[y] = solid;
        }
        support[t % COLS] = below;
    }
}

static b2Pos tile_origin(int t) {
    return (b2Pos){t % COLS * TILE / SCALE, t / COLS * TILE / SCALE};
}

static void add_surface(b2BodyId body, const b2ShapeDef *def, b2Vec2 *points, int count) {
    for (int i = 0; i < count; ++i)
        points[i] = b2MulSV(1.f / SCALE, points[i]);
    // All four corners are separated by at least half a cell. Box2D
    // may simplify a nearly collinear crest on a shallow slope.
    b2Hull hull = b2ComputeHull(points, count);
    b2Polygon polygon = b2MakePolygon(&hull, 0);
    b2CreatePolygonShape(body, def, &polygon);
}

// Evenly spaced steps sample a straight line halfway up each riser.
// Extending that line to the tile boundary keeps the two sides of a
// shallow ramp aligned even when a step lies exactly on the seam.
static bool fit_stairs(b2BodyId body, const int *top, Run span, int base, const b2ShapeDef *def) {
    int left = span.left, right = span.right;
    int direction = top[right - 1] > top[left] ? 1 : -1;
    int first = 0, last = 0, stride = 0;
    for (int x = left + 1; x < right; ++x) {
        int step = top[x] - top[x - 1];
        if (!step)
            continue;
        if (step != direction || (stride && x - last != stride))
            return false;
        if (!first)
            first = x;
        else {
            stride = x - last;
            if (stride < 3)
                return false;
        }
        last = x;
    }
    if (!stride)
        return false;

    // Long plateaus stay flat. End the ramp half a tread beyond the step.
    if (first - left > stride) {
        int end = first - stride / 2;
        rectangle(body, left, top[left], end - left, base - top[left], TERRAIN, 0);
        left = end;
    }
    if (right - last > stride) {
        int start = last + stride / 2;
        rectangle(body, start, top[start], right - start, base - top[start], TERRAIN, 0);
        right = start;
    }
    float y0 = top[left] + direction * (0.5f - (float)(first - left) / stride);
    float y1 = top[right - 1] - direction * (0.5f - (float)(right - last) / stride);
    b2Vec2 points[] = {{left, fmaxf(0, y0)}, {right, fmaxf(0, y1)}, {right, base}, {left, base}};
    add_surface(body, def, points, 4);
    return true;
}

// Join neighboring segments at the center of the column they share.
// Extend the low end out to the edge of the last cell. Leave up to one
// level cell at the crest for a resting box. Reserve at least as much
// horizontal run as rise so a walkable slope never exceeds 45 degrees.
static void surface_segment(b2BodyId body, const int *top, Run span, int a, int b, int base,
                            const b2ShapeDef *def) {
    float slope = (float)(top[b] - top[a]) / (b - a);
    bool left = a == span.left, right = b + 1 == span.right;
    float x0 = left ? (float)a : a + 0.5f;
    float x1 = right ? b + 1.f : b + 0.5f;
    float y0 = top[a] - (left ? 0.5f * fminf(slope, 0) : 0);
    float y1 = top[b] + (right ? 0.5f * fmaxf(slope, 0) : 0);
    b2Vec2 points[5] = {{x0, y0}, {x1, y1}, {x1, base}, {x0, base}};
    int count = 4;
    float crest = fminf(1.f, x1 - x0 - fabsf(y1 - y0));
    if (left && slope > 0)
        points[count++] = (b2Vec2){x0 + crest, y0};
    if (right && slope < 0)
        points[count++] = (b2Vec2){x1 - crest, y1};
    add_surface(body, def, points, count);
}

static bool fit_surface(b2BodyId body, const int *top, Run span, int base, int relief, bool powder,
                        int group) {
    b2ShapeDef def = fixture(TERRAIN, group);
    // Box2D mixes friction geometrically. With the default prop friction
    // of 0.6, the combined value must exceed 1 to hold a beam at 45 degrees.
    if (powder)
        def.material.friction = 2.f;
    if (!group && fit_stairs(body, top, span, base, &def))
        return true;
    if (relief < 3)
        return false;
    for (int a = span.left; a + 1 < span.right;) {
        // Fit the longest chord within three quarters of a cell of the
        // intervening heights. Each adjacent pair differs by at most one.
        Slopes slopes = {-2, 1, 2, 1};
        int b = a + 1;
        for (int x = a + 1; x < span.right; ++x) {
            int dy = top[x] - top[a], dx = x - a;
            if (!constrain(&slopes, dy, dx, 3))
                break;
            if (fits_slope(slopes, dy, dx))
                b = x;
        }
        surface_segment(body, top, span, a, b, base, &def);
        a = b;
    }
    return true;
}

// Find adjacent columns with a common base. Only exposed materials
// determine friction. A pocket of sand inside rock adds no surface.
static void fit_surfaces(b2BodyId body, uint64_t *rows, const uint64_t *grains, const int *groups) {
    int top[TILE];
    uint64_t prev = 0, mixed = 0;
    for (int y = 0; y < TILE; ++y) {
        uint64_t row = rows[y];
        uint64_t starts = row & ~prev;
        while (starts)
            top[work_pop(&starts)] = y;
        // Leave any column crossing a cargo boundary to the labeled fitter.
        if (groups) {
            mixed &= row;
            uint64_t continuing = row & prev & ~mixed;
            while (continuing) {
                int x = work_pop(&continuing);
                if (groups[y * TILE + x] != groups[top[x] * TILE + x])
                    work_add(&mixed, x);
            }
        }
        prev = row;
        uint64_t below = y + 1 < TILE ? rows[y + 1] : 0;
        uint64_t ends = row & ~below & ~mixed;
        while (ends) {
            int start = work_pop(&ends);
            int lo = top[start], hi = lo;
            int group = groups ? groups[y * TILE + start] : 0;
            bool powder = (grains[lo] >> start) & 1;
            int end = start + 1;
            while (ends && __builtin_ctzll(ends) == end && abs(top[end] - top[end - 1]) <= 1 &&
                   ((grains[top[end]] >> end) & 1) == powder &&
                   (!groups || groups[y * TILE + end] == group)) {
                if (top[end] < lo)
                    lo = top[end];
                if (top[end] > hi)
                    hi = top[end];
                ++end;
                work_pop(&ends);
            }
            int rise = hi - lo;
            if (rise < 2 || end - start < 6)
                continue;
            Run span = {start, end};
            uint64_t bits = run_bits(span);
            // An uninterrupted 45-degree face is already exact in row
            // order. A hole deep below it can split the column span without
            // splitting the face. Leave these slopes to the row fitter.
            if (!groups && !powder) {
                if (rise == end - start - 1)
                    continue;
                Run first = run_at(rows[lo], rows[lo] & bits), bottom;
                uint64_t runs[TILE];
                if (taper(rows + lo, grains + lo, rise + 1, first, &bottom, runs) == rise + 1)
                    continue;
            }
            if (!fit_surface(body, top, span, y + 1, rise, powder, group))
                continue;
            // Stop each column at its first gap, leaving overhangs intact.
            for (int j = y; j >= lo; --j) {
                bits &= rows[j];
                rows[j] ^= bits;
            }
        }
    }
}

static void terrain(World *w) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    sand_support(w);
    for (int t = 0; t < TILES; ++t) {
        Terrain *tile = &s->terrain[t];
        // The checkpoint codec reserves a stable body for each tile.
        // Leave its refit pending while the tile is paused.
        if (!tile->dirty || (B2_IS_NON_NULL(tile->body) && sim_marked(&w->blocked, t)))
            continue;
        tile->dirty = false;
        sim_mark(&w->work.colliders, t);
        // Destruction wakes touching islands, even on removal of the last
        // support. Refit dirty active tiles before CCD.
        if (B2_IS_NON_NULL(tile->body))
            b2DestroyBody(tile->body);
        b2BodyDef def = b2DefaultBodyDef();
        def.position = tile_origin(t);
        tile->body = b2CreateBody(r->solver, &def);
        ++r->stats.builds;
        uint64_t rows[TILE];
        memcpy(rows, tile->solid, sizeof rows);
        const int *groups = tile->cargo_hash ? w->component + t * TILE * TILE : NULL;
        fit_surfaces(tile->body, rows, w->rows.grain[t], groups);
        if (!groups) {
            fit_rows(tile->body, rows, w->rows.grain[t], TILE, TERRAIN, 0);
            continue;
        }
        int solid[TILE * TILE] = {0};
        for (int y = 0; y < TILE; ++y)
            while (rows[y]) {
                int i = y * TILE + work_pop(&rows[y]);
                solid[i] = groups[i] ? groups[i] : 1;
            }
        fit_boxes(tile->body, solid, TILE, TILE, TERRAIN);
    }
}

static uint8_t *pixel(Rigid *r, int pos) {
    int code = r->map[pos] - 1;
    return code < 0 ? NULL : &r->pieces[code / PIXELS]->mask[code % PIXELS];
}

// The caller has already found an occupied pixel at this raster position.
static uint8_t *pixel_age_at(Rigid *r, int pos) {
    int code = r->map[pos] - 1;
    return pixel_ages(r->pieces[code / PIXELS]) + code % PIXELS;
}

uint8_t rigid_at(const World *w, int x, int y) {
    const uint8_t *c = pixel(w->rigid, y * ROOM_W + x);
    return c ? *c : AIR;
}

uint8_t rigid_neighbor(const World *w, int x, int y, const uint8_t *source_age) {
    int pos = y * ROOM_W + x;
    uint8_t *c = pixel(w->rigid, pos);
    if (!c || !*c)
        return AIR;
    if (source_age && pixel_age_at(w->rigid, pos) == source_age)
        return BARRIER;
    return *c;
}

static int foreground_code(const Rigid *r, int pos) {
    int code = r->map[pos];
    return code && r->pieces[(code - 1) / PIXELS]->background ? 0 : code;
}

uint8_t rigid_foreground_at(const World *w, int x, int y) {
    const Rigid *r = w->rigid;
    int code = foreground_code(r, y * ROOM_W + x) - 1;
    return code < 0 ? AIR : r->pieces[code / PIXELS]->mask[code % PIXELS];
}

static int blocking_code(const Rigid *r, int pos) {
    int code = r->map[pos];
    if (!code)
        return 0;
    // During fracture repair, the raster can still name a removed piece.
    const Piece *p = r->pieces[(code - 1) / PIXELS];
    return p && !collisionless(p) ? code : 0;
}

uint8_t rigid_blocking_at(const World *w, int x, int y) {
    const Rigid *r = w->rigid;
    int code = blocking_code(r, y * ROOM_W + x) - 1;
    return code < 0 ? AIR : r->pieces[code / PIXELS]->mask[code % PIXELS];
}

bool rigid_same_piece(const World *w, int a, int b) {
    const int *map = w->rigid->map;
    return map[a] && map[b] && (map[a] - 1) / PIXELS == (map[b] - 1) / PIXELS;
}

bool rigid_blocks_wake(const World *w, int x, int y, uint8_t material) {
    const Rigid *r = w->rigid;
    int code = r->old_map[y * ROOM_W + x];
    if (!code)
        return false;
    const Piece *p = r->pieces[(code - 1) / PIXELS];
    return p->background ? material_powder(w->mat, material)
                         : p->surrounding != (material_buoyant(w->mat, material) ? 1 : 2);
}

static bool pickable(const State *s, const Piece *p) {
    if (anchored(p))
        return false;
    for (int i = 0; i < PLAYERS; ++i)
        if (s->grips[i].id == p->id)
            return false;
    return true;
}

// The grab outline and the host's hit test agree on which cells reveal a prop.
static bool visible(const World *w, const Piece *p, uint8_t cell) {
    return !p->background || cell == AIR ||
           (material_liquid(w->mat, cell) && w->mat->cells[cell].alpha < 255);
}

// Sample both flying and landed art from local pixels at the world cell center.
enum { PIXEL_Q = 256, ROT_Q = 16384 };
typedef struct {
    int ox, oy, c, s;
} PixelTransform;

static PixelTransform pixel_transform(b2WorldTransform pose) {
    return (PixelTransform){roundf(pose.p.x * SCALE * PIXEL_Q), roundf(pose.p.y * SCALE * PIXEL_Q),
                            roundf(pose.q.c * ROT_Q), roundf(pose.q.s * ROT_Q)};
}

static inline int local_pixel(PixelTransform t, int width, int height, int x, int y) {
    int dx = x * PIXEL_Q + PIXEL_Q / 2 - t.ox, dy = y * PIXEL_Q + PIXEL_Q / 2 - t.oy;
    int u = t.c * dx + t.s * dy, v = t.c * dy - t.s * dx;
    int unit = ROT_Q * PIXEL_Q;
    if ((unsigned)u >= (unsigned)(width * unit) || (unsigned)v >= (unsigned)(height * unit))
        return -1;
    return v / unit * width + u / unit;
}

static b2WorldTransform arrow_pose(b2Pos tip, b2Vec2 velocity) {
    b2Vec2 direction = b2Normalize(velocity);
    // A vertical shot can be exactly still at its apex.
    b2Rot rotation =
        b2LengthSquared(direction) > 0 ? (b2Rot){direction.x, direction.y} : (b2Rot){0, 1};
    b2Vec2 local_tip = {(ARROW_W - .5f) / SCALE, 1.5f / SCALE};
    return (b2WorldTransform){b2OffsetPos(tip, b2Neg(b2RotateVector(rotation, local_tip))),
                              rotation};
}

static void draw_arrow(const World *w, RigidOverlay *overlay, TileSet *covered, Arrow a) {
    const PropDef *def = prop_projectile(w->textures, a.flags & ARROW_BURNING);
    const Texture *arrow = def ? def->image : NULL;
    if (!arrow)
        return;
    b2Pos tip = b2Body_GetPosition(a.body);
    int tip_x = (int)floorf(tip.x * SCALE), tip_y = (int)floorf(tip.y * SCALE);
    PixelTransform pose = pixel_transform(arrow_pose(tip, b2Body_GetLinearVelocity(a.body)));
    for (int dy = -ARROW_W; dy <= ARROW_W; ++dy)
        for (int dx = -ARROW_W; dx <= ARROW_W; ++dx) {
            int x = tip_x + dx, y = tip_y + dy;
            if ((unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H)
                continue;
            int local = local_pixel(pose, ARROW_W, ARROW_H, x, y);
            if (local < 0)
                continue;
            int u = local % ARROW_W, v = local / ARROW_W;
            if (def->mask && !texture_sample(def->mask, u, v, ARROW_W, ARROW_H))
                continue;
            uint8_t ink = def->tile
                              ? arrow->pixels[v % arrow->height * arrow->width + u % arrow->width]
                              : texture_sample(arrow, u, v, ARROW_W, ARROW_H);
            if (!ink)
                continue;
            int t = sim_tile(x, y);
            if (w->activity.wait[t] || sim_marked(&w->excluded, t))
                continue;
            // Preserve the demo's spark markers. Other palette colors travel
            // inline so a private projectile looks the same before landing.
            Texel color = ink == 't'   ? ARROW_FEATHER
                          : ink == 'b' ? ARROW_SHAFT
                          : ink == 'S' ? ARROW_POINT
                          : ink == 'l' ? (a.flags & ARROW_BURNING ? ARROW_FLAME : ARROW_EDGE)
                                       : OVERLAY_INK | ink;
            art_edit(&overlay->texel, t)[sim_index(x, y)] = color;
            sim_mark(covered, t);
        }
}

bool rigid_paint(World *w, int x, int y, uint8_t texel) {
    if (!texture_is_paint(texel))
        return false;
    Rigid *r = w->rigid;
    int code = r->map[y * ROOM_W + x] - 1;
    if (code < 0)
        return true;
    Piece **slot = &r->pieces[code / PIXELS];
    Piece *p = *slot;
    int local = code % PIXELS;
    if (!material_solid(w->mat, p->mask[local]) ||
        !visible(w, p, w->cells[sim_tile(x, y)][sim_index(x, y)]))
        return true;
    if (!p->painted) {
        if (texture_resolve(w->textures, base_texel(w->textures, p, local)) == texel)
            return true;
        if (!allocate_paint(slot))
            return false;
        p = *slot;
    }
    p->mask[art_index(p, local)] = texel;
    return true;
}

static const uint16_t *source_offsets(const World *w, const Piece *p) {
    // Offsets depend on geometry and sampling mode only. Distinct images
    // with the same dimensions share a table, even after slot reuse.
    Rigid *r = w->rigid;
    const Texture *image = texture_get(w->textures, p->texture);
    if (!image || (image->width == p->width && image->height == p->height))
        return NULL;
    for (int i = 0; i < r->scale_count; ++i) {
        const PropScale *scale = &r->scales[i];
        if (scale->source_width == image->width && scale->source_height == image->height &&
            scale->tile == p->tile && scale->width == p->width && scale->height == p->height)
            return scale->offsets;
    }
    if (r->scale_count == PROP_SCALES)
        return NULL;
    PropScale *scale = &r->scales[r->scale_count++];
    scale->source_width = image->width;
    scale->source_height = image->height;
    scale->tile = p->tile;
    scale->width = p->width;
    scale->height = p->height;
    for (int j = 0; j < p->width * p->height; ++j)
        scale->offsets[j] = (uint16_t)base_texel(w->textures, p, j);
    return scale->offsets;
}

static const uint8_t glow[] = {0, 'r', 'R', FLASH_RED, FLASH_ORANGE, 'a', FLASH_GOLD, 'Y'};

// Group the final visible pixels by body. Large, sleeping and background
// pieces stay entirely on the confirmed timeline. Never expose body handles.
static void capture_motion(const World *w, RigidOverlay *overlay) {
    const Rigid *r = w->rigid;
    for (int i = 0; i < r->foreground && overlay->motion_count < RIGID_MOTIONS;) {
        int first = i;
        int index = (r->map[r->touched[i]] - 1) / PIXELS;
        const Piece *p = r->pieces[index];
        int left = ROOM_W, top = ROOM_H, right = 0, bottom = 0;
        do {
            int pos = r->touched[i++], x = pos % ROOM_W, y = pos / ROOM_W;
            if (x < left)
                left = x;
            if (x > right)
                right = x;
            if (y < top)
                top = y;
            if (y > bottom)
                bottom = y;
        } while (i < r->foreground && (r->map[r->touched[i]] - 1) / PIXELS == index);
        int width = right - left + 1, height = bottom - top + 1;
        if (p->background || width > MOTION_SIDE || height > MOTION_SIDE ||
            !b2Body_IsEnabled(p->body) || !b2Body_IsAwake(p->body) ||
            b2Body_GetType(p->body) != b2_dynamicBody)
            continue;
        b2Pos center = {(left + 0.5f * width) / SCALE, (top + 0.5f * height) / SCALE};
        b2Vec2 v = b2Body_GetWorldPointVelocity(p->body, center);
        int vx = (int)roundf(v.x * SCALE * SUBCELL / HZ),
            vy = (int)roundf(v.y * SCALE * SUBCELL / HZ);
        int spin = (int)roundf(b2Body_GetAngularVelocity(p->body) * 256 / HZ);
        if ((!spin && abs(vx) + abs(vy) < 3) || abs(vx) > PLAYER_MAX_SPEED ||
            abs(vy) > PLAYER_MAX_SPEED || abs(spin) > 127)
            continue;
        PropMotion *m = &overlay->motions[overlay->motion_count];
        *m = (PropMotion){.bounds = {left, top, width, height}, .vx = vx, .vy = vy, .spin = spin};
        // A composite cannot reveal an occluded wall. Only project over
        // empty backdrops where clearing the old footprint is unambiguous.
        bool clear = true;
        for (int j = first; j < i; ++j) {
            int pos = r->touched[j], x = pos % ROOM_W, y = pos / ROOM_W;
            int t = sim_tile(x, y), k = sim_index(x, y);
            if (w->wall.slot[t] && art_read(&w->wall, t)[k]) {
                clear = false;
                break;
            }
            work_add(&m->rows[y - top], x - left);
        }
        if (clear)
            ++overlay->motion_count;
    }
}

static TileSet composite(const World *w, Grid cells, RigidOverlay *overlay) {
    const Rigid *r = w->rigid;
    TileSet covered = w->prop_tiles;
    skin_reset(&overlay->skins);
    overlay->motion_count = 0;
    if (!r)
        return covered;
    capture_motion(w, overlay);
    for (int i = 0; i < r->state.drops.count; ++i) {
        const Drop *d = &r->state.drops.items[i];
        uint8_t *c = &cells[sim_tile(d->x, d->y)][sim_index(d->x, d->y)];
        if (*c == AIR && !rigid_foreground_at(w, d->x, d->y)) {
            int tile = sim_tile(d->x, d->y);
            sim_mark(&covered, tile);
            work_add(&overlay->airborne[tile * TILE + d->y % TILE], d->x % TILE);
            *c = d->material;
        }
    }
    // Rasterization groups the touched cells by piece.
    const Piece *previous = NULL;
    bool available = false;
    const uint16_t *offsets = NULL;
    const uint8_t *overrides = NULL, *baked = NULL;
    TextureId skin = 0;
    for (int i = 0; i < r->used; ++i) {
        unsigned pos = r->touched[i], x = pos % ROOM_W, y = pos / ROOM_W;
        unsigned code = r->map[pos] - 1;
        const Piece *p = r->pieces[code / PIXELS];
        uint8_t *cell = &cells[sim_tile(x, y)][sim_index(x, y)];
        if (!visible(w, p, *cell))
            continue;
        if (previous != p) {
            previous = p;
            available = pickable(&r->state, p);
            offsets = p->texture ? source_offsets(w, p) : NULL;
            baked = !p->texture && p->baked ? p->mask + 2 * p->width * p->height : NULL;
            skin =
                baked && !p->terrain ? skin_add(&overlay->skins, baked, p->width * p->height) : 0;
            // Only horizontally cropped paint needs an index conversion.
            overrides = p->painted && p->right - p->left == p->width
                            ? p->mask + base_size(p) - p->top * p->width
                            : NULL;
        }
        int row = sim_tile(x, y) * TILE + y % TILE;
        if (available)
            work_add(&overlay->pickable[row], x % TILE);
        int local = code % PIXELS;
        if (p->background) {
            // Keep the liquid in the view grid so it can be blended over this pixel.
            work_add(&overlay->background[row], x % TILE);
            if (material_flame(w->mat, p->mask[local]))
                continue;
        } else {
            work_add(&overlay->foreground[row], x % TILE);
            *cell = p->mask[local];
        }
        // The original mask coordinates survive both rotation and fracture.
        Texel ink = 0;
        if (w->mat->cells[p->mask[local]].conduct)
            ink = glow[p->mask[p->width * p->height + local] / HEAT_PER_SHADE];
        if (!ink)
            ink = overrides ? overrides[local] : paint(p, local);
        if (!ink) {
            if (offsets)
                ink = texture_ref(p->texture, offsets[local]);
            else if (p->texture)
                ink = base_texel(w->textures, p, local);
            else if (skin)
                ink = texture_ref(skin, local);
            else
                ink = baked ? baked[local] : 0;
            if (p->terrain && ink && ink <= PATTERN_LINE)
                ink = CUT_INK + (ink - 1) * 256 + p->terrain;
            // The cell plane still holds air or liquid behind this prop.
            // Preserve the bare shell through skin eviction and transparent art.
            if (p->background) {
                if (!skin_resolve(&overlay->skins, w->textures, ink))
                    ink = BARE_INK + p->material;
            }
        }

        if (p->fuse) {
            int period = p->fuse > HZ ? 24 : p->fuse > HZ / 3 ? 12 : 6;
            if (p->fuse % period < period / 3) {
                uint8_t color = skin_resolve(&overlay->skins, w->textures, ink);
                if (color && color != '#')
                    ink = color == 'B' || color == 'd' ? 'o' : 'Y';
            }
        }
        art_edit(&overlay->texel, sim_tile(x, y))[sim_index(x, y)] = ink;
    }
    for (int i = 0; i < r->state.arrows; ++i)
        draw_arrow(w, overlay, &covered, r->state.flight[i]);
    // Only overwrite the view's color plane. Keep collision, placement,
    // picking and material ownership unchanged even at the flash peak.
    unsigned hold = texture_presentation(w->textures).flash_hold;
    for (int i = 0; i < FLASHES; ++i) {
        Flash f = r->flashes[i];
        if (!f.tick || w->tick - f.tick >= hold * FLASH_CELS)
            continue;
        TextureId id = TEXTURE_FLASH + (w->tick - f.tick) / hold;
        const Texture *cel = texture_get(w->textures, texture_binding(w->textures, id));
        if (!cel || cel->width != FLASH_SIDE || cel->height != FLASH_SIDE)
            continue;
        sim_include(&covered, sim_rect(f.x - FLASH_RADIUS, f.y - FLASH_RADIUS, f.x + FLASH_RADIUS,
                                       f.y + FLASH_RADIUS));
        for (int y = b2MaxInt(0, f.y - FLASH_RADIUS); y <= f.y + FLASH_RADIUS && y < ROOM_H; ++y)
            for (int x = b2MaxInt(0, f.x - FLASH_RADIUS); x <= f.x + FLASH_RADIUS && x < ROOM_W;
                 ++x) {
                int row = y - f.y + FLASH_RADIUS, col = x - f.x + FLASH_RADIUS;
                uint8_t ink = cel->pixels[row * FLASH_SIDE + col];
                if (ink)
                    art_edit(&overlay->texel, sim_tile(x, y))[sim_index(x, y)] = OVERLAY_INK | ink;
            }
    }
    return covered;
}

static void placeholder(Grid cells, RigidOverlay *overlay, int t) {
    memset(cells[t], BARRIER, TILE * TILE);
    art_fill(&overlay->texel, t, LOADING_INK);
}

bool rigid_overlay_equal(const RigidOverlay *a, const RigidOverlay *b) {
    return !memcmp(a, b, offsetof(RigidOverlay, texel)) && art_equal(&a->texel, &b->texel) &&
           skin_equal(&a->skins, &b->skins);
}

// Inline ink travels with the snapshot. Cooling reveals the original wall paint.
static void draw_heat(const World *w, RigidOverlay *overlay, int t) {
    static const uint8_t molten[] = {'a', FLASH_GOLD,  'Y',         'Y',
                                     'Y', FLASH_WHITE, FLASH_WHITE, FLASH_WHITE};
    if (!w->tiles[t].conductors)
        return;
    for (int row = 0; row < TILE; ++row) {
        WorkSet candidates =
            w->rows.reactive[t][row] & (w->rows.solid[t][row] | w->rows.liquid[t][row]);
        while (candidates) {
            int k = row * TILE + work_pop(&candidates);
            const Material *a = &w->mat->cells[w->cells[t][k]];
            if (!a->conduct)
                continue;
            int band = w->ages[t][k] / HEAT_PER_SHADE;
            Texel ink = a->kind == LIQUID ? OVERLAY_INK | molten[band] : glow[band];
            if (ink)
                art_edit(&overlay->texel, t)[k] = ink;
        }
    }
}

void rigid_draw(const World *w, Grid cells, RigidOverlay *overlay) {
    memset(overlay->pickable, 0, sizeof overlay->pickable);
    memset(overlay->airborne, 0, sizeof overlay->airborne);
    memset(overlay->foreground, 0, sizeof overlay->foreground);
    memset(overlay->background, 0, sizeof overlay->background);
    art_clone(&overlay->texel, &w->wall);
    for (int t = 0; t < TILES; ++t)
        if (w->activity.wait[t])
            placeholder(cells, overlay, t);
        else
            draw_heat(w, overlay, t);
    composite(w, cells, overlay);
}

TileSet rigid_refresh(const World *w, Grid cells, RigidOverlay *overlay, const TileSet *pending) {
    for (int i = 0; i < TILE_WORDS; ++i) {
        WorkSet tiles = pending->words[i];
        while (tiles) {
            int t = 64 * i + work_pop(&tiles);
            if (w->activity.wait[t]) {
                // Drawing over a placeholder allocates a private art page.
                // An unchanged loading page still has its original clear masks.
                if (overlay->texel.slot[t] == LOADING_INK)
                    continue;
                placeholder(cells, overlay, t);
            } else {
                memcpy(cells[t], w->cells[t], TILE * TILE);
                art_copy(&overlay->texel, t, &w->wall, t);
                draw_heat(w, overlay, t);
            }
            memset(overlay->pickable + t * TILE, 0, TILE * sizeof(uint64_t));
            memset(overlay->airborne + t * TILE, 0, TILE * sizeof(uint64_t));
            memset(overlay->foreground + t * TILE, 0, TILE * sizeof(uint64_t));
            memset(overlay->background + t * TILE, 0, TILE * sizeof(uint64_t));
        }
    }
    return composite(w, cells, overlay);
}

static void ignite(World *w, Piece *p, int local) {
    uint8_t *c = &p->mask[local];
    if (w->mat->cells[*c].burn && w->mat->flame) {
        pixel_ages(p)[local] = 0;
        *c = w->mat->flame;
        ++w->transfers.converted;
    }
}

static void clear_pixel(Piece *p, int local) {
    p->mask[local] = AIR;
    pixel_ages(p)[local] = 0;
    p->dirty = true;
}

static void carve_pixel(World *w, Piece *p, int local) {
    clear_pixel(p, local);
    ++w->transfers.removed;
}

static void cut_pixel(World *w, Piece *p, int local) {
    if (!p->resistant && local >= 0 && p->mask[local])
        carve_pixel(w, p, local);
}

static bool cracks(const World *w, const Piece *p) {
    return w->mat->props[p->material].crack &&
           (p->pixels > 1 || w->mat->props[p->material].shard_material);
}

static b2Vec2 local_center(const Piece *p, int local);

static Origin pixel_cell(const Piece *p, int local) {
    b2Pos at = b2Body_GetWorldPoint(p->body, local_center(p, local));
    return (Origin){(int)floorf(at.x * SCALE), (int)floorf(at.y * SCALE)};
}

// A strip spans the thickness of a wall or plate. Move it as a unit so
// compression on the near face produces a matching bulge on the far face.
enum { MAX_BEND = 5 };
typedef struct {
    uint8_t first, last, bend;
    int8_t direction;
} Strip;

// Approximate normal pressure with linear range falloff and a squared
// incidence factor. The two-cell spread softens very close blasts.
static int deflection(int depth, int lateral, int thickness, int radius) {
    int spread = depth + 2;
    if (depth <= 0 || depth >= radius || abs(lateral) > 2 * spread)
        return 0;
    // Thin rails yield easily. A thick joint can brace a whole panel.
    int flex = 9 - thickness * thickness / 6;
    if (flex <= 0)
        return 0;
    int load = flex * (radius - depth) * spread * spread;
    int scale = radius * (spread * spread + lateral * lateral);
    return b2MinInt(MAX_BEND, (load + scale / 2) / scale);
}

// Only the first surface facing the blast on each side takes the load.
// Stop at the next occupied strip or the edge of the authored mask.
static int strip_travel(const Piece *p, const int16_t *source, int base, int length, int step,
                        Strip s, int center, int lateral, int radius) {
    int front = s.direction > 0 ? s.first : s.last;
    int back = s.direction > 0 ? s.last : s.first;
    int depth = (front - center) * s.direction;
    int want = deflection(depth, lateral, s.last - s.first + 1, radius);
    if (!want)
        return 0;
    // A gap opened in the first pass cannot expose a new target.
    for (int i = front - s.direction; i != center && i >= 0 && i < length; i -= s.direction)
        if (p->mask[base + i * step])
            return 0;
    int gap = 0;
    while (gap < want) {
        int i = back + (gap + 1) * s.direction;
        if (i < 0 || i >= length)
            break;
        int k = base + i * step;
        // A detached fragment must never grow a new bottom anchor.
        int area = p->width * p->height;
        if (source[k] >= 0 || (p->rooted && k >= area - p->width) ||
            (p->liquid && !p->mask[area * (2 + p->baked) + k]))
            break;
        ++gap;
    }
    return gap;
}

// Pin single-cell joints. Wider seams can slip by one cell without breaking
// four-way connectivity. Overlapping strips both move in the same direction
// unless one crosses the blast center, in which case that strip is fixed.
static void brace_strips(Strip *strips, const int16_t *owner, int area, int stride) {
    for (int k = stride; k < area; ++k) {
        if (owner[k] < 0 || owner[k - stride] < 0)
            continue;
        Strip *a = &strips[owner[k]], *b = &strips[owner[k - stride]];
        if (b2MinInt(a->last, b->last) == b2MaxInt(a->first, b->first))
            a->bend = b->bend = 0;
    }
    // Propagate supports outwards, one cell of allowed slope per line.
    for (int level = 0; level < MAX_BEND - 1; ++level)
        for (int k = stride; k < area; ++k) {
            if (owner[k] < 0 || owner[k - stride] < 0)
                continue;
            Strip *a = &strips[owner[k]], *b = &strips[owner[k - stride]];
            if (a->bend == level && b->bend > level + 1)
                b->bend = level + 1;
            if (b->bend == level && a->bend > level + 1)
                a->bend = level + 1;
        }
}

// The source index follows each cell through both passes. A vetoed hit,
// a root or a cell already displaced along the other axis pins its strip.
static bool bend_axis(const Piece *p, const uint8_t *hit, const int16_t *source, int16_t *out,
                      bool vertical, int center, int across, int radius) {
    int length = vertical ? p->height : p->width, lines = vertical ? p->width : p->height;
    int step = vertical ? p->width : 1, stride = vertical ? 1 : p->width;
    int area = p->width * p->height;
    Strip strips[PIXELS];
    int16_t owner[PIXELS] = {0};
    int count = 0;
    for (int line = 0; line < lines; ++line) {
        int base = line * stride;
        for (int i = 0; i < length;) {
            if (source[base + i * step] < 0) {
                owner[base + i * step] = -1;
                ++i;
                continue;
            }
            Strip s = {.first = i, .direction = i > center ? 1 : -1};
            bool movable = true;
            do {
                int k = base + i * step;
                owner[k] = count;
                movable &= source[k] == k && hit[k] && !(p->rooted && k >= area - p->width);
                ++i;
            } while (i < length && source[base + i * step] >= 0);
            s.last = i - 1;
            if (movable)
                s.bend =
                    strip_travel(p, source, base, length, step, s, center, line - across, radius);
            strips[count++] = s;
        }
    }
    brace_strips(strips, owner, area, stride);
    bool changed = false;
    for (int k = 0; k < area; ++k)
        out[k] = -1;
    for (int k = 0; k < area; ++k) {
        if (owner[k] < 0)
            continue;
        Strip s = strips[owner[k]];
        changed |= s.bend != 0;
        out[k + step * s.direction * s.bend] = source[k];
    }
    return changed;
}

static bool bend_shell(World *w, Piece **slot, const uint8_t *hit, b2Pos center, int radius) {
    Piece *p = *slot;
    int area = p->width * p->height;
    b2Vec2 at = b2Body_GetLocalPoint(p->body, center);
    int x = (int)floorf(at.x * SCALE), y = (int)floorf(at.y * SCALE);
    int16_t source[PIXELS] = {0}, tmp[PIXELS];
    for (int i = 0; i < area; ++i)
        source[i] = p->mask[i] ? i : -1;
    bool changed = bend_axis(p, hit, source, tmp, true, y, x, radius);
    changed |= bend_axis(p, hit, tmp, source, false, x, y, radius);
    if (!changed)
        return true;

    // Bake the displaced skin once. Its original texture coordinates no
    // longer describe this piece. Keep player paint in its own cropped plane.
    Piece header = *p;
    header.dirty = true;
    header.baked |= p->texture != 0;
    header.texture = 0;
    header.pixels = 0;
    header.right = header.bottom = 0;
    for (int k = 0; k < area; ++k)
        if (source[k] >= 0)
            include_pixel(&header, k);
    Piece *bent = calloc(1, piece_bytes(&header));
    if (!bent)
        return false;
    *bent = header;
    if (p->liquid)
        memcpy(bent->mask + base_size(bent) - area - 2, p->mask + base_size(p) - area - 2,
               area + 2);
    float moment = 0;
    b2Vec2 mass_center = b2Body_GetLocalCenter(p->body);
    for (int k = 0; k < area; ++k) {
        int from = source[k];
        if (from < 0)
            continue;
        if (from != k) {
            b2Vec2 pos = local_center(p, from);
            b2Vec2 shift = b2Sub(local_center(p, k), pos);
            moment += b2Cross(b2Sub(pos, mass_center), shift);
        }
        bent->mask[k] = p->mask[from];
        pixel_ages(bent)[k] = pixel_ages(p)[from];
        if (bent->baked)
            bent->mask[2 * area + k] =
                texture_resolve(w->textures, base_texel(w->textures, p, from));
        if (p->painted)
            bent->mask[art_index(bent, k)] = paint(p, from);
    }
    for (int i = 0; i < PLAYERS; ++i) {
        Grip *g = &w->rigid->state.grips[i];
        if (g->id != p->id)
            continue;
        int k = 0;
        while (k < area && source[k] != g->local)
            ++k;
        if (k < area)
            g->local = k;
        else
            *g = (Grip){0};
    }
    // The radial launch acts at the center of mass. Add the turning
    // effect of uneven loading, using each cell's bend as a proxy for
    // its normal impulse (6 m/s per displaced cell, capped for tiny parts).
    if (!anchored(p) && b2Body_IsEnabled(p->body)) {
        float impulse = 6.f * SCALE * moment * b2Body_GetMass(p->body) / bent->pixels;
        float limit = 8.f * b2Body_GetRotationalInertia(p->body);
        b2Body_ApplyAngularImpulse(p->body, b2ClampFloat(impulse, -limit, limit), true);
    }
    *slot = bent;
    free(p);
    return true;
}

// Only move a pixel if its four neighbors stay connected around it. Each
// occupied corner joins two sides. A bridge in a thin strut must stay put.
static bool movable_pixel(const Piece *p, int k) {
    int w = p->width;
    const uint8_t *m = p->mask;
    bool up = k >= w && m[k - w], down = k + w < w * p->height && m[k + w];
    bool left = k % w && m[k - 1], right = (k + 1) % w && m[k + 1];
    int sides = up + down + left + right;
    int links = (up && left && m[k - w - 1]) + (up && right && m[k - w + 1]) +
                (down && left && m[k + w - 1]) + (down && right && m[k + w + 1]);
    return sides && links >= sides - 1;
}

// Bound work per hit even for large blasts. Prefer a nearby recess with
// support on multiple sides, breaking ties in local row-major order. Stay
// inside the current crop so paint moves without resizing its storage.
static void dent(Piece *p, int local) {
    if (!movable_pixel(p, local))
        return;
    enum { REACH = 4 };
    int w = p->width, x = local % w, y = local / w;
    int best = -1, score = INT_MAX;
    uint8_t cell = p->mask[local];
    p->mask[local] = AIR;
    for (int row = b2MaxInt(y - REACH, p->top); row < p->bottom && row <= y + REACH; ++row) {
        for (int col = b2MaxInt(x - REACH, p->left); col < p->right && col <= x + REACH; ++col) {
            int k = row * w + col;
            if (k == local || p->mask[k])
                continue;
            int dx = col - x, dy = row - y;
            // Reservoir holes are defined relative to the original shell.
            if (p->liquid && !p->mask[w * p->height * (2 + p->baked) + k])
                continue;
            int sides = (col && p->mask[k - 1]) + (col + 1 < w && p->mask[k + 1]) +
                        (row && p->mask[k - w]) + (row + 1 < p->height && p->mask[k + w]);
            int cost = dx * dx + dy * dy - 3 * sides;
            if (sides && cost < score) {
                best = k;
                score = cost;
            }
        }
    }
    if (best < 0) {
        p->mask[local] = cell;
        return;
    }
    p->mask[best] = cell;
    pixel_ages(p)[best] = pixel_ages(p)[local];
    pixel_ages(p)[local] = 0;
    if (p->baked) {
        uint8_t *skin = p->mask + 2 * w * p->height;
        skin[best] = skin[local];
        skin[local] = 0;
    }
    if (p->painted) {
        p->mask[art_index(p, best)] = paint(p, local);
        p->mask[art_index(p, local)] = 0;
    }
    p->dirty = true;
}

static bool emit_hit(World *w, DamageEvent event, Piece *target, int local, uint8_t *blast) {
    if (event.kind != DAMAGE_MANUAL) {
        unsigned sources = target ? w->damage.props : w->damage.players;
        if (!(sources & (1u << event.kind)))
            return true;
        event.tick = w->tick;
        if (target && event.kind == DAMAGE_BLAST)
            event.amount = 4;
        else if (target && event.kind == DAMAGE_ARROW)
            event.amount = 2;
        else if (!target || event.kind != DAMAGE_IMPACT)
            event.amount = 1;
    }
    if (target) {
        event.slot = -1;
        event.instance = target->instance;
        event.piece = target->id;
        event.group = target->damage_group;
        if (event.kind == DAMAGE_IMPACT || event.kind == DAMAGE_BURN) {
            Origin at = pixel_cell(target, local);
            event.x = at.x;
            event.y = at.y;
        }
    }
    bool carve = false;
    if (!sim_damage(w, &event, &carve))
        return false;
    if (target && carve && !target->resistant && local >= 0 && target->mask[local] &&
        event.amount >= w->mat->props[target->material].hardness) {
        if (blast)
            blast[local] = 1;
        else if (cracks(w, target)) {
            if (!target->crack)
                target->crack = local + 1;
            target->dirty = true;
        } else if (w->mat->props[target->material].deform)
            dent(target, local);
        else
            carve_pixel(w, target, local);
    }
    return true;
}

static bool emit(World *w, DamageEvent event, Piece *target, int local) {
    return emit_hit(w, event, target, local, NULL);
}

static bool release_arrows(Rigid *r) {
    if (!r->release_arrows)
        return false;
    r->release_arrows = false;
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (p->anchor < 0) {
            p->anchor = 0;
            b2Body_SetType(p->body, b2_dynamicBody);
            b2Body_UpdateMassFromShapes(p->body);
        }
    }
    return true;
}

void rigid_convert(World *w, int x, int y, uint8_t product) {
    int code = w->rigid->map[y * ROOM_W + x] - 1;
    Piece *p = w->rigid->pieces[code / PIXELS];
    int local = code % PIXELS;
    if (p->mask[local] == product)
        return;
    if (!product) {
        carve_pixel(w, p, local);
        return;
    }
    if (material_flame(w->mat, product)) {
        p->mask[local] = product;
        pixel_ages(p)[local] = 0;
    } else {
        // Transfer ownership exactly once, including when a rotated pixel
        // covers two cells. The next mask repair handles any fracture.
        assert(sim_unit(w, x, y).material == AIR);
        clear_pixel(p, local);
        sim_write(w, x, y, product);
    }
    ++w->transfers.converted;
}

uint8_t rigid_temperature(const World *w, int x, int y) {
    return *pixel_age_at(w->rigid, y * ROOM_W + x);
}

bool rigid_heat(World *w, int x, int y, uint8_t amount) {
    uint8_t *age = pixel_age_at(w->rigid, y * ROOM_W + x);
    int heat = *age + amount;
    if (heat < MELT_HEAT) {
        *age = heat;
        return false;
    }
    uint8_t product = w->mat->cells[rigid_at(w, x, y)].melt;
    rigid_convert(w, x, y, product);
    if (heat > MELT_HEAT && w->mat->cells[product].conduct)
        sim_heat(w, x, y, heat - MELT_HEAT);
    return true;
}

void rigid_edit(World *w, int x, int y, Operation op) {
    Rigid *r = w->rigid;
    int code = r->map[y * ROOM_W + x] - 1;
    if (code < 0)
        return;
    Piece *p = r->pieces[code / PIXELS];
    int local = code % PIXELS;
    uint8_t c = p->mask[local];
    if (!c)
        return;
    const Material *a = &w->mat->cells[c];
    if (op == HEAT_TOOL && a->conduct)
        rigid_heat(w, x, y, 16);
    else if (op == HEAT_TOOL && a->melt)
        rigid_convert(w, x, y, a->melt);
    else if (op == IGNITE || op == HEAT_TOOL)
        ignite(w, p, local);
    else if (op == COOL_TOOL) {
        if (a->conduct)
            pixel_ages(p)[local] = 0;
        else if (material_flame(w->mat, c)) {
            pixel_ages(p)[local] = 0;
            p->mask[local] = p->material;
            ++w->transfers.converted;
        } else if (a->cool)
            rigid_convert(w, x, y, a->cool);
    } else if (op == CUT || op == ERASE)
        cut_pixel(w, p, local);
}

// Inclusive cell bounds. The two-cell raster margin also covers rounding
// the transform when testing unquantized forward-mapped centers for cuts.
typedef struct {
    int left, top, right, bottom;
} PixelBounds;

static PixelBounds pixel_bounds(const Piece *p, PixelTransform t) {
    // Rotate only the occupied rectangle. A chip can be far from its
    // original origin. Double the center and extents to keep half cells.
    int cx = p->left + p->right, cy = p->top + p->bottom;
    int width = p->right - p->left, height = p->bottom - p->top;
    int center_x = t.ox * (2 * ROT_Q / PIXEL_Q) + t.c * cx - t.s * cy;
    int center_y = t.oy * (2 * ROT_Q / PIXEL_Q) + t.s * cx + t.c * cy;
    int extent_x = abs(t.c) * width + abs(t.s) * height;
    int extent_y = abs(t.s) * width + abs(t.c) * height;
    int left = (center_x - extent_x) / (2 * ROT_Q) - 2;
    int top = (center_y - extent_y) / (2 * ROT_Q) - 2;
    int right = (center_x + extent_x) / (2 * ROT_Q) + 2;
    int bottom = (center_y + extent_y) / (2 * ROT_Q) + 2;
    return (PixelBounds){left, top, right, bottom};
}

// Inverse sampling can miss local pixels on a rotated mask. Also test
// forward-mapped centers for destructive brushes. Already cleared pixels
// cannot count twice and the old pose remains valid until fracture.
static bool cut_disk(World *w, int64_t x, int64_t y, int radius, const Piece *bomb) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (!bomb && p->resistant)
            continue;
        b2WorldTransform pose = b2Body_GetTransform(p->body);
        PixelBounds b = pixel_bounds(p, pixel_transform(pose));
        if (x + radius < b.left || x - radius > b.right || y + radius < b.top ||
            y - radius > b.bottom)
            continue;
        // Dispatch against the untouched shell. A blast starts one crack
        // at the nearest approved pixel, with row-major ties.
        uint8_t hit[PIXELS];
        bool deform = bomb && w->mat->props[p->material].deform && !p->resistant;
        bool crack = bomb && cracks(w, p) && !p->resistant && !p->crack;
        int64_t nearest = INT64_MAX;
        if (deform || crack)
            memset(hit, 0, p->width * p->height * sizeof *hit);
        for (int row = p->top; row < p->bottom; ++row)
            for (int col = p->left; col < p->right; ++col) {
                int j = row * p->width + col;
                if (!p->mask[j])
                    continue;
                b2Vec2 center = {(col + 0.5f) / SCALE, (row + 0.5f) / SCALE};
                b2Pos point = b2TransformWorldPoint(pose, center);
                int px = (int)floorf(point.x * SCALE), py = (int)floorf(point.y * SCALE);
                int64_t dx = px - x, dy = py - y;
                if (dx * dx > (int64_t)radius * radius - dy * dy)
                    continue;
                if (!bomb) {
                    carve_pixel(w, p, j);
                    continue;
                }
                DamageEvent event = {.kind = DAMAGE_BLAST,
                                     .source_slot = -1,
                                     .source_piece = bomb->id,
                                     .source_instance = bomb->instance,
                                     .x = px,
                                     .y = py};
                if (!emit_hit(w, event, p, j, deform || crack ? hit : NULL))
                    return false;
                if (crack && hit[j] && dx * dx + dy * dy < nearest) {
                    nearest = dx * dx + dy * dy;
                    p->crack = j + 1;
                    p->dirty = true;
                }
            }
        if (deform && !p->anchor && memchr(hit, 1, p->width * p->height)) {
            b2Pos center = {(x + 0.5f) / SCALE, (y + 0.5f) / SCALE};
            if (!bend_shell(w, &r->pieces[i], hit, center, radius))
                return false;
        }
    }
    return true;
}

void rigid_cut(World *w, int64_t x, int64_t y, int radius) {
    cut_disk(w, x, y, radius, NULL);
}

static void clear_map(Rigid *r) {
    for (int i = 0; i < r->used; ++i)
        r->map[r->touched[i]] = 0;
    r->used = 0;
}

// Sample the liquid before removing any of it. A gap left by the previous
// mask below a layer of water or oil is not a free surface.
static bool exposed(const World *w, int x, int y) {
    if (!y || sim_blocked(w, x, y - 1) || w->cells[sim_tile(x, y - 1)][sim_index(x, y - 1)] != AIR)
        return false;
    for (int j = y - 2; j >= 0 && !sim_blocked(w, x, j); --j) {
        uint8_t c = w->cells[sim_tile(x, j)][sim_index(x, j)];
        if (c != AIR)
            return !material_liquid(w->mat, c);
    }
    return true;
}

static bool terrain_at(const Rigid *r, int x, int y) {
    const Terrain *tile = &r->state.terrain[sim_tile(x, y)];
    return (tile->solid[y % TILE] >> (x % TILE)) & 1;
}

static bool sliding_at(const World *w, b2ShapeId shape, b2Pos point) {
    if (b2Shape_GetUserMaterial(shape) & SLIPPERY)
        return true;
    if (b2Shape_GetFilter(shape).categoryBits == CHARACTER) {
        b2BodyId body = b2Shape_GetBody(shape);
        for (int i = 0; i < PLAYERS; ++i)
            if (B2_ID_EQUALS(body, w->rigid->state.players[i]))
                return w->rigid->sliding[i];
    }
    return slippery_point(w, point, (b2Vec2){0, 1}, true);
}

// A sliding box can strike the side of the next tile. Rounded feet can
// also pick up a diagonal normal there. Discard the shared corner when
// both tiles form one flat floor, keeping vertical support and real steps.
static void floor_seam(b2ShapeId a, b2ShapeId b, b2Manifold *m, void *context) {
    if (fabsf(m->normal.x) < 0.0001f)
        return;
    bool first = b2Shape_GetUserMaterial(a) == TERRAIN;
    b2Vec2 inward = first ? b2Neg(m->normal) : m->normal;
    const World *w = context;
    const Rigid *r = w->rigid;
    // Pre-solve anchors are relative to the body origin in Box2D 3.2.
    b2Pos origin = b2Body_GetPosition(b2Shape_GetBody(first ? a : b));
    for (int i = 0; i < m->pointCount; ++i) {
        const b2ManifoldPoint *pt = m->points + i;
        b2Pos point = b2OffsetPos(origin, first ? pt->anchorA : pt->anchorB);
        // Shift the midpoint to the terrain side of a speculative contact.
        point = b2OffsetPos(point, b2MulSV(0.5f * pt->separation, inward));
        int x = (int)roundf(point.x * SCALE), y = (int)roundf(point.y * SCALE);
        if (x <= 0 || x >= ROOM_W || x % TILE || y <= 0 || y >= ROOM_H ||
            fabsf(point.x * SCALE - x) > 0.01f || fabsf(point.y * SCALE - y) > 0.125f ||
            !terrain_at(r, x - 1, y) || !terrain_at(r, x, y) || terrain_at(r, x - 1, y - 1) ||
            terrain_at(r, x, y - 1) || !sliding_at(w, first ? b : a, point))
            return;
    }
    m->pointCount = 0;
}

// The swept pose can be far from the final mask. Use the same local pixel
// as the solver and keep the stamp on this piece, even across a cut.
static void stain_piece(World *w, int code, uint8_t material) {
    const Material *a = &w->mat->cells[material];
    if (!a->stain || (a->stain_odds > 1 && seed_word(w->seeds.splatter, code) % a->stain_odds))
        return;
    Rigid *r = w->rigid;
    Piece **slot = &r->pieces[code / PIXELS];
    Piece *p = *slot;
    int local = code % PIXELS;
    if (!material_solid(w->mat, p->mask[local]) || paint(p, local) == a->stain)
        return;
    ++w->stains;
    if (!p->painted && !allocate_paint(slot))
        return;
    p = *slot;
    p->mask[art_index(p, local)] = a->stain;
    StainPixel pixels[STAIN_PIXELS];
    int count = texture_splatter(w->seeds.splatter, (Origin){0}, local % p->width, local / p->width,
                                 p->width, p->height, pixels);
    for (int i = 0; i < count; ++i) {
        int q = pixels[i].y * p->width + pixels[i].x;
        if (material_solid(w->mat, p->mask[q]) && paint(p, q) != a->stain)
            p->mask[art_index(p, q)] = a->edge;
    }
}

void rigid_stain(World *w, int x, int y, uint8_t material) {
    int code = foreground_code(w->rigid, y * ROOM_W + x);
    if (code)
        stain_piece(w, code - 1, material);
}

static b2Vec2 local_center(const Piece *p, int local) {
    return (b2Vec2){(local % p->width + 0.5f) / SCALE, (local / p->width + 0.5f) / SCALE};
}

// Include partially covered cells at either edge.
static PropRect player_bounds(const Player *p) {
    return (PropRect){p->x / SUBCELL, p->y / SUBCELL, PLAYER_W + (p->x % SUBCELL != 0),
                      PLAYER_H + (p->y % SUBCELL != 0)};
}

enum RasterPass { BEFORE_STEP, FINAL_POSE, RESTORE };

static bool label_cavities(const uint8_t *mask, int width, int height, int *label);

static bool may_have_pockets(const Piece *p) {
    return !p->background && (!p->open_mask || p->dirty) &&
           p->pixels < (unsigned)(p->width * p->height);
}

// A rotation can map two grid neighbors to diagonally touching air
// pixels on opposite sides of a thin wall. Stamp the intervening wall
// on the exterior side, leaving the pocket's capacity intact.
static int seal_corner(const Piece *p, PixelTransform t, const int *label, int x, int y,
                       int local) {
    const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
    for (int i = 0; i < 4; ++i) {
        int near = local_pixel(t, p->width, p->height, x + dx[i], y + dy[i]);
        if (near >= 0 && label[near] > 0) {
            // Both shared neighbors must be wall pixels. Pick the one
            // on the exterior sample's row for a stable damage target.
            return local / p->width * p->width + near % p->width;
        }
    }
    return local;
}

static void sweep_contact(World *w, Piece *p, int code, int local, uint8_t cell, int x, int y) {
    Rigid *r = w->rigid;
    int pos = y * ROOM_W + x;
    if (material_liquid(w->mat, cell)) {
        // Capture the striking pixel before displacement moves
        // the entire connected patch, including submerged hits.
        if (w->mat->cells[cell].stain)
            stain_piece(w, code - 1, cell);
        if (!((r->impact[pos / 64] >> (pos % 64)) & 1) && exposed(w, x, y)) {
            // Each hit requires air directly above it. No liquid moves
            // during rasterization, so at most half the cells can hit.
            assert(r->hits <= CELLS - 2);
            work_add(&r->impact[pos / 64], pos % 64);
            w->component[r->hits++] = pos;
            w->component[r->hits++] = code;
        }
    } else {
        if (w->mat->cells[cell].hot)
            ignite(w, p, local);
        sim_write(w, x, y, AIR);
        ++w->transfers.removed;
    }
}

// Intermediate poses only touch liquids, gases and sources (always reactive).
// Skip empty stretches of the swept rectangle before inverse mapping any pixels.
static void sweep_mask(World *w, int index, PixelTransform t, PixelBounds bounds) {
    Rigid *r = w->rigid;
    Piece *p = r->pieces[index];
    int left = b2MaxInt(bounds.left, 0), right = b2MinInt(bounds.right, ROOM_W - 1);
    for (int y = b2MaxInt(bounds.top, 0); y <= bounds.bottom && y < ROOM_H; ++y) {
        int row = y % TILE;
        for (int start = left; start <= right; start += TILE - start % TILE) {
            int tile = sim_tile(start, y);
            WorkSet jobs = w->rows.liquid[tile][row] | w->rows.gas[tile][row] |
                           (w->rows.reactive[tile][row] & ~w->rows.solid[tile][row]);
            jobs &= UINT64_MAX << (start % TILE);
            int base = start - start % TILE;
            while (jobs) {
                int x = base + work_pop(&jobs);
                if (x > right)
                    break;
                int local = local_pixel(t, p->width, p->height, x, y);
                if (local < 0 || !p->mask[local] || r->map[y * ROOM_W + x])
                    continue;
                uint8_t cell = w->cells[tile][sim_index(x, y)];
                MaterialKind kind = w->mat->cells[cell].kind;
                if (kind == LIQUID || kind == GAS || kind == SOURCE) {
                    sweep_contact(w, p, 1 + index * PIXELS + local, local, cell, x, y);
                    p = r->pieces[index];
                }
            }
        }
    }
}

// Quantize once, then inverse-map world cell centers to half-open local
// pixels. Never rotate a raster from the preceding tick.
static void raster(World *w, int index, b2WorldTransform pose, enum RasterPass pass) {
    Rigid *r = w->rigid;
    Piece *p = r->pieces[index];
    bool sweep = !p->background && pass == FINAL_POSE;
    bool blocking = !collisionless(p);
    PixelTransform t = pixel_transform(pose);
    PixelBounds bounds = pixel_bounds(p, t);
    int label[PIXELS];
    bool seal =
        t.c && t.s && may_have_pockets(p) && label_cavities(p->mask, p->width, p->height, label);
    int left = bounds.left, top = bounds.top, right = bounds.right, bottom = bounds.bottom;
    for (int y = top < 0 ? 0 : top; y <= bottom && y < ROOM_H; ++y)
        for (int x = left < 0 ? 0 : left; x <= right && x < ROOM_W; ++x) {
            int local = local_pixel(t, p->width, p->height, x, y);
            if (local < 0)
                continue;
            if (!p->mask[local]) {
                if (!seal || label[local] >= 0)
                    continue;
                local = seal_corner(p, t, label, x, y, local);
                if (!p->mask[local])
                    continue;
            }
            int pos = y * ROOM_W + x;
            uint8_t cell = w->cells[sim_tile(x, y)][sim_index(x, y)];
            // After the solve, heat_grid can turn overlapping wood into fire.
            // Restore its original priority until the next terrain refit.
            if (material_solid(w->mat, cell) ||
                (w->mat->cells[cell].kind == EXPLOSIVE && !p->background) || r->map[pos] ||
                (blocking && (material_powder(w->mat, cell) || pass == RESTORE) &&
                 terrain_at(r, x, y))) {
                // Overlap between layers or two background props is intentional.
                r->stats.overlaps += !(p->background && r->map[pos]);
                continue;
            }
            int code = 1 + index * PIXELS + local;
            if (sweep && cell && !material_powder(w->mat, cell)) {
                sweep_contact(w, p, code, local, cell, x, y);
                p = r->pieces[index]; // First paint can relocate the piece.
            }
            r->map[pos] = code;
            sim_mark(&w->prop_tiles, sim_tile(x, y));
            r->touched[r->used++] = pos;
        }
}

static void sweep_piece(World *w, int i, b2WorldTransform b) {
    const Piece *p = w->rigid->pieces[i];
    b2WorldTransform a = p->previous;
    // In addition to solver CCD against solid fixtures, sample the
    // moving mask along its translation and rotation for loose matter.
    float travel = b2Distance(a.p, b.p) * SCALE;
    float turn = fabsf(a.q.c - b.q.c) + fabsf(a.q.s - b.q.s);
    int steps = 1 + (int)(2 * travel + 4 * turn * (p->width + p->height));
    for (int k = 1; k < steps; ++k) {
        float t = (float)k / steps;
        b2WorldTransform pose = {b2LerpPos(a.p, b.p, t), b2NLerp(a.q, b.q, t)};
        PixelTransform transform = pixel_transform(pose);
        sweep_mask(w, i, transform, pixel_bounds(p, transform));
        p = w->rigid->pieces[i];
    }
}

static void stamp(World *w, enum RasterPass pass) {
    Rigid *r = w->rigid;
    clear_map(r);
    w->prop_tiles = (TileSet){0};
    r->anchor_tiles = (TileSet){0};
    // One map serves both layers. Colliding masks take priority over pass-through art.
    enum { FRONT, BACK, PASS_THROUGH };
    for (int layer = FRONT; layer <= PASS_THROUGH; ++layer) {
        for (int i = 0; i < r->state.count; ++i) {
            Piece *p = r->pieces[i];
            int order = !p->background ? FRONT : collisionless(p) ? PASS_THROUGH : BACK;
            if (order != layer)
                continue;
            if (p->anchor) {
                int pos = abs(p->anchor) - 1;
                sim_mark(&r->anchor_tiles, sim_tile(pos % ROOM_W, pos / ROOM_W));
            }
            b2WorldTransform pose = b2Body_GetTransform(p->body);
            enum RasterPass mode = b2Body_IsEnabled(p->body) ? pass : RESTORE;
            if (mode == FINAL_POSE && !p->background)
                sweep_piece(w, i, pose);
            if (pass == BEFORE_STEP)
                p->first = r->used;
            raster(w, i, pose, mode);
            if (pass == BEFORE_STEP)
                p->end = r->used;
        }
        if (layer == FRONT)
            r->foreground = r->used;
        if (layer == BACK)
            r->blocking = r->used;
    }
}

// Wide beams and tall silhouettes share one bounded mask and flood queue.
static bool valid_dimensions(int width, int height) {
    return width > 0 && width <= PROP_MAX_WIDTH && height > 0 && height <= PROP_MAX_HEIGHT &&
           width * height <= PIXELS;
}

PropShape rigid_prop_shape(Input input, const PropDef *def) {
    if (!def || !valid_dimensions(def->width, def->height))
        return (PropShape){0};
    int dx = def->width / 2, dy = def->bottom ? def->height - 1 : def->height / 2;
    if (input.x < INT_MIN + dx || input.y < INT_MIN + dy)
        return (PropShape){0};
    return (PropShape){
        .bounds = {input.x - dx, input.y - dy, def->width, def->height},
        .background =
            def->background || (def->allow_background && (input.controls & BACKGROUND_PROP)),
        .masked = def->mask != NULL,
    };
}

static bool valid_blast(const Materials *m, bool armed, int radius, int reach, BlastCut cut) {
    if (!armed)
        return !radius && !reach && !cut.radius && !cut.shards && !cut.fallback;
    if (radius <= 0 || radius > MAX_BLAST_RADIUS || reach < radius + BLAST_RIM ||
        reach > MAX_BLAST_REACH)
        return false;
    if (!cut.radius)
        return !cut.shards && !cut.fallback;
    return cut.radius > radius && cut.radius <= reach && cut.shards != 1 &&
           cut.shards <= CRACK_LIMIT &&
           (!cut.fallback || (m && material_cut_shell(m, cut.fallback)));
}

// Out-of-range indices mark missing neighbors.
static void neighbors(int k, int width, int near[4]) {
    near[0] = k - width;
    near[1] = k % width ? k - 1 : -1;
    near[2] = (k + 1) % width ? k + 1 : -1;
    near[3] = k + width;
}

// Label four-connected air pockets by their first local pixel + 1. Air
// reaching the perimeter is exterior, even after a one-pixel cut.
static bool label_cavities(const uint8_t *mask, int width, int height, int *label) {
    int queue[PIXELS], area = width * height;
    memset(label, 0, area * sizeof *label);
    bool enclosed = false;
    for (int start = 0; start < area; ++start) {
        if (mask[start] || label[start])
            continue;
        int tail = 1;
        queue[0] = start;
        label[start] = start + 1;
        bool outside = false;
        for (int head = 0; head < tail; ++head) {
            int near[4];
            neighbors(queue[head], width, near);
            for (int i = 0; i < 4; ++i) {
                int k = near[i];
                if ((unsigned)k >= (unsigned)area) {
                    outside = true;
                } else if (!mask[k] && !label[k]) {
                    label[k] = start + 1;
                    queue[tail++] = k;
                }
            }
        }
        if (outside) {
            for (int i = 0; i < tail; ++i)
                label[queue[i]] = -1;
        } else {
            enclosed = true;
        }
    }
    return enclosed;
}

// Select enclosed cells bottom-up, with left-to-right order within each row.
static bool cavity_cells(const uint8_t *mask, int width, int height, int volume, int *cells) {
    int label[PIXELS];
    if (!label_cavities(mask, width, height, label))
        return false;
    int count = 0;
    for (int y = height - 1; y >= 0; --y)
        for (int x = 0; x < width; ++x) {
            int k = y * width + x;
            if (label[k] <= 0)
                continue;
            if (cells)
                cells[count] = k;
            if (++count == volume)
                return true;
        }
    return false;
}

static bool valid_rollers(int diameter, int width, int height, bool circle) {
    return !diameter || (!circle && diameter >= 3 && diameter <= PROP_MAX_ROLLER_DIAMETER &&
                         diameter <= width && diameter <= height && width <= TILE);
}

static bool prop_parameters(const PropDef *def) {
    if (!def || !valid_dimensions(def->width, def->height) ||
        (def->materials && def->material && !material_solid(def->materials, def->material)) ||
        (def->circle && def->width != def->height) || (def->rooted && (def->spin || def->fuse)) ||
        (def->pass_through && (!def->rooted || !def->background)) ||
        (def->roller_diameter && !def->mask) ||
        !valid_rollers(def->roller_diameter, def->width, def->height, def->circle) ||
        (def->volume && def->fill) ||
        (def->cavity &&
         (!def->mask || !def->volume || def->background || def->allow_background || def->spin)))
        return false;
    int radius = def->fuse && !def->radius ? DEFAULT_BLAST_RADIUS : def->radius;
    int reach = def->fuse && !def->reach ? DEFAULT_BLAST_REACH : def->reach;
    if (!valid_blast(def->materials, def->fuse, radius, reach, def->cut))
        return false;
    if (def->speed) {
        if (def->speed > MAX_SPEED * SCALE / HZ || def->width != ARROW_W ||
            def->height != ARROW_H || !def->image || def->rooted || def->spin || def->volume ||
            def->fill ||
            (def->mask && !texture_sample(def->mask, ARROW_W - 1, ARROW_H / 2, ARROW_W, ARROW_H)))
            return false;
    } else if (def->attach || def->burning) {
        return false;
    }
    if (!def->volume && !def->fill)
        return !def->random_liquid && !def->liquid;
    return !def->fuse &&
           (def->random_liquid
                ? !def->liquid && (!def->materials || def->materials->liquid_count)
                : def->liquid && (!def->materials || material_liquid(def->materials, def->liquid)));
}

bool rigid_valid_prop(const PropDef *def) {
    if (!prop_parameters(def))
        return false;
    bool count_fill = def->fill * def->width * def->height > UINT16_MAX;
    if (!def->mask)
        return !count_fill;
    if (def->cavity) {
        uint8_t mask[PIXELS] = {0};
        for (int y = 0; y < def->height; ++y)
            for (int x = 0; x < def->width; ++x)
                mask[y * def->width + x] = texture_sample(def->mask, x, y, def->width, def->height);
        if (!cavity_cells(mask, def->width, def->height, def->volume, NULL))
            return false;
    }
    // Only count the entire scaled mask if a full rectangle would overflow.
    // Otherwise one occupied pixel (on the bottom row for roots) suffices.
    unsigned occupied = 0;
    for (int y = def->height - 1; y >= 0; --y) {
        for (int x = 0; x < def->width; ++x) {
            if (!texture_sample(def->mask, x, y, def->width, def->height))
                continue;
            if (!count_fill)
                return true;
            ++occupied;
        }
        if (def->rooted && !occupied)
            return false;
    }
    return occupied && def->fill * occupied <= UINT16_MAX;
}

static bool fits(const World *w, PropShape shape, const Texture *mask) {
    PropRect b = shape.bounds;
    if (!valid_dimensions(b.width, b.height) || b.x < 0 || b.x > ROOM_W - b.width || b.y < 0 ||
        b.y > ROOM_H - b.height)
        return false;
    bool filled = false;
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            if (!rigid_footprint(shape, mask, x, y))
                continue;
            filled = true;
            int col = b.x + x, row = b.y + y;
            if (w->activity.wait[sim_tile(col, row)])
                return false;
            uint8_t cell = shape.background ? w->cells[sim_tile(col, row)][sim_index(col, row)]
                                            : sim_at(w, col, row);
            if (!rigid_can_place(w->mat, shape, cell) ||
                (!shape.background && player_occupies(w->players, col, row)))
                return false;
        }
    return filled;
}

// Reserve the whole batch before assigning IDs or mutating the solver.
// The coverage map stores 1 + index * PIXELS + local in a signed int.
static bool reserve_pieces(Rigid *r, int extra) {
    if (extra > INT_MAX / PIXELS - r->state.count || (unsigned)extra > UINT_MAX - r->state.next) {
        log_write(LOG_ERROR, "Rigid piece index or ID range exhausted");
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
    if ((size_t)capacity > SIZE_MAX / sizeof *r->pieces) {
        log_write(LOG_ERROR, "Rigid piece allocation exceeds address space");
        return false;
    }
    Piece **pieces = realloc(r->pieces, (size_t)capacity * sizeof *pieces);
    if (!pieces) {
        log_write(LOG_ERROR, "Cannot allocate storage for %d rigid pieces", capacity);
        return false;
    }
    r->pieces = pieces;
    r->capacity = capacity;
    return true;
}

// Sample each axis once. Temporary images and masks use the same
// cell-center coordinates as shared art and placement previews.
static void sample_image(uint8_t *dst, const Texture *image, int width, int height, bool tile) {
    if (width == image->width && height == image->height) {
        memcpy(dst, image->pixels, width * height);
        return;
    }
    uint16_t column[PROP_MAX_WIDTH];
    for (int x = 0; x < width; ++x)
        column[x] = tile ? x % image->width : texture_coordinate(image->width, x, width);
    for (int y = 0; y < height; ++y) {
        int row = tile ? y % image->height : texture_coordinate(image->height, y, height);
        const uint8_t *src = image->pixels + (size_t)row * image->width;
        for (int x = 0; x < width; ++x)
            *dst++ = src[column[x]];
    }
}

static void fill_mask(Piece *p, const Texture *mask) {
    if (!mask) {
        p->pixels = p->width * p->height;
        p->right = p->width;
        p->bottom = p->height;
        memset(p->mask, p->material, p->pixels);
        return;
    }
    sample_image(p->mask, mask, p->width, p->height, false);
    for (int y = 0; y < p->height; ++y) {
        uint8_t *row = p->mask + y * p->width;
        int first = p->width, last = 0;
        for (int x = 0; x < p->width; ++x) {
            if (!row[x])
                continue;
            row[x] = p->material;
            if (x < first)
                first = x;
            last = x + 1;
            ++p->pixels;
        }
        if (!last)
            continue;
        if (!p->bottom) {
            p->left = first;
            p->top = y;
        }
        if (first < p->left)
            p->left = first;
        if (last > p->right)
            p->right = last;
        p->bottom = y + 1;
    }
}

Piece *rigid_make_prop(const PropDef *def, int x, int y, uint64_t sample, PropRect *bounds) {
    if (!bounds || !prop_parameters(def) ||
        (!def->materials && (!def->material || def->random_liquid)) ||
        (!def->material && !def->materials->prop))
        return NULL;
    PropShape shape = rigid_prop_shape((Input){.x = x, .y = y}, def);
    if (!shape.bounds.width)
        return NULL;
    const Texture *image = def->image;
    Piece header = {.width = def->width,
                    .height = def->height,
                    .material = def->material ? def->material : def->materials->prop,
                    .tags = def->tags,
                    .circle = def->circle,
                    .roller_diameter = def->roller_diameter,
                    .spin = def->spin,
                    .resistant = def->resistant,
                    .damage_group = def->damage_group,
                    .texture = image ? image->id : 0,
                    .baked = image && !image->id,
                    .tile = def->tile,
                    .rooted = def->rooted,
                    .pass_through = def->pass_through,
                    .background = def->background,
                    .liquid = def->random_liquid
                                  ? def->materials->liquids[sample % def->materials->liquid_count]
                                  : def->liquid,
                    .volume = def->volume,
                    .cavity = def->cavity,
                    .fuse = def->fuse};
    Piece *piece = calloc(1, piece_bytes(&header));
    if (!piece)
        return NULL;
    *piece = header;
    if (def->fuse) {
        piece->radius = def->radius ? def->radius : DEFAULT_BLAST_RADIUS;
        piece->blast_reach = def->reach ? def->reach : DEFAULT_BLAST_REACH;
        piece->cut = def->cut;
    }
    fill_mask(piece, def->mask);
    if (!piece->pixels || (piece->rooted && !anchored(piece)) ||
        def->fill * piece->pixels > UINT16_MAX ||
        (piece->cavity &&
         !cavity_cells(piece->mask, piece->width, piece->height, piece->volume, NULL))) {
        free(piece);
        return NULL;
    }

    // Temporary map images can expire immediately, even if this
    // placement waits for a neighbor tile or gets sent to sleeping storage.
    int area = piece->width * piece->height;
    if (piece->baked)
        sample_image(piece->mask + 2 * area, image, piece->width, piece->height, def->tile);
    if (piece->liquid && !piece->cavity) {
        if (def->fill)
            piece->volume = def->fill * piece->pixels;
        memcpy(piece->mask + area * (2 + piece->baked), piece->mask, area);
        frame_put(piece->mask + base_size(piece) - 2, piece->volume, 2);
    }
    *bounds = shape.bounds;
    return piece;
}

static void register_piece(Rigid *r, Piece *p) {
    p->id = ++r->state.next;
    r->pieces[r->state.count++] = p;
}

// Map objects must clear both layers, including any edits made during loading.
static bool available(const World *w, const Piece *piece, PropRect b) {
    for (int i = 0; i < PLAYERS; ++i) {
        const Player *p = &w->players[i];
        if (p->spawned && p->x < (b.x + b.width) * SUBCELL && p->y < (b.y + b.height) * SUBCELL &&
            p->x + PLAYER_W * SUBCELL > b.x * SUBCELL && p->y + PLAYER_H * SUBCELL > b.y * SUBCELL)
            return false;
    }
    PropShape shape = {.background = piece->background};
    for (int y = 0; y < b.height; ++y)
        for (int x = 0; x < b.width; ++x) {
            if (!piece->mask[y * b.width + x])
                continue;
            int col = b.x + x, row = b.y + y;
            uint8_t cell = w->cells[sim_tile(col, row)][sim_index(col, row)];
            if (!rigid_can_place(w->mat, shape, cell) || (w->rigid && rigid_at(w, col, row)))
                return false;
        }
    return true;
}

static bool install_piece(World *w, Piece *p, PropRect b, bool batch) {
    int contents[PIXELS];
    if (p->cavity) {
        if (!cavity_cells(p->mask, p->width, p->height, p->volume, contents)) {
            free(p);
            return false;
        }
        for (int i = 0; i < p->volume; ++i) {
            int x = b.x + contents[i] % p->width, y = b.y + contents[i] / p->width;
            if (sim_at(w, x, y) != AIR || (w->rigid && rigid_blocking_at(w, x, y)) ||
                player_occupies(w->players, x, y)) {
                free(p);
                return true;
            }
        }
    }
    if ((!w->rigid && !rigid_open(w)) || !reserve_pieces(w->rigid, 1)) {
        free(p);
        return false;
    }
    w->transfers.added += p->pixels + p->volume;
    if (p->cavity) {
        for (int i = 0; i < p->volume; ++i)
            sim_write(w, b.x + contents[i] % p->width, b.y + contents[i] / p->width, p->liquid);
        p->liquid = AIR;
        p->volume = 0;
        p->cavity = false;
    }
    uint64_t start = b2GetTicks();
    Rigid *r = w->rigid;
    register_piece(r, p);
    b2WorldTransform pose = {{(float)b.x / SCALE, (float)b.y / SCALE}, b2Rot_identity};
    float omega = 0;
    if (p->spin) {
        uint64_t sample = seed_event(w->seeds.spin, w->tick, p->id);
        omega = (1.f + (sample % 16) / 10.f) * (sample >> 63 ? 1 : -1);
        // Rotate about the center. Limit the initial tilt on large masks.
        int extent = p->width > p->height ? p->width : p->height;
        pose.q = b2MakeRot(omega / fmaxf(32.f, extent * 2.f));
        b2Vec2 center = {p->width / (2.f * SCALE), p->height / (2.f * SCALE)};
        pose.p = b2OffsetPos(pose.p, b2Sub(center, b2RotateVector(pose.q, center)));
    }
    create(w, p, pose, b2Vec2_zero, omega);
    if (batch) {
        // Expose this mask to the next conflict check without restamping every body.
        raster(w, r->state.count - 1, pose, BEFORE_STEP);
    } else {
        stamp(w, BEFORE_STEP);
    }
    r->stats.build_ms += b2GetMilliseconds(start);
    return true;
}

bool rigid_install(World *w, Piece *p, PropRect b) {
    assert(b.width == p->width && b.height == p->height);
    assert(b.x >= 0 && b.y >= 0 && b.x <= ROOM_W - b.width && b.y <= ROOM_H - b.height);
    if (!available(w, p, b)) {
        free(p);
        return true;
    }
    return install_piece(w, p, b, true);
}

void rigid_finish_install(World *w) {
    if (w->rigid)
        stamp(w, BEFORE_STEP);
}

static bool spawn_prop(World *w, const PropDef *def, Input input, uint64_t instance) {
    if (!def)
        return false;
    PropDef bound = *def;
    bound.materials = w->mat;
    def = &bound;
    if (!prop_parameters(def))
        return false;
    PropShape shape = rigid_prop_shape(input, def);
    if (!fits(w, shape, def->mask))
        return true;
    uint64_t sample = def->random_liquid ? seed_event(w->seeds.barrel, w->tick,
                                                      w->rigid ? w->rigid->state.next + 1 : 1)
                                         : 0;
    PropRect b;
    Piece *piece = rigid_make_prop(def, input.x, input.y, sample, &b);
    if (!piece)
        return false;
    piece->background = shape.background;
    piece->instance = instance;
    return install_piece(w, piece, b, false);
}

bool rigid_spawn_prop(World *w, const PropDef *def, int x, int y, uint64_t instance) {
    return spawn_prop(w, def, (Input){.x = x, .y = y}, instance);
}

bool rigid_spawn(World *w, Input input) {
    const PropDef *def = prop_placement(w->textures, input.op);
    return !def || spawn_prop(w, def, input, 0);
}

bool rigid_add(World *w, int x, int y, int width, int height, float vy, float omega) {
    PropShape shape = {.bounds = {x, y, width, height}};
    if (!w->rigid || w->tick || !fits(w, shape, NULL) ||
        !(fabsf(vy) <= MAX_SPEED && fabsf(omega) <= 20) || !reserve_pieces(w->rigid, 1))
        return false;
    PropDef def = {.width = width, .height = height, .materials = w->mat};
    PropRect b;
    Piece *p = rigid_make_prop(&def, x + width / 2, y + height / 2, 0, &b);
    if (!p)
        return false;
    register_piece(w->rigid, p);
    b2WorldTransform pose = {{(float)b.x / SCALE, (float)b.y / SCALE}, b2Rot_identity};
    create(w, p, pose, (b2Vec2){0, vy}, omega);
    stamp(w, BEFORE_STEP);
    sim_commit(w, false);
    return true;
}

// The flood queue contains exactly the surviving local pixels. Find their
// crop before allocating so even a painted child needs only one allocation.
static Piece *fragment(const Piece *parent, const int *locals, int count) {
    Piece header = {.width = parent->width,
                    .height = parent->height,
                    .background = parent->background,
                    .material = parent->material,
                    .terrain = parent->terrain,
                    .resistant = parent->resistant,
                    .roller_diameter = parent->roller_diameter,
                    .damage_group = parent->damage_group,
                    .tags = parent->tags,
                    .texture = parent->texture,
                    .rooted = parent->rooted,
                    .pass_through = parent->pass_through,
                    .baked = parent->baked,
                    .tile = parent->tile,
                    .liquid = parent->liquid};
    for (int i = 0; i < count; ++i) {
        int local = locals[i];
        if (parent->anchor && local == ARROW_TIP)
            header.anchor = parent->anchor;
        include_pixel(&header, local);
        if (paint(parent, local))
            header.painted = true;
    }
    Piece *child = calloc(1, piece_bytes(&header));
    if (!child)
        return NULL;
    *child = header;
    int area = child->width * child->height;
    memcpy(child->mask + 2 * area, parent->mask + 2 * area, base_size(child) - 2 * area);
    for (int i = 0; i < count; ++i) {
        int local = locals[i];
        child->mask[local] = parent->mask[local];
        child->mask[area + local] = parent->mask[area + local];
        if (child->painted)
            child->mask[art_index(child, local)] = paint(parent, local);
    }
    return child;
}

// Prefer a rooted stump to a larger falling crown. Within either group,
// the largest component wins, with the first pixel breaking ties.
static bool inherits_id(const Piece *candidate, const Piece *current) {
    if (anchored(candidate) != anchored(current))
        return anchored(candidate);
    return candidate->pixels > current->pixels;
}

void rigid_bind_events(World *w, RigidEvents *events) {
    w->events = events;
}

typedef struct {
    RigidEvents *events;
    RigidEvent event;
} PendingEvent;

static bool append_event(void *context) {
    PendingEvent *pending = context;
    RigidEvents *events = pending->events;
    if (events->count >= RIGID_EVENTS) {
        log_write(LOG_ERROR, "Prop event queue full");
        return false;
    }
    events->items[events->count++] = pending->event;
    return true;
}

static bool queue_event(World *w, uint64_t instance, bool exploded, unsigned fragments) {
    if (!instance || !w->events)
        return true;
    PendingEvent pending = {.events = w->events, .event = {instance, exploded, fragments}};
    return workers_call(w->job, append_event, &pending);
}

// Flood only across intact bonds. Before repair, zero means untouched and
// negative labels distinguish the two sides of each procedural crack.
static int flood(const Piece *p, int start, int *label, int mark, int *queue) {
    int match = label[start], area = p->width * p->height;
    label[start] = mark;
    queue[0] = start;
    int tail = 1;
    for (int head = 0; head < tail; ++head) {
        int near[4];
        neighbors(queue[head], p->width, near);
        for (int j = 0; j < 4; ++j) {
            int q = near[j];
            if (q >= 0 && q < area && p->mask[q] && label[q] == match) {
                label[q] = mark;
                queue[tail++] = q;
            }
        }
    }
    return tail;
}

// The first crack runs through the hit toward the center. Branches cross
// the largest remaining shard near its center and end at the earlier seams.
static int branch(const Piece *p, int *label, int *queue, int part, int next, int count,
                  uint64_t seed) {
    int width = p->width, area = width * p->height;
    int sum_x = 0, sum_y = 0;
    for (int k = 0; k < area; ++k) {
        if (label[k] == -part) {
            sum_x += k % width;
            sum_y += k / width;
        }
    }
    int start = p->crack - 1;
    if (next > 2) {
        int nearest = INT_MAX;
        for (int k = 0; k < area; ++k) {
            if (label[k] != -part)
                continue;
            int u = k % width - sum_x / count, v = k / width - sum_y / count;
            if (u * u + v * v < nearest) {
                nearest = u * u + v * v;
                start = k;
            }
        }
    }
    int x = start % width, y = start / width;
    int dx = sum_x - count * x, dy = sum_y - count * y;
    // Use a random direction for central hits. Otherwise tilt the line
    // slightly so even repeated edge hits have different slopes.
    if (next > 2 || b2MaxInt(abs(dx), abs(dy)) < count) {
        dx = 2 * (int)(seed & 255) - 255;
        dy = 2 * (int)((seed >> 8) & 255) - 255;
    }
    int scale = b2MaxInt(abs(dx), abs(dy));
    int tilt = (int)(seed % 33) - 16;
    int ax = 64 * dx / scale, ay = 64 * dy / scale;
    dx = ax - tilt * ay / 64;
    dy = ay + tilt * ax / 64;
    // Keep the line heading inward at a corner of a stepped silhouette.
    if (dx * ax < 0 || dy * ay < 0) {
        dx = ax;
        dy = ay;
    }

    // Break a bond right at the origin, choosing the neighbor farthest
    // across the line. Even a one-cell-wide strip gets two distinct seeds.
    int near[4], other = -1, cross = 0;
    neighbors(start, width, near);
    for (int j = 0; j < 4; ++j) {
        int q = near[j];
        if (q < 0 || q >= area || label[q] != -part)
            continue;
        int offset = dx * (q / width - y) - dy * (q % width - x);
        if (other < 0 || abs(offset) > abs(cross)) {
            other = q;
            cross = offset;
        }
    }
    // Positive labels are preferences. Grow connected sides from both
    // seeds, then absorb unreachable pockets without creating loose specks.
    for (int k = 0; k < area; ++k) {
        if (label[k] != -part)
            continue;
        int u = k % width - x, v = k / width - y;
        int along = abs(dx) > abs(dy) ? u : v;
        int jitter = abs(along) < 2 ? 0 : (int)(seed_word(seed, along) % 129) - 64;
        label[k] = (dx * v - dy * u + jitter) * cross > 0 ? next : part;
    }
    queue[0] = start;
    queue[1] = other;
    label[start] = -part;
    label[other] = -next;
    int tail = 2, added = 1;
    for (int pass = 0; pass < 2 && tail < count; ++pass) {
        for (int head = 0; head < tail; ++head) {
            int side = label[queue[head]];
            neighbors(queue[head], width, near);
            for (int j = 0; j < 4; ++j) {
                int q = near[j];
                if (q < 0 || q >= area || label[q] <= 0 || (!pass && label[q] != -side))
                    continue;
                label[q] = side;
                added += side == -next;
                queue[tail++] = q;
            }
        }
    }
    return added;
}

static int split_cracks(const Piece *p, int *label, int *queue, int *sizes, int target,
                        uint64_t seed) {
    int parts = b2MinInt(sizes[1], target);
    for (int next = 2; next <= parts; ++next) {
        int largest = 1;
        for (int i = 2; i < next; ++i)
            if (sizes[i] > sizes[largest])
                largest = i;
        sizes[next] = branch(p, label, queue, largest, next, sizes[largest], seed_word(seed, next));
        sizes[largest] -= sizes[next];
    }
    return parts;
}

static int crack(const World *w, const Piece *p, int *label, int *queue, int *sizes) {
    int local = p->crack - 1;
    if (!p->mask[local])
        return 0;
    uint64_t seed = seed_event(w->seeds.crack, w->tick, (uint64_t)p->id << 32 | (unsigned)local);
    sizes[1] = flood(p, local, label, -1, queue);
    return split_cracks(p, label, queue, sizes, w->mat->props[p->material].crack, seed);
}

enum { CRACK_DEBRIS = INT_MAX };

static int debris_site(const World *w, const Piece *p, int local) {
    Origin at = pixel_cell(p, local);
    if ((unsigned)at.x >= ROOM_W || (unsigned)at.y >= ROOM_H || sim_blocked(w, at.x, at.y) ||
        w->activity.wait[sim_tile(at.x, at.y)])
        return -1;
    return at.y * ROOM_W + at.x;
}

// After removing the center, all its same-piece cardinal neighbors must
// still reach each other around the eight-pixel ring.
static bool seam_connected(const Piece *p, const int *label, int local) {
    static const int dx[] = {-1, 0, 1, 1, 1, 0, -1, -1}, dy[] = {-1, -1, -1, 0, 1, 1, 1, 0};
    int x = local % p->width, y = local / p->width, part = label[local];
    unsigned ring = 0;
    for (int i = 0; i < 8; ++i) {
        int u = x + dx[i], v = y + dy[i];
        if (u >= 0 && u < p->width && v >= 0 && v < p->height && label[v * p->width + u] == part)
            ring |= 1u << i;
    }
    if (ring == 255)
        return true;
    int start = 0, runs = 0;
    while (ring & (1u << start))
        ++start;
    bool connected = false;
    for (int i = 1; i < 8; ++i) {
        int k = (start + i) % 8;
        if (!(ring & (1u << k)))
            connected = false;
        else if ((k & 1) && !connected) {
            connected = true;
            ++runs;
        }
    }
    return runs == 1;
}

// Grow a connected crop from any seed. Bounds can only grow, so a
// neighbor that no longer fits stays available to seed another piece.
static int cut_region(uint8_t *selected, int width, int length, int start, int *cells,
                      PropRect *box) {
    int material = selected[start];
    int left = start % width, right = left, top = start / width, bottom = top;
    selected[start] = 0;
    cells[0] = start;
    int count = 1;
    for (int i = 0; i < count; ++i) {
        int near[4];
        neighbors(cells[i], width, near);
        for (int j = 0; j < 4; ++j) {
            int q = near[j];
            if (q < 0 || q >= length || selected[q] != material)
                continue;
            int x = q % width, y = q / width;
            int a = b2MinInt(x, left), b = b2MaxInt(x, right);
            int c = b2MinInt(y, top), d = b2MaxInt(y, bottom);
            if (!valid_dimensions(b - a + 1, d - c + 1))
                continue;
            left = a;
            right = b;
            top = c;
            bottom = d;
            selected[q] = 0;
            cells[count++] = q;
        }
    }
    *box = (PropRect){left, top, right - left + 1, bottom - top + 1};
    return count;
}

// Widen one side of a procedural seam without severing a thin bridge or
// erasing a small shard. Removed pixels stay in the region's transfer list.
static void cut_seams(const Piece *shape, int *label, int *sizes) {
    int area = shape->width * shape->height;
    for (int k = 0; k < area; ++k) {
        int part = -label[k];
        if (!part || sizes[part] <= SHARD_MIN_PIXELS)
            continue;
        int near[4];
        neighbors(k, shape->width, near);
        for (int j = 0; j < 4; ++j) {
            int q = near[j];
            if (q >= 0 && q < area && label[q] < -part && seam_connected(shape, label, k)) {
                label[k] = 0;
                --sizes[part];
                break;
            }
        }
    }
}

// The queue now links each shard's pixels by local index. Keep its tight
// bounds so later solver steps and saves do not pay for the other shards.
static Piece *cut_piece(const World *w, PropRect box, uint8_t source, uint8_t shell,
                        const int *next, int first, Origin *origin) {
    int left = box.width, top = box.height, right = 0, bottom = 0;
    for (int k = first; k >= 0; k = next[k]) {
        int x = k % box.width, y = k / box.width;
        left = b2MinInt(left, x);
        top = b2MinInt(top, y);
        right = b2MaxInt(right, x);
        bottom = b2MaxInt(bottom, y);
    }
    *origin = (Origin){box.x + left, box.y + top};
    Piece header = {.width = right - left + 1,
                    .height = bottom - top + 1,
                    .material = shell,
                    .terrain = source,
                    .baked = true};
    Piece *p = calloc(1, piece_bytes(&header));
    if (!p)
        return NULL;
    *p = header;
    int area = p->width * p->height;
    uint64_t noise = seed_word(w->seeds.view, 3);
    for (int i = first; i >= 0; i = next[i]) {
        int x = box.x + i % box.width, y = box.y + i / box.width;
        int k = (y - origin->y) * p->width + x - origin->x;
        int t = sim_tile(x, y), index = sim_index(x, y);
        include_pixel(p, k);
        p->mask[k] = shell;
        if (source == shell)
            pixel_ages(p)[k] = w->ages[t][index];
        Texel ref = art_read(&w->wall, t)[index];
        uint8_t ink = texture_resolve(w->textures, ref);
        if (!ink) {
            int wx = x + w->origin.x, wy = y + w->origin.y;
            ink = texture_pattern(w->mat->cells[source].pattern, wx, wy, seed_xy(noise, wx, wy));
        }
        p->mask[2 * area + k] = ink;
    }
    return p;
}

static bool detach_region(World *w, uint8_t *selected, PropRect bounds, int start, uint8_t shell,
                          int shards, int minimum) {
    int cells[PIXELS], label[PIXELS], queue[PIXELS];
    int source = selected[start];
    PropRect box;
    int count =
        cut_region(selected, bounds.width, bounds.width * bounds.height, start, cells, &box);
    if (count < minimum) {
        for (int i = 0; i < count; ++i)
            sim_write(w, bounds.x + cells[i] % bounds.width, bounds.y + cells[i] / bounds.width,
                      AIR);
        w->transfers.removed += count;
        return true;
    }
    memset(label, 0, box.width * box.height * sizeof *label);
    for (int i = 0; i < count; ++i) {
        int x = cells[i] % bounds.width, y = cells[i] / bounds.width;
        queue[i] = (y - box.y) * box.width + x - box.x;
        label[queue[i]] = -1;
    }
    box.x += bounds.x;
    box.y += bounds.y;
    int parts = 1;
    if (shards && count > 1) {
        int sizes[CRACK_LIMIT + 1] = {[1] = count};
        uint64_t key =
            sim_cell_key(w, bounds.x + start % bounds.width, bounds.y + start / bounds.width);
        uint64_t seed = seed_event(w->seeds.crack, w->tick, key);
        Piece shape = {.width = box.width, .height = box.height, .crack = queue[seed % count] + 1};
        parts = split_cracks(&shape, label, queue, sizes, shards, seed);
        cut_seams(&shape, label, sizes);
    }

    if ((!w->rigid && !rigid_open(w)) || !reserve_pieces(w->rigid, parts))
        return false;
    int first[CRACK_LIMIT + 1];
    for (int i = 1; i <= parts; ++i)
        first[i] = -1;
    for (int k = 0; k < box.width * box.height; ++k) {
        int part = -label[k];
        if (part) {
            queue[k] = first[part];
            first[part] = k;
        }
    }
    Origin origins[CRACK_LIMIT];
    Piece *pieces[CRACK_LIMIT];
    int remaining = count;
    for (int i = 0; i < parts; ++i) {
        pieces[i] = cut_piece(w, box, source, shell, queue, first[i + 1], &origins[i]);
        if (!pieces[i]) {
            while (i)
                free(pieces[--i]);
            return false;
        }
        remaining -= pieces[i]->pixels;
    }
    // Only the seam leaves the world. The rest changes owner in place.
    w->transfers.removed += remaining;
    if (source != shell)
        w->transfers.converted += count - remaining;
    for (int i = 0; i < count; ++i)
        sim_write(w, bounds.x + cells[i] % bounds.width, bounds.y + cells[i] / bounds.width, AIR);
    for (int i = 0; i < parts; ++i) {
        b2WorldTransform pose = {{(float)origins[i].x / SCALE, (float)origins[i].y / SCALE},
                                 b2Rot_identity};
        register_piece(w->rigid, pieces[i]);
        create(w, pieces[i], pose, b2Vec2_zero, 0);
    }
    return true;
}

// Zero marks the outside of the cut. Keep open cells and trimmed pixels
// nonzero until all eight-neighbor checks finish, so the rim never grows
// in scan order. Only material IDs can start a flood.
enum { CUT_OPEN = BARRIER };

// Scan a tile row at a time. A large scripted cut can cover mostly sleeping
// chunks or open space. Both can be classified without probing each cell.
static bool select_cut(World *w, uint8_t *selection, PropRect bounds, const PropCut *cut,
                       const uint8_t action[256]) {
    bool any = false;
    int right = bounds.x + bounds.width;
    for (int y = bounds.y; y < bounds.y + bounds.height; ++y) {
        int64_t row = (int64_t)y + w->origin.y - cut->area.y;
        int64_t offset = row * cut->area.width + w->origin.x - cut->area.x;
        uint8_t *selected = selection + (y - bounds.y) * bounds.width;
        for (int left = bounds.x, end; left < right; left = end) {
            int t = sim_tile(left, y);
            end = b2MinInt(right, left + TILE - left % TILE);
            uint8_t *cell = selected + (left - bounds.x);
            if (w->activity.wait[t] || (w->activity.limited && !w->activity.remaining[t]) ||
                sim_marked(&w->excluded, t) || sim_marked(&w->blocked, t)) {
                memset(cell, 0, (end - left) * sizeof *cell);
                continue;
            }
            bool props = sim_marked(&w->prop_tiles, t);
            if (!props && !cut->mask && !w->rows.solid[t][y % TILE] &&
                (!cut->delete_others || !w->tiles[t].occupied)) {
                memset(cell, CUT_OPEN, end - left);
                continue;
            }
            for (int x = left; x < end; ++x, ++cell) {
                *cell = 0;
                if ((cut->mask && !cut->mask[offset + x]) || (props && rigid_at(w, x, y)))
                    continue;
                uint8_t c = w->cells[t][sim_index(x, y)];
                if (!action[c]) {
                    if (!material_solid(w->mat, c))
                        *cell = CUT_OPEN;
                } else if (action[c] == BARRIER) {
                    sim_write(w, x, y, AIR);
                    ++w->transfers.removed;
                    *cell = CUT_OPEN;
                } else if (!player_occupies(w->players, x, y)) {
                    *cell = c;
                    any = true;
                }
            }
        }
    }
    return any;
}

static bool cut_interior(const uint8_t *cell, int stride) {
    return cell[-stride - 1] && cell[-stride] && cell[-stride + 1] && cell[-1] && cell[1] &&
           cell[stride - 1] && cell[stride] && cell[stride + 1];
}

static bool trim_cut(World *w, uint8_t *cell, PropRect bounds) {
    bool retained = false;
    for (int y = 0; y < bounds.height; ++y)
        for (int x = 0; x < bounds.width; ++x, ++cell) {
            if (!*cell || *cell == CUT_OPEN)
                continue;
            if (x && y && x + 1 < bounds.width && y + 1 < bounds.height &&
                cut_interior(cell, bounds.width)) {
                retained = true;
                continue;
            }
            *cell = CUT_OPEN;
            sim_write(w, bounds.x + x, bounds.y + y, AIR);
            ++w->transfers.removed;
        }
    return retained;
}

bool rigid_cut_into_prop(World *w, const PropCut *cut) {
    PropRect a = cut->area;
    if (a.width <= 0 || a.height <= 0 || a.height > INT32_MAX / a.width ||
        a.x > INT32_MAX - (a.width - 1) || a.y > INT32_MAX - (a.height - 1) ||
        cut->mask_size != (cut->mask ? (size_t)a.width * a.height : 0) ||
        (cut->fallback && (!material_cut_shell(w->mat, cut->fallback) || cut->delete_solids)) ||
        cut->shards == 1 || cut->shards > CRACK_LIMIT)
        return false;
    int64_t x0 = (int64_t)a.x - w->origin.x, y0 = (int64_t)a.y - w->origin.y;
    if (x0 >= ROOM_W || y0 >= ROOM_H || x0 + a.width <= 0 || y0 + a.height <= 0)
        return true;
    int left = x0 < 0 ? 0 : x0, top = y0 < 0 ? 0 : y0;
    int right = x0 + a.width > ROOM_W ? ROOM_W : x0 + a.width;
    int bottom = y0 + a.height > ROOM_H ? ROOM_H : y0 + a.height;
    PropRect bounds = {left, top, right - left, bottom - top};

    // Resolve policy once per material. BARRIER here means delete without a body.
    uint8_t action[256] = {0};
    for (int c = 1; c <= w->mat->count; ++c) {
        if (cut->filtered && !(cut->filter.words[c / 64] & (UINT64_C(1) << (c % 64))))
            continue;
        if (material_cut_shell(w->mat, c))
            action[c] = c;
        else if (material_solid(w->mat, c))
            action[c] = cut->delete_solids ? BARRIER : cut->fallback;
        else if (cut->delete_others)
            action[c] = BARRIER;
    }

    // Reuse the world's flood scratch before the solve. Adjacent materials must
    // stay distinct even when they use the same fallback.
    uint8_t *selected = (uint8_t *)w->component;
    if (!select_cut(w, selected, bounds, cut, action) || !trim_cut(w, selected, bounds))
        return true;
    uint64_t start = b2GetTicks();
    int length = bounds.width * bounds.height;
    for (int i = 0; i < length; ++i) {
        int c = selected[i];
        if (c && c != CUT_OPEN && !detach_region(w, selected, bounds, i, action[c], cut->shards, 0))
            return false;
    }
    rigid_finish_install(w);
    w->rigid->stats.build_ms += b2GetMilliseconds(start);
    return true;
}

// Closed edges may hide an anchor. Never detach part of a sleeping structure.
static bool support_closed(const World *w, int t) {
    return sim_marked(&w->blocked, t) || sim_marked(&w->excluded, t) || w->activity.wait[t];
}

// Follow all detachable solids together so two different shells cannot hold
// each other in midair. A confirmed anchor ends the search immediately. Cache
// that result for every queued cell, including those we have yet to expand.
static int unsupported(World *w, int start, uint8_t material) {
    int count = 1;
    w->component[0] = start;
    sim_visit(w, start, material);
    for (int i = 0; i < count; ++i) {
        int near[4];
        neighbors(w->component[i], ROOM_W, near);
        for (int d = 0; d < 4; ++d) {
            int pos = near[d];
            if ((unsigned)pos >= CELLS || w->visited[pos] == BARRIER)
                goto supported;
            if (w->visited[pos])
                continue;
            int x = pos % ROOM_W, y = pos / ROOM_W, t = sim_tile(x, y);
            if (support_closed(w, t))
                goto supported;
            uint8_t c = w->cells[t][sim_index(x, y)];
            if (!material_solid(w->mat, c))
                continue;
            if (!w->mat->props[c].detach_min_pixels)
                goto supported;
            sim_visit(w, pos, c);
            w->component[count++] = pos;
        }
    }
    w->work.support_visits += count;
    return count;

supported:
    w->work.support_visits += count;
    for (int i = 0; i < count; ++i)
        w->visited[w->component[i]] = BARRIER;
    return 0;
}

static bool detach_island(World *w, int start, uint8_t material) {
    int count = unsupported(w, start, material);
    // The flood marks double as a sparse cut mask. Partition each shell into
    // bounded bodies without trimming a rim off thin or irregular structures.
    PropRect grid = {0, 0, ROOM_W, ROOM_H};
    for (int i = 0; i < count; ++i) {
        int pos = w->component[i];
        uint8_t c = w->visited[pos];
        if (c && !detach_region(w, w->visited, grid, pos, c, 0, w->mat->props[c].detach_min_pixels))
            return false;
        // The solver has already stepped. Give the new mask priority during
        // rasterization and checkpoint restore until the next collider refit.
        if (w->rigid) {
            int x = pos % ROOM_W, y = pos / ROOM_W;
            Terrain *tile = &w->rigid->state.terrain[sim_tile(x, y)];
            tile->solid[y % TILE] &= ~(UINT64_C(1) << (x % TILE));
        }
    }
    return true;
}

static int crack_debris(const World *w, const Piece *p, int index, int *label, int *sizes,
                        int parts) {
    const Particles *drops = &w->rigid->state.drops;
    int available = DROPS - drops->count, count = 0, area = p->width * p->height;
    if (drops->next > UINT64_MAX - (unsigned)available)
        available = UINT64_MAX - drops->next;
    int minimum = w->mat->props[p->material].shard_min_pixels;
    for (int part = 1; part <= parts; ++part) {
        if (sizes[part] >= minimum || sizes[part] > available)
            continue;
        int fits = 0;
        for (int k = 0; k < area; ++k)
            if (label[k] == -part && debris_site(w, p, k) >= 0 && !(p->anchor && k == ARROW_TIP))
                ++fits;
        if (fits != sizes[part])
            continue;
        for (int k = 0; k < area; ++k)
            if (label[k] == -part)
                label[k] = CRACK_DEBRIS;
        available -= fits;
        count += fits;
    }
    // Take pixels from one side of each seam. Leave thin bridges and the
    // struck pixel in place, and make room only where the grid is open.
    for (int k = 0; available && k < area; ++k) {
        int part = -label[k];
        if (part <= 0 || sizes[part] <= minimum || k == p->crack - 1 ||
            (p->rooted && k / p->width == p->height - 1) || (p->anchor && k == ARROW_TIP))
            continue;
        int near[4];
        bool edge = false;
        neighbors(k, p->width, near);
        for (int j = 0; j < 4; ++j) {
            int q = near[j];
            edge |= q >= 0 && q < area && label[q] < -part;
        }
        if (!edge)
            continue;
        int pos = debris_site(w, p, k);
        if (pos < 0 || sim_unit(w, pos % ROOM_W, pos / ROOM_W).material ||
            player_occupies(w->players, pos % ROOM_W, pos / ROOM_W))
            continue;
        int code = blocking_code(w->rigid, pos) - 1;
        if ((code >= 0 && code / PIXELS != index) || !seam_connected(p, label, k))
            continue;
        label[k] = CRACK_DEBRIS;
        --sizes[part];
        --available;
        ++count;
    }
    return count;
}

// Retain the local coordinate system across splits, including empty margins.
static bool fracture(World *w, int index) {
    Rigid *r = w->rigid;
    Piece *p = r->pieces[index];
    int label[PIXELS] = {0}, queue[PIXELS];
    Piece *children[PIXELS + 1];
    int n = 0, keeper = 0, surviving = 0, area = p->width * p->height;
    int debris = 0;
    uint8_t shard_material = w->mat->props[p->material].shard_material;
    if (p->crack) {
        int sizes[CRACK_LIMIT + 1];
        int parts = crack(w, p, label, queue, sizes);
        if (parts && shard_material)
            debris = crack_debris(w, p, index, label, sizes, parts);
    }
    for (int start = 0; start < area; ++start) {
        if (!p->mask[start] || label[start] > 0)
            continue;
        int tail = flood(p, start, label, ++n, queue);
        surviving += tail;
        children[n] = fragment(p, queue, tail);
        if (!children[n])
            goto fail;
        if (!keeper || inherits_id(children[n], children[keeper]))
            keeper = n;
    }
    // Commit only after every child and its slot are available.
    State *s = &r->state;
    if (n > 1 && !reserve_pieces(r, n - 1))
        goto fail;
    if ((n != 1 || debris) && !queue_event(w, p->instance, false, n))
        goto fail;
    b2WorldTransform pose = b2Body_GetTransform(p->body);
    float omega = b2Body_GetAngularVelocity(p->body);
    // Divide the remaining liquid by surviving area, carrying the rounding
    // remainder forward. Even a repeated split cannot refill or lose a unit.
    unsigned share = 0;
    for (int k = 1; k <= n; ++k) {
        Piece *child = children[k];
        share += p->volume * child->pixels;
        child->volume = share / surviving;
        share %= surviving;
        child->id = k == keeper ? p->id : ++s->next;
        child->instance = k == keeper ? p->instance : 0;
        if (k == keeper) {
            child->fuse = p->fuse;
            child->radius = p->radius;
            child->blast_reach = p->blast_reach;
            child->cut = p->cut;
        }
        if (p->tmp_since || (child->rooted && !anchored(child)))
            child->tmp_since = k == keeper && p->tmp_since ? p->tmp_since : w->tick;
        child->revision = p->revision + 1;
        create(w, child, pose, b2Vec2_zero, omega);
        // Sample v + omega cross offset at the new center of mass.
        if (!anchored(p)) {
            b2Pos center = b2Body_GetWorldCenter(child->body);
            b2Vec2 velocity = b2Body_GetWorldPointVelocity(p->body, center);
            // Opposite fragments separate in proportion to their distance
            // from the mass center.
            if (p->crack && n > 1) {
                b2Vec2 offset = b2Sub(center, b2Body_GetWorldCenter(p->body));
                float rate = 6.f * SCALE / b2MaxInt(p->right - p->left, p->bottom - p->top);
                velocity = b2MulAdd(velocity, rate, offset);
                // Separate touching fixture corners before the first contact
                // solve. Keep the shift below half a cell.
                b2Vec2 gap = b2MulSV(0.45f / SCALE, b2Normalize(offset));
                b2Body_SetTransform(child->body, b2OffsetPos(pose.p, gap), pose.q);
            }
            b2Body_SetLinearVelocity(child->body, velocity);
        }
        int slot = k == keeper ? index : s->count++;
        r->pieces[slot] = child;
    }
    for (int i = 0; i < PLAYERS; ++i) {
        Grip *g = &s->grips[i];
        if (g->id == p->id) {
            int k = label[g->local];
            if (k && k != CRACK_DEBRIS)
                g->id = children[k]->id;
            else
                *g = (Grip){0};
        }
    }
    if (debris) {
        for (int k = 0; k < area; ++k) {
            if (label[k] != CRACK_DEBRIS)
                continue;
            Origin at = pixel_cell(p, k);
            bool released = particle_release(w, &s->drops, at.x, at.y, shard_material);
            assert(released); // Crack planning reserves a slot for every converted pixel.
            (void)released;
        }
    }
    b2DestroyBody(p->body);
    if (!n) {
        w->transfers.removed += p->volume;
        r->pieces[index] = NULL;
    }
    free(p);
    return true;
fail:
    for (int k = 1; k <= n; ++k)
        free(children[k]);
    return false;
}

static void prop_contacts(World *w) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i], code = r->map[pos] - 1;
        if (code < 0)
            continue;
        Piece *p = r->pieces[code / PIXELS];
        int k = code % PIXELS, x = pos % ROOM_W, y = pos / ROOM_W;
        if (!p->tags || !p->mask[k] || sim_blocked(w, x, y))
            continue;
        int near[4];
        neighbors(pos, ROOM_W, near);
        for (int d = 0; d < 4; ++d) {
            int q = near[d];
            if ((unsigned)q >= CELLS)
                continue;
            uint8_t c = sim_at(w, q % ROOM_W, q / ROOM_W);
            ContactEffect effect = sim_contact(w, c, p->tags, false, ((uint64_t)p->id << 32) | k);
            if (effect == CONTACT_ERASE) {
                cut_pixel(w, p, k);
                break;
            }
            if (effect == CONTACT_BURN && w->mat->flame && !material_flame(w->mat, p->mask[k])) {
                pixel_ages(p)[k] = 0;
                p->mask[k] = w->mat->flame;
                ++w->transfers.converted;
                break;
            }
        }
    }
}

static void quench(World *w) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i];
        if (sim_blocked(w, pos % ROOM_W, pos / ROOM_W))
            continue;
        uint8_t *c = pixel(r, pos);
        if (!material_flame(w->mat, *c))
            continue;
        int x = pos % ROOM_W, y = pos / ROOM_W;
        if (w->mat->cells[sim_at(w, x - 1, y)].quench ||
            w->mat->cells[sim_at(w, x + 1, y)].quench ||
            w->mat->cells[sim_at(w, x, y - 1)].quench ||
            w->mat->cells[sim_at(w, x, y + 1)].quench) {
            *pixel_age_at(r, pos) = 0;
            *c = r->pieces[(r->map[pos] - 1) / PIXELS]->material;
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
        if (sim_blocked(w, pos % ROOM_W, pos / ROOM_W))
            continue;
        uint8_t c = *pixel(r, pos);
        if (!material_flame(w->mat, c) || *pixel_age_at(r, pos) <= 1)
            continue;
        int near[4];
        neighbors(pos, ROOM_W, near);
        uint64_t source = sim_cell_key(w, pos % ROOM_W, pos / ROOM_W);
        for (int d = 0; d < 4; ++d) {
            int q = near[d];
            if ((unsigned)q >= CELLS)
                continue;
            int x = q % ROOM_W, y = q / ROOM_W;
            if (sim_blocked(w, x, y))
                continue;
            uint8_t shell = rigid_at(w, x, y);
            if (shell && !sim_unit(w, x, y).material) {
                const Material *a = &w->mat->cells[shell];
                if (a->conduct)
                    rigid_heat(w, x, y, FLAME_HEAT);
                else if (a->melt)
                    rigid_convert(w, x, y, a->melt);
                continue; // spread_fire already handled flammable neighbors.
            }
            uint8_t fuel = sim_at(w, x, y);
            const Material *target = &w->mat->cells[fuel];
            if (target->conduct)
                sim_heat(w, x, y, FLAME_HEAT);
            else if (target->melt || sim_ignites(w, source, d, fuel)) {
                sim_write(w, x, y, target->melt ? target->melt : target->burn);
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
        if (sim_blocked(w, pos % ROOM_W, pos / ROOM_W))
            continue;
        uint8_t c = *pixel(r, pos);
        if (!material_flame(w->mat, c) || !*pixel_age_at(r, pos))
            continue;
        int near[4];
        neighbors(pos, ROOM_W, near);
        uint64_t source = sim_cell_key(w, pos % ROOM_W, pos / ROOM_W);
        int body = (r->map[pos] - 1) / PIXELS;
        for (int d = 0; d < 4; ++d) {
            int q = near[d];
            if ((unsigned)q >= CELLS || !r->map[q] || sim_blocked(w, q % ROOM_W, q / ROOM_W))
                continue;
            if ((r->map[q] - 1) / PIXELS != body && sim_ignites(w, source, d, *pixel(r, q)))
                rigid_edit(w, q % ROOM_W, q / ROOM_W, IGNITE);
        }
    }
    // Fresh ignitions have age zero. Finish spreading before aging any
    // timers so a new pixel cannot light the rest of its row in one tick.
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (!b2Body_IsEnabled(p->body))
            continue;
        int area = p->width * p->height;
        for (int k = 0; k < area; ++k) {
            uint8_t c = p->mask[k];
            if (!material_flame(w->mat, c) || !pixel_ages(p)[k])
                continue;
            int near[4];
            neighbors(k, p->width, near);
            uint64_t source = (uint64_t)p->id << 32 | (unsigned)k;
            for (int d = 0; d < 4; ++d)
                if (near[d] >= 0 && near[d] < area && sim_ignites(w, source, d, p->mask[near[d]]))
                    ignite(w, p, near[d]);
        }
    }
}

// Quenching has priority over spread and expiry. Age each local pixel once,
// even if rotation covers two world cells.
static bool burn(World *w) {
    Rigid *r = w->rigid;
    for (int t = 0; t < TILES; ++t)
        if (w->tiles[t].prop_sources && !sim_marked(&w->blocked, t)) {
            prop_contacts(w);
            break;
        }
    quench(w);
    spread_fire(w);
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (!b2Body_IsEnabled(p->body))
            continue;
        for (int k = 0; k < p->width * p->height; ++k) {
            if (!material_flame(w->mat, p->mask[k]))
                continue;
            if (++pixel_ages(p)[k] == w->mat->cells[w->mat->flame].lifetime) {
                pixel_ages(p)[k] = 0;
                // Expiry is a single event even if the script leaves the pixel intact.
                p->mask[k] = p->material;
                if (!emit(w, (DamageEvent){.kind = DAMAGE_BURN, .source_slot = -1}, p, k))
                    return false;
                // A dent can move the restored shell away from the expired flame.
                if (p->mask[k] || w->mat->props[p->material].deform)
                    ++w->transfers.converted;
            }
        }
    }
    return true;
}

static Piece *find_piece(const Rigid *r, unsigned id) {
    for (int i = 0; id && i < r->state.count; ++i)
        if (r->pieces[i]->id == id)
            return r->pieces[i];
    return NULL;
}

static b2Vec2 player_anchor(Grip g) {
    int pixel = (g.local - 1) % PLAYER_GRIP_PIXELS;
    return (b2Vec2){(pixel % PLAYER_W + 0.5f - 0.5f * PLAYER_W) / SCALE,
                    (pixel / PLAYER_W + 0.5f - 0.5f * PLAYER_H) / SCALE};
}

GripPose rigid_grip(const World *w, int slot) {
    if (!w->rigid || (unsigned)slot >= PLAYERS)
        return (GripPose){0};
    Grip g = w->rigid->state.grips[slot];
    int player = grip_player(g);
    b2Pos point;
    if (player >= 0) {
        b2BodyId body = w->rigid->state.players[player];
        if (B2_IS_NULL(body))
            return (GripPose){0};
        point = b2Body_GetWorldPoint(body, player_anchor(g));
    } else {
        const Piece *p = find_piece(w->rigid, g.id);
        if (!p)
            return (GripPose){0};
        point = b2Body_GetWorldPoint(p->body, local_center(p, g.local));
    }
    return (GripPose){(int)floorf(point.x * SCALE), (int)floorf(point.y * SCALE), g.id, player + 1};
}

void rigid_remove_player(World *w, int slot) {
    if (!w->rigid)
        return;
    State *s = &w->rigid->state;
    for (int i = 0; i < PLAYERS; ++i)
        if (i == slot || grip_player(s->grips[i]) == slot)
            s->grips[i] = (Grip){0};
    if (B2_IS_NON_NULL(s->players[slot])) {
        b2DestroyBody(s->players[slot]);
        s->players[slot] = b2_nullBodyId;
    }
}

bool rigid_resume_drag(const World *w, int slot, Input *input) {
    if (!w->rigid || (unsigned)slot >= PLAYERS)
        return false;
    Grip g = w->rigid->state.grips[slot];
    if (!g.id && !g.local)
        return false;
    input->op = DRAG;
    input->x = g.x;
    input->y = g.y;
    return true;
}

// Drive the picked point toward the cursor. Limit the target speed even
// for a one-tick flick across the screen. Correct the tangential impulse
// for rotation about the center so a long lever cannot amplify the pull.
static void pull(Rigid *r, b2BodyId body, b2Vec2 local, Grip g, bool drag, bool steady) {
    b2Pos point = b2Body_GetWorldPoint(body, local);
    b2Pos target = {(g.x + 0.5f) / SCALE, (g.y + 0.5f) / SCALE};
    b2Vec2 desired = b2MulSV(20, b2Sub(target, point));
    float speed = b2Length(desired);
    b2Vec2 velocity = b2Body_GetWorldPointVelocity(body, point);
    // CCD can carry the launch speed across a one-cell gap into the next tick.
    // Ramp up a held prop from rest, but keep the full one-tick release flick.
    float limit = drag ? fminf(32, b2Length(velocity) + 16) : 32;
    if (speed > limit)
        desired = b2MulSV(limit / speed, desired);
    if (steady)
        point = b2Body_GetWorldCenter(body);
    b2Vec2 delta = b2Sub(desired, velocity);
    b2Vec2 tangent = b2LeftPerp(b2Sub(point, b2Body_GetWorldCenter(body)));
    float mass = b2Body_GetMass(body);
    float denom = b2Body_GetRotationalInertia(body) / mass + b2LengthSquared(tangent);
    if (!b2Body_GetMotionLocks(body).angularZ && denom > 0)
        delta = b2MulSub(delta, b2Dot(delta, tangent) / denom, tangent);
    // A grip can instantly add more than HIT_SPEED even against a wall.
    // Keep its contribution separate from motion carried into this tick.
    assert(r->delta_count < PLAYERS);
    PullDelta *change = &r->deltas[r->delta_count++];
    change->body = body;
    b2Vec2 before = b2Body_GetLinearVelocity(body);
    float spin = b2Body_GetAngularVelocity(body);
    if (steady)
        b2Body_SetAngularVelocity(body, 0.5f * spin);
    b2Body_ApplyLinearImpulse(body, b2MulSV(0.5f * mass, delta), point, true);
    change->linear = b2Sub(b2Body_GetLinearVelocity(body), before);
    change->angular = b2Body_GetAngularVelocity(body) - spin;
}

// Even a half-cell lever arm spins a suspended load over a long drag.
// Pull through the center of mass for a central grip on a loaded prop.
// Grabbing an end still gives the player leverage to tip out the load.
static bool steady_grip(const World *w, const Piece *p, b2Vec2 local) {
    float reach = (p->right - p->left) / (4.f * SCALE);
    if (b2Distance(local, b2Body_GetLocalCenter(p->body)) > reach)
        return false;
    for (int j = p->first; j < p->end; ++j) {
        int pos = w->rigid->touched[j];
        uint8_t c = sim_at(w, pos % ROOM_W, pos / ROOM_W - 1);
        if (material_powder(w->mat, c) || (!p->background && material_liquid(w->mat, c)))
            return true;
    }
    return false;
}

static void pull_grip(World *w, Grip g, Operation op) {
    Rigid *r = w->rigid;
    if (g.id) {
        const Piece *p = find_piece(r, g.id);
        b2Vec2 local = local_center(p, g.local);
        bool rolling = false;
        if (op == DRAG && p->roller_diameter) {
            // Pull through the chassis during a rolling drag. A larger
            // vertical movement still lets the handle lift or tip the prop.
            float height = b2Body_GetWorldPoint(p->body, local).y * SCALE;
            rolling = fabsf(g.y + 0.5f - height) < 0.5f * p->roller_diameter;
        }
        pull(r, p->body, local, g, op == DRAG, rolling || (op != TOSS && steady_grip(w, p, local)));
    } else {
        // Apply after computing the player's motor forces so the motor
        // doesn't immediately cancel a drag or the final flick of a toss.
        assert(r->pull_count < PLAYERS); // Each slot supplies at most one pull per tick.
        r->pulls[r->pull_count++] = g;
    }
}

static bool player_pickable(const State *s, int holder, int target) {
    if (grip_player(s->grips[target]) == holder)
        return false;
    for (int i = 0; i < PLAYERS; ++i)
        if (grip_player(s->grips[i]) == target)
            return false;
    return true;
}

static int pick_player(const World *w, int holder, int x, int y) {
    const State *s = &w->rigid->state;
    if (B2_IS_NULL(s->players[holder]) || sim_blocked(w, x, y))
        return -1;
    for (int i = 0; i < PLAYERS; ++i)
        if (i != holder && B2_IS_NON_NULL(s->players[i]) && player_covers(&w->players[i], x, y))
            return i;
    return -1;
}

// Return the raster code for a visible prop pixel, or zero on a miss.
static int visible_prop(const World *w, int x, int y) {
    const Rigid *r = w->rigid;
    int code = r->map[y * ROOM_W + x];
    if (!code)
        return 0;
    const Piece *p = r->pieces[(code - 1) / PIXELS];
    return visible(w, p, w->cells[sim_tile(x, y)][sim_index(x, y)]) ? code : 0;
}

static int pick_prop(const World *w, int x, int y) {
    const Rigid *r = w->rigid;
    int code = visible_prop(w, x, y);
    if (code)
        return pickable(&r->state, r->pieces[(code - 1) / PIXELS]) ? code : 0;

    // Compare cell centers. Equal distances keep the first pixel in row order.
    int best = RIGID_GRAB_RADIUS * RIGID_GRAB_RADIUS + 1;
    for (int dy = -RIGID_GRAB_RADIUS; dy <= RIGID_GRAB_RADIUS; ++dy) {
        if ((unsigned)(y + dy) >= ROOM_H)
            continue;
        for (int dx = -RIGID_GRAB_RADIUS; dx <= RIGID_GRAB_RADIUS; ++dx) {
            int distance = dx * dx + dy * dy;
            if (distance >= best || (unsigned)(x + dx) >= ROOM_W)
                continue;
            int candidate = visible_prop(w, x + dx, y + dy);
            if (candidate && pickable(&r->state, r->pieces[(candidate - 1) / PIXELS])) {
                best = distance;
                code = candidate;
            }
        }
    }
    return code;
}

static void manipulate(World *w, const Frame *frame) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    // Release before picking. A numbered release can include a final flick
    // even when SDL delivered both button events in the same poll.
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        Grip *g = &s->grips[i];
        int player = grip_player(*g);
        if (player >= 0 && (B2_IS_NULL(s->players[i]) || B2_IS_NULL(s->players[player])))
            *g = (Grip){0};
        if ((!g->id && !g->local) || in.op == JUMP || in.op == TOGGLE_FLIGHT || in.op == CUT ||
            in.op == DIG || in.op == KICK || in.op == CUSTOM)
            continue;
        if (in.op == DRAG || (in.op == TOSS && (in.x != g->x || in.y != g->y))) {
            g->x = in.x;
            g->y = in.y;
            pull_grip(w, *g, in.op);
        }
        if (in.op != DRAG)
            *g = (Grip){0};
    }
    for (int i = 0; i < PLAYERS; ++i) {
        Input in = frame->slots[i];
        if (in.op != GRAB)
            continue;
        int player = pick_player(w, i, in.x, in.y);
        if (player >= 0) {
            if (player_pickable(s, i, player)) {
                const Player *p = &w->players[player];
                int x = b2MinInt(in.x - p->x / SUBCELL, PLAYER_W - 1);
                int y = b2MinInt(in.y - p->y / SUBCELL, PLAYER_H - 1);
                int local = 1 + player * PLAYER_GRIP_PIXELS + y * PLAYER_W + x;
                s->grips[i] = (Grip){0, local, in.x, in.y};
                pull_grip(w, s->grips[i], in.op);
            }
            continue;
        }
        int code = pick_prop(w, in.x, in.y) - 1;
        if (code < 0)
            continue;
        const Piece *p = r->pieces[code / PIXELS];
        s->grips[i] = (Grip){p->id, code % PIXELS, in.x, in.y};
        pull_grip(w, s->grips[i], in.op);
    }
}

void rigid_begin(World *w) {
    w->rigid->stats = (RigidStats){0};
}

static void discard_piece(World *w, int index) {
    Rigid *r = w->rigid;
    Piece *p = r->pieces[index];
    for (int slot = 0; slot < PLAYERS; ++slot)
        if (r->state.grips[slot].id == p->id)
            r->state.grips[slot] = (Grip){0};
    // A queued carve may have debited part of this mask before repair.
    w->transfers.removed += p->volume;
    if (p->dirty) {
        for (int k = 0; k < p->width * p->height; ++k)
            w->transfers.removed += p->mask[k] != AIR;
    } else
        w->transfers.removed += p->pixels;
    b2DestroyBody(p->body);
    free(p);
    r->pieces[index] = NULL;
}

static bool compact_pieces(Rigid *r) {
    int kept = 0;
    for (int i = 0; i < r->state.count; ++i)
        if (r->pieces[i])
            r->pieces[kept++] = r->pieces[i];
    bool removed = kept < r->state.count;
    r->state.count = kept;
    return removed;
}

void rigid_force(World *w, uint64_t instance, unsigned id, float x, float y) {
    Rigid *r = w->rigid;
    if (!r)
        return;
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (instance ? p->instance != instance : p->id != id)
            continue;
        if (anchored(p) || !b2Body_IsEnabled(p->body))
            return;
        b2Vec2 impulse = {x / HZ, y / HZ};
        // Box2D squares speeds in single precision. If that would overflow,
        // apply its speed limit in double precision to preserve direction.
        double mass = b2Body_GetMass(p->body);
        b2Vec2 v = b2Body_GetLinearVelocity(p->body);
        double vx = v.x + impulse.x / mass, vy = v.y + impulse.y / mass;
        double squared = vx * vx + vy * vy;
        if (squared > FLT_MAX) {
            double scale = MAX_SPEED / sqrt(squared);
            b2Body_SetLinearVelocity(p->body, (b2Vec2){vx * scale, vy * scale});
        } else
            b2Body_ApplyLinearImpulseToCenter(p->body, impulse, true);
        return;
    }
}

bool rigid_destroy_prop(World *w, uint64_t instance) {
    Rigid *r = w->rigid;
    if (!instance || !r)
        return true;
    for (int i = 0; i < r->state.count; ++i) {
        if (r->pieces[i]->instance == instance) {
            discard_piece(w, i);
            compact_pieces(r);
            stamp(w, BEFORE_STEP);
            break;
        }
    }
    return true;
}

static bool repair(World *w, enum RasterPass pass, bool cleanup) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    uint64_t start = b2GetTicks();
    int original = s->count, first_shard = s->drops.count;
    for (int i = 0; i < original; ++i)
        if (r->pieces[i]->dirty && !fracture(w, i))
            return false;
    for (int i = 0; cleanup && i < s->count; ++i) {
        Piece *p = r->pieces[i];
        if (p && p->pixels <= CLEANUP_MAX_PIXELS && b2Body_IsEnabled(p->body))
            discard_piece(w, i);
    }
    compact_pieces(r);
    r->stats.build_ms += b2GetMilliseconds(start);
    stamp(w, pass);
    particle_settle(w, &s->drops, first_shard);
    return true;
}

// Keep solver precision between ticks. Only spawns, teleports and transfers
// between world windows import a quantized pose.
enum { UNITS = SCALE * SUBCELL };
static const float speed_unit = (float)HZ / UNITS;

static int position(float meters, int extent, int limit) {
    float left = meters * UNITS - extent * SUBCELL / 2;
    return (int)roundf(b2ClampFloat(left, 0, (limit - extent) * SUBCELL));
}

static bool matches(b2BodyId body, const Player *p) {
    b2Pos at = b2Body_GetPosition(body);
    b2Vec2 v = b2Body_GetLinearVelocity(body);
    return position(at.x, PLAYER_W, ROOM_W) == p->x && position(at.y, PLAYER_H, ROOM_H) == p->y &&
           roundf(v.x / speed_unit) == p->vx && roundf(v.y / speed_unit) == p->vy;
}

static b2BodyId create_player(Rigid *r, const Player *p) {
    b2BodyDef def = b2DefaultBodyDef();
    def.type = b2_dynamicBody;
    def.motionLocks.angularZ = true;
    def.position = (b2Pos){(p->x + PLAYER_W * SUBCELL / 2) / (float)UNITS,
                           (p->y + PLAYER_H * SUBCELL / 2) / (float)UNITS};
    def.linearVelocity = (b2Vec2){p->vx * speed_unit, p->vy * speed_unit};
    def.gravityScale = PLAYER_GRAVITY * speed_unit * HZ / GRAVITY;
    b2BodyId body = b2CreateBody(r->solver, &def);
    // Rounded feet ride over pixel steps. The straight sides can slide
    // along a wall without the motor's horizontal force arresting a fall.
    float radius = (float)PLAYER_RADIUS / UNITS;
    b2Polygon box = b2MakeRoundedBox(0.5f * PLAYER_W / SCALE - radius,
                                     0.5f * PLAYER_H / SCALE - radius, radius);
    b2ShapeDef shape = b2DefaultShapeDef();
    shape.material.friction = 0;
    shape.filter.categoryBits = CHARACTER;
    shape.filter.maskBits = TERRAIN | FOREGROUND;
    shape.enableHitEvents = true;
    b2CreatePolygonShape(body, &shape, &box);
    return body;
}

static bool sync_players(World *w) {
    for (int i = 0; i < PLAYERS; ++i) {
        Player *p = &w->players[i];
        bool active = p->spawned && !sim_blocked(w, p->x / SUBCELL, p->y / SUBCELL);
        if (!w->rigid && active && !rigid_open(w))
            return false;
        if (!w->rigid)
            continue;
        b2BodyId *body = &w->rigid->state.players[i];
        if (B2_IS_NON_NULL(*body) && (!active || !matches(*body, p))) {
            b2DestroyBody(*body);
            *body = b2_nullBodyId;
            if (active)
                p->grounded = false;
        }
        if (active && B2_IS_NULL(*body))
            *body = create_player(w->rigid, p);
    }
    return true;
}

static b2Vec2 pull_velocity(const Rigid *r, b2BodyId body, b2Vec2 anchor) {
    for (int i = 0; i < r->delta_count; ++i) {
        const PullDelta *d = &r->deltas[i];
        if (B2_ID_EQUALS(d->body, body))
            return b2Add(d->linear, b2CrossSV(d->angular, anchor));
    }
    return b2Vec2_zero;
}

// Require closing speed both at the solve and before this tick's pulls.
// Count rotation at each contact point, including on the other prop.
static bool hard_contact(const Rigid *r, const b2ContactData *c, const b2ManifoldPoint *pt) {
    if (pt->persisted || pt->totalNormalImpulse <= 0 || pt->normalVelocity > -HIT_SPEED)
        return false;
    if (!r->delta_count)
        return true;
    b2Vec2 a = pull_velocity(r, b2Shape_GetBody(c->shapeIdA), pt->anchorA);
    b2Vec2 b = pull_velocity(r, b2Shape_GetBody(c->shapeIdB), pt->anchorB);
    return pt->normalVelocity - b2Dot(b2Sub(b, a), c->manifold.normal) <= -HIT_SPEED;
}

typedef struct {
    bool incline, slippery;
} Footing;

static b2BodyId footing(const World *w, b2BodyId body, int vy, bool impact_only, Footing *floor) {
    Rigid *r = w->rigid;
    int n = b2Body_GetContactData(body, r->contacts, CONTACTS);
    for (int j = 0; j < n; ++j) {
        const b2ContactData *c = &r->contacts[j];
        bool first = B2_ID_EQUALS(body, b2Shape_GetBody(c->shapeIdA));
        float down = first ? c->manifold.normal.y : -c->manifold.normal.y;
        if (down < 0.5f)
            continue;
        for (int k = 0; k < c->manifold.pointCount; ++k) {
            const b2ManifoldPoint *pt = &c->manifold.points[k];
            bool support = pt->totalNormalImpulse > 0 || (pt->separation < 0.01f && !vy);
            if (impact_only ? hard_contact(r, c, pt) : support) {
                b2ShapeId other = first ? c->shapeIdB : c->shapeIdA;
                if (floor) {
                    floor->incline = down < 1 && down >= 0.7f;
                    uint64_t flags = b2Shape_GetUserMaterial(other);
                    b2Pos point =
                        b2OffsetPos(b2Body_GetWorldCenter(body), first ? pt->anchorA : pt->anchorB);
                    b2Vec2 normal = first ? c->manifold.normal : b2Neg(c->manifold.normal);
                    floor->slippery =
                        (flags & SLIPPERY) ||
                        (w->mat->slippery && slippery_point(w, point, normal, flags & TERRAIN));
                }
                return b2Shape_GetBody(other);
            }
        }
    }
    return b2_nullBodyId;
}

// Match the speed underfoot through each substep, even as friction or water
// slows the prop. A horizontal motor leaves walls and vertical motion free.
static b2JointId ride(Rigid *r, int slot, b2BodyId support, float speed) {
    // Kicks, blasts and other players' grips can launch a rider.
    if (b2LengthSquared(r->launches[slot]) > 0)
        return b2_nullJointId;
    for (int i = 0; i < r->pull_count; ++i)
        if (grip_player(r->pulls[i]) == slot)
            return b2_nullJointId;

    b2BodyId body = r->state.players[slot];
    b2MoverJointDef def = b2DefaultMoverJointDef();
    def.base.bodyIdA = support;
    def.base.bodyIdB = body;
    def.base.collideConnected = true;
    // The joint uses center velocities. Add the contribution from rotation.
    def.linearVelocity.x = speed - b2Body_GetLinearVelocity(support).x;
    // Allow one tick of acceleration in the first substep after a drag impulse.
    def.maxVelocityForce.x =
        b2Body_GetMass(body) * HZ * SUBSTEPS * PLAYER_ACCELERATION * speed_unit;
    return b2CreateMoverJoint(r->solver, &def);
}

static b2Vec2 support_velocity(b2BodyId body, b2BodyId support) {
    if (B2_IS_NULL(support) || b2Body_GetType(support) != b2_dynamicBody)
        return b2Vec2_zero;
    b2Pos feet = b2Body_GetPosition(body);
    feet.y += 0.5f * PLAYER_H / SCALE;
    return b2Body_GetWorldPointVelocity(support, feet);
}

SupportMotion rigid_support(const World *w, int slot) {
    const Player *p = &w->players[slot];
    if (!w->rigid || !p->spawned || !p->grounded || p->flying)
        return (SupportMotion){0};
    b2BodyId body = w->rigid->state.players[slot];
    if (B2_IS_NULL(body))
        return (SupportMotion){0};
    b2Vec2 v = support_velocity(body, footing(w, body, p->vy, false, NULL));
    // A rotating edge can move faster than the solver's center speed limit.
    int vx = (int)roundf(b2ClampFloat(v.x / speed_unit, -PLAYER_MAX_SPEED, PLAYER_MAX_SPEED));
    return (SupportMotion){vx || roundf(v.y / speed_unit) != 0, vx};
}

static void drive(World *w, const Frame *frame, b2Vec2 forces[PLAYERS], b2JointId rides[PLAYERS]) {
    for (int i = 0; i < PLAYERS; ++i) {
        b2BodyId body = w->rigid->state.players[i];
        if (B2_IS_NULL(body))
            continue;
        Player *p = &w->players[i];
        // This tick's edits may have removed last tick's support.
        Footing floor = {0};
        b2BodyId support = p->grounded ? footing(w, body, p->vy, false, &floor) : b2_nullBodyId;
        p->grounded = B2_IS_NON_NULL(support);
        p->slippery_support = floor.slippery;
        float speed = support_velocity(body, support).x;
        Input in = frame->slots[i];
        PlayerMotion m = player_control(w, i, in, (int)roundf(speed / speed_unit));
        w->rigid->sliding[i] = m.slippery;
        float mass = b2Body_GetMass(body);
        b2Vec2 v = b2Body_GetLinearVelocity(body);
        b2Vec2 target = {m.vx * speed_unit, m.vy * speed_unit};
        // Keep walking forces on the player so they can push against a ledge
        // on the same prop. On a static incline the motor also holds an
        // idle player against gravity without adding friction to walls.
        bool standing = floor.incline && !m.vx && b2Body_GetType(support) == b2_staticBody;
        if ((speed || standing) && !p->flying && !m.jump && !m.slippery &&
            !(in.controls & (WALK_LEFT | WALK_RIGHT)))
            rides[i] = ride(w->rigid, i, support, speed);
        if (B2_IS_NON_NULL(rides[i]))
            target.x = v.x;
        if (m.jump) {
            b2Body_ApplyLinearImpulseToCenter(body, (b2Vec2){0, mass * (target.y - v.y)}, true);
            v.y = target.y;
        }
        // Subtract the solver's gravity contribution. The motor is bounded
        // before contacts, so the solve can impart arbitrary additional motion.
        target.y -= PLAYER_GRAVITY * speed_unit;
        forces[i] = b2MulSV(mass * HZ, b2Sub(target, v));
        b2Vec2 launch = w->rigid->launches[i];
        bool launched = b2LengthSquared(launch) > 0;
        if (launched)
            b2Body_ApplyLinearImpulseToCenter(body, b2MulSV(mass, launch), true);
        // Box2D sweeps bullets against ordinary dynamic bodies. Reserve
        // this for fast motion so a resting player can be hit by a fast prop.
        b2Body_SetBullet(body, launched || abs(m.vy) > PLAYER_SPEED || abs(m.vx) > PLAYER_SPEED);
    }
}

static bool finish_players(World *w, const b2BodyId impacts[PLAYERS]) {
    Rigid *r = w->rigid;
    for (int i = 0; i < PLAYERS; ++i) {
        b2BodyId body = r->state.players[i];
        if (B2_IS_NULL(body))
            continue;
        Player *p = &w->players[i];
        b2Vec2 v = b2Body_GetLinearVelocity(body);
        int incoming = p->vy;
        p->vx = (int)roundf(v.x / speed_unit);
        p->vy = (int)roundf(v.y / speed_unit);
        if (b2Body_GetContactCapacity(body) > CONTACTS)
            return false;
        Footing floor = {0};
        p->grounded = B2_IS_NON_NULL(footing(w, body, p->vy, false, &floor));
        p->slippery_support = floor.slippery;
        if (player_finish(p, w, B2_IS_NON_NULL(impacts[i]) ? incoming : 0)) {
            r->landings[i] = impacts[i];
            DamageEvent event = {.kind = DAMAGE_FALL,
                                 .slot = i,
                                 .source_slot = -1,
                                 .x = p->x / SUBCELL + PLAYER_W / 2,
                                 .y = p->y / SUBCELL + PLAYER_H - 1};
            if (!emit(w, event, NULL, -1))
                return false;
        }
    }
    return true;
}

// Shared velocity change in m/s. Bias the radial push upward so a blast
// at ground level lifts its targets clear of the floor.
static b2Vec2 blast_velocity(b2Pos center, b2BodyId body, int reach) {
    b2Pos at = b2Body_GetWorldCenter(body);
    b2Vec2 offset = {(at.x - center.x) * SCALE, (at.y - center.y) * SCALE};
    float distance = b2Length(offset);
    if (distance >= reach)
        return b2Vec2_zero;
    float speed = 52.f * (reach - distance) / reach;
    b2Vec2 delta = b2MulSV(speed / fmaxf(1, distance), offset);
    delta.y -= speed * 0.4f;
    return delta;
}

static bool cut_blast_terrain(World *w, int cx, int cy, BlastCut cut) {
    int left = b2MaxInt(0, cx - cut.radius), top = b2MaxInt(0, cy - cut.radius);
    int right = b2MinInt(ROOM_W - 1, cx + cut.radius);
    int bottom = b2MinInt(ROOM_H - 1, cy + cut.radius);
    if (left > right || top > bottom)
        return true;
    // The cut uses one flood entry per selected rectangle cell. Its circular
    // mask fits in the unused tail of that same scratch buffer.
    enum { SIDE = 2 * MAX_BLAST_REACH + 1 };
    _Static_assert(2 * SIDE * SIDE <= CELLS, "blast mask must fit beside flood scratch");
    int width = right - left + 1, height = bottom - top + 1;
    uint8_t *mask = (uint8_t *)(w->component + width * height);
    for (int y = top; y <= bottom; ++y)
        for (int x = left; x <= right; ++x) {
            int dx = x - cx, dy = y - cy;
            mask[(y - top) * width + x - left] = dx * dx + dy * dy <= cut.radius * cut.radius;
        }
    PropCut disk = {.area = {w->origin.x + left, w->origin.y + top, width, height},
                    .mask = mask,
                    .mask_size = width * height,
                    .shards = cut.shards,
                    .fallback = cut.fallback};
    return rigid_cut_into_prop(w, &disk);
}

static bool explode(World *w, Piece *bomb) {
    Rigid *r = w->rigid;
    b2Pos center = b2Body_GetWorldCenter(bomb->body);
    int cx = (int)floorf(center.x * SCALE), cy = (int)floorf(center.y * SCALE);
    r->flashes[r->next_flash++ % FLASHES] = (Flash){cx, cy, w->tick};

    // The regular repair pass retires the empty shell and releases any grip.
    // Edits earlier in this tick already debited any missing pixels.
    for (int i = 0; i < bomb->width * bomb->height; ++i)
        w->transfers.removed += bomb->mask[i] != AIR;
    memset(bomb->mask, AIR, bomb->width * bomb->height);
    bomb->dirty = true;
    // Walk each mask once. An inverse raster pass could deliver the same
    // blast twice when a handler leaves a rotated pixel intact.
    if ((w->damage.props & (1u << DAMAGE_BLAST)) && !cut_disk(w, cx, cy, bomb->radius, bomb))
        return false;
    sim_crater(w, cx, cy, bomb->radius);
    uint64_t seed = seed_event(w->seeds.blast, w->tick, bomb->id);
    particle_blast(w, &r->state.drops, cx, cy, bomb->blast_reach,
                   seed_event(w->seeds.scatter, w->tick, bomb->id));

    // Detach the surviving terrain before the impulse so new shards launch too.
    if (bomb->cut.radius && !cut_blast_terrain(w, cx, cy, bomb->cut))
        return false;

    // Fragments inherit this change in velocity when the crater is repaired.
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (p == bomb || anchored(p) || !b2Body_IsEnabled(p->body))
            continue;
        b2Vec2 delta = blast_velocity(center, p->body, bomb->blast_reach);
        if (b2LengthSquared(delta) == 0)
            continue;
        // Rotate up to 12 degrees either way while preserving impulse strength.
        int degrees = (int)(seed_word(seed, p->id) % 25) - 12;
        delta = b2RotateVector(b2MakeRot(degrees * 0.01745329252f), delta);
        b2Body_ApplyLinearImpulseToCenter(p->body, b2MulSV(b2Body_GetMass(p->body), delta), true);
    }
    // Apply after computing motor forces so steering cannot cancel the blast.
    for (int i = 0; i < PLAYERS; ++i) {
        b2BodyId body = r->state.players[i];
        if (B2_IS_NON_NULL(body))
            r->launches[i] = b2Add(r->launches[i], blast_velocity(center, body, bomb->blast_reach));
    }
    return true;
}

bool rigid_prepare(World *w, const Frame *frame) {
    if (!sync_players(w))
        return false;
    if (!w->rigid)
        return true;
    memset(w->rigid->launches, 0, sizeof w->rigid->launches);
    memset(w->rigid->landings, 0, sizeof w->rigid->landings);
    w->rigid->pull_count = 0;
    w->rigid->delta_count = 0;
    // Stable ID order. A resting bomb ticks even while its solver body sleeps.
    // Newly detached terrain has no fuse.
    int count = w->rigid->state.count;
    for (int i = 0; i < count; ++i) {
        Piece *p = w->rigid->pieces[i];
        if (p->fuse && b2Body_IsEnabled(p->body) && --p->fuse == 0) {
            if (!queue_event(w, p->instance, true, 0))
                return false;
            if (!explode(w, p))
                return false;
            p->instance = 0; // The repair pass must not also report a fracture.
        }
    }
    if (!burn(w))
        return false;
    // Check repaired masks once per simulated second, before restamping coverage.
    if (!repair(w, BEFORE_STEP, w->tick && w->tick % HZ == 0))
        return false;
    manipulate(w, frame);
    return true;
}

static void kick_piece(const World *w, const Piece *p, int slot, int side) {
    // Reference the default box mass and cap the speed gain for small fragments.
    float area = DEFAULT_RADIUS * DEFAULT_RADIUS;
    float reference_mass = b2Body_GetMass(p->body) * area / fmaxf(p->pixels, area / 2);
    b2Vec2 velocity = {14 * side, -6};
    b2Body_ApplyLinearImpulseToCenter(p->body, b2MulSV(reference_mass, velocity), true);

    uint64_t key = ((uint64_t)p->id << 32) | (unsigned)slot;
    uint64_t sample = seed_event(w->seeds.kick, w->tick, key);
    unsigned choice = sample >> 60;
    float spin = (0.75f + (choice & 7) * 0.125f) * fminf(1, DEFAULT_RADIUS / sqrtf(p->pixels));
    if (choice & 8)
        spin = -spin;
    b2Body_SetAngularVelocity(p->body, b2Body_GetAngularVelocity(p->body) + spin);
}

static bool kick_player(World *w, int slot, int side, int x, int y, bool *hit) {
    for (int i = 0; i < PLAYERS; ++i) {
        Player *target = &w->players[i];
        if (i == slot || B2_IS_NULL(w->rigid->state.players[i]))
            continue;
        if (side * (target->x - w->players[slot].x) < 0)
            continue;
        PropRect b = player_bounds(target);
        if (x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height) {
            // Launch well beyond a jump's range while keeping a level landing safe.
            b2Vec2 velocity = {32 * side, -14};
            w->rigid->launches[i] = b2Add(w->rigid->launches[i], velocity);
            *hit = true;
            DamageEvent event = {
                .kind = DAMAGE_KICK, .slot = i, .source_slot = slot, .x = x, .y = y};
            return emit(w, event, NULL, -1);
        }
    }
    return true;
}

bool rigid_kick(World *w, int slot, bool facing_left) {
    enum {
        REACH = 7,
        ABOVE_FEET = PLAYER_H - 1,
        BELOW_FEET = 3,
        KICK_ROWS = ABOVE_FEET + BELOW_FEET + 1,
        KICK_SPRAY_LIMIT = 3
    };
    typedef struct {
        int x, y;
        Drop launch;
    } KickSpray;
    if (!w->rigid || B2_IS_NULL(w->rigid->state.players[slot]))
        return true;
    const Player *p = &w->players[slot];
    int side = facing_left ? -1 : 1;
    int edge = facing_left ? p->x / SUBCELL - 1 : (p->x + SUBCELL - 1) / SUBCELL + PLAYER_W;
    int feet = (p->y + PLAYER_H * SUBCELL - 1) / SUBCELL;
    // Players can share the kicker's leading column without extending past it.
    bool hit = false;
    for (int y = feet; y >= feet - ABOVE_FEET; --y) {
        if (!kick_player(w, slot, side, edge - side, y, &hit))
            return false;
        if (hit)
            return true;
    }

    KickSpray loose[KICK_SPRAY_LIMIT];
    int count = 0;
    bool blocked[KICK_ROWS] = {0};
    // Search nearest columns first, starting just below the feet. Terrain blocks its row.
    // A prop or player takes priority over spray even with loose material in front.
    for (int d = 0; d < REACH; ++d) {
        int x = edge + d * side;
        if ((unsigned)x >= ROOM_W)
            break;
        int lowest = feet;
        // Reach down over an open ledge, keeping the floor between the foot and any cell below it.
        for (; lowest < feet + BELOW_FEET; ++lowest) {
            uint8_t cell = sim_at(w, x, lowest);
            if (material_solid(w->mat, cell))
                break;
        }
        for (int row = 0; row < KICK_ROWS; ++row) {
            int y = feet + BELOW_FEET - row;
            if ((unsigned)y >= ROOM_H || blocked[row])
                continue;
            int pos = y * ROOM_W + x;
            uint8_t cell = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if (material_solid(w->mat, cell)) {
                if (y <= lowest && w->mat->cells[cell].hit) {
                    sim_write(w, x, y, w->mat->cells[cell].hit);
                    ++w->transfers.converted;
                }
                blocked[row] = true;
                continue;
            }
            if (y > lowest)
                continue;
            int code = blocking_code(w->rigid, pos) - 1;
            if (code >= 0) {
                Piece *target = w->rigid->pieces[code / PIXELS];
                if (!anchored(target))
                    kick_piece(w, target, slot, side);
                DamageEvent event = {.kind = DAMAGE_KICK, .source_slot = slot, .x = x, .y = y};
                return emit(w, event, target, code % PIXELS) &&
                       (!target->dirty || repair(w, BEFORE_STEP, false));
            }
            if (!kick_player(w, slot, side, x, y, &hit))
                return false;
            if (hit)
                return true;
            if (count == KICK_SPRAY_LIMIT ||
                (!material_powder(w->mat, cell) && !material_liquid(w->mat, cell)))
                continue;
            Drop launch = {.x = x, .y = y - 1, .vx = side, .vy = -1};
            if (sim_at_for(w, x, y - 1, cell) != AIR) {
                // A steep sand face can shed grains into the air in front of it.
                if (!material_powder(w->mat, cell) || sim_at_for(w, x - side, y, cell) != AIR)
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
    for (int i = 0; i < count; ++i) {
        KickSpray spray = loose[i];
        if (!particle_eject(w, &w->rigid->state.drops, spray.x, spray.y, spray.launch)) {
            log_write(LOG_ERROR, "Cannot kick loose material into the particle queue");
            return false;
        }
    }
    return true;
}

bool rigid_particle(World *w, uint8_t material, int x, int y, int vx, int vy) {
    if (!w->rigid || (unsigned)x >= ROOM_W || (unsigned)y >= ROOM_H || sim_blocked(w, x, y) ||
        w->activity.wait[sim_tile(x, y)] || sim_marked(&w->excluded, sim_tile(x, y)))
        return false;
    Drop drop = {.material = material, .x = x, .y = y, .vx = vx, .vy = vy};
    return particle_spawn(w, &w->rigid->state.drops, drop);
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

static void write_arrow(uint8_t data[ARROW_BYTES], Arrow a) {
    frame_put(data, body_key(a.body), 8);
    data[8] = a.flags;
}

static uint64_t shape_key(b2ShapeId shape) {
    return b2StoreShapeId(shape) & ~UINT64_C(0xffff0000);
}

// A contact can sit just outside the shape or on a shared corner. Pick
// the nearest surviving center, breaking ties in local row-major order.
static int contact_pixel(const Piece *p, b2Vec2 offset) {
    b2Pos point = b2OffsetPos(b2Body_GetWorldCenter(p->body), offset);
    b2Vec2 local = b2Body_GetLocalPoint(p->body, point);
    int best = -1;
    float distance = 0;
    for (int i = 0; i < p->width * p->height; ++i) {
        if (!p->mask[i])
            continue;
        float d = b2LengthSquared(b2Sub(local_center(p, i), local));
        if (best < 0 || d < distance) {
            best = i;
            distance = d;
        }
    }
    return best;
}

bool rigid_damage(World *w, DamageEvent event, bool positioned) {
    if (event.kind != DAMAGE_MANUAL || !event.name || event.slot < -1 || event.slot >= PLAYERS ||
        (positioned && ((unsigned)event.x >= ROOM_W || (unsigned)event.y >= ROOM_H)))
        return false;
    if (!w->damage.emit)
        return true;
    if (event.slot >= 0) {
        const Player *p = &w->players[event.slot];
        if (!p->spawned)
            return true;
        if (!positioned) {
            event.x = p->x / SUBCELL + PLAYER_W / 2;
            event.y = p->y / SUBCELL + PLAYER_H / 2;
        }
        return emit(w, event, NULL, -1);
    }
    Rigid *r = w->rigid;
    for (int i = 0; r && i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (event.instance ? p->instance != event.instance : p->id != event.piece)
            continue;
        int local;
        if (positioned) {
            PixelTransform pose = pixel_transform(b2Body_GetTransform(p->body));
            // Inverse raster arithmetic assumes a point near the rotated mask.
            PixelBounds b = pixel_bounds(p, pose);
            local = event.x < b.left || event.x > b.right || event.y < b.top || event.y > b.bottom
                        ? -1
                        : local_pixel(pose, p->width, p->height, event.x, event.y);
        } else {
            local = contact_pixel(p, b2Vec2_zero);
            if (local < 0)
                return true;
            Origin at = pixel_cell(p, local);
            event.x = at.x;
            event.y = at.y;
        }
        return emit(w, event, p, local);
    }
    return true;
}

static void hash_contact(RigidStats *out, unsigned piece, const b2ContactData *contact) {
    const b2Manifold *m = &contact->manifold;
    uint64_t h = sim_mix(out->contacts, piece);
    h = sim_mix(h, shape_key(contact->shapeIdA));
    h = sim_mix(h, shape_key(contact->shapeIdB));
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
    }
    out->points += m->pointCount;
    out->contacts = h;
}

static bool contacts(World *w, bool collect_hits) {
    bool prop_hits = w->damage.props & (1u << DAMAGE_IMPACT);
    collect_hits &= prop_hits || (w->damage.players & (1u << DAMAGE_IMPACT));
    Rigid *r = w->rigid;
    RigidStats *out = &r->stats;
    bool hash_state = w->hash_state;
    if (hash_state) {
        out->contacts = out->impulses = 0;
        out->points = 0;
    }
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (!b2Body_IsEnabled(p->body))
            continue;
        if (b2Body_GetContactCapacity(p->body) > CONTACTS) {
            log_write(LOG_ERROR, "Rigid piece %u exceeded %d contact candidates", p->id, CONTACTS);
            return false;
        }
        if (!collect_hits && !hash_state)
            continue;
        int n = b2Body_GetContactData(p->body, r->contacts, CONTACTS);
        for (int j = 0; j < n; ++j) {
            const b2ContactData *c = &r->contacts[j];
            if (hash_state)
                hash_contact(out, p->id, c);
            if (!collect_hits)
                continue;
            const b2Manifold *m = &c->manifold;
            bool first = B2_ID_EQUALS(p->body, b2Shape_GetBody(c->shapeIdA));
            b2BodyId other = b2Shape_GetBody(first ? c->shapeIdB : c->shapeIdA);
            int slot = 0;
            while (slot < PLAYERS && !B2_ID_EQUALS(other, r->state.players[slot]))
                ++slot;
            if (!prop_hits && slot == PLAYERS)
                continue;
            for (int k = 0; k < m->pointCount; ++k) {
                const b2ManifoldPoint *pt = &m->points[k];
                // Only new contacts can strike. A drag can sustain a large
                // impulse against the same wall. Keep the strongest point
                // across fixtures so a flat face loses just one pixel.
                if (pt->totalNormalImpulse <= p->strikes[slot].impulse)
                    continue;
                b2Vec2 anchor = first ? pt->anchorA : pt->anchorB;
                bool landing = slot < PLAYERS && B2_ID_EQUALS(p->body, r->landings[slot]);
                if (!landing && !hard_contact(r, c, pt))
                    continue;
                if (slot < PLAYERS && !landing) {
                    // A player jumping into a stationary or sliding prop isn't a prop strike.
                    b2Vec2 v = b2Add(p->velocity, b2CrossSV(p->omega, anchor));
                    v = b2Sub(v, pull_velocity(r, p->body, anchor));
                    if (b2Dot(v, m->normal) * (first ? 1 : -1) < HIT_SPEED)
                        continue;
                }
                p->strikes[slot].impulse = pt->totalNormalImpulse;
                p->strikes[slot].pixel = contact_pixel(p, anchor);
                // One point at the hard-contact threshold, another per 6 m/s.
                float strength = 1 + (-pt->normalVelocity - HIT_SPEED) / 6;
                p->strikes[slot].strength = b2ClampFloat(strength, 1, UINT8_MAX);
            }
        }
    }
    return true;
}

bool rigid_detach(World *w) {
    bool had_solver = w->rigid != NULL;
    int before = had_solver ? w->rigid->state.count : 0;
    sim_clear_visits(w);
    // Every detachable neighbor is already in the same flood. Transferring
    // its cells cannot disconnect another island or enqueue another search.
    w->support.detaching = true;
    for (int i = 0; i < TILE_WORDS; ++i) {
        WorkSet *tiles = &w->support.tiles.words[i];
        while (*tiles) {
            int t = i * 64 + work_pop(tiles);
            for (int y = 0; y < TILE; ++y) {
                WorkSet seeds = w->support.seeds[t][y] & w->rows.solid[t][y];
                w->support.seeds[t][y] = 0;
                if (!seeds || support_closed(w, t))
                    continue;
                while (seeds) {
                    int x = work_pop(&seeds);
                    int pos = (t / COLS * TILE + y) * ROOM_W + t % COLS * TILE + x;
                    uint8_t c = w->cells[t][y * TILE + x];
                    if (!w->visited[pos] && w->mat->props[c].detach_min_pixels &&
                        !detach_island(w, pos, c))
                        return false;
                }
            }
        }
    }
    w->support.detaching = w->support.pending = false;
    if (!w->rigid)
        return true;
    bool released = release_arrows(w->rigid);
    if (!released && w->rigid->state.count == before)
        return true;
    stamp(w, RESTORE);
    if (!had_solver)
        terrain(w); // A first solver needs its tile bodies before a checkpoint.
    return !released || contacts(w, false);
}

static bool restamp_after_removal(World *w) {
    for (int i = 0; i < TILE_WORDS; ++i)
        w->last_props.words[i] |= w->prop_tiles.words[i];
    stamp(w, RESTORE);
    return contacts(w, false);
}

static bool tmp_in_area(const World *w, const Piece *p, const TileSet *active) {
    b2WorldTransform pose = b2Body_GetTransform(p->body);
    for (int local = 0; local < p->width * p->height; ++local) {
        if (!p->mask[local])
            continue;
        b2Pos point = b2TransformWorldPoint(pose, local_center(p, local));
        int x = (int)floorf(point.x * SCALE), y = (int)floorf(point.y * SCALE);
        if ((unsigned)x < ROOM_W && (unsigned)y < ROOM_H) {
            int tile = sim_tile(x, y);
            if (sim_marked(active, tile) && !w->activity.wait[tile] &&
                !sim_marked(&w->excluded, tile))
                return true;
        }
    }
    return false;
}

bool rigid_expire_tmp(World *w, const TileSet *active) {
    Rigid *r = w->rigid;
    if (!r)
        return true;
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (p->tmp_since && !tmp_in_area(w, p, active))
            discard_piece(w, i);
    }
    return !compact_pieces(r) || restamp_after_removal(w);
}

bool rigid_impacts(World *w) {
    Rigid *r = w->rigid;
    bool restamp = release_arrows(r) || r->arrow_props_added;
    r->arrow_props_added = false;
    bool damaged = false;
    bool prop_hits = w->damage.props & (1u << DAMAGE_IMPACT);
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (!b2Body_IsEnabled(p->body))
            continue;
        for (int slot = 0; prop_hits && slot <= PLAYERS; ++slot) {
            if (p->strikes[slot].impulse <= 0)
                continue;
            DamageEvent event = {.kind = DAMAGE_IMPACT,
                                 .amount = p->strikes[slot].strength,
                                 .source_slot = slot < PLAYERS ? slot : -1};
            if (!emit(w, event, p, p->strikes[slot].pixel))
                return false;
        }
        damaged |= p->dirty;
    }
    // Fracture destroys old contacts. Hash only the contacts that a checkpoint
    // can reconstruct, without applying any damage again.
    if (!damaged) {
        if (restamp) {
            stamp(w, RESTORE);
            return contacts(w, false);
        }
        return true;
    }
    if (!repair(w, RESTORE, false) || !contacts(w, false))
        return false;
    for (int slot = 0; slot < PLAYERS; ++slot)
        if (w->players[slot].grounded && B2_IS_NON_NULL(r->state.players[slot])) {
            Player *p = &w->players[slot];
            Footing floor = {0};
            p->grounded = B2_IS_NON_NULL(footing(w, r->state.players[slot], p->vy, false, &floor));
            p->slippery_support = floor.slippery;
        }
    return true;
}

// A submerged sand bed blocks a sample just like a tank wall. Grains
// resting on the prop itself still contribute to its load.
static uint8_t support_at(const World *w, int x, int y) {
    uint8_t cell = sim_at(w, x, y);
    return material_powder(w->mat, cell) && terrain_at(w->rigid, x, y) ? BARRIER : cell;
}

// The mask displaces the liquid inside it. Estimate immersion from the
// water at both ends of each horizontal run. A wall hides one sample.
static int buoyant_sides(const World *w, uint8_t left, uint8_t right) {
    if (material_solid(w->mat, left))
        left = right;
    if (material_solid(w->mat, right))
        right = left;
    return material_buoyant(w->mat, left) + material_buoyant(w->mat, right);
}

static bool covers(const Rigid *r, int index, int pos) {
    return pos < CELLS && r->map[pos] && (r->map[pos] - 1) / PIXELS == index;
}

// Treat a gap between runs as displaced volume only where this piece
// also has a floor beneath it. Each vertical stack bears on one face.
typedef struct {
    int left, right, lift;
    bool light;
} Span;

// A one-row change in draft raises the free surface much farther in a
// narrow tank. Estimate the available width beside the waterline.
static int clearance(const World *w, int x, int y, int step) {
    enum { WATERLINE_RANGE = 128 };
    int n = 0;
    for (; n < WATERLINE_RANGE; ++n) {
        uint8_t c = support_at(w, x + n * step, y);
        if (material_solid(w->mat, c))
            break;
    }
    return n;
}

static void column(const World *w, Support *s, const Span rows[], int top, int x, int y) {
    for (int j = y - 1; j >= 0; --j) {
        uint8_t c = sim_at(w, x, j);
        bool enclosed = j >= top && x > rows[j].left && x < rows[j].right;
        if (!enclosed && !material_powder(w->mat, c)) {
            s->light_above += material_light(w->mat, c);
            s->dense_above += material_buoyant(w->mat, c);
            break;
        }
        if (c != AIR && !material_powder(w->mat, c) && !material_liquid(w->mat, c))
            break;
        if (enclosed) {
            ++s->volume;
            s->wet += rows[j].lift;
            s->wet_moment += rows[j].lift * (2 * x + 1);
        }
        // A load unit is one tenth of a density-100 cell. A continuous
        // light liquid layer can circulate through the recess.
        int load = (w->mat->cells[c].density + 5) / 10;
        if (rows[j].light && material_light(w->mat, c))
            load = 0;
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
        s.outside_liquid |= material_liquid(w->mat, a) || material_liquid(w->mat, b);
        int lift = 5 * buoyant_sides(w, a, b);
        if (lift && !s.clearance)
            s.clearance = clearance(w, left - 1, y, -1) + clearance(w, right + 1, y, 1);
        rows[y] = (Span){left, right, lift, material_light(w->mat, a) || material_light(w->mat, b)};
        if (material_light(w->mat, a) && material_light(w->mat, b))
            s.light_sides += next - start;
        for (; start < next; ++start) {
            int pos = r->touched[start], x = pos % ROOM_W;
            s.moment += 2 * x + 1;
            s.wet += lift;
            s.wet_moment += lift * (2 * x + 1);
            if (y && !covers(r, index, pos - ROOM_W))
                column(w, &s, rows, top, x, y);
            if (!covers(r, index, pos + ROOM_W)) {
                ++s.bottom;
                uint8_t c = support_at(w, x, y + 1);
                s.outside_liquid |= material_liquid(w->mat, c);
                s.dense_below += material_buoyant(w->mat, c);
                s.supported += material_buoyant(w->mat, c) || material_solid(w->mat, c) ||
                               (c == AIR && material_buoyant(w->mat, sim_at(w, x, y + 2)));
            }
        }
    }
    return s;
}

typedef struct {
    WorkerJob job;
    const World *world;
    int first, end, stride;
} SupportTask;

static void sample_support(void *context) {
    SupportTask *task = context;
    Rigid *r = task->world->rigid;
    for (int i = task->first; i < task->end; i += task->stride) {
        const Piece *p = r->pieces[i];
        if (!p->background && p->first < p->end && b2Body_IsEnabled(p->body))
            r->supports[i % SUPPORT_BATCH] = measure_support(task->world, i, p->first, p->end);
    }
}

// The pre-step stamp groups foreground samples by piece. Interleave pieces
// across threads so that a cluster of large masks shares the work.
static int sample_batch(const World *w, int first) {
    Rigid *r = w->rigid;
    if (!w->workers || r->foreground < PARALLEL_SUPPORT_PIXELS ||
        r->state.count - first < PARALLEL_SUPPORT_PIECES)
        return first;
    int end = b2MinInt(first + SUPPORT_BATCH, r->state.count);
    int threads = workers_count(w->workers);
    SupportTask tasks[WORKERS_MAX];
    tasks[0] = (SupportTask){.world = w, .first = first, .end = end, .stride = threads};
    for (int j = 1; j < threads; ++j) {
        tasks[j] = tasks[0];
        tasks[j].first += j;
        workers_submit(w->workers, &tasks[j].job, sample_support, &tasks[j]);
    }
    sample_support(&tasks[0]);
    for (int j = 1; j < threads; ++j)
        workers_wait(&tasks[j].job);
    return end;
}

// Apply the forces and wake bodies in solver order. Read a complete batch
// before reusing its slots. Measure a small final group inline.
static void buoyancy(const World *w) {
    Rigid *r = w->rigid;
    int measured = 0;
    for (int i = 0; i < r->state.count; ++i) {
        if (i == measured)
            measured = sample_batch(w, i);
        Piece *p = r->pieces[i];
        if (p->background || p->first == p->end || !b2Body_IsEnabled(p->body))
            continue;
        Support s =
            i < measured ? r->supports[i % SUPPORT_BATCH] : measure_support(w, i, p->first, p->end);
        // A partial bath can cover the deck before the whole piece is
        // submerged. Liquid in a recess doesn't count as exposed above.
        p->immersed = (s.dense_above || s.light_above) && s.outside_liquid;
        p->surrounding = AIR;
        if (s.wet == 10 * s.volume && s.dense_above == s.bottom)
            p->surrounding = 1;
        else if (s.light_sides == s.area && s.light_above == s.bottom)
            p->surrounding = 2;
        b2BodyId body = p->body;
        if (!w->mat->cells[p->material].floating) {
            // A dense shell displaces liquid and experiences drag, but never
            // balances on the surface or between liquid layers.
            float fraction = fminf(1, (s.wet + 10 * s.light_sides) / (10.f * s.area));
            if (fraction && b2Body_IsAwake(body)) {
                float drag = 4.f * fraction;
                b2Vec2 v = b2Body_GetLinearVelocity(body);
                b2Body_ApplyForceToCenter(body, b2MulSV(-drag * b2Body_GetMass(body), v), false);
                b2Body_ApplyTorque(body,
                                   -drag * b2Body_GetRotationalInertia(body) *
                                       b2Body_GetAngularVelocity(body),
                                   false);
            }
            continue;
        }
        // A receding pool can still coat both ends of a rising piece.
        int limit = 10LL * s.volume * s.supported / s.bottom;
        int wet = s.wet < limit ? s.wet : limit;
        int net = wet - s.load;
        int weight = (20 * s.area + 1) / 3;
        bool supported = s.dense_below * 2 > s.bottom;
        bool surface = supported && s.dense_above * 2 < s.bottom;
        bool interface = supported && s.light_above && s.wet < 10 * s.volume;
        // The waterline is only resolved to one row. Within that precision,
        // cancel gravity and damp residual motion instead of alternating
        // between two raster poses on successive solves.
        int tolerance = 8 * s.bottom;
        if (s.clearance)
            tolerance += 5 * s.bottom * s.bottom / s.clearance;
        bool floating = interface || (surface && abs(net - weight) <= tolerance);
        int draft = floating ? weight : net;
        int torque = s.wet_moment - s.load_moment - (s.wet - s.load) * s.moment / s.area;
        if (floating && abs(torque) <= 2 * s.bottom * s.bottom)
            torque = 0;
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
        if (surface || s.light_above)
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
    int x = pos % ROOM_W, y = pos / ROOM_W;
    const Piece *p = r->pieces[code / PIXELS];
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
    uint64_t sample = seed_event(w->seeds.splash, w->tick, sim_cell_key(w, x, y));
    float transfer = 0.7f + 0.1f * (float)(sample >> 62);
    float push = transfer * (0.7f * v.x + side * 0.5f * fabsf(v.y));
    float lift = transfer * (fabsf(v.y) + 0.5f * fabsf(v.x));
    int vx = side * (int)roundf(b2ClampFloat(fabsf(push), 1, 6));
    int vy = -(int)roundf(fminf(7, 1 + lift));
    // Look just outside the new silhouette, never across another body or
    // terrain. Reserve each launch site once, even on a broad flat impact.
    for (int offset = 0; offset <= abs(vx) + 1; ++offset) {
        int a = x + side * offset, b = y - 1;
        if ((unsigned)a >= ROOM_W || sim_blocked(w, a, b) ||
            w->cells[sim_tile(a, b)][sim_index(a, b)] != AIR)
            break;
        int owner = foreground_code(r, b * ROOM_W + a);
        if (owner && (owner - 1) / PIXELS != code / PIXELS)
            break;
        if (owner || offset < abs(vx) / 2)
            continue;
        if (w->visited[b * ROOM_W + a])
            break;
        sim_visit(w, b * ROOM_W + a, 1);
        Drop d = {.x = a, .y = b, .vx = vx, .vy = vy};
        return particle_eject(w, &r->state.drops, x, y, d);
    }
    return true;
}

// Use the old masks along the route. A second prop can push a shelf
// upward and finish in the space its load has already crossed.
static bool cargo_blocked(const World *w, int index, int x, int y, uint8_t c) {
    bool powder = material_powder(w->mat, c);
    if (sim_blocked(w, x, y) || w->activity.wait[sim_tile(x, y)] ||
        (powder && player_occupies(w->players, x, y)))
        return true;
    int old = w->rigid->old_map[y * ROOM_W + x] - 1;
    if (old >= 0 && old / PIXELS != index &&
        (powder || !w->rigid->pieces[old / PIXELS]->background))
        return true;
    uint8_t cell = sim_unit(w, x, y).material;
    return cell && !material_liquid(w->mat, cell) && !material_powder(w->mat, cell);
}

// Check intermediate cells in crossing order, including both sides of
// an exact corner. The caller checks the destination against final poses.
static bool cargo_path(const World *w, int index, int x, int y, int dx, int dy, uint8_t c) {
    int ax = abs(dx), ay = abs(dy);
    int sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1;
    int i = 0, j = 0;
    while (i < ax || j < ay) {
        int a = (2 * i + 1) * ay, b = (2 * j + 1) * ax;
        if (a == b &&
            (cargo_blocked(w, index, x + sx, y, c) || cargo_blocked(w, index, x, y + sy, c)))
            return false;
        if (a <= b) {
            x += sx;
            ++i;
        }
        if (b <= a) {
            y += sy;
            ++j;
        }
        if ((i < ax || j < ay) && cargo_blocked(w, index, x, y, c))
            return false;
    }
    return true;
}

// Move one contiguous column, keeping all units in the grid. An obstructed
// stack stays put for ordinary pressure and impact handling.
static void carry_stack(World *w, int index, int x, int floor, int dx, int dy) {
    Rigid *r = w->rigid;
    const Piece *p = r->pieces[index];
    int top = floor;
    while (top > 0 && !sim_blocked(w, x, top - 1)) {
        int y = top - 1, pos = y * ROOM_W + x;
        uint8_t c = sim_unit(w, x, y).material;
        bool liquid = material_liquid(w->mat, c);
        if (!material_powder(w->mat, c) && (!liquid || p->background))
            break;
        // Liquid surrounding a submerged piece circulates into its wake.
        if (liquid && p->immersed)
            break;
        int old = r->old_map[pos];
        if (old && (!liquid || !r->pieces[(old - 1) / PIXELS]->background))
            break;
        if (w->visited[pos])
            break;
        --top;
    }
    for (int y = top; y < floor; ++y) {
        uint8_t c = sim_unit(w, x, y).material;
        uint8_t dest = sim_at_for(w, x + dx, y + dy, c);
        bool overlap = !dx && y + dy >= top && y + dy < floor;
        if ((dest != AIR && (!overlap || dest == BARRIER)) ||
            !cargo_path(w, index, x, y, dx, dy, c))
            return;
    }
    // Copy the leading end first when source and destination overlap.
    for (int i = 0; i < floor - top; ++i) {
        int y = dy > 0 ? floor - 1 - i : top + i;
        int pos = y * ROOM_W + x;
        r->impact[pos / 64] &= ~(UINT64_C(1) << (pos % 64));
        sim_put(w, x + dx, y + dy, sim_unit(w, x, y));
        sim_write(w, x, y, AIR);
        sim_visit(w, pos + dy * ROOM_W + dx, 1);
    }
}

// Project a local pixel center with the same precision as pixel_bounds.
// Subtract one fixed-point unit so half-cell translations agree with the
// half-open intervals in local_pixel. Return -1 outside the room.
static int previous_cell(PixelTransform t, int width, int local) {
    enum { UNIT = 2 * ROT_Q };
    int u = 2 * (local % width) + 1, v = 2 * (local / width) + 1;
    int x = t.ox * (UNIT / PIXEL_Q) + t.c * u - t.s * v - 1;
    int y = t.oy * (UNIT / PIXEL_Q) + t.s * u + t.c * v - 1;
    if ((unsigned)x >= ROOM_W * UNIT || (unsigned)y >= ROOM_H * UNIT)
        return -1;
    return y / UNIT * ROOM_W + x / UNIT;
}

// A rotating wall can cross a whole column without a matching floor pixel.
// Keep units that still fit in their pocket, and move only those overtaken
// by the shell. A swept hit on either kind must not launch spray outside.
static void carry_enclosed(World *w, int index, PixelTransform old, PixelTransform now) {
    Rigid *r = w->rigid;
    Piece *p = r->pieces[index];
    int label[PIXELS];
    if (!label_cavities(p->mask, p->width, p->height, label)) {
        p->open_mask = true;
        return;
    }

    // Link empty sites per pocket, bottom row first. A rotated unit square
    // can sample at most two grid centers. Index zero ends each list.
    struct {
        int pos, next;
    } sites[2 * PIXELS + 1];
    int first[PIXELS + 1] = {0}, count = 0;
    PixelBounds bounds = pixel_bounds(p, now);
    for (int y = b2MaxInt(0, bounds.top); y <= bounds.bottom && y < ROOM_H; ++y)
        for (int x = b2MinInt(ROOM_W - 1, bounds.right); x >= bounds.left && x >= 0; --x) {
            int k = local_pixel(now, p->width, p->height, x, y);
            if (k < 0 || label[k] <= 0 || sim_at(w, x, y) != AIR)
                continue;
            int pocket = label[k];
            assert(count < 2 * PIXELS);
            sites[++count].pos = y * ROOM_W + x;
            sites[count].next = first[pocket];
            first[pocket] = count;
        }

    bounds = pixel_bounds(p, old);
    for (int y = b2MaxInt(0, bounds.top); y <= bounds.bottom && y < ROOM_H; ++y)
        for (int x = b2MaxInt(0, bounds.left); x <= bounds.right && x < ROOM_W; ++x) {
            int k = local_pixel(old, p->width, p->height, x, y);
            if (k < 0 || label[k] <= 0)
                continue;
            int pos = y * ROOM_W + x, pocket = label[k];
            CellUnit unit = sim_unit(w, x, y);
            uint8_t c = unit.material;
            if (w->visited[pos] || (!material_liquid(w->mat, c) && !material_powder(w->mat, c)) ||
                cargo_blocked(w, index, x, y, c))
                continue;
            r->impact[pos / 64] &= ~(UINT64_C(1) << (pos % 64));
            int dest = local_pixel(now, p->width, p->height, x, y);
            if (dest >= 0 && label[dest] == pocket) {
                sim_visit(w, pos, 1);
                continue;
            }
            int site = first[pocket];
            if (!site)
                continue;
            int q = sites[site].pos, a = q % ROOM_W, b = q / ROOM_W;
            if (sim_at_for(w, a, b, c) != AIR || !cargo_path(w, index, x, y, a - x, b - y, c))
                continue;
            first[pocket] = sites[site].next;
            sim_put(w, a, b, unit);
            sim_write(w, x, y, AIR);
            sim_visit(w, q, 1);
        }
}

// Match each upward-facing pixel to the same local pixel before the solve.
// Rotation can skip or duplicate a sample. Only exact matches can transfer
// a stack, and marking arrivals prevents a second ride in the same tick.
static void carry_cargo(World *w) {
    Rigid *r = w->rigid;
    sim_clear_visits(w);
    for (int i = 0; i < r->state.count; ++i) {
        const Piece *p = r->pieces[i];
        // A falling container can outrun its contents. Check sealed pockets
        // even when no unit was resting directly on a support pixel.
        bool pockets = may_have_pockets(p);
        if ((!p->loaded && !pockets) || !b2Body_IsEnabled(p->body))
            continue;
        PixelTransform old = pixel_transform(p->previous);
        PixelTransform now = pixel_transform(b2Body_GetTransform(p->body));
        if (old.ox == now.ox && old.oy == now.oy && old.c == now.c && old.s == now.s)
            continue;
        if (pockets)
            carry_enclosed(w, i, old, now);
        if (!p->loaded)
            continue;
        // Start at the leading edge so a neighboring column can move
        // into the vacated space without pushing or copying its contents.
        PixelBounds bounds = pixel_bounds(p, now);
        int left = b2MaxInt(0, bounds.left), right = b2MinInt(ROOM_W - 1, bounds.right);
        int top = b2MaxInt(1, bounds.top), bottom = b2MinInt(ROOM_H - 1, bounds.bottom);
        for (int col = left; col <= right; ++col) {
            int x = now.ox > old.ox ? right - (col - left) : col;
            for (int row = top; row <= bottom; ++row) {
                int y = now.oy > old.oy ? bottom - (row - top) : row;
                int pos = y * ROOM_W + x;
                if (!covers(r, i, pos) || covers(r, i, pos - ROOM_W))
                    continue;
                int from = previous_cell(old, p->width, (r->map[pos] - 1) % PIXELS);
                if (from < 0 || from == pos || r->old_map[from] != r->map[pos])
                    continue;
                int a = from % ROOM_W, b = from / ROOM_W;
                carry_stack(w, i, a, b, x - a, y - b);
            }
        }
    }
}

static bool displace(World *w) {
    Rigid *r = w->rigid;
    Particles *drops = &r->state.drops;
    int start = drops->count;
    carry_cargo(w);
    if (r->hits) {
        sim_clear_visits(w);
        for (int i = 0; i < r->hits; i += 2) {
            int pos = w->component[i];
            WorkSet bit = UINT64_C(1) << (pos % 64);
            if ((r->impact[pos / 64] & bit) && !splash(w, pos, w->component[i + 1] - 1))
                return false;
            r->impact[pos / 64] &= ~bit;
        }
        r->hits = 0;
    }
    int end = drops->count;
    // Only the final mask needs space. The rest of a submerged sweep
    // leaves liquid in place. Relocation can now reuse the impact scratch.
    sim_clear_visits(w);
    for (int i = 0; i < r->blocking; ++i) {
        int pos = r->touched[i], x = pos % ROOM_W, y = pos / ROOM_W;
        if (sim_blocked(w, x, y))
            continue;
        uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
        if ((material_powder(w->mat, c) || (i < r->foreground && material_liquid(w->mat, c))) &&
            !particle_displace(w, drops, x, y))
            return false;
    }
    // A player can move into falling grains between grid sweeps. Leave
    // supported sand to the solver, including small overlaps at the feet.
    for (int i = 0; i < PLAYERS; ++i) {
        if (B2_IS_NULL(r->state.players[i]))
            continue;
        PropRect b = player_bounds(&w->players[i]);
        for (int y = b.y; y < b.y + b.height; ++y)
            for (int x = b.x; x < b.x + b.width; ++x)
                if (material_powder(w->mat, w->cells[sim_tile(x, y)][sim_index(x, y)]) &&
                    !sim_blocked(w, x, y) && !terrain_at(r, x, y) &&
                    player_occupies(w->players, x, y) && !particle_displace(w, drops, x, y))
                    return false;
    }
    // Displacement can raise the waterline around the impact. Follow only
    // that new rise, with lift bounded by the speed of this splash.
    for (int i = start; i < end; ++i) {
        Drop *d = &drops->items[i];
        int limit = d->y + d->vy;
        while (d->y > limit &&
               material_pool(w->mat, sim_at(w, d->x, d->y)) == material_pool(w->mat, d->material)) {
            uint8_t above = sim_at(w, d->x, d->y - 1);
            if (above != AIR && material_pool(w->mat, above) != material_pool(w->mat, d->material))
                break;
            --d->y;
        }
        if (d->y > limit && sim_at(w, d->x, d->y - 1) == AIR)
            --d->y;
    }
    return true;
}

// A filled notch can overflow. Push through at most three cells of matching
// liquid. A plugged or submerged outlet keeps its unit for a later attempt.
static bool drip(World *w, int x, int y, uint8_t liquid) {
    uint8_t cell = sim_at(w, x, y);
    if (cell == AIR) {
        sim_write(w, x, y, liquid);
        return true;
    }
    if (cell != liquid)
        return false;
    static const int dx[] = {0, -1, 1}, dy[] = {-1, 0, 0};
    for (int d = 0; d < 3; ++d)
        for (int i = 1; i <= 3; ++i) {
            int a = x + i * dx[d], b = y + i * dy[d];
            cell = sim_at(w, a, b);
            if (cell == AIR) {
                sim_write(w, a, b, liquid);
                return true;
            }
            if (cell != liquid)
                break;
        }
    return false;
}

// Only missing shell pixels along the cut face can drip. The tapered
// corners were never part of the shell, and the far side of a split moves independently.
static void leak(World *w, Piece *p) {
    uint64_t sample = seed_event(w->seeds.leak, w->tick, p->id);
    int released = 0, area = p->width * p->height;
    for (int local = 0; local < area; ++local) {
        if (p->mask[local] || seed_word(sample, local) % LEAK_INTERVAL)
            continue;
        if (!p->mask[area * (2 + p->baked) + local])
            continue;
        int near[4];
        neighbors(local, p->width, near);
        bool edge = false;
        for (int d = 0; d < 4; ++d)
            if (near[d] >= 0 && near[d] < area && p->mask[near[d]])
                edge = true;
        if (!edge)
            continue;
        b2Pos point = b2Body_GetWorldPoint(p->body, local_center(p, local));
        int x = (int)floorf(point.x * SCALE), y = (int)floorf(point.y * SCALE);
        if (!drip(w, x, y, p->liquid))
            continue;
        --p->volume;
        if (!p->volume || ++released == LEAK_LIMIT)
            return;
    }
}

// Only request dynamic CCD for a prop that could hit a player this tick.
// Include the player's own maximum travel on top of the prop's swept bounds.
static bool near_player(const World *w, const Piece *piece) {
    b2Pos center = b2Body_GetWorldCenter(piece->body);
    int range = sweep_radius(piece) + MAX_SPEED * SCALE / HZ + 1;
    for (int i = 0; i < PLAYERS; ++i) {
        if (B2_IS_NULL(w->rigid->state.players[i]))
            continue;
        const Player *p = &w->players[i];
        float dx = center.x * SCALE - p->x / SUBCELL - PLAYER_W / 2;
        float dy = center.y * SCALE - p->y / SUBCELL - PLAYER_H / 2;
        if (fabsf(dx) <= range + PLAYER_W / 2 && fabsf(dy) <= range + PLAYER_H / 2)
            return true;
    }
    return false;
}

// Box2D sweeps a bullet against the final pose of a non-bullet. When
// both objects move quickly they can cross before that sweep. Refresh
// contact pairs during the tick if their swept bounds can meet.
static int contact_steps(const Rigid *r, b2BodyId body, float spin) {
    b2AABB box = b2Body_ComputeBounds(body);
    b2Vec2 size = b2Sub(box.upperBound, box.lowerBound);
    float rotation = fabsf(spin) * b2Length(size);
    b2Vec2 velocity = b2Body_GetLinearVelocity(body);
    int steps = 1;
    for (int i = 0; i < PLAYERS; ++i) {
        b2BodyId other = r->state.players[i];
        if (B2_IS_NULL(other))
            continue;
        b2Vec2 v = b2Body_GetLinearVelocity(other);
        if (b2LengthSquared(v) < 1)
            continue;
        float travel = (b2Length(b2Sub(velocity, v)) + rotation) / HZ;
        b2AABB player = b2Body_ComputeBounds(other);
        if (box.upperBound.x + travel < player.lowerBound.x ||
            box.upperBound.y + travel < player.lowerBound.y ||
            player.upperBound.x + travel < box.lowerBound.x ||
            player.upperBound.y + travel < box.lowerBound.y)
            continue;
        // Aim for at most a quarter of a character width between checks.
        while (steps < 16 && travel * SCALE > steps * PLAYER_W * 0.25f)
            steps *= 2;
    }
    return steps;
}

// A push from below can start a resting shelf moving during the solve.
// Let its grains move before stamping either piece. A restore before
// the next refit must likewise give the swept mask priority here.
static void release_cargo(World *w, int pos, Piece *p) {
    int x = pos % ROOM_W, y = pos / ROOM_W - 1;
    if (y < 0)
        return;
    uint8_t c = sim_unit(w, x, y).material;
    bool powder = material_powder(w->mat, c);
    p->loaded |= powder || (!p->background && !p->immersed && material_liquid(w->mat, c));
    if (!powder || !w->rigid->state.terrain[sim_tile(x, y)].cargo_hash)
        return;
    b2BodyId body = p->body;
    if (supports_sand(body))
        return;
    int group = cargo_group(body);
    for (; y >= 0 && !sim_blocked(w, x, y); --y) {
        int t = sim_tile(x, y);
        Terrain *tile = &w->rigid->state.terrain[t];
        if (!tile->cargo_hash || w->component[t * TILE * TILE + sim_index(x, y)] != group)
            break;
        tile->solid[y % TILE] &= ~(UINT64_C(1) << (x % TILE));
        tile->dirty = true;
    }
}

static bool launch_arrows(World *w, const Frame *frame, unsigned external);
static bool sweep_arrows(World *w, bool station);

// For example, cold steel only reacts with water and brine. The raster
// bounds include the one-cell halo, even across a tile seam.
static bool reactive_shell(const World *w, Piece *p) {
    if (!w->mat->cells[p->material].reactive || !b2Body_IsEnabled(p->body))
        return false;
    static const uint8_t cold[PIXELS] = {0};
    if (!w->mat->props[p->material].liquid_only ||
        memcmp(pixel_ages(p), cold, p->width * p->height))
        return true;
    PixelBounds b = pixel_bounds(p, pixel_transform(b2Body_GetTransform(p->body)));
    TileRect area = sim_rect(b.left, b.top, b.right, b.bottom);
    for (int y = area.top; y < area.bottom; ++y)
        for (int x = area.left; x < area.right; ++x)
            if (w->tiles[y * COLS + x].kinds)
                return true;
    return false;
}

// Grid sources have already acted. Under rotation, use the first exposed
// raster sample of each local pixel so it cannot cool or react twice.
static void react_props(World *w) {
    Rigid *r = w->rigid;
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (!reactive_shell(w, p))
            continue;
        WorkSet seen[PIXELS / 64] = {0};
        for (int j = p->first; j < p->end; ++j) {
            int pos = r->touched[j], k = (r->map[pos] - 1) % PIXELS;
            int x = pos % ROOM_W, y = pos / ROOM_W;
            if (p->mask[k] != p->material || sim_blocked(w, x, y) || sim_unit(w, x, y).material ||
                (seen[k / 64] >> (k % 64) & 1))
                continue;
            work_add(&seen[k / 64], k % 64);
            sim_react_prop(w, x, y, p->material, pixel_ages(p) + k);
        }
    }
}

bool rigid_step(World *w, const Frame *frame, unsigned external, bool station) {
    // Reactions change the mask immediately. Rebuild colliders together
    // with impacts so detached roots first move on the next active tick.
    react_props(w);
    Rigid *r = w->rigid;
    State *s = &r->state;
    int existing = s->drops.count;
    release_arrows(r);
    uint64_t start = b2GetTicks();
    terrain(w);
    r->stats.build_ms += b2GetMilliseconds(start);
    if (!launch_arrows(w, frame, external))
        return false;
    for (int i = 0; i < s->arrows; ++i) {
        Arrow *a = &s->flight[i];
        a->previous = b2Body_GetPosition(a->body);
        a->velocity = b2Body_GetLinearVelocity(a->body);
    }
    b2Vec2 forces[PLAYERS] = {0};
    b2JointId rides[PLAYERS] = {0};
    drive(w, frame, forces, rides);
    for (int i = 0; i < r->pull_count; ++i) {
        Grip g = r->pulls[i];
        b2BodyId body = s->players[grip_player(g)];
        pull(r, body, player_anchor(g), g, false, false);
        b2Body_SetBullet(body, true);
    }
    int steps = 1;
    bool leaking = false;
    bool impacts_enabled = (w->damage.players | w->damage.props) & (1u << DAMAGE_IMPACT);
    bool check_landings = impacts_enabled || (w->damage.players & (1u << DAMAGE_FALL));
    for (int i = 0; i < s->count; ++i) {
        Piece *p = r->pieces[i];
        p->loaded = false;
        if (!b2Body_IsEnabled(p->body))
            continue;
        if (!anchored(p))
            check_grip(w, p->body);
        leaking |= p->volume && p->revision;
        p->previous = b2Body_GetTransform(p->body);
        p->velocity = b2Body_GetLinearVelocity(p->body);
        p->omega = b2Body_GetAngularVelocity(p->body);
        if (!p->background && !anchored(p)) {
            bool fast =
                (b2LengthSquared(p->velocity) > 16 || fabsf(p->omega) > 2) && near_player(w, p);
            b2Body_SetBullet(p->body, fast);
            if (fast)
                steps = b2MaxInt(steps, contact_steps(r, p->body, p->omega));
        }
        if (impacts_enabled)
            memset(p->strikes, 0, sizeof p->strikes);
    }
    // Restoring a solver snapshot clears callbacks. Bind the current grid
    // here as worlds can also move between tick boundaries.
    if (w->mat->slippery) {
        b2World_SetPreSolveCallback(r->solver, floor_seam, NULL, w);
        b2World_SetPointFrictionCallback(r->solver, contact_friction, w);
    }
    // Small islands rarely cover the cost of waking the pool. A split
    // frontier already uses these threads for independent grids.
    Workers *workers = w->workers;
    if (workers && b2World_GetAwakeBodyCount(r->solver) < PARALLEL_BODIES)
        workers = NULL;
    b2World_SetWorkerCount(r->solver, workers_count(workers));
    b2BodyId impacts[PLAYERS] = {0};
    for (int step = 0; step < steps; ++step) {
        // Each world step clears forces. Impulses and controls run only once.
        buoyancy(w);
        for (int i = 0; i < PLAYERS; ++i)
            if (forces[i].x || forces[i].y)
                b2Body_ApplyForceToCenter(s->players[i], forces[i], true);
        start = b2GetTicks();
        r->workers = workers;
        r->task_count = 0;
        b2World_Step(r->solver, 1.0f / (steps * HZ), b2MaxInt(1, SUBSTEPS / steps));
        r->workers = NULL;
        r->stats.step_ms += b2GetMilliseconds(start);
        // A hard landing may already be a resting contact by the final solve.
        for (int i = 0; check_landings && i < PLAYERS; ++i)
            if (B2_IS_NON_NULL(s->players[i]) && w->players[i].vy >= PLAYER_HARD_LANDING &&
                B2_IS_NULL(impacts[i]))
                impacts[i] = footing(w, s->players[i], w->players[i].vy, true, NULL);
        if (step + 1 < steps && !contacts(w, true))
            return false;
    }
    for (int i = 0; i < PLAYERS; ++i)
        if (B2_IS_NON_NULL(rides[i]))
            b2DestroyJoint(rides[i]);
    sim_clear_blocks(&r->old_blocks, r->old_map, sizeof *r->old_map);
    for (int i = 0; i < r->blocking; ++i) {
        int pos = r->touched[i];
        sim_touch(&r->old_blocks, pos);
        // A reaction may have replaced this sample with loose material.
        int code = r->map[pos] - 1;
        Piece *p = r->pieces[code / PIXELS];
        if (p->mask[code % PIXELS]) {
            r->old_map[pos] = code + 1;
            release_cargo(w, pos, p);
        }
    }
    // Use all final poses for displacement and particle landings. Sample
    // immersion and damage only after the displaced liquid has settled.
    for (int i = 0; i < PLAYERS; ++i) {
        if (B2_IS_NULL(s->players[i]))
            continue;
        b2Pos at = b2Body_GetPosition(s->players[i]);
        w->players[i].x = position(at.x, PLAYER_W, ROOM_W);
        w->players[i].y = position(at.y, PLAYER_H, ROOM_H);
    }
    stamp(w, FINAL_POSE);
    if (!displace(w)) {
        log_write(LOG_ERROR, "Cannot displace material with %d airborne particles", s->drops.count);
        return false;
    }
    particle_step(w, &s->drops, existing);
    if (leaking)
        for (int i = 0; i < s->count; ++i) {
            Piece *p = r->pieces[i];
            if (p->volume && p->revision && b2Body_IsEnabled(p->body))
                leak(w, p);
        }
    // Grid reactions and the sweep can ignite wood after the first quench.
    // Use the final waterline after displacement for these contacts.
    quench(w);
    heat_grid(w);
    if (!finish_players(w, impacts) || !contacts(w, true))
        return false;
    if (!(w->damage.players & (1u << DAMAGE_IMPACT)))
        return sweep_arrows(w, station);
    for (int i = 0; i < s->count; ++i) {
        Piece *p = r->pieces[i];
        if (!b2Body_IsEnabled(p->body))
            continue;
        for (int slot = 0; slot < PLAYERS; ++slot) {
            if (p->strikes[slot].impulse <= 0 || B2_ID_EQUALS(p->body, r->landings[slot]))
                continue;
            Origin hit = pixel_cell(p, p->strikes[slot].pixel);
            DamageEvent event = {.kind = DAMAGE_IMPACT,
                                 .slot = slot,
                                 .source_slot = -1,
                                 .source_piece = p->id,
                                 .source_instance = p->instance,
                                 .x = hit.x,
                                 .y = hit.y};
            if (!emit(w, event, NULL, -1))
                return false;
        }
    }
    return sweep_arrows(w, station);
}

static bool land_arrow(World *w, b2WorldTransform pose, int x, int y, bool fixed, bool burning) {
    const PropDef *def = prop_projectile(w->textures, burning);
    if (!def)
        return true;
    if (!reserve_pieces(w->rigid, 1))
        return false;
    PropRect bounds;
    Piece *p = rigid_make_prop(def, 0, 0, 0, &bounds);
    if (!p)
        return false;
    register_piece(w->rigid, p);
    p->tmp_since = w->tick;
    if (fixed && def->attach) {
        p->anchor = y * ROOM_W + x + 1;
        sim_mark(&w->rigid->anchor_tiles, sim_tile(x, y));
    }
    create(w, p, pose, b2Vec2_zero, 0);
    w->rigid->arrow_props_added = true;
    w->transfers.added += p->pixels;
    return true;
}

static bool arrow_hits_prop(World *w, DamageEvent event, bool *hit) {
    Rigid *r = w->rigid;
    bool burning = event.burning;
    int code = blocking_code(r, event.y * ROOM_W + event.x) - 1;
    if (code < 0)
        return true;
    Piece *p = r->pieces[code / PIXELS];
    int local = code % PIXELS;
    if (!p->mask[local])
        return true;
    *hit = !p->background;
    if (*hit && !emit(w, event, p, local))
        return false;
    if (p->fuse) {
        if (burning || !p->background)
            p->fuse = 1;
    } else if (p->background) {
        if (burning)
            ignite(w, p, local);
    } else {
        // Ignite adjacent wood when the target was chipped, otherwise ignite the hit.
        if (burning && p->mask[local])
            ignite(w, p, local);
        else if (burning) {
            int near[4];
            neighbors(local, p->width, near);
            for (int d = 0; d < 4; ++d)
                if ((unsigned)near[d] < (unsigned)(p->width * p->height))
                    ignite(w, p, near[d]);
        }
    }
    return true;
}

static int arrow_cell(int units) {
    return units / PIXEL_Q - (units % PIXEL_Q < 0);
}

typedef enum { ARROW_FLYING, ARROW_SPENT, ARROW_FAILED } ArrowResult;

// Visit every cell entered by the tip, in order. At a shared corner enter
// the diagonal cell directly. A closed edge consumes the projectile.
static ArrowResult sweep_arrow(World *w, Arrow a, int width, int height) {
    b2Pos end = b2Body_GetPosition(a.body);
    int unit_x = (int)floorf(a.previous.x * SCALE * PIXEL_Q);
    int unit_y = (int)floorf(a.previous.y * SCALE * PIXEL_Q);
    int end_x = (int)floorf(end.x * SCALE * PIXEL_Q);
    int end_y = (int)floorf(end.y * SCALE * PIXEL_Q);
    int x = arrow_cell(unit_x), y = arrow_cell(unit_y);
    int last_x = arrow_cell(end_x), last_y = arrow_cell(end_y);
    int sx = end_x < unit_x ? -1 : 1, sy = end_y < unit_y ? -1 : 1;
    int dx = abs(end_x - unit_x), dy = abs(end_y - unit_y);
    int to_x = sx < 0 ? unit_x % PIXEL_Q : PIXEL_Q - unit_x % PIXEL_Q;
    int to_y = sy < 0 ? unit_y % PIXEL_Q : PIXEL_Q - unit_y % PIXEL_Q;
    bool burning = a.flags & ARROW_BURNING;
    int owner = a.flags & ~ARROW_BURNING;
    float entry = 0;
    for (;;) {
        if ((unsigned)x >= (unsigned)width || (unsigned)y >= (unsigned)height ||
            sim_blocked(w, x, y) || w->activity.wait[sim_tile(x, y)])
            return ARROW_SPENT;
        uint8_t cell = w->cells[sim_tile(x, y)][sim_index(x, y)];
        bool fixed = material_solid(w->mat, cell) || material_powder(w->mat, cell);
        if (burning && !fixed && w->mat->cells[cell].burn)
            sim_ignite_fuel(w, x, y);
        DamageEvent event = {
            .kind = DAMAGE_ARROW, .x = x, .y = y, .source_slot = owner, .burning = burning};
        if (fixed && w->mat->cells[cell].hit) {
            sim_write(w, x, y, w->mat->cells[cell].hit);
            ++w->transfers.converted;
            return ARROW_SPENT;
        }
        bool hit = fixed;
        if (!fixed && !arrow_hits_prop(w, event, &hit))
            return ARROW_FAILED;
        for (int i = 0; i < PLAYERS && !hit; ++i) {
            Player *p = &w->players[i];
            if (i != owner && player_covers(p, x, y)) {
                if (burning)
                    p->burning = true;
                event.slot = i;
                if (!emit(w, event, NULL, -1))
                    return ARROW_FAILED;
                hit = true;
            }
        }
        if (hit) {
            b2Pos tip = b2LerpPos(a.previous, end, entry);
            // Keep the tip just inside the struck pixel, including on grid edges.
            const float inset = 1.f / PIXEL_Q;
            tip.x = b2ClampFloat(tip.x, (x + inset) / SCALE, (x + 1 - inset) / SCALE);
            tip.y = b2ClampFloat(tip.y, (y + inset) / SCALE, (y + 1 - inset) / SCALE);
            b2Vec2 v = b2Lerp(a.velocity, b2Body_GetLinearVelocity(a.body), entry);
            if (!land_arrow(w, arrow_pose(tip, v), x, y, fixed, burning))
                return ARROW_FAILED;
            if (fixed && burning)
                sim_ignite_fuel(w, x, y);
            return ARROW_SPENT;
        }
        if (x == last_x && y == last_y)
            return ARROW_FLYING;
        int next_x = x == last_x ? INT_MAX : to_x * dy;
        int next_y = y == last_y ? INT_MAX : to_y * dx;
        if (next_x <= next_y) {
            entry = (float)to_x / dx;
            x += sx;
            to_x += PIXEL_Q;
        }
        if (next_y <= next_x) {
            entry = (float)to_y / dy;
            y += sy;
            to_y += PIXEL_Q;
        }
    }
}

static bool sweep_arrows(World *w, bool station) {
    State *state = &w->rigid->state;
    int width = station ? STATION_W : ROOM_W, height = station ? STATION_H : ROOM_H;
    int kept = 0;
    for (int i = 0; i < state->arrows; ++i) {
        Arrow a = state->flight[i];
        ArrowResult result = sweep_arrow(w, a, width, height);
        if (result == ARROW_FAILED)
            return false;
        if (result == ARROW_FLYING)
            state->flight[kept++] = a;
        else
            b2DestroyBody(a.body);
    }
    state->arrows = kept;
    return true;
}

static bool create_flight(Rigid *r, b2Pos tip, b2Vec2 velocity, uint8_t flags) {
    // The solver supplies gravity and motion. The tip sweep resolves gameplay
    // collisions, including loose sand and background props without contacts.
    b2BodyDef def = b2DefaultBodyDef();
    def.type = b2_dynamicBody;
    def.position = tip;
    def.linearVelocity = velocity;
    def.enableSleep = false;
    def.motionLocks.angularZ = true;
    b2BodyId body = b2CreateBody(r->solver, &def);
    if (B2_IS_NULL(body))
        return false;
    b2Body_SetMassData(body, (b2MassData){.mass = 1});
    r->state.flight[r->state.arrows++] = (Arrow){.body = body, .flags = flags};
    return true;
}

static bool launch_arrows(World *w, const Frame *frame, unsigned external) {
    Rigid *r = w->rigid;
    uint64_t seed = seed_word(w->seeds.arrow, w->tick);
    for (int i = 0; i < PLAYERS && r->state.arrows < ARROW_LIMIT; ++i) {
        Input in = frame->slots[i];
        const Player *p = &w->players[i];
        if ((external & (1u << i)) || !p->spawned ||
            (in.op != SHOOT_ARROW && in.op != SHOOT_FIRE_ARROW))
            continue;
        const PropDef *def = prop_projectile(w->textures, in.op == SHOOT_FIRE_ARROW);
        if (!def || !def->speed)
            continue;
        b2Pos tip = {(p->x / (float)SUBCELL + PLAYER_W / 2.f) / SCALE,
                     (p->y / (float)SUBCELL + PLAYER_H / 2.f) / SCALE};
        b2Pos target = {(in.x + .5f) / SCALE, (in.y + .5f) / SCALE};
        b2Vec2 aim = b2SubPos(target, tip);
        if (!b2LengthSquared(aim))
            continue;
        // Add a perpendicular component for up to 1.5 degrees of angular spread.
        int sample = (int)(seed_word(seed, i) % 129) - 64;
        b2Vec2 spread = b2MulSV(sample / 2450.f, b2LeftPerp(aim));
        b2Vec2 velocity =
            b2MulSV(def->speed * (HZ / (float)SCALE), b2Normalize(b2Add(aim, spread)));
        uint8_t flags = i | (def->burning ? ARROW_BURNING : 0);
        if (!create_flight(r, tip, velocity, flags))
            return false;
    }
    return true;
}

static void describe_piece(const Piece *p, bool frozen, PieceInfo *info) {
    b2WorldTransform pose = frozen ? p->previous : b2Body_GetTransform(p->body);
    bool enabled = !frozen && b2Body_IsEnabled(p->body);
    b2Vec2 v = enabled ? b2Body_GetLinearVelocity(p->body) : p->velocity;
    *info = (PieceInfo){p->id,
                        p->pixels,
                        p->revision,
                        pose.p.x * SCALE,
                        pose.p.y * SCALE,
                        pose.q.s,
                        v.x,
                        v.y,
                        enabled ? b2Body_GetAngularVelocity(p->body) : p->omega,
                        !frozen && b2Body_IsAwake(p->body),
                        p->background,
                        anchored(p),
                        p->tmp_since != 0,
                        p->liquid,
                        p->volume,
                        p->texture,
                        p->instance,
                        p->width,
                        p->height,
                        p->material,
                        p->fuse,
                        pose.q.c,
                        enabled,
                        p->damage_group};
}

bool rigid_piece(const World *w, int index, PieceInfo *info) {
    if (!w->rigid || index < 0 || index >= w->rigid->state.count)
        return false;
    describe_piece(w->rigid->pieces[index], false, info);
    return true;
}

bool rigid_set_texture(World *w, unsigned piece_id, TextureId texture) {
    Piece *p = w->rigid ? find_piece(w->rigid, piece_id) : NULL;
    if (!p || !texture || texture_dynamic(texture))
        return false;
    p->texture = texture;
    p->tile = false;
    return true;
}

void rigid_collect_textures(const World *w, TextureSet *used) {
    for (int t = 0; t < TILES; ++t) {
        const MapProps *list = w->pending_props[t];
        if (list)
            for (size_t i = 0; i < list->count; ++i)
                texture_mark(used, list->items[i].piece->texture);
    }
    if (w->rigid)
        for (int i = 0; i < w->rigid->state.count; ++i)
            texture_mark(used, w->rigid->pieces[i]->texture);
}

bool rigid_remap_textures(World *w, const TextureId *remap) {
    Rigid *r = w->rigid;
    if (!r)
        return true;
    for (int i = 0; i < r->state.count; ++i) {
        TextureId id = r->pieces[i]->texture;
        if (id && (!remap[id] || texture_dynamic(remap[id])))
            return false;
    }
    for (int i = 0; i < r->state.count; ++i) {
        Piece *p = r->pieces[i];
        if (p->texture)
            p->texture = remap[p->texture];
    }
    return true;
}

void rigid_accumulate(const World *w, RigidProfile *profile) {
    const RigidStats *stats = &w->rigid->stats;
    profile->builds += stats->builds;
    profile->build_ms += stats->build_ms;
    profile->step_ms += stats->step_ms;
}

void rigid_debug_draw(const World *w, b2DebugDraw *draw) {
    if (w->rigid)
        b2World_Draw(w->rigid->solver, draw);
}

RigidStats rigid_stats(const World *w) {
    const Rigid *r = w->rigid;
    const State *s = &r->state;
    RigidStats stats = r->stats;
    stats.solver = b2World_GetStateHash(r->solver);
    // The touched list preserves the raster order, and each position is assigned once.
    stats.coverage = 0;
    for (int i = 0; i < r->used; ++i) {
        int pos = r->touched[i];
        stats.coverage = sim_mix(sim_mix(stats.coverage, pos), r->map[pos]);
    }
    // Prop diagnostics exclude characters, which have no material masks.
    stats.awake = 0;
    stats.bodies = s->count;
    stats.airborne = s->drops.count;
    stats.particles = particle_digest(&s->drops);
    uint64_t hash = sim_mix(s->next, s->count);
    for (int i = 0; i < s->count; ++i) {
        const Piece *p = r->pieces[i];
        stats.awake += b2Body_IsAwake(p->body);
        hash = sim_mix(hash, p->id);
        hash = sim_mix(hash, body_key(p->body));
        hash = sim_mix(hash, p->revision);
        hash = sim_mix(hash, p->width);
        hash = sim_mix(hash, p->height);
        hash = sim_mix(sim_mix(hash, p->material), p->tags);
        hash =
            sim_mix(hash, p->background | (anchored(p) << 1) | (!b2Body_IsEnabled(p->body) << 2) |
                              p->damage_group << 3 | p->pass_through << 11);
        if (!b2Body_IsEnabled(p->body)) {
            hash = sim_mix(hash, bits(p->velocity.x));
            hash = sim_mix(hash, bits(p->velocity.y));
            hash = sim_mix(hash, bits(p->omega));
        }
        hash = sim_mix(hash, p->draft);
        hash = sim_mix(hash, p->torque);
        if (p->fuse)
            hash = sim_mix(hash, p->fuse | p->radius << 8 | p->blast_reach << 16 |
                                     (uint64_t)p->cut.radius << 24 | (uint64_t)p->cut.shards << 32 |
                                     (uint64_t)p->cut.fallback << 40);
        if (p->liquid)
            hash = sim_mix(hash, p->liquid | (p->volume << 8));
        if (p->rooted || p->resistant || p->circle)
            hash = sim_mix(hash, p->rooted | p->resistant << 1 | p->circle << 2);
        if (p->roller_diameter)
            hash = sim_mix(hash, p->roller_diameter);
        if (p->instance)
            hash = sim_mix(hash, p->instance);
        if (p->liquid) {
            int area = p->width * p->height;
            for (int j = 0; j < area; ++j)
                hash = sim_mix(hash, p->mask[area * (2 + p->baked) + j]);
        }
        if (p->anchor)
            hash = sim_mix(hash, p->anchor);
        if (p->tmp_since)
            hash = sim_mix(hash, p->tmp_since);
        for (int j = 0; j < p->width * p->height; ++j) {
            hash = sim_mix(hash, p->mask[j] | p->mask[p->width * p->height + j] << 8);
            stats.burning += material_flame(w->mat, p->mask[j]);
        }
    }
    stats.masks = hash;
    return stats;
}

uint64_t rigid_digest(const World *w) {
    RigidStats s = rigid_stats(w);
    // Rules tag includes the scalar, single-precision Box2D 3.2.0 build.
    uint64_t h = sim_mix(UINT64_C(0x0302002002), SCALE);
    h = sim_mix(sim_mix(h, SUBSTEPS), s.solver);
    h = sim_mix(h, s.masks);
    h = sim_mix(h, s.contacts);
    h = sim_mix(h, s.impulses);
    h = sim_mix(h, s.particles);
    h = sim_mix(h, s.coverage);
    const State *state = &w->rigid->state;
    for (int i = 0; i < state->arrows; ++i) {
        uint8_t data[ARROW_BYTES];
        write_arrow(data, state->flight[i]);
        h = sim_mix(sim_mix(h, frame_get(data, 8)), data[8]);
    }
    for (int i = 0; i < PLAYERS; ++i) {
        h = sim_mix(h, body_key(w->rigid->state.players[i]));
        Grip g = w->rigid->state.grips[i];
        if (g.id || g.local) {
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
        h = sim_mix(h, tile->cargo_hash);
        for (int y = 0; y < TILE; ++y)
            h = sim_mix(h, tile->solid[y]);
    }
    return h;
}

struct RigidSave {
    uint64_t seed, tick, digest;
    Grid cells, ages;
    ArtGrid wall;
    Input previous[PLAYERS];
    Player players[PLAYERS];
    Transfers transfers;
    State state;
    Activity activity;
    b2WorldId solver;
    int bytes;
    size_t pending;
    uint8_t image[]; // Solver bytes followed by live pieces and pending map props.
};

RigidSave *rigid_save(const World *w) {
    const Rigid *r = w->rigid;
    if (!r || !w->hash_state)
        return NULL;
    int bytes = b2World_GetSnapshot(r->solver, NULL, 0);
    if (bytes <= 0 || (size_t)bytes > SIZE_MAX - sizeof(RigidSave))
        return NULL;
    size_t base = sizeof(RigidSave) + (size_t)bytes;
    for (int i = 0; i < r->state.count; ++i) {
        const Piece *p = r->pieces[i];
        size_t size = piece_bytes(p);
        if (size > SIZE_MAX - base)
            return NULL;
        base += size;
    }
    size_t pending = rigid_encode_pending(w, NULL, SIZE_MAX - base);
    if (!pending)
        return NULL;
    RigidSave *save = malloc(base + pending);
    if (!save)
        return NULL;
    if (b2World_GetSnapshot(r->solver, save->image, bytes) != bytes) {
        free(save);
        return NULL;
    }
    save->solver = r->solver;
    save->bytes = bytes;
    save->pending = pending;
    save->seed = w->seeds.game;
    save->tick = w->tick;
    save->digest = w->digest;
    memcpy(save->cells, w->cells, sizeof w->cells);
    memcpy(save->ages, w->ages, sizeof w->ages);
    art_clone(&save->wall, &w->wall);
    memcpy(save->previous, w->previous, sizeof w->previous);
    memcpy(save->players, w->players, sizeof w->players);
    save->transfers = w->transfers;
    save->state = r->state;
    save->activity = w->activity;
    uint8_t *out = save->image + bytes;
    for (int i = 0; i < r->state.count; ++i) {
        const Piece *p = r->pieces[i];
        size_t size = piece_bytes(p);
        memcpy(out, p, size);
        out += size;
    }
    if (rigid_encode_pending(w, out, pending) != pending) {
        free(save);
        return NULL;
    }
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
    memcpy(w->ages, save->ages, sizeof w->ages);
    memcpy(w->players, save->players, sizeof w->players);
    map_close(w);
    bool ok = sim_restore_assets(w, save->seed, save->tick, save->activity, w->textures);
    w->rigid = r;
    if (!ok)
        return false;
    art_clone(&w->wall, &save->wall);
    memcpy(w->previous, save->previous, sizeof w->previous);
    w->transfers = save->transfers;
    for (int i = 0; i < r->state.count; ++i)
        free(r->pieces[i]);
    memset(r->flashes, 0, sizeof r->flashes);
    r->next_flash = 0;
    r->state = save->state;
    r->state.count = 0;
    const uint8_t *in = save->image + save->bytes;
    while (r->state.count < save->state.count) {
        Piece header;
        memcpy(&header, in, sizeof header);
        size_t size = piece_bytes(&header);
        Piece *p = malloc(size);
        if (!p)
            return false;
        memcpy(p, in, size);
        in += size;
        r->pieces[r->state.count++] = p;
    }
    if (rigid_decode_pending(w, in, save->pending, NULL) != save->pending)
        return false;
    r->stats = (RigidStats){0};
    r->release_arrows = r->arrow_props_added = false;
    stamp(w, RESTORE);
    if (!contacts(w, false))
        return false;
    // sim_resume already hashed the restored cells.
    sim_commit(w, false);
    return w->digest == save->digest;
}

// The solver image has its own version and layout checks. Encode the Pixelfall
// fields separately, excluding handles' process-local world slots and scratch.
// Save the last solved collision rows and their group hashes. Fixed and sand
// rows follow the grid, which may already have changed during displacement.
enum {
    STATE_HEADER = 48,
    TILE_BYTES = 17 + TILE * 8,
    GRIP_BYTES = 10,
    DROP_BYTES = 17,
    PIECE_HEADER = 65,
    PIECE_BACKGROUND = 1,
    PIECE_TMP = 2,
    PIECE_BAKED = 4,
    PIECE_ROOTED = 8,
    PIECE_ARMED = 16,
    PIECE_INSTANCE = 32,
    PIECE_TILED = 64,
    PIECE_PASS_THROUGH = 128,
    PIECE_CIRCLE = 1, // Second flag byte.
    PIECE_RESISTANT = 2,
    PIECE_ROLLER_SHIFT = 2, // Remaining six bits store the diameter.

    INSTANCE_BYTES = 8,
    TMP_TICK_BYTES = 8,
    STATE_BYTES = STATE_HEADER + PLAYERS * (GRIP_BYTES + 8) + TILES * TILE_BYTES
};

// Additional bytes per checkpoint piece. The original material footprint of
// a liquid container distinguishes newly opened holes from empty space.
static int encoded_base(const uint8_t *data) {
    int area = data[24] * data[25];
    bool liquid = !(data[26] & PIECE_ARMED) && data[30];
    return area * (2 + !!(data[26] & PIECE_BAKED)) + (liquid ? area + 2 : 0);
}

static size_t state_size(const Rigid *r) {
    size_t size = STATE_BYTES + r->state.drops.count * DROP_BYTES + r->state.arrows * ARROW_BYTES;
    for (int i = 0; i < r->state.count; ++i) {
        const Piece *p = r->pieces[i];
        size_t bytes = PIECE_HEADER + base_size(p) + art_size(p) +
                       (p->tmp_since ? TMP_TICK_BYTES : 0) + (p->instance ? INSTANCE_BYTES : 0);
        if (bytes > SIZE_MAX - size)
            return 0;
        size += bytes;
    }
    return size;
}

size_t rigid_checkpoint_size(const World *w) {
    const Rigid *r = w->rigid;
    if (!r || !w->tick)
        return 0;
    size_t size = state_size(r);
    int bytes = b2World_GetSnapshot(r->solver, NULL, 0);
    return size && bytes > 0 && size <= SIZE_MAX - bytes ? size + bytes : 0;
}

bool rigid_encode(const World *w, uint8_t *data, size_t size) {
    if (!w->rigid || !w->tick)
        return false;
    const State *s = &w->rigid->state;
    size_t base = state_size(w->rigid);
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
    frame_put(data + 44, s->arrows, 4);
    data += STATE_HEADER;
    for (int i = 0; i < PLAYERS; ++i, data += GRIP_BYTES) {
        Grip g = s->grips[i];
        frame_put(data, g.id, 4);
        frame_put(data + 4, g.local, 2);
        frame_put(data + 6, g.x, 2);
        frame_put(data + 8, g.y, 2);
    }
    for (int i = 0; i < PLAYERS; ++i, data += 8)
        frame_put(data, body_key(s->players[i]), 8);
    for (int i = 0; i < TILES; ++i, data += TILE_BYTES) {
        const Terrain *t = &s->terrain[i];
        frame_put(data, body_key(t->body), 8);
        data[8] = t->dirty;
        frame_put(data + 9 + TILE * 8, t->cargo_hash, 8);
        for (int j = 0; j < TILE; ++j)
            frame_put(data + 9 + j * 8, t->solid[j], 8);
    }
    for (int i = 0; i < s->drops.count; ++i, data += DROP_BYTES) {
        Drop d = s->drops.items[i];
        frame_put(data, d.id, 8);
        frame_put(data + 8, d.x, 2);
        frame_put(data + 10, d.y, 2);
        data[12] = d.vx - INT8_MIN;
        data[13] = d.vy - INT8_MIN;
        data[14] = d.material;
        data[15] = d.retries;
        data[16] = d.age;
    }
    for (int i = 0; i < s->arrows; ++i, data += ARROW_BYTES)
        write_arrow(data, s->flight[i]);
    for (int i = 0; i < s->count; ++i) {
        const Piece *p = w->rigid->pieces[i];
        frame_put(data, body_key(p->body), 8);
        frame_put(data + 8, p->id, 4);
        frame_put(data + 12, p->revision, 4);
        frame_put(data + 16, (int64_t)p->draft - INT32_MIN, 4);
        frame_put(data + 20, (int64_t)p->torque - INT32_MIN, 4);
        data[24] = p->width;
        data[25] = p->height;
        data[26] = (p->background ? PIECE_BACKGROUND : 0) | (p->tmp_since ? PIECE_TMP : 0) |
                   (p->tile ? PIECE_TILED : 0) | (p->baked ? PIECE_BAKED : 0) |
                   (p->rooted ? PIECE_ROOTED : 0) | (p->fuse ? PIECE_ARMED : 0) |
                   (p->instance ? PIECE_INSTANCE : 0) | (p->pass_through ? PIECE_PASS_THROUGH : 0);
        data[27] = (p->circle ? PIECE_CIRCLE : 0) | (p->resistant ? PIECE_RESISTANT : 0) |
                   (p->roller_diameter << PIECE_ROLLER_SHIFT);
        frame_put(data + 28, art_size(p), 2);
        // Timers and reservoirs are mutually exclusive.
        data[30] = p->fuse ? p->fuse : p->liquid;
        if (p->fuse) {
            data[31] = p->radius;
            data[32] = p->blast_reach;
        } else {
            frame_put(data + 31, p->volume, 2);
        }
        bool paused = !b2Body_IsEnabled(p->body);
        frame_put(data + 33, paused ? bits(p->velocity.x) : 0, 4);
        frame_put(data + 37, paused ? bits(p->velocity.y) : 0, 4);
        frame_put(data + 41, paused ? bits(p->omega) : 0, 4);
        frame_put(data + 45, p->anchor, 4);
        frame_put(data + 49, p->texture, 2);
        data[51] = p->damage_group;
        data[52] = p->material;
        frame_put(data + 53, p->tags, 8);
        data[61] = p->terrain;
        data[62] = p->cut.radius;
        data[63] = p->cut.shards;
        data[64] = p->cut.fallback;
        int bytes = base_size(p) + art_size(p);
        memcpy(data + PIECE_HEADER, p->mask, bytes);
        data += PIECE_HEADER + bytes;
        if (p->instance) {
            frame_put(data, p->instance, INSTANCE_BYTES);
            data += INSTANCE_BYTES;
        }
        if (p->tmp_since) {
            frame_put(data, p->tmp_since, TMP_TICK_BYTES);
            data += TMP_TICK_BYTES;
        }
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

static bool valid_contents(const World *w, const Piece *p) {
    if (p->terrain && (!p->baked || !material_solid(w->mat, p->terrain)))
        return false;
    if (p->material > w->mat->count || !material_solid(w->mat, p->material) ||
        (w->mat->tag_count < 64 && p->tags >> w->mat->tag_count))
        return false;
    if (!valid_blast(w->mat, p->fuse, p->radius, p->blast_reach, p->cut))
        return false;
    if (p->circle && (p->width != p->height || p->revision))
        return false;
    if (!valid_rollers(p->roller_diameter, p->width, p->height, p->circle))
        return false;
    if (p->rooted && (p->fuse || (!p->revision && !anchored(p))))
        return false;
    if (p->pass_through && (!p->rooted || !p->background))
        return false;
    if (p->anchor && (p->width != ARROW_W || p->height != ARROW_H || !p->mask[ARROW_TIP]))
        return false;
    if (p->cavity) {
        if (p->background || p->spin || p->fuse || !p->volume ||
            !material_liquid(w->mat, p->liquid) ||
            !cavity_cells(p->mask, p->width, p->height, p->volume, NULL))
            return false;
    } else if (p->liquid) {
        unsigned capacity = frame_get(p->mask + base_size(p) - 2, 2);
        if (!material_liquid(w->mat, p->liquid) || !capacity || p->volume > capacity ||
            (!p->revision && p->volume != capacity))
            return false;
    } else if (p->volume) {
        return false;
    }
    int area = p->width * p->height;
    for (int i = 0; i < area; ++i) {
        if (p->baked) {
            uint8_t ink = p->mask[2 * area + i];
            if (ink && !texture_is_paint(ink) && !(p->terrain && ink <= PATTERN_LINE))
                return false;
        }
        if (p->liquid && !p->cavity) {
            uint8_t original = p->mask[area * (2 + p->baked) + i];
            if ((original && original != p->material) || (!original && p->mask[i]) ||
                (!p->revision && original && !p->mask[i]))
                return false;
        }
    }
    return true;
}

// An anchor can be loaded before the neighboring tile under its mask. Save
// the generated piece itself so restore never calls the game's generator.
enum { PENDING_SIZE = 8, PENDING_HEADER = 31 };
_Static_assert(TILES <= UINT16_MAX, "pending tile index must fit");

size_t rigid_encode_pending(const World *w, uint8_t *out, size_t capacity) {
    if (capacity < PENDING_SIZE)
        return 0;
    size_t size = PENDING_SIZE;
    for (int t = 0; t < TILES; ++t) {
        const MapProps *list = w->pending_props[t];
        if (!list)
            continue;
        for (size_t i = 0; i < list->count; ++i) {
            const MapProp *prop = &list->items[i];
            const Piece *p = prop->piece;
            size_t bytes = PENDING_HEADER + base_size(p);
            if (bytes > capacity - size)
                return 0;
            if (out) {
                uint8_t *record = out + size;
                frame_put(record, t, 2);
                frame_put(record + 2, prop->bounds.x + PROP_MAX_WIDTH, 2);
                frame_put(record + 4, prop->bounds.y + PROP_MAX_HEIGHT, 2);
                record[6] = p->width;
                record[7] = p->height;
                record[8] = p->background | p->rooted << 1 | p->circle << 2 | p->spin << 3 |
                            p->resistant << 4 | p->baked << 5 | p->tile << 6 | prop->endless << 7;
                record[9] = p->material;
                record[10] = p->damage_group;
                record[11] = p->fuse;
                record[12] = p->radius;
                record[13] = p->blast_reach;
                record[14] = p->liquid;
                frame_put(record + 15, p->volume, 2);
                frame_put(record + 17, p->texture, 2);
                frame_put(record + 19, p->tags, 8);
                record[27] = p->cavity | (p->roller_diameter << 1) | (p->pass_through << 7);
                record[28] = p->cut.radius;
                record[29] = p->cut.shards;
                record[30] = p->cut.fallback;
                memcpy(record + PENDING_HEADER, p->mask, base_size(p));
            }
            size += bytes;
        }
    }
    if (out)
        frame_put(out, size, PENDING_SIZE);
    return size;
}

static bool valid_pending(const World *w, Piece *p) {
    if (!material_solid(w->mat, p->material) || (p->rooted && p->spin) || (p->fuse && p->liquid))
        return false;
    for (int j = 0; j < p->width * p->height; ++j) {
        if (p->mask[p->width * p->height + j])
            return false;
        if (!p->mask[j])
            continue;
        if (p->mask[j] != p->material)
            return false;
        include_pixel(p, j);
    }
    return p->pixels && valid_contents(w, p);
}

size_t rigid_decode_pending(World *w, const uint8_t *data, size_t size, const TextureId *remap) {
    if (size < PENDING_SIZE || frame_get(data, PENDING_SIZE) > size)
        return 0;
    size_t length = frame_get(data, PENDING_SIZE);
    if (length < PENDING_SIZE)
        return 0;
    int previous = 0;
    for (size_t offset = PENDING_SIZE; offset < length;) {
        if (length - offset < PENDING_HEADER)
            return 0;
        const uint8_t *record = data + offset;
        int t = frame_get(record, 2);
        int x = (int)frame_get(record + 2, 2) - PROP_MAX_WIDTH;
        int y = (int)frame_get(record + 4, 2) - PROP_MAX_HEIGHT;
        uint8_t flags = record[8];
        TextureId id = frame_get(record + 17, 2);
        Piece header = {.width = record[6],
                        .height = record[7],
                        .background = flags & 1,
                        .rooted = flags & 2,
                        .circle = flags & 4,
                        .spin = flags & 8,
                        .resistant = flags & 16,
                        .baked = flags & 32,
                        .tile = flags & 64,
                        .material = record[9],
                        .damage_group = record[10],
                        .tags = frame_get(record + 19, 8),
                        .fuse = record[11],
                        .radius = record[12],
                        .blast_reach = record[13],
                        .cut = {record[28], record[29], record[30]},
                        .liquid = record[14],
                        .volume = frame_get(record + 15, 2),
                        .cavity = (record[27] & 1) != 0,
                        .roller_diameter = (record[27] >> 1) & 63,
                        .pass_through = record[27] & 128,
                        .texture = remap ? remap[id] : id};
        int width = header.width, height = header.height;
        // The pivot is at the center or the bottom center of the mask.
        if (t < previous || t >= TILES || w->activity.wait[t] || w->activity.mode == RESIDENT ||
            !valid_dimensions(width, height) || (unsigned)(x + width / 2) >= TILE ||
            ((unsigned)(y + height / 2) >= TILE && (unsigned)(y + height - 1) >= TILE) ||
            (id && (!header.texture || header.baked || texture_dynamic(header.texture))))
            return 0;
        size_t bytes = PENDING_HEADER + base_size(&header);
        if (bytes > length - offset)
            return 0;
        Piece *piece = malloc(piece_bytes(&header));
        if (!piece)
            return 0;
        *piece = header;
        memcpy(piece->mask, record + PENDING_HEADER, base_size(piece));
        if (!valid_pending(w, piece)) {
            free(piece);
            return 0;
        }
        MapProp prop = {{x, y, width, height}, piece, flags & 128};
        if (!map_append_prop(&w->pending_props[t], prop))
            return 0;
        previous = t;
        offset += bytes;
    }
    return length;
}

static bool decode_piece(const World *w, Piece *p, const uint8_t *data, b2WorldId solver,
                         unsigned previous, unsigned last) {
    *p = (Piece){.id = frame_get(data + 8, 4),
                 .revision = frame_get(data + 12, 4),
                 .draft = (int64_t)frame_get(data + 16, 4) + INT32_MIN,
                 .torque = (int64_t)frame_get(data + 20, 4) + INT32_MIN,
                 .width = data[24],
                 .height = data[25],
                 .background = (data[26] & PIECE_BACKGROUND) != 0,
                 .circle = data[27] & PIECE_CIRCLE,
                 .resistant = data[27] & PIECE_RESISTANT,
                 .roller_diameter = data[27] >> PIECE_ROLLER_SHIFT,
                 .material = data[52],
                 .terrain = data[61],
                 .cut = {data[62], data[63], data[64]},
                 .tags = frame_get(data + 53, 8),
                 .texture = frame_get(data + 49, 2),
                 .damage_group = data[51],
                 .painted = frame_get(data + 28, 2) != 0,
                 .baked = data[26] & PIECE_BAKED,
                 .rooted = data[26] & PIECE_ROOTED,
                 .tile = data[26] & PIECE_TILED,
                 .pass_through = data[26] & PIECE_PASS_THROUGH,
                 .liquid = data[26] & PIECE_ARMED ? AIR : data[30],
                 .fuse = data[26] & PIECE_ARMED ? data[30] : 0,
                 .radius = data[26] & PIECE_ARMED ? data[31] : 0,
                 .blast_reach = data[26] & PIECE_ARMED ? data[32] : 0,
                 .volume = data[26] & PIECE_ARMED ? 0 : frame_get(data + 31, 2)};
    uint64_t anchor = frame_get(data + 45, 4);
    if (p->id <= previous || p->id > last || texture_dynamic(p->texture) ||
        (data[26] & PIECE_ARMED && !p->fuse) || anchor > CELLS)
        return false;
    p->anchor = anchor;
    int area = p->width * p->height;
    memcpy(p->mask, data + PIECE_HEADER, base_size(p));
    for (int j = 0; j < area; ++j) {
        uint8_t c = p->mask[j];
        uint8_t age = pixel_ages(p)[j];
        if (!material_valid_age(&w->mat->cells[c], age))
            return false;
        if (!c)
            continue;
        if (c != p->material && !material_flame(w->mat, c))
            return false;
        include_pixel(p, j);
    }
    if (!p->pixels || !valid_contents(w, p) || !decode_body(&p->body, solver, data, body_type(p)))
        return false;
    float *motion[] = {&p->velocity.x, &p->velocity.y, &p->omega};
    for (int i = 0; i < 3; ++i) {
        uint32_t raw = frame_get(data + 33 + 4 * i, 4);
        if (raw && (b2Body_IsEnabled(p->body) || anchored(p)))
            return false;
        memcpy(motion[i], &raw, sizeof raw);
        if (!isfinite(*motion[i]))
            return false;
    }
    int bytes = art_size(p);
    if (bytes != (int)frame_get(data + 28, 2))
        return false;
    if (bytes) {
        memcpy(p->mask + base_size(p), data + PIECE_HEADER + base_size(p), bytes);
        for (int y = p->top; y < p->bottom; ++y)
            for (int x = p->left; x < p->right; ++x) {
                int local = y * p->width + x;
                uint8_t texel = paint(p, local);
                if (texel && (!p->mask[local] || !texture_is_paint(texel)))
                    return false;
            }
    }
    return true;
}

static bool decode_state(World *w, const uint8_t *data, int count, int drops, int arrows) {
    Rigid *r = w->rigid;
    State *s = &r->state;
    if (!reserve_pieces(r, count))
        return false;
    s->next = frame_get(data + 4, 4);
    s->drops.count = drops;
    s->drops.next = frame_get(data + 12, 8);
    s->arrows = arrows;
    data += STATE_HEADER;
    for (int i = 0; i < PLAYERS; ++i, data += GRIP_BYTES)
        s->grips[i] = (Grip){frame_get(data, 4), frame_get(data + 4, 2), frame_get(data + 6, 2),
                             frame_get(data + 8, 2)};
    int bodies = count + TILES + 1 + arrows;
    for (int i = 0; i < PLAYERS; ++i, data += 8) {
        if (!frame_get(data, 8))
            continue;
        b2BodyId *body = &s->players[i];
        if (!w->players[i].spawned || !decode_body(body, r->solver, data, b2_dynamicBody) ||
            !b2Body_GetMotionLocks(*body).angularZ || !matches(*body, &w->players[i]) ||
            b2Body_GetUserData(*body))
            return false;
        b2Body_SetUserData(*body, body);
        ++bodies;
    }
    if (b2World_GetCounters(r->solver).bodyCount != bodies)
        return false;
    init_terrain(r, w);
    for (int i = 0; i < TILES; ++i, data += TILE_BYTES) {
        Terrain *t = &s->terrain[i];
        if (data[8] > 1 || !decode_body(&t->body, r->solver, data, b2_staticBody))
            return false;
        b2Pos origin = tile_origin(i), pos = b2Body_GetPosition(t->body);
        if (pos.x != origin.x || pos.y != origin.y)
            return false;
        // Rooted props are static too. Reserve terrain handles before decoding pieces.
        b2Body_SetUserData(t->body, t);
        t->dirty = data[8];
        t->cargo_hash = frame_get(data + 9 + TILE * 8, 8);
        for (int j = 0; j < TILE; ++j)
            t->solid[j] = frame_get(data + 9 + j * 8, 8);
    }
    uint64_t previous = 0;
    for (int i = 0; i < drops; ++i, data += DROP_BYTES) {
        Drop d = {frame_get(data, 8),
                  frame_get(data + 8, 2),
                  frame_get(data + 10, 2),
                  data[12] + INT8_MIN,
                  data[13] + INT8_MIN,
                  data[14],
                  data[15],
                  data[16]};
        if (!particle_valid(w->mat, d) || d.id <= previous || d.id > s->drops.next ||
            (d.retries > 2 && d.retries != UINT8_MAX))
            return false;
        previous = d.id;
        s->drops.items[i] = d;
    }
    for (int i = 0; i < arrows; ++i, data += ARROW_BYTES) {
        Arrow *a = &s->flight[i];
        a->flags = data[8];
        if ((a->flags & ~ARROW_BURNING) >= PLAYERS ||
            !decode_body(&a->body, r->solver, data, b2_dynamicBody) ||
            b2Body_GetUserData(a->body) || b2Body_GetShapeCount(a->body) ||
            !b2Body_IsEnabled(a->body) || b2Body_GetMass(a->body) != 1)
            return false;
        b2Pos tip = b2Body_GetPosition(a->body);
        if (!(tip.x >= 0 && tip.x < (float)ROOM_W / SCALE && tip.y >= 0 &&
              tip.y < (float)ROOM_H / SCALE) ||
            !b2IsValidVec2(b2Body_GetLinearVelocity(a->body)))
            return false;
        b2Body_SetUserData(a->body, a);
    }
    unsigned previous_id = 0;
    for (int i = 0; i < count; ++i) {
        Piece *p = malloc(sizeof(Piece) + encoded_base(data) + frame_get(data + 28, 2));
        if (!p)
            return false;
        r->pieces[s->count++] = p;
        if (!decode_piece(w, p, data, r->solver, previous_id, s->next))
            return false;
        if (p->anchor) {
            int pos = p->anchor - 1, x = pos % ROOM_W, y = pos / ROOM_W;
            uint8_t c = w->cells[sim_tile(x, y)][sim_index(x, y)];
            if (!material_solid(w->mat, c) && !material_powder(w->mat, c))
                return false;
        }
        bool tmp = data[26] & PIECE_TMP;
        bool instance = data[26] & PIECE_INSTANCE;
        data += PIECE_HEADER + base_size(p) + art_size(p);
        if (instance) {
            p->instance = frame_get(data, INSTANCE_BYTES);
            if (!p->instance)
                return false;
            data += INSTANCE_BYTES;
        }
        if (tmp) {
            p->tmp_since = frame_get(data, TMP_TICK_BYTES);
            if (!p->tmp_since || p->tmp_since > w->tick)
                return false;
            data += TMP_TICK_BYTES;
        }
        previous_id = p->id;
        // Box2D clears user data on load. Mark each body during this pass
        // so two pieces cannot claim it, even when their poses coincide.
        if (b2Body_GetUserData(p->body))
            return false;
        b2Body_SetUserData(p->body, p);
    }
    for (int i = 0; i < TILES; ++i)
        b2Body_SetUserData(s->terrain[i].body, NULL);
    for (int i = 0; i < count; ++i)
        b2Body_SetUserData(r->pieces[i]->body, NULL);
    for (int i = 0; i < arrows; ++i)
        b2Body_SetUserData(s->flight[i].body, NULL);
    unsigned held_players = 0;
    for (int i = 0; i < PLAYERS; ++i) {
        if (B2_IS_NON_NULL(s->players[i]))
            b2Body_SetUserData(s->players[i], NULL);
        Grip g = s->grips[i];
        if (!g.id && !g.local) {
            if (g.x || g.y)
                return false;
            continue;
        }
        if (g.x >= ROOM_W || g.y >= ROOM_H)
            return false;
        int target = grip_player(g);
        if (target >= 0) {
            if (target >= PLAYERS || target == i || B2_IS_NULL(s->players[i]) ||
                B2_IS_NULL(s->players[target]) || (held_players & (1u << target)) ||
                grip_player(s->grips[target]) == i)
                return false;
            held_players |= 1u << target;
            continue;
        }
        const Piece *p = find_piece(r, g.id);
        if (!p || anchored(p) || g.local >= p->width * p->height || !p->mask[g.local])
            return false;
        for (int j = 0; j < i; ++j)
            if (s->grips[j].id == g.id)
                return false;
    }
    stamp(w, RESTORE);
    return contacts(w, false);
}

bool rigid_decode(World *w, const uint8_t *data, size_t size) {
    if (!w->tick || w->rigid || size <= STATE_BYTES || !compatible_solver())
        return false;
    uint64_t count = frame_get(data, 4), drops = frame_get(data + 8, 4);
    uint64_t arrows = frame_get(data + 44, 4);
    if (drops > DROPS || arrows > ARROW_LIMIT || count > INT_MAX / PIXELS)
        return false;
    // Locate the solver snapshot only after checking every variable-length record.
    size_t base = STATE_BYTES + drops * DROP_BYTES + arrows * ARROW_BYTES;
    if (base >= size)
        return false;
    for (uint64_t i = 0; i < count; ++i) {
        if (size - base < PIECE_HEADER)
            return false;
        int width = data[base + 24], height = data[base + 25];
        size_t art = frame_get(data + base + 28, 2);
        size_t bytes = PIECE_HEADER + encoded_base(data + base) + art +
                       (data[base + 26] & PIECE_INSTANCE ? INSTANCE_BYTES : 0) +
                       (data[base + 26] & PIECE_TMP ? TMP_TICK_BYTES : 0);
        if (!valid_dimensions(width, height) || art > (size_t)(width * height) ||
            bytes >= size - base)
            return false;
        base += bytes;
    }
    if (size - base > INT_MAX)
        return false;
    Rigid *r = calloc(1, sizeof *r);
    if (!r)
        return false;
    // In-place restore keeps the task callbacks installed on this shell.
    r->solver = create_solver(r);
    if (B2_IS_NULL(r->solver)) {
        free(r);
        return false;
    }
    w->rigid = r;
    if (!b2World_RestoreFromSnapshot(r->solver, data + base, (int)(size - base)) ||
        !decode_state(w, data, count, drops, arrows)) {
        rigid_close(w);
        return false;
    }
    w->transfers =
        (Transfers){frame_get(data + 20, 4), frame_get(data + 24, 4), frame_get(data + 28, 4),
                    frame_get(data + 32, 4), frame_get(data + 36, 4), frame_get(data + 40, 4)};
    sim_commit(w, false);
    return true;
}

// Keep the editable masks, private paint and velocities while their chunks
// are cold. Poses stay relative to a nearby origin even during distant travel.
typedef struct FrozenPiece {
    struct FrozenPiece *next;
    Origin origin;
    uint64_t tick;
    Piece *piece;
    Grip grips[PLAYERS];
} FrozenPiece;

bool rigid_pending_blocks(const MapProps *props, int x, int y, bool endless) {
    for (size_t i = 0; i < props->count; ++i) {
        const MapProp *prop = &props->items[i];
        PropRect b = prop->bounds;
        if ((!prop->endless || endless) && !prop->piece->background && x < b.x + b.width &&
            x + PLAYER_W > b.x && y < b.y + b.height && y + PLAYER_H > b.y)
            return true;
    }
    return false;
}

bool rigid_frozen_blocks(const RigidStore *store, Origin position) {
    for (const FrozenPiece *item = store->pieces; item; item = item->next) {
        const Piece *p = item->piece;
        if (p->background)
            continue;
        int64_t x = (int64_t)position.x - item->origin.x;
        int64_t y = (int64_t)position.y - item->origin.y;
        PixelTransform pose = pixel_transform(p->previous);
        PixelBounds b = pixel_bounds(p, pose);
        if (x > b.right || x + PLAYER_W <= b.left || y > b.bottom || y + PLAYER_H <= b.top)
            continue;
        for (int row = y; row < y + PLAYER_H; ++row)
            for (int col = x; col < x + PLAYER_W; ++col) {
                int local = local_pixel(pose, p->width, p->height, col, row);
                if (local >= 0 && p->mask[local])
                    return true;
            }
    }
    return false;
}

void rigid_visit(const World *w, uint8_t group, RigidVisit visit, void *context) {
    if (!w->rigid)
        return;
    for (int i = 0; i < w->rigid->state.count; ++i) {
        const Piece *piece = w->rigid->pieces[i];
        if (group && piece->damage_group != group)
            continue;
        PieceInfo info;
        describe_piece(piece, false, &info);
        visit(context, w->origin, &info);
    }
}

void rigid_frozen(const RigidStore *store, uint8_t group, RigidVisit visit, void *context) {
    for (const FrozenPiece *item = store->pieces; item; item = item->next) {
        if (group && item->piece->damage_group != group)
            continue;
        PieceInfo info;
        describe_piece(item->piece, true, &info);
        visit(context, item->origin, &info);
    }
}

typedef struct FrozenDrop {
    struct FrozenDrop *next;
    Drop drop;
} FrozenDrop;

typedef struct MovingArrow {
    struct MovingArrow *next;
    Origin origin;
    b2Pos tip;
    b2Vec2 velocity;
    uint8_t flags;
} MovingArrow;

bool rigid_unload(World *w, RigidStore *store) {
    Rigid *r = w->rigid;
    if (!r)
        return true;
    State *s = &r->state;
    for (int i = 0; i < PLAYERS; ++i) {
        Grip g = s->grips[i];
        if (grip_player(g) < 0)
            continue;
        store->player_grips[i].tick = w->tick;
        store->player_grips[i].origin = w->origin;
        store->player_grips[i].local = g.local;
        store->player_grips[i].x = g.x;
        store->player_grips[i].y = g.y;
    }
    for (int i = s->count - 1; i >= 0; --i) {
        FrozenPiece *item = calloc(1, sizeof *item);
        if (!item)
            return false;
        Piece *p = r->pieces[i];
        item->origin = w->origin;
        item->tick = w->tick;
        item->piece = p;
        p->previous = b2Body_GetTransform(p->body);
        if (b2Body_IsEnabled(p->body)) {
            p->velocity = b2Body_GetLinearVelocity(p->body);
            p->omega = b2Body_GetAngularVelocity(p->body);
        }
        for (int j = 0; j < PLAYERS; ++j)
            if (s->grips[j].id == p->id)
                item->grips[j] = s->grips[j];
        r->pieces[i] = NULL;
        item->next = store->pieces;
        store->pieces = item;
    }
    for (int i = s->drops.count - 1; i >= 0; --i) {
        FrozenDrop *item = malloc(sizeof *item);
        if (!item)
            return false;
        item->drop = s->drops.items[i];
        item->drop.x += w->origin.x;
        item->drop.y += w->origin.y;
        item->next = store->drops;
        store->drops = item;
    }
    for (int i = s->arrows - 1; i >= 0; --i) {
        MovingArrow *item = malloc(sizeof *item);
        if (!item)
            return false;
        Arrow a = s->flight[i];
        *item = (MovingArrow){.next = store->arrows,
                              .origin = w->origin,
                              .tip = b2Body_GetPosition(a.body),
                              .velocity = b2Body_GetLinearVelocity(a.body),
                              .flags = a.flags};
        store->arrows = item;
    }
    rigid_close(w);
    return true;
}

static bool owns(const World *w, int64_t x, int64_t y) {
    return x >= 0 && x < ROOM_W && y >= 0 && y < ROOM_H &&
           !sim_marked(&w->excluded, sim_tile(x, y));
}

bool rigid_reload(World *w, RigidStore *store) {
    FrozenPiece **link = &store->pieces;
    while (*link) {
        FrozenPiece *item = *link;
        Piece *p = item->piece;
        int64_t dx = (int64_t)item->origin.x - w->origin.x;
        int64_t dy = (int64_t)item->origin.y - w->origin.y;
        b2WorldTransform pose = p->previous;
        b2Vec2 center = {(p->left + p->right) / (2.f * SCALE),
                         (p->top + p->bottom) / (2.f * SCALE)};
        b2Pos point = b2TransformWorldPoint(pose, center);
        int64_t x = dx + (p->anchor ? (p->anchor - 1) % ROOM_W : (int)floorf(point.x * SCALE));
        int64_t y = dy + (p->anchor ? (p->anchor - 1) / ROOM_W : (int)floorf(point.y * SCALE));
        if (!owns(w, x, y)) {
            link = &item->next;
            continue;
        }
        if ((!w->rigid && !rigid_open(w)) || !reserve_pieces(w->rigid, 1))
            return false;
        Rigid *r = w->rigid;
        pose.p.x += dx / SCALE;
        pose.p.y += dy / SCALE;
        if (p->anchor)
            p->anchor = y * ROOM_W + x + 1;
        create(w, p, pose, p->velocity, p->omega);
        p->id = ++r->state.next;
        r->pieces[r->state.count++] = p;
        for (int i = 0; i < PLAYERS; ++i) {
            Grip g = item->grips[i];
            // A grip crosses grids with the prop, even if the avatar stays
            // behind. An evicted prop must never revive an old grip on return.
            if (g.id && item->tick == w->tick && g.x + dx >= 0 && g.x + dx < ROOM_W &&
                g.y + dy >= 0 && g.y + dy < ROOM_H)
                r->state.grips[i] = (Grip){p->id, g.local, g.x + dx, g.y + dy};
        }
        *link = item->next;
        free(item);
    }
    MovingArrow **flight = &store->arrows;
    while (*flight) {
        MovingArrow *item = *flight;
        int64_t dx = (int64_t)item->origin.x - w->origin.x;
        int64_t dy = (int64_t)item->origin.y - w->origin.y;
        int64_t x = dx + (int)floorf(item->tip.x * SCALE);
        int64_t y = dy + (int)floorf(item->tip.y * SCALE);
        if (!owns(w, x, y) || w->activity.wait[sim_tile(x, y)]) {
            flight = &item->next;
            continue;
        }
        if (!w->rigid && !rigid_open(w))
            return false;
        b2Pos tip = b2OffsetPos(item->tip, (b2Vec2){dx / (float)SCALE, dy / (float)SCALE});
        if (w->rigid->state.arrows < ARROW_LIMIT &&
            !create_flight(w->rigid, tip, item->velocity, item->flags))
            return false;
        *flight = item->next;
        free(item);
    }
    FrozenDrop **next = &store->drops;
    while (*next) {
        FrozenDrop *item = *next;
        Drop d = item->drop;
        int64_t x = (int64_t)d.x - w->origin.x, y = (int64_t)d.y - w->origin.y;
        if (!owns(w, x, y)) {
            next = &item->next;
            continue;
        }
        if (!w->rigid && !rigid_open(w))
            return false;
        Particles *drops = &w->rigid->state.drops;
        if (drops->count == DROPS)
            return false;
        d.x = x;
        d.y = y;
        d.id = ++drops->next;
        drops->items[drops->count++] = d;
        *next = item->next;
        free(item);
    }
    for (int i = 0; i < PLAYERS; ++i) {
        if (!w->players[i].spawned || !store->player_grips[i].local ||
            store->player_grips[i].tick != w->tick)
            continue;
        Origin origin = store->player_grips[i].origin;
        Grip g = {0, store->player_grips[i].local, 0, 0};
        int64_t x = (int64_t)origin.x - w->origin.x + store->player_grips[i].x;
        int64_t y = (int64_t)origin.y - w->origin.y + store->player_grips[i].y;
        if (!w->players[grip_player(g)].spawned || x < 0 || x >= ROOM_W || y < 0 || y >= ROOM_H)
            continue;
        if (!w->rigid && !rigid_open(w))
            return false;
        g.x = x;
        g.y = y;
        w->rigid->state.grips[i] = g;
        store->player_grips[i].local = 0;
    }
    if (w->rigid)
        stamp(w, RESTORE);
    return true;
}

void rigid_destroy_frozen(RigidStore *store, uint64_t instance) {
    if (!instance)
        return;
    FrozenPiece **link = &store->pieces;
    while (*link) {
        FrozenPiece *item = *link;
        if (item->piece->instance == instance) {
            *link = item->next;
            free(item->piece);
            free(item);
            return;
        }
        link = &item->next;
    }
}

void rigid_discard_transients(RigidStore *store) {
    while (store->arrows) {
        MovingArrow *item = store->arrows;
        store->arrows = item->next;
        free(item);
    }
    FrozenPiece **link = &store->pieces;
    while (*link) {
        FrozenPiece *item = *link;
        if (item->piece->tmp_since) {
            *link = item->next;
            free(item->piece);
            free(item);
        } else {
            link = &item->next;
        }
    }
}

void rigid_discard(RigidStore *store) {
    rigid_discard_transients(store);
    while (store->pieces) {
        FrozenPiece *item = store->pieces;
        store->pieces = item->next;
        free(item->piece);
        free(item);
    }
    while (store->drops) {
        FrozenDrop *item = store->drops;
        store->drops = item->next;
        free(item);
    }
}
