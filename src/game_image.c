#define _POSIX_C_SOURCE 200809L

#include "game_image.h"
#include "game_canvas.h"

#include <errno.h>
#include <lauxlib.h>
#include <limits.h>
#include <png.h>
#include <stdio.h>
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

// Keep the scratch pixels rooted across Lua allocations, including finalizers
// that load another image. The caller closes the file even on a Lua error.
static int decode(lua_State *L) {
    png_image *png = lua_touserdata(L, 1);
    size_t count = (size_t)png->width * png->height;
    uint8_t *pixels = lua_newuserdata(L, 4 * count);
    png->format = PNG_FORMAT_RGBA;
    if (!png_image_finish_read(png, NULL, pixels, 0, NULL))
        return luaL_error(L, "invalid PNG");
    if (!lua_toboolean(L, 2))
        index_pixels(pixels, count);
    return 1;
}

const uint8_t *game_image_read(lua_State *L, const Game *game, int index, ImageTarget target,
                               int *width, int *height) {
    size_t length;
    luaL_checktype(L, index, LUA_TSTRING);
    const char *path = lua_tolstring(L, index, &length);
    luaL_argcheck(L, length && !memchr(path, 0, length), index, "expected a path without NUL");
    lua_pushcfunction(L, decode);
    FILE *file = game_open_file(game->root, path);
    if (!file)
        luaL_error(L, "cannot load image '%s': %s", path, strerror(errno));
    png_image png = {.version = PNG_IMAGE_VERSION};
    const char *error = NULL;
    int status = 0;
    if (!png_image_begin_read_from_stdio(&png, file))
        error = "invalid PNG";
    else if (!png.width || !png.height || png.height > SIZE_MAX / 4 / png.width ||
             (target == IMAGE_GRID && png.height > INT_MAX / png.width) ||
             (target != IMAGE_GRID && (png.width > UINT16_MAX || png.height > UINT16_MAX)) ||
             (target == IMAGE_RGBA && png.height > CANVAS_PIXELS / png.width) ||
             (target == IMAGE_SHARED && png.height > TEXTURE_PIXELS / png.width))
        error = "invalid image dimensions";
    else {
        *width = png.width;
        *height = png.height;
        lua_pushlightuserdata(L, &png);
        lua_pushboolean(L, target == IMAGE_RGBA || target == IMAGE_MAP);
        status = lua_pcall(L, 2, 1, 0);
    }
    png_image_free(&png);
    fclose(file);
    if (error)
        luaL_error(L, "cannot load image '%s': %s", path, error);
    if (status)
        lua_error(L);
    return lua_touserdata(L, -1);
}
