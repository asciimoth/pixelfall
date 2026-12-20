#ifndef PIXELFALL_BUILTIN_H
#define PIXELFALL_BUILTIN_H

#include "texture.h"

// Authoritative sources for hosts, solo play and replay. A joining viewer
// starts with texture_create() and only populates it from asset packets.
TextureCatalog *builtin_catalog(uint64_t art); // NULL on failure. Release with texture_destroy.
// Height of a repeating mountain silhouette. Column is in [0, SKY_W)
// and layer zero is the most distant ridge.
int builtin_ridge(uint64_t art, int column, int layer);
// Return prop or stencil ink, or zero for an unknown reference.
uint8_t builtin_texel(uint64_t art, Texel texel);
// Local coordinates are inside the original, uncut prop bounds. Runtime
// images match the mask dimensions. Built-ins scale to fit, except tiled grain.
Texel builtin_prop(TextureId id, int x, int y, int width, int height);
// Sample inside the host's spray stencil. Zero is transparent.
uint8_t builtin_spray(int x, int y);

#endif
