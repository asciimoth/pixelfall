#define _POSIX_C_SOURCE 200809L

#include "game_image.h"

#include <errno.h>
#include <limits.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t game_image_index(uint32_t rgb) {
    int best = INT_MAX;
    uint8_t ink = 0;
    for (unsigned i = ARROW_LAST_INK + 1; i <= UINT8_MAX; ++i) {
        uint32_t color = texture_color(i);
        if (!color)
            continue;
        int r = (int)(rgb >> 16) - (int)(color >> 16);
        int g = (int)(rgb >> 8 & 255) - (int)(color >> 8 & 255);
        int b = (int)(rgb & 255) - (int)(color & 255);
        int distance = r * r + g * g + b * b;
        if (distance < best) {
            ink = i;
            best = distance;
            if (!distance)
                break;
        }
    }
    return ink;
}

// Compact RGBA in place. Most pixel art uses long runs of a single color.
static void index_pixels(uint8_t *pixels, size_t count) {
    uint32_t previous = UINT32_MAX;
    uint8_t ink = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *p = pixels + 4 * i;
        if (p[3] < 128) {
            pixels[i] = 0;
            continue;
        }
        uint32_t rgb = p[0] << 16 | p[1] << 8 | p[2];
        if (rgb != previous) {
            ink = game_image_index(rgb);
            previous = rgb;
        }
        pixels[i] = ink;
    }
}

const char *game_image_read(Game *game, const char *path, int *width, int *height) {
    FILE *file = game_open_file(game->root, path);
    if (!file)
        return strerror(errno);
    png_image png = {.version = PNG_IMAGE_VERSION};
    const char *error = "invalid PNG";
    if (!png_image_begin_read_from_stdio(&png, file))
        goto done;
    if (!png.width || png.width > UINT16_MAX || !png.height || png.height > UINT16_MAX ||
        png.height > TEXTURE_PIXELS / png.width) {
        error = "invalid texture dimensions";
        goto done;
    }
    if (!game->image_buffer)
        game->image_buffer = malloc(4 * TEXTURE_PIXELS);
    if (!game->image_buffer) {
        error = "cannot allocate PNG buffer";
        goto done;
    }
    png.format = PNG_FORMAT_RGBA;
    if (!png_image_finish_read(&png, NULL, game->image_buffer, 0, NULL))
        goto done;
    *width = png.width;
    *height = png.height;
    index_pixels(game->image_buffer, png.width * png.height);
    error = NULL;
done:
    png_image_free(&png);
    fclose(file);
    return error;
}
