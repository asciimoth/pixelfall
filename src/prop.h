#ifndef PIXELFALL_PROP_H
#define PIXELFALL_PROP_H

#include "texture.h"

// Checkpoints and placement manifests store each dimension in one byte.
// Mask processing uses a fixed number of cells per piece.
enum { PROP_MAX_WIDTH = UINT8_MAX, PROP_MAX_HEIGHT = UINT8_MAX, PROP_MAX_PIXELS = 2048 };
enum { PROP_MAX_ROLLER_DIAMETER = 63 };

// An explosive can detach terrain beyond its crater before the shock wave.
// A zero radius disables the cut. Set shards to zero to keep each region intact.
typedef struct {
    uint8_t radius;   // Cells, greater than the crater radius and at most the reach.
    uint8_t shards;   // 0 or 2..CRACK_LIMIT per bounded region.
    uint8_t fallback; // Optional shell for solids that cannot form props.
} BlastCut;

// Immutable, validated at publication. Dimensions and pivot are in simulation
// cells. The owner holds both source images through the last placement call.
// A missing mask means a filled rectangle. A missing image means plain material.
typedef struct PropDef {
    const Texture *image, *mask;
    int width, height;
    bool tile, bottom, rooted, background, allow_background;
    bool pass_through; // A background prop ignores collisions while rooted.
    bool circle, spin, resistant;
    uint8_t roller_diameter;    // Diameter in cells of round feet on the bottom of the mask.
    uint8_t damage_group;       // Optional game-defined category. Zero has no group.
    const Materials *materials; // Borrowed through placement.
    uint64_t tags;
    uint8_t material;      // Solid shell.
    uint8_t fuse;          // Active ticks until detonation, zero to disable.
    uint8_t radius, reach; // Crater and push distances in cells, zero selects defaults.
    BlastCut cut;
    // Choose one liquid or request seeded selection. Fill is the number of
    // liquid cells per occupied pixel, an alternative to a fixed volume.
    bool random_liquid;
    uint8_t liquid, fill;
    uint16_t volume;
    bool cavity; // Place a fixed liquid volume in enclosed grid cells at spawn.
    // Projectile launch speed in cells per tick and impact behavior.
    uint8_t speed;
    bool attach, burning;
} PropDef;

// Bind one immutable definition per placement ID, retaining its images.
// Return false on invalid or duplicate IDs. Lookup returns NULL if unbound.
bool prop_bind(TextureCatalog *catalog, int id, const PropDef *def);
const PropDef *prop_placement(const TextureCatalog *catalog, int id);
bool prop_bind_projectile(TextureCatalog *catalog, const PropDef *def);
const PropDef *prop_projectile(const TextureCatalog *catalog, bool burning);

#endif
