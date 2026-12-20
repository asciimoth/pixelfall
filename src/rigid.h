#ifndef PIXELFALL_RIGID_H
#define PIXELFALL_RIGID_H

#include "sim.h"
#include "texture.h"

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
    uint8_t liquid;  // AIR for non-barrels.
    unsigned volume; // Liquid cells still inside this piece.
    TextureId texture;
} PieceInfo;

enum { TMP_PROP_LIMIT = 64, TMP_PROP_EVICTION_CHOICES = 5 };

typedef struct {
    int x, y, width, height;
} PropRect;

// Shape and physics are authoritative even when a viewer has no image.
typedef enum { PROP_GRAIN, PROP_BARREL, PROP_FIR, PROP_BOMB, PROP_ARROW } PropKind;

static inline TextureId rigid_texture(PropKind kind) {
    static const TextureId ids[] = {TEXTURE_GRAIN, TEXTURE_BARREL, TEXTURE_FIR, TEXTURE_BOMB,
                                    TEXTURE_ARROW};
    return ids[kind];
}

typedef struct {
    PropRect bounds;
    bool background;
    PropKind kind;
    int rim; // Boat floor thickness, side thickness and side height, or zero for solid props.
} PropShape;

// A fir grows up from the clicked bottom-center cell. Other props are centered
// on the input. Test pixels in local coordinates within the returned bounds.
PropShape rigid_shape(Input input);
// Number of missing cells on each side of a barrel row.
static inline int rigid_barrel_inset(PropShape shape, int y) {
    int h = shape.bounds.height;
    int end = y < h / 2 ? y : h - 1 - y;
    return end == 0 && h >= 11 ? 2 : end < h / 3 ? 1 : 0;
}

// Image-shaped props need an explicit mask for a placement preview.
// Zero means the dimensions alone determine the footprint.
static inline TextureId rigid_mask_id(PropShape shape) {
    return shape.kind == PROP_FIR || shape.kind == PROP_BOMB || shape.kind == PROP_ARROW
               ? rigid_texture(shape.kind)
               : 0;
}

// Test a local cell using only the supplied image or geometric dimensions.
// Missing image masks leave the preview empty until delivery.
static inline bool rigid_footprint(PropShape shape, const Texture *mask, int x, int y) {
    if (rigid_mask_id(shape))
        return mask && mask->pixels[texture_offset(mask->width, mask->height, x, y,
                                                   shape.bounds.width, shape.bounds.height)];
    if (shape.kind == PROP_BARREL) {
        int inset = rigid_barrel_inset(shape, y);
        return x >= inset && x < shape.bounds.width - inset;
    }
    return y >= shape.rim || x < shape.rim || x >= shape.bounds.width - shape.rim;
}

// Authoritative host mask for simulation and map generation.
bool rigid_filled(PropShape shape, int x, int y);

// Placement checks use the same grid rules in the viewer and the solver.
// The caller checks overlap with other props separately.
static inline bool rigid_can_place(PropShape shape, uint8_t cell) {
    return cell == AIR || (shape.background && sim_is_liquid(cell));
}

// Build a detached map piece, including mask and contents, without a solver.
// The caller owns it until installation and may discard it with free().
struct Piece *rigid_make_piece(PropShape shape, uint64_t sample);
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

// Return the displayed grip for a slot, or an empty grip.
GripPose rigid_grip(const World *w, int slot);
// Destroy the slot's body and release grips held by or targeting it.
void rigid_remove_player(World *w, int slot);
// If still held, resume dragging toward the last pointer target after a hotkey.
bool rigid_resume_drag(const World *w, int slot, Input *input);

// Attach to an initialized grid. The world owns the solver until rigid_close.
// Add non-overlapping rectangles before tick one. Origin is the top left
// cell, maximum dimensions 128 x 16. Speeds are limited to 80 m/s
// vertically (positive down) and 20 rad/s (positive clockwise).
// False on invalid dimensions, overlap or storage failure.
bool rigid_open(World *w);
bool rigid_add(World *w, int x, int y, int width, int height, float vy, float omega);
void rigid_close(World *w);
RigidStats rigid_stats(const World *w);
// Add the last tick's work to a running total without hashing the solver again.
void rigid_accumulate(const World *w, RigidProfile *profile);
// Index in ascending stable ID order. Returns false for an absent piece.
bool rigid_piece(const World *w, int index, PieceInfo *info);
// Change only the image of a live piece. Generated images have one pixel per
// original mask cell. Fragments inherit the image and keep their local paint.
// False for a missing piece or the reserved zero texture ID.
bool rigid_set_texture(World *w, unsigned piece_id, TextureId texture);
// Live paint override bytes. Excludes the image catalog, metadata and views.
size_t rigid_texture_bytes(const World *w);

// Grid integration requires an open solver. Cell coordinates are in bounds,
// except a dig brush center may extend below the room. The brush radius is
// at most BOMB_RADIUS. Coverage is never grid mass. Draw into a view copy.
// Players and liquids see foreground only. rigid_at includes both layers.
uint8_t rigid_foreground_at(const World *w, int x, int y);
uint8_t rigid_at(const World *w, int x, int y);
static inline uint8_t rigid_at_for(const World *w, int x, int y, uint8_t material) {
    return material == GRAIN ? rigid_at(w, x, y) : rigid_foreground_at(w, x, y);
}
// Are both in-bounds row-major cell indices covered by the same piece?
bool rigid_same_piece(const World *w, int a, int b);
// During displacement, must this material avoid the previous footprint?
bool rigid_blocks_wake(const World *w, int x, int y, uint8_t material);
// Retain hit testing for the displayed tick. Airborne drops are visible but
// don't block placement. Only free props can be picked up. Each mask stores
// one word per tile row in the same tile order as Grid.
typedef struct {
    uint64_t pickable[CELLS / 64], airborne[CELLS / 64];
    uint64_t foreground[CELLS / 64], background[CELLS / 64];
    // Composite wall and visible prop art. Zero on plain cells and burning background pixels.
    ArtGrid texel;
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
// Paint a visible wooden pixel under an in-bounds room coordinate. Requires
// an open solver. Hidden or absent pixels are skipped. False for invalid paint
// or if allocating the first override plane fails.
bool rigid_paint(World *w, int x, int y, uint8_t texel);
// Mark a foreground contact on the current mask. Ignore cosmetic allocation failure.
void rigid_stain(World *w, int x, int y);
void rigid_edit(World *w, int x, int y, Tool tool);
void rigid_cut(World *w, int x, int y, int radius);
// Retire an unloaded tile collider before writing new cells. Requires an open solver.
void rigid_load_tile(World *w, int t);
// Notify anchors and collider seams before sim_write replaces sand or solid terrain.
void rigid_update_cell(World *w, int x, int y, uint8_t cell);
// Include swept prop bounds and suspend bodies outside the resulting tiles.
// cuts marks tiles where an edit can detach a rooted tree this tick.
void rigid_activate(World *w, TileSet *active, const TileSet *cuts);
// Delete temporary props whose occupied pixels no longer reach the base active tiles.
bool rigid_expire_tmp(World *w, const TileSet *active);
// At a completed tick, evict temporary props across the given grids using a seed
// mixed with the session tick. Refresh changed digests. False on contact capacity failure.
bool rigid_limit_tmp(World *const worlds[], int count, uint64_t seed);
void rigid_begin(World *w);
// Sync character bodies and repair cut masks before kicks and cell passes.
// Failure stops the session before publication.
bool rigid_prepare(World *w, const Frame *frame);
// Kick from a spawned player slot, using the prepared prop coverage if present.
// False on fracture or particle storage failure.
bool rigid_kick(World *w, int slot, bool facing_left);
// Launch one drop from a damaged player. False on particle storage failure.
bool rigid_bleed(World *w, int slot);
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
bool rigid_unload(World *world, RigidStore *store);
bool rigid_reload(World *world, RigidStore *store);
// End a window move. Temporary props and flights outside the installed grids expire.
void rigid_discard_transients(RigidStore *store);
void rigid_discard(RigidStore *store);

#endif
