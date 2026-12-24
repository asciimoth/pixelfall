#include "game_canvas_fx.h"
#include "game_canvas.h"
#include "game_helpers.h"
#include "game_play.h"
#include "seed.h"

#include <glib.h>
#include <lauxlib.h>
#include <math.h>
#include <string.h>

static unsigned luminance(uint32_t p) {
    return (77 * ((p >> 16) & 255) + 150 * ((p >> 8) & 255) + 29 * (p & 255) + 128) >> 8;
}

static int luma_mask(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    CanvasClip b = c->clip;
    for (int y = b.top; y < b.bottom; ++y)
        for (int x = b.left; x < b.right; ++x) {
            uint32_t *p = c->pixels + y * c->width + x;
            unsigned alpha = (luminance(*p) * (*p >> 24) + 127) / 255;
            *p = (*p & 0xffffff) | alpha << 24;
        }
    ++c->revision;
    return 0;
}

static uint32_t interpolate(uint32_t a, uint32_t b, unsigned t, unsigned length) {
    uint32_t pixel = 0xff000000;
    for (int shift = 0; shift <= 16; shift += 8) {
        unsigned v = ((a >> shift) & 255) * (length - t) + ((b >> shift) & 255) * t;
        pixel |= ((v + length / 2) / length) << shift;
    }
    return pixel;
}

static int gradient(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    uint32_t a = game_play_integer(L, 2, 0, 0xffffff), b = game_play_integer(L, 3, 0, 0xffffff);
    if (!lua_isnoneornil(L, 4))
        luaL_checktype(L, 4, LUA_TBOOLEAN);
    bool horizontal = lua_toboolean(L, 4);
    int length = MAX(1, (horizontal ? c->width : c->height) - 1);
    CanvasClip area = c->clip;
    // Interpolate each distinct sample once. The clip never changes its phase.
    for (int y = area.top; y < area.bottom; ++y) {
        uint32_t *row = c->pixels + y * c->width;
        if (!horizontal) {
            uint32_t pixel = interpolate(a, b, y, length);
            for (int x = area.left; x < area.right; ++x)
                row[x] = pixel;
        } else if (y == area.top) {
            for (int x = area.left; x < area.right; ++x)
                row[x] = interpolate(a, b, x, length);
        } else {
            memcpy(row + area.left, c->pixels + area.top * c->width + area.left,
                   (area.right - area.left) * sizeof *row);
        }
    }
    ++c->revision;
    return 0;
}

// Ordered dithering keeps the pattern anchored to the canvas when clipped.
static int ramp(lua_State *L) {
    static const uint8_t bayer[4][4] = {
        {0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    GameCanvas *c = game_canvas_check(L);
    luaL_checktype(L, 2, LUA_TTABLE);
    size_t n = lua_objlen(L, 2);
    luaL_argcheck(L, n >= 2 && n <= 256, 2, "expected 2 to 256 colors");
    uint32_t palette[256];
    size_t count = 0;
    lua_pushnil(L);
    while (lua_next(L, 2)) {
        double key = lua_tonumber(L, -2), rgb = lua_tonumber(L, -1);
        luaL_argcheck(L, lua_type(L, -2) == LUA_TNUMBER && key >= 1 && key <= n && (int)key == key,
                      2, "expected consecutive colors");
        luaL_argcheck(
            L, lua_type(L, -1) == LUA_TNUMBER && rgb >= 0 && rgb <= 0xffffff && (int)rgb == rgb, 2,
            "invalid ramp color");
        palette[(int)key - 1] = (uint32_t)rgb;
        ++count;
        lua_pop(L, 1);
    }
    luaL_argcheck(L, count == n, 2, "expected consecutive colors");
    if (!lua_isnoneornil(L, 3))
        luaL_checktype(L, 3, LUA_TBOOLEAN);
    bool dither = lua_toboolean(L, 3);
    CanvasClip b = c->clip;
    for (int y = b.top; y < b.bottom; ++y)
        for (int x = b.left; x < b.right; ++x) {
            uint32_t *p = c->pixels + y * c->width + x;
            unsigned bias = dither ? 8 + 16 * bayer[y % 4][x % 4] : 127;
            *p = (*p & 0xff000000) | palette[(luminance(*p) * (n - 1) + bias) / 255];
        }
    ++c->revision;
    return 0;
}

static double factor(lua_State *L, int i) {
    if (lua_isnoneornil(L, i))
        return 1;
    luaL_checktype(L, i, LUA_TNUMBER);
    double value = lua_tonumber(L, i);
    luaL_argcheck(L, value >= 0 && value <= 16, i, "expected a multiplier from 0 to 16");
    return value;
}

// HSV in six sectors. Keep value on the byte scale until final rounding.
static uint32_t shift_hsv(uint32_t p, double hue, double saturation, double value) {
    int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
    int high = MAX(r, MAX(g, b)), range = high - MIN(r, MIN(g, b));
    if (!high)
        return p;
    if (range) {
        if (r == high)
            hue += (double)(g - b) / range;
        else if (g == high)
            hue += 2 + (double)(b - r) / range;
        else
            hue += 4 + (double)(r - g) / range;
    }
    while (hue < 0)
        hue += 6;
    while (hue >= 6)
        hue -= 6;
    int sector = (int)hue;
    double v = MIN(255, high * value), chroma = v * MIN(1, saturation * range / high);
    double t = hue - sector;
    unsigned hi = v + 0.5, lo = v - chroma + 0.5,
             mid = v - chroma * ((sector & 1) ? t : 1 - t) + 0.5;
    unsigned red = sector == 0 || sector == 5 ? hi : sector == 1 || sector == 4 ? mid : lo;
    unsigned green = sector == 1 || sector == 2 ? hi : sector == 0 || sector == 3 ? mid : lo;
    unsigned blue = sector == 3 || sector == 4 ? hi : sector == 2 || sector == 5 ? mid : lo;
    return (p & 0xff000000) | red << 16 | green << 8 | blue;
}

static int hsv(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    double h = game_play_integer(L, 2, -360, 360) / 60.0, s = factor(L, 3), v = factor(L, 4);
    CanvasClip b = c->clip;
    uint32_t previous = 0, result = 0;
    for (int y = b.top; y < b.bottom; ++y)
        for (int x = b.left; x < b.right; ++x) {
            uint32_t *p = c->pixels + y * c->width + x;
            if (*p != previous) {
                previous = *p;
                result = shift_hsv(*p, h, s, v);
            }
            *p = result;
        }
    ++c->revision;
    return 0;
}

static int outline(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    uint32_t rgb = game_play_integer(L, 2, 0, 0xffffff);
    unsigned alpha = lua_isnoneornil(L, 3) ? 255 : game_play_integer(L, 3, 0, 255);
    CanvasClip b = c->clip;
    int width = b.right - b.left;
    if (!width)
        return 0;
    // Record the boundary before writing so the new edge can't grow again.
    uint8_t *edge = lua_newuserdata(L, width * (b.bottom - b.top));
    for (int y = b.top; y < b.bottom; ++y) {
        const uint32_t *row = c->pixels + y * c->width;
        for (int x = b.left; x < b.right; ++x) {
            uint32_t neighbors = 0;
            if (!(row[x] >> 24)) {
                if (x)
                    neighbors |= row[x - 1];
                if (x + 1 < c->width)
                    neighbors |= row[x + 1];
                if (y)
                    neighbors |= row[x - c->width];
                if (y + 1 < c->height)
                    neighbors |= row[x + c->width];
            }
            edge[(y - b.top) * width + x - b.left] = neighbors >> 24;
        }
    }
    for (int y = b.top; y < b.bottom; ++y)
        for (int x = b.left; x < b.right; ++x)
            if (edge[(y - b.top) * width + x - b.left])
                c->pixels[y * c->width + x] = rgb | alpha << 24;
    ++c->revision;
    return 0;
}

typedef struct {
    unsigned a, r, g, b;
} Sum;

static Sum weighted(uint32_t p) {
    unsigned a = p >> 24;
    return (Sum){a, a * ((p >> 16) & 255), a * ((p >> 8) & 255), a * (p & 255)};
}

static void add(Sum *s, Sum v) {
    s->a += v.a;
    s->r += v.r;
    s->g += v.g;
    s->b += v.b;
}

static void subtract(Sum *s, Sum v) {
    s->a -= v.a;
    s->r -= v.r;
    s->g -= v.g;
    s->b -= v.b;
}

static uint32_t average(Sum s, unsigned count) {
    if (!s.a)
        return 0;
    unsigned half = s.a / 2;
    return ((s.a + count / 2) / count) << 24 | ((s.r + half) / s.a) << 16 |
           ((s.g + half) / s.a) << 8 | (s.b + half) / s.a;
}

static int blur(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    // At most 255^2 samples of (alpha * channel), so even white fits uint32.
    int r = game_play_integer(L, 2, 0, 127);
    const GameCanvas *src = lua_isnoneornil(L, 3) ? c : game_canvas_test(L, 3);
    luaL_argcheck(L, src && src->width == c->width && src->height == c->height, 3,
                  "expected a canvas of the same size");
    CanvasClip b = c->clip;
    int w = b.right - b.left, h = b.bottom - b.top;
    if (!w || (!r && src == c))
        return 0;
    if (!r) {
        for (int y = b.top; y < b.bottom; ++y) {
            int i = y * c->width + b.left;
            memcpy(c->pixels + i, src->pixels + i, w * sizeof *c->pixels);
        }
        ++c->revision;
        return 0;
    }
    int left = MAX(0, b.left - r), right = MIN(c->width, b.right + r);
    size_t bytes = sizeof(Sum) * (right - left);
    Sum *columns = lua_newuserdata(L, bytes);
    memset(columns, 0, bytes);
    int rows = src == c ? MIN(r + 1, h) : 0;
    uint32_t *out = rows ? lua_newuserdata(L, sizeof *out * w * rows) : NULL;
    // Slide vertical sums down one row at a time, and a horizontal sum
    // across those columns. Only round once. Ignore samples past the edges.
    int top = MAX(0, b.top - r), bottom = top;
    for (int y = b.top; y < b.bottom; ++y) {
        if (top < y - r) {
            const uint32_t *row = src->pixels + top++ * c->width;
            for (int x = left; x < right; ++x)
                subtract(&columns[x - left], weighted(row[x]));
        }
        while (bottom <= y + r && bottom < c->height) {
            const uint32_t *row = src->pixels + bottom++ * c->width;
            for (int x = left; x < right; ++x)
                add(&columns[x - left], weighted(row[x]));
        }
        uint32_t *slot = c->pixels + y * c->width + b.left;
        if (rows) {
            // In place, delay each write until its source row leaves the sum.
            slot = out + ((y - b.top) % rows) * w;
            if (y >= b.top + rows)
                memcpy(c->pixels + (y - rows) * c->width + b.left, slot, w * sizeof *out);
        }
        Sum s = {0};
        int first = left, last = left;
        for (int x = b.left; x < b.right; ++x) {
            if (first < x - r)
                subtract(&s, columns[first++ - left]);
            while (last <= x + r && last < right)
                add(&s, columns[last++ - left]);
            slot[x - b.left] = average(s, (last - first) * (bottom - top));
        }
    }
    for (int y = b.bottom - rows; y < b.bottom; ++y)
        memcpy(c->pixels + y * c->width + b.left, out + ((y - b.top) % rows) * w, w * sizeof *out);
    ++c->revision;
    return 0;
}

static double smooth(double t) {
    return t * t * (3 - 2 * t);
}

static double column(uint64_t seed, uint32_t x, uint32_t y, double t) {
    double a = (seed_xy(seed, x, y) >> 11) * 0x1p-45;
    double b = (seed_xy(seed, x, y + 1) >> 11) * 0x1p-45;
    return a + (b - a) * t;
}

static int noise(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    uint64_t seed;
    luaL_argcheck(L, game_helpers_read_seed(L, 2, &seed), 2, "invalid seed");
    int spacing = game_play_integer(L, 3, 1, UINT16_MAX);
    int octaves = lua_isnoneornil(L, 4) ? 1 : game_play_integer(L, 4, 1, 16);
    int dx =
        lua_isnoneornil(L, 5) ? 0 : game_play_integer(L, 5, INT32_MIN, INT32_MAX - c->width + 1);
    int dy =
        lua_isnoneornil(L, 6) ? 0 : game_play_integer(L, 6, INT32_MIN, INT32_MAX - c->height + 1);
    CanvasClip b = c->clip;
    int w = b.right - b.left;
    if (!w)
        return 0;
    double *row = lua_newuserdata(L, sizeof *row * w);
    for (int y = b.top; y < b.bottom; ++y) {
        memset(row, 0, sizeof *row * w);
        double weight = 1, total = 0;
        int step = spacing;
        for (int i = 0; i < octaves && step; i++, step /= 2, weight *= 0.5) {
            uint64_t layer = i ? seed_word(seed, i) : seed;
            double py = (dy + y) / (double)step;
            int v = floor(py);
            double t = smooth(py - v);
            int u = floor((dx + b.left) / (double)step);
            // Reuse the shared lattice edge between adjacent cells.
            double a = column(layer, u, v, t), z = column(layer, (uint32_t)u + 1, v, t);
            for (int x = b.left; x < b.right; ++x) {
                double px = (dx + x) / (double)step;
                if (px - u >= 1) {
                    ++u;
                    a = z;
                    z = column(layer, (uint32_t)u + 1, v, t);
                }
                row[x - b.left] += (a + (z - a) * smooth(px - u)) * weight;
            }
            total += weight;
        }
        for (int x = b.left; x < b.right; ++x) {
            unsigned n = MIN(255, (unsigned)(row[x - b.left] / total));
            c->pixels[y * c->width + x] = 0xff000000 | n * 0x010101;
        }
    }
    ++c->revision;
    return 0;
}

void game_canvas_fx_register(lua_State *L) {
    static const luaL_Reg methods[] = {
        {"gradient", gradient},   {"ramp", ramp}, {"hsv", hsv},     {"outline", outline},
        {"luma_mask", luma_mask}, {"blur", blur}, {"noise", noise}, {NULL, NULL}};
    luaL_register(L, NULL, methods);
}
