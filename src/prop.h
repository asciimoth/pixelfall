#ifndef PIXELFALL_PROP_H
#define PIXELFALL_PROP_H

#include "texture.h"

// Immutable, validated at publication. Dimensions and pivot are in simulation
// cells. The owner holds both source images through the last placement call.
// A missing mask means a filled rectangle. A missing image means plain material.
typedef struct PropDef {
    const Texture *image, *mask;
    int width, height;
    bool tile, bottom, rooted, background, allow_background;
    bool circle, spin, resistant;
    uint8_t material;      // WOOD (default) or ROCK.
    uint8_t fuse;          // Active ticks until detonation, zero to disable.
    uint8_t radius, reach; // Crater and push distances in cells, zero selects defaults.
    // Choose one liquid or request seeded selection. Fill is the number of
    // liquid cells per occupied pixel, an alternative to a fixed volume.
    bool random_liquid;
    uint8_t liquid, fill;
    uint16_t volume;
    // Projectile launch speed in cells per tick and impact behavior.
    uint8_t speed;
    bool attach, burning;
} PropDef;

// Variants are compiled in increasing brush size. A single entry is fixed.
enum { PROP_LABEL = 12 };
typedef struct {
    PropDef variants[MAX_RADIUS];
    uint32_t color;
    uint8_t count, position, alternate;
    char label[PROP_LABEL + 1];
} PropTool;

const PropTool *prop_binding(const TextureCatalog *catalog, Tool tool);
// Copy validated definitions, retaining their image dependencies.
bool prop_bind(TextureCatalog *catalog, Tool tool, const PropTool *binding);
bool prop_bind_projectile(TextureCatalog *catalog, const PropDef *def);
bool texture_bind_tool(TextureCatalog *catalog, Tool tool, const PropDef *def, const char *name);
const PropDef *prop_tool(const TextureCatalog *catalog, Tool tool);
const PropDef *prop_tool_variant(const TextureCatalog *catalog, Tool tool, unsigned radius);
const PropDef *prop_projectile(const TextureCatalog *catalog, bool burning);

#endif
