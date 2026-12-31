#ifndef PIXELFALL_RIGID_H
#define PIXELFALL_RIGID_H

#include "prop.h"
#include "sim.h"
#include "skin.h"
#include "texture.h"

// Maximum distance in world cells for a grab that misses.
enum { RIGID_GRAB_RADIUS = 6 };

// Diagnostics for the last tick. Timing is excluded from simulation state.
typedef struct {
    uint64_t solver, masks, contacts, impulses, particles, coverage;
    int bodies, awake, points, airborne, builds, overlaps, burning;
    float build_ms, step_ms;
} RigidStats;

typedef struct {
    uint64_t builds;
    double build_ms, step_ms;
} RigidProfile;

typedef struct {
    unsigned id, pixels, revision;
    float x, y, sine, vx, vy, omega; // local origin in cells, velocity in m/s and rad/s
    bool awake, background, anchored, tmp;
    uint8_t liquid;  // AIR for props without contents.
    unsigned volume; // Liquid cells still inside this piece.
    TextureId texture;
    uint64_t instance; // Script identity, zero for unscripted pieces.
    int width, height;
    uint8_t material, fuse;
    float cosine;
    bool enabled;
    uint8_t damage_group;
} PieceInfo;

typedef struct {
    int x, y, width, height;
} PropRect;

typedef struct {
    PropRect bounds;
    bool background, masked;
} PropShape;

// Empty for an unbound prop. Test pixels relative to the returned bounds.
PropShape rigid_prop_shape(Input input, const PropDef *def);
// A masked preview remains empty until the image arrives.
static inline bool rigid_footprint(PropShape shape, const Texture *mask, int x, int y) {
    return !shape.masked ||
           (mask && texture_sample(mask, x, y, shape.bounds.width, shape.bounds.height));
}

// World-cell rectangle with an optional borrowed row-major byte mask (nonzero selects).
// Dimensions are positive and their product and last coordinates must fit int32.
// Filter by original material before any replacement or deletion. Zero initialization
// selects every material, leaves unsupported cells alone and makes intact pieces.
typedef struct {
    PropRect area;
    const uint8_t *mask;
    size_t mask_size;
    MaterialSet filter;
    bool filtered, delete_solids, delete_others;
    uint8_t fallback; // AIR or a supported shell, used only for unsupported solids.
    uint8_t shards;   // 0 or 2..CRACK_LIMIT per bounded connected region.
} PropCut;

// Transfer active, loaded terrain to free foreground bodies before the physics step.
// The outer pixel layer is removed before partitioning, even for thin selections
// with no interior. Mask edges and uncut solid obstacles also leave clearance.
// Call once per live grid. False on invalid input or storage failure. On storage
// failure earlier components may be committed, so stop before publishing the tick.
bool rigid_cut_into_prop(World *w, const PropCut *cut);

// Drain support checks after the tick's terrain edits. New props start moving
// next tick. False on storage failure, in which case stop the session.
bool rigid_detach(World *w);

// Placement checks use the same grid rules in the viewer and the solver.
// The caller checks overlap with other props separately.
static inline bool rigid_can_place(const Materials *m, PropShape shape, uint8_t cell) {
    return cell == AIR || (shape.background && material_liquid(m, cell));
}

// Optional host event queue, owned and reset by the caller. Only script
// instances emit events. Events follow solver traversal order across grids.
// Queue overflow stops the tick before publication.
enum { RIGID_EVENTS = 4096 };
typedef struct {
    uint64_t instance;
    bool exploded;
    unsigned fragments; // Zero if removed. The principal child keeps the instance.
} RigidEvent;
typedef struct RigidEvents {
    size_t count;
    RigidEvent items[RIGID_EVENTS];
} RigidEvents;
void rigid_bind_events(World *w, RigidEvents *events);

// Validate a template before publication. A silhouette must cover at least
// one cell, and a rooted prop must include a cell on the bottom row.
bool rigid_valid_prop(const PropDef *def);
// Prepare a detached prop at the given pivot. Returns NULL on invalid input
// or allocation failure. Images are borrowed for this call only. The sample
// selects contents for templates with randomized liquid.
struct Piece *rigid_make_prop(const PropDef *def, int x, int y, uint64_t sample, PropRect *bounds);
void rigid_free_piece(struct Piece *piece);
// Hash simulation fields of a detached piece.
uint64_t rigid_hash_pending(const struct Piece *piece, uint64_t hash);
// Place an immutable definition at a grid-relative cell. A blocked placement
// is a successful no-op. A nonzero script ID must be unique in the session.
// Destroy removes its current principal fragment. Missing IDs are no-ops.
bool rigid_spawn_prop(World *w, const PropDef *def, int x, int y, uint64_t instance);
bool rigid_destroy_prop(World *w, uint64_t instance);
// Apply a one-tick center force in newtons to a dynamic body by script instance
// or, with instance zero, by current solver ID. Missing or fixed bodies are skipped.
void rigid_force(World *w, uint64_t instance, unsigned id, float x, float y);

// Consume a prepared piece, including on conflict or failure. Finish the
// batch once after all installs to restore foreground-first raster order.
bool rigid_install(World *world, struct Piece *piece, PropRect bounds);
void rigid_finish_install(World *world);

// Blocked placements are no-ops. False on solver setup or storage failure.
bool rigid_spawn(World *w, Input input);
typedef struct {
    int x, y;        // Anchor in room cells.
    unsigned id;     // Stable prop ID, zero for a player or an empty grip.
    unsigned player; // One-based target slot, zero for a prop or an empty grip.
} GripPose;

static inline bool rigid_holding(GripPose grip) {
    return grip.id || grip.player;
}

// These hotkeys interrupt the pull for one tick without dropping the grip.
static inline bool rigid_pauses_drag(int op) {
    return op == JUMP || op == TOGGLE_FLIGHT || op == CUT || op == DIG || op == KICK ||
           op == CUSTOM;
}

typedef struct {
    bool moving;
    int vx; // Horizontal speed at the player's feet in subcells per tick.
} SupportMotion;

// Measure the dynamic support used by the walking motor, including rotation.
SupportMotion rigid_support(const World *w, int slot);

// Return the displayed grip for a slot, or an empty grip.
GripPose rigid_grip(const World *w, int slot);
// Destroy the slot's body and release grips held by or targeting it.
void rigid_remove_player(World *w, int slot);
// If still held, resume dragging toward the last pointer target after a hotkey.
bool rigid_resume_drag(const World *w, int slot, Input *input);

// Attach to an initialized grid. The world owns the solver until rigid_close.
// Add non-overlapping rectangles before tick one. Origin is the top left
// cell. Use the same dimensions as a prop. Speeds are limited to 80 m/s
// vertically (positive down) and 20 rad/s (positive clockwise).
// False on invalid dimensions, overlap or storage failure.
bool rigid_open(World *w);
bool rigid_add(World *w, int x, int y, int width, int height, float vy, float omega);
void rigid_close(World *w);
RigidStats rigid_stats(const World *w);

// Borrow the Box2D drawing callbacks at a completed tick. Bounds and callback
// positions are in meters relative to the grid. No callbacks without a solver.
enum { RIGID_CELLS_PER_METER = 16 };
struct b2DebugDraw;
void rigid_debug_draw(const World *w, struct b2DebugDraw *draw);
// Add the last tick's work to a running total without hashing the solver again.
void rigid_accumulate(const World *w, RigidProfile *profile);
// Index in ascending stable ID order. Returns false for an absent piece.
bool rigid_piece(const World *w, int index, PieceInfo *info);
// Change only the image of a live piece. Images scale to the uncut bounds.
// Fragments inherit the image and keep their local paint.
// False for a missing piece, zero or a snapshot-local texture ID.
bool rigid_set_texture(World *w, unsigned piece_id, TextureId texture);
// Rebind a restored solver's shared images. Supply all 65536 source entries.
// Missing or snapshot-local destinations return false and leave all IDs unchanged.
bool rigid_remap_textures(World *w, const TextureId *remap);
// Live paint override bytes. Excludes the image catalog, metadata and views.
size_t rigid_texture_bytes(const World *w);

// Grid integration requires an open solver. Cell coordinates are in bounds
// unless stated otherwise. Coverage is never grid mass. Draw into a view copy.
// Players and liquids see foreground only. rigid_at includes both layers,
// including pass-through props. rigid_blocking_at excludes pass-through props.
uint8_t rigid_foreground_at(const World *w, int x, int y);
uint8_t rigid_at(const World *w, int x, int y);
uint8_t rigid_blocking_at(const World *w, int x, int y);
static inline uint8_t rigid_at_for(const World *w, int x, int y, uint8_t material) {
    return material_powder(w->mat, material) ? rigid_blocking_at(w, x, y)
                                             : rigid_foreground_at(w, x, y);
}
// Are both in-bounds row-major cell indices covered by the same piece?
bool rigid_same_piece(const World *w, int a, int b);
// During displacement, must this material avoid the previous footprint?
bool rigid_blocks_wake(const World *w, int x, int y, uint8_t material);
// A short-lived presentation sample. Rows are local to the mask bounds.
// Linear speed is measured at the bounds center in subcells per tick.
// Angular speed is in 1/256 radians per tick.
enum { RIGID_MOTIONS = 128, MOTION_SIDE = 64 };
typedef struct {
    PropRect bounds;
    int vx, vy, spin;
    uint64_t rows[MOTION_SIDE];
} PropMotion;

// A stationary mask is useful only when previewing a local pull.
static inline bool rigid_motion_moving(const PropMotion *m) {
    return m->vx || m->vy || m->spin;
}

// Test a grid cell against the sample. On the client an implicit mask
// also needs a confirmed foreground pixel at this point.
static inline bool rigid_motion_at(const PropMotion *m, int x, int y) {
    PropRect b = m->bounds;
    return x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height &&
           (m->rows[y - b.y] >> (x - b.x) & 1);
}

// Retain hit testing for the displayed tick. Airborne drops are visible but
// don't block placement. Only free props can be picked up. Each mask stores
// one word per tile row in the same tile order as Grid.
typedef struct {
    uint64_t pickable[CELLS / 64], airborne[CELLS / 64];
    uint64_t foreground[CELLS / 64], background[CELLS / 64];
    // Composite wall and visible prop art. Zero on plain cells and burning background pixels.
    ArtGrid texel;
    SkinCache skins;
    unsigned motion_count;
    PropMotion motions[RIGID_MOTIONS];
} RigidOverlay;
static inline bool rigid_marked(const uint64_t bits[CELLS / 64], int x, int y) {
    int pos = sim_tile(x, y) * TILE * TILE + sim_index(x, y);
    return (bits[pos / 64] >> (pos % 64)) & 1;
}
bool rigid_overlay_equal(const RigidOverlay *a, const RigidOverlay *b);
void rigid_draw(const World *w, Grid cells, RigidOverlay *overlay);
// Refresh a reused view. Initialize the texel grid with art_reset or rigid_draw.
// Pending contains all changed tiles since its last use (all tiles initially).
// Return tiles with transient overlays to undo next time.
TileSet rigid_refresh(const World *w, Grid cells, RigidOverlay *overlay, const TileSet *pending);
// Paint a visible solid pixel at an in-bounds room coordinate. Requires
// an open solver. Hidden or absent pixels are skipped. False for invalid paint
// or if allocating the first override plane fails.
bool rigid_paint(World *w, int x, int y, uint8_t texel);
// Mark a foreground contact on the current mask. Ignore cosmetic allocation failure.
void rigid_stain(World *w, int x, int y, uint8_t material);
void rigid_edit(World *w, int x, int y, Operation op);
// Like rigid_at, returning BARRIER for a second sample of the same local
// pixel. Pass NULL for a grid source.
uint8_t rigid_neighbor(const World *w, int x, int y, const uint8_t *source_age);
// For an occupied mask sample over empty terrain during the reaction pass.
// A new material leaves the mask for the grid, except the catalog flame.
void rigid_convert(World *w, int x, int y, uint8_t product);
// Read or add heat on a conducting shell. True if the pixel melted.
uint8_t rigid_temperature(const World *w, int x, int y);
bool rigid_heat(World *w, int x, int y, uint8_t amount);
// Cut around a signed world coordinate relative to this grid. Radius is nonnegative.
void rigid_cut(World *w, int64_t x, int64_t y, int radius);
// Retire an unloaded tile collider before writing new cells. Requires an open solver.
// Returns true if the tile is free of anchors and can be filled in bulk.
bool rigid_load_tile(World *w, int t);
// Notify anchors and collider seams before sim_write replaces powder or solid terrain.
void rigid_update_cell(World *w, int x, int y, uint8_t cell);
// Include swept prop bounds and suspend bodies outside the resulting tiles.
// cuts marks tiles where an edit can detach a rooted tree this tick.
void rigid_activate(World *w, TileSet *active, const TileSet *cuts);
// Delete temporary props whose occupied pixels no longer reach the base active tiles.
bool rigid_expire_tmp(World *w, const TileSet *active);
void rigid_begin(World *w);
// Sync character bodies and repair cut masks before kicks and cell passes.
// Failure stops the session before publication.
bool rigid_prepare(World *w, const Frame *frame);
// Kick from a spawned player slot, using the prepared prop coverage if present.
// False on fracture or particle storage failure.
bool rigid_kick(World *w, int slot, bool facing_left);
// Add one grain or liquid drop at an available grid cell. Velocities are
// signed 8-bit cells per tick. False on invalid input or full queue.
bool rigid_particle(World *w, uint8_t material, int x, int y, int vx, int vy);
// Dispatch a manual event against a live slot, instance or piece. Optional
// position is grid relative. Missing targets are a no-op. False on handler failure.
bool rigid_damage(World *w, DamageEvent event, bool positioned);
// Solve movement and sweep arrows against the resulting grid and poses.
// External slots belong to another grid. False on contact, storage or transfer failure.
bool rigid_step(World *w, const Frame *frame, unsigned external, bool station);
// After all players move, resolve strong contacts and hard landings.
// False on contact capacity or fracture failure.
bool rigid_impacts(World *w);
// Hash the solver, masks, particles and remaining deterministic rigid state.
uint64_t rigid_digest(const World *w);

// Local checkpoint for the same Box2D build.
// At a completed tick, query the byte count (zero on failure), then encode
// into exactly that much storage. Decode into a restored grid-only staging
// world. On success the world owns the new solver until rigid_close.
// On failure the staging world remains grid-only.
size_t rigid_checkpoint_size(const World *w);
bool rigid_encode(const World *w, uint8_t *data, size_t size);
bool rigid_decode(World *w, const uint8_t *data, size_t size);

// Pending map props have no solver bodies. Return bytes used, or zero on error.
// Pass NULL output to measure. Decode into a fresh staging world, with the shared
// texture ID remap (NULL for the same catalog). Call sim_close even after failure.
size_t rigid_encode_pending(const World *w, uint8_t *out, size_t capacity);
size_t rigid_decode_pending(World *w, const uint8_t *data, size_t size, const TextureId *remap);

// Trusted local tick boundary with state hashing enabled. Restore into the same live solver.
// Caller owns the returned image and releases it with free. On failure stop.
typedef struct RigidSave RigidSave;
RigidSave *rigid_save(const World *w);
bool rigid_restore(World *w, const RigidSave *save);

// At a tick boundary transfer bodies and particles between local grids and
// the session's sparse store. Stop on failure and release both owners.
typedef struct {
    struct FrozenPiece *pieces;
    struct FrozenDrop *drops;
    struct MovingArrow *arrows;
    struct {
        uint64_t tick;
        Origin origin;
        int local, x, y;
    } player_grips[PLAYERS];
} RigidStore;
typedef void (*RigidVisit)(void *context, Origin origin, const PieceInfo *piece);
// Check foreground masks against the character rectangle in world cells.
bool rigid_frozen_blocks(const RigidStore *store, Origin position);
// Pending foreground props reserve their full bounds. x and y are relative
// to the anchor tile and may lie just outside it.
bool rigid_pending_blocks(const MapProps *props, int x, int y, bool endless);
// Visit pieces in storage order, optionally restricted to a damage group (zero
// selects all). Borrow each description during the callback. Do not edit the solver.
void rigid_visit(const World *world, uint8_t group, RigidVisit visit, void *context);
// Same for suspended pieces relative to their saved origins, without waking them.
void rigid_frozen(const RigidStore *store, uint8_t group, RigidVisit visit, void *context);
bool rigid_unload(World *world, RigidStore *store);
bool rigid_reload(World *world, RigidStore *store);
// End a window move. Temporary props and flights outside the installed grids expire.
void rigid_discard_transients(RigidStore *store);
// Remove an instance in a sleeping region. Missing or zero IDs have no effect.
void rigid_destroy_frozen(RigidStore *store, uint64_t instance);
void rigid_discard(RigidStore *store);

// Mark shared images referenced by live and pending pieces for a checkpoint manifest.
void rigid_collect_textures(const World *w, TextureSet *used);

#endif
