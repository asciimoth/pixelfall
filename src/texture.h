#ifndef PIXELFALL_TEXTURE_H
#define PIXELFALL_TEXTURE_H

#include <stdint.h>

// Indexed pixel art. Zero means use the material's normal color.
// The upper half of the byte addresses the repeating 16 x 8 grain pattern.
enum { HOUSE_W = 56, HOUSE_H = 48, SPRAY_W = 13, SPRAY_H = 11, GRAIN_BASE = 128 };
enum { LOADING_INK = 1 }; // Snapshot only. Never stored on a painted wall.
// Reserved for the transient color plane. Sample offsets within FLASH_RADIUS
// for ages 0..FLASH_TICKS-1. Zero leaves the underlying art visible.
enum { FLASH_DARK = 2, FLASH_SMOKE, FLASH_RED, FLASH_ORANGE, FLASH_GOLD, FLASH_WHITE };
enum {
    ARROW_FEATHER = FLASH_WHITE + 1,
    ARROW_SHAFT,
    ARROW_EDGE,
    ARROW_POINT,
    ARROW_FLAME,
    ARROW_LAST_INK = ARROW_FLAME,
    ARROW_W = 9,
    ARROW_H = 3,
    ARROW_TIP = ARROW_W + ARROW_W - 1
};
enum { FLASH_RADIUS = 48, FLASH_TICKS = 30 };
uint8_t texture_flash(int x, int y, int age);
enum { BLOOD_INK = 'K', BLOOD_EDGE = 'k' };
enum {
    STAIN_RADIUS = 3,
    STAIN_SIDE = 2 * STAIN_RADIUS + 1,
    STAIN_PIXELS = STAIN_SIDE * STAIN_SIDE
};
typedef struct {
    int x, y;
} StainPixel;
enum { BRUSH_INK = 'C', BRUSH_RGB = 0x38f5eb };
typedef enum {
    TEXTURE_GRAIN,
    TEXTURE_BARREL,
    TEXTURE_FIR,
    TEXTURE_BOMB,
    TEXTURE_ARROW
} PropTexture;

static inline uint32_t texture_noise(uint32_t x, uint32_t y) {
    uint32_t v = x * 32531u + y * 9176u;
    v = (v ^ (v >> 13)) * 2654435761u;
    return v ^ (v >> 16);
}

// Height in cells of a repeating mountain silhouette. Column is in
// [0, SKY_W) and layer zero is the most distant ridge.
enum { SKY_W = 1440, SKY_LAYERS = 5 };
int texture_ridge(int column, int layer);

// Return the number of edge pixels around an in-bounds hit, clipped to the
// room or the prop's original local bounds. The caller checks the material.
int texture_splatter(int x, int y, int width, int height, StainPixel pixels[STAIN_PIXELS]);

// Local pixel coordinates must be inside the original, uncut bounds.
// The fixed spray stencil returns zero for transparent pixels.
uint8_t texture_spray(int x, int y);
uint8_t texture_house(int x, int y);
// Firs and bombs use zero for transparent pixels.
enum { BOMB_SIZE = 11 };
uint8_t texture_prop(PropTexture texture, int x, int y, int width, int height);
// Return 0xRRGGBB for an art palette entry, or zero for an unknown entry.
uint32_t texture_color(uint8_t texel);

#endif
