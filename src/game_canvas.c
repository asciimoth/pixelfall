#include "game_canvas.h"
#include "game_canvas_fx.h"
#include "game_helpers.h"
#include "game_image.h"
#include "game_play.h"
#include "game_text.h"

#include <float.h>
#include <lauxlib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>

#define CANVAS "pixelfall.canvas"

const GameCanvas *game_canvas_test(lua_State *L, int index) {
    return luaL_testudata(L, index, CANVAS);
}

GameCanvas *game_canvas_check(lua_State *L) {
    return luaL_checkudata(L, 1, CANVAS);
}

static int dimension(lua_State *L, int index) {
    return game_play_integer(L, index, 1, UINT16_MAX);
}

// Leave room for coordinates plus extents and signed line differences.
static int coordinate(lua_State *L, int index) {
    return game_play_integer(L, index, -0xffffff, 0xffffff);
}

static double radius(lua_State *L, int index) {
    double r = game_helpers_number(L, index);
    luaL_argcheck(L, r >= 0 && r <= UINT16_MAX, index, "radius out of range");
    return r;
}

static bool outline(lua_State *L, int index) {
    if (!lua_isnoneornil(L, index))
        luaL_checktype(L, index, LUA_TBOOLEAN);
    return lua_toboolean(L, index);
}

static unsigned opacity(lua_State *L, int index) {
    return lua_isnoneornil(L, index) ? 255 : game_play_integer(L, index, 0, 255);
}

static uint32_t color(lua_State *L, int index) {
    return game_play_integer(L, index, 0, 0xffffff) | (opacity(L, index + 1) << 24);
}

static uint32_t background(lua_State *L, int index) {
    if (!lua_isnoneornil(L, index))
        return color(L, index);
    luaL_argcheck(L, lua_isnoneornil(L, index + 1), index, "missing color");
    return 0;
}

static GameCanvas *allocate(lua_State *L, int w, int h) {
    if (h > CANVAS_PIXELS / w)
        luaL_error(L, "canvas exceeds pixel limit");
    GameCanvas *c = lua_newuserdata(L, sizeof *c + (size_t)w * h * sizeof *c->pixels);
    *c = (GameCanvas){.width = w, .height = h, .clip = {0, 0, w, h}, .revision = 1};
    luaL_getmetatable(L, CANVAS);
    lua_setmetatable(L, -2);
    return c;
}

static int create(lua_State *L) {
    uint32_t pixel = background(L, 3);
    GameCanvas *c = allocate(L, dimension(L, 1), dimension(L, 2));
    for (int i = 0; i < c->width * c->height; ++i)
        c->pixels[i] = pixel;
    return 1;
}

static int size(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    lua_pushinteger(L, c->width);
    lua_pushinteger(L, c->height);
    return 2;
}

static int from_rgba(lua_State *L, const uint8_t *p, int w, int h) {
    GameCanvas *c = allocate(L, w, h);
    for (int i = 0; i < w * h; ++i, p += 4)
        c->pixels[i] = (uint32_t)p[3] << 24 | p[0] << 16 | p[1] << 8 | p[2];
    return 1;
}

int game_canvas_load(lua_State *L) {
    Game *game = lua_touserdata(L, lua_upvalueindex(1));
    int w, h;
    const uint8_t *p = game_image_read(L, game, 1, IMAGE_RGBA, &w, &h);
    return from_rgba(L, p, w, h);
}

static const uint8_t *bytes(lua_State *L, int w, int h, int channels) {
    luaL_checktype(L, 1, LUA_TSTRING);
    size_t length;
    const char *p = lua_tolstring(L, 1, &length);
    luaL_argcheck(L, h <= CANVAS_PIXELS / w && length == (size_t)w * h * channels, 1,
                  "invalid canvas byte count");
    return (const uint8_t *)p;
}

static int rgba_input(lua_State *L) {
    int w = dimension(L, 2), h = dimension(L, 3);
    return from_rgba(L, bytes(L, w, h, 4), w, h);
}

static int indexed_input(lua_State *L) {
    int w = dimension(L, 2), h = dimension(L, 3);
    const uint8_t *p = bytes(L, w, h, 1);
    GameCanvas *c = allocate(L, w, h);
    for (int i = 0; i < w * h; ++i) {
        uint8_t ink = p[i];
        if (ink && !texture_is_paint(ink))
            return luaL_argerror(L, 1, "invalid palette ink");
        c->pixels[i] = ink ? 0xff000000 | texture_color(ink) : 0;
    }
    return 1;
}

static int rgba(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int n = c->width * c->height;
    uint8_t *p = lua_newuserdata(L, 4 * n);
    for (int i = 0; i < n; ++i) {
        uint32_t v = c->pixels[i];
        p[4 * i] = v >> 16;
        p[4 * i + 1] = v >> 8;
        p[4 * i + 2] = v;
        p[4 * i + 3] = v >> 24;
    }
    lua_pushlstring(L, (const char *)p, 4 * n);
    return 1 + size(L);
}

static int indexed(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int n = c->width * c->height;
    uint8_t *out = lua_newuserdata(L, n);
    // Cache repeated colors across runs and rows, including dither patterns.
    uint32_t cache[1024] = {0};
    for (int i = 0; i < n; ++i) {
        uint32_t v = c->pixels[i];
        if (v < 0x80000000) {
            out[i] = 0;
            continue;
        }
        uint32_t rgb = v & 0xffffff;
        unsigned slot = (rgb * 2654435761u) >> 22;
        if (!cache[slot] || (cache[slot] & 0xffffff) != rgb)
            cache[slot] = rgb | (uint32_t)game_image_index(rgb) << 24;
        out[i] = cache[slot] >> 24;
    }
    lua_pushlstring(L, (const char *)out, n);
    return 1 + size(L);
}

static CanvasClip intersect(CanvasClip b, int x, int y, int w, int h) {
    b.left = MAX(b.left, x);
    b.top = MAX(b.top, y);
    b.right = MIN(b.right, x + w);
    b.bottom = MIN(b.bottom, y + h);
    if (b.right <= b.left || b.bottom <= b.top)
        return (CanvasClip){0};
    return b;
}

static int clip(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    CanvasClip b = {0, 0, c->width, c->height};
    if (lua_gettop(L) > 1)
        b = intersect(b, coordinate(L, 2), coordinate(L, 3), game_play_integer(L, 4, 0, UINT16_MAX),
                      game_play_integer(L, 5, 0, UINT16_MAX));
    c->clip = b;
    return 0;
}

static void fill_rect(GameCanvas *c, CanvasClip b, uint32_t pixel) {
    for (int y = b.top; y < b.bottom; ++y) {
        uint32_t *row = c->pixels + y * c->width;
        for (int x = b.left; x < b.right; ++x)
            row[x] = pixel;
    }
}

static int fill(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    fill_rect(c, c->clip, background(L, 2));
    ++c->revision;
    return 0;
}

static int rect(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = coordinate(L, 2), y = coordinate(L, 3);
    int w = dimension(L, 4), h = dimension(L, 5);
    uint32_t pixel = color(L, 6);
    if (outline(L, 8)) {
        fill_rect(c, intersect(c->clip, x, y, w, 1), pixel);
        fill_rect(c, intersect(c->clip, x, y + h - 1, w, 1), pixel);
        fill_rect(c, intersect(c->clip, x, y, 1, h), pixel);
        fill_rect(c, intersect(c->clip, x + w - 1, y, 1, h), pixel);
    } else
        fill_rect(c, intersect(c->clip, x, y, w, h), pixel);
    ++c->revision;
    return 0;
}

static bool inside(CanvasClip b, int x, int y) {
    return x >= b.left && y >= b.top && x < b.right && y < b.bottom;
}

static void put(GameCanvas *c, int x, int y, uint32_t pixel) {
    if (inside(c->clip, x, y))
        c->pixels[y * c->width + x] = pixel;
}

static int point(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    put(c, coordinate(L, 2), coordinate(L, 3), color(L, 4));
    ++c->revision;
    return 0;
}

static int get(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = game_play_integer(L, 2, 0, c->width - 1), y = game_play_integer(L, 3, 0, c->height - 1);
    uint32_t v = c->pixels[y * c->width + x];
    lua_pushinteger(L, v & 0xffffff);
    lua_pushinteger(L, v >> 24);
    return 2;
}

static void stroke(GameCanvas *c, int x, int y, int x2, int y2, uint32_t pixel) {
    int dx = x2 - x, dy = y2 - y;
    // Always walk the major axis forward so reversing the endpoints
    // resolves halfway ties identically. Start at the first visible step.
    bool steep = abs(dy) > abs(dx);
    if ((steep ? dy : dx) < 0) {
        x += dx;
        y += dy;
        dx = -dx;
        dy = -dy;
    }
    int start = steep ? y : x, major = steep ? dy : dx;
    int lo = steep ? c->clip.top : c->clip.left, hi = steep ? c->clip.bottom : c->clip.right;
    int first = MAX(0, lo - start), last = MIN(major, hi - start - 1);
    if (first > last)
        return;
    int delta = steep ? dx : dy, minor = abs(delta);
    int64_t phase = (int64_t)first * minor + major / 2;
    int steps = major ? phase / major : 0;
    int error = phase - (int64_t)steps * major;
    int other = (steep ? x : y) + (delta < 0 ? -steps : steps);
    for (int i = first; i <= last; ++i) {
        put(c, steep ? other : start + i, steep ? start + i : other, pixel);
        error += minor;
        if (error >= major) {
            error -= major;
            other += delta < 0 ? -1 : 1;
        }
    }
}

static int line(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = coordinate(L, 2), y = coordinate(L, 3);
    int x2 = coordinate(L, 4), y2 = coordinate(L, 5);
    stroke(c, x, y, x2, y2, color(L, 6));
    ++c->revision;
    return 0;
}

static int arc(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = coordinate(L, 2), y = coordinate(L, 3);
    double r = radius(L, 4), start = game_helpers_number(L, 5);
    double sweep = game_helpers_number(L, 6);
    luaL_argcheck(L, fabs(sweep) <= 2 * G_PI, 6, "sweep exceeds one turn");
    uint32_t pixel = color(L, 7);
    // With steps at most 1/sqrt(r) radians, each chord misses the curve
    // by at most an eighth of a pixel before rounding the endpoints.
    int segments = lua_isnoneornil(L, 9) ? MAX(1, (int)ceil(fabs(sweep) * sqrt(r)))
                                         : game_play_integer(L, 9, 1, UINT16_MAX);
    if (!sweep)
        return 0;
    // Reduce only when adding small steps to a large start angle could
    // lose more than an eighth of a pixel. Preserve ordinary rounding ties.
    if (fabs(start) * DBL_EPSILON * r > 0.125)
        start = atan2(sin(start), cos(start));
    if (!r)
        segments = 1;
    int px = x, py = y;
    for (int i = 0; i <= segments; ++i) {
        double a = i == segments && fabs(sweep) == 2 * G_PI ? start : start + sweep * i / segments;
        int u = x + (int)floor(r * cos(a) + 0.5);
        int v = y + (int)floor(r * sin(a) + 0.5);
        if (i)
            stroke(c, px, py, u, v, pixel);
        px = u;
        py = v;
    }
    ++c->revision;
    return 0;
}

static int diamond(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = coordinate(L, 2), y = coordinate(L, 3);
    double rx = radius(L, 4), ry = radius(L, 5), angle = game_helpers_number(L, 6);
    uint32_t pixel = color(L, 7);
    bool border = outline(L, 9);
    double ca = cos(angle), sa = sin(angle);
    int dx = (int)floor(rx * ca + 0.5), dy = (int)floor(rx * sa + 0.5);
    int px = (int)floor(-ry * sa + 0.5), py = (int)floor(ry * ca + 0.5);
    int xs[] = {x + dx, x + px, x - dx, x - px, x + dx};
    int ys[] = {y + dy, y + py, y - dy, y - py, y + dy};
    if (!border) {
        // Fill between the two edge crossings on each visible scanline.
        int h = MAX(abs(dy), abs(py));
        int first = MAX(c->clip.top, y - h), last = MIN(c->clip.bottom, y + h);
        for (int row = first; row < last; ++row) {
            double left = x + UINT16_MAX, right = x - UINT16_MAX;
            for (int i = 0; i < 4; ++i) {
                int a = ys[i], b = ys[i + 1];
                if (row < MIN(a, b) || row >= MAX(a, b))
                    continue;
                double at = xs[i] + (double)(row - a) * (xs[i + 1] - xs[i]) / (b - a);
                left = MIN(left, at);
                right = MAX(right, at);
            }
            int start = (int)ceil(left), end = (int)floor(right);
            fill_rect(c, intersect(c->clip, start, row, end - start + 1, 1), pixel);
        }
    }
    for (int i = 0; i < 4; ++i)
        stroke(c, xs[i], ys[i], xs[i + 1], ys[i + 1], pixel);
    ++c->revision;
    return 0;
}

static int circle(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = coordinate(L, 2), y = coordinate(L, 3), r = game_play_integer(L, 4, 0, UINT16_MAX);
    uint32_t pixel = color(L, 5);
    bool border = outline(L, 7);
    int a = r, b = 0, error = 1 - r;
    while (a >= b) {
        for (int sign = -1; sign <= 1; sign += 2) {
            if (border) {
                put(c, x + a, y + sign * b, pixel);
                put(c, x - a, y + sign * b, pixel);
                put(c, x + b, y + sign * a, pixel);
                put(c, x - b, y + sign * a, pixel);
            } else {
                fill_rect(c, intersect(c->clip, x - a, y + sign * b, 2 * a + 1, 1), pixel);
                if (error >= 0)
                    fill_rect(c, intersect(c->clip, x - b, y + sign * a, 2 * b + 1, 1), pixel);
            }
        }
        if (error >= 0)
            error -= 2 * --a;
        error += 2 * ++b + 1;
    }
    ++c->revision;
    return 0;
}

static int flood(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = coordinate(L, 2), y = coordinate(L, 3);
    uint32_t pixel = color(L, 4);
    CanvasClip b = c->clip;
    if (!inside(b, x, y))
        return 0;
    int start = y * c->width + x;
    if (c->pixels[start] == pixel)
        return 0;
    int *queue =
        lua_newuserdata(L, (size_t)(b.right - b.left) * (b.bottom - b.top) * sizeof *queue);
    // The allocation may have run a finalizer that edited the seed.
    uint32_t old = c->pixels[start];
    if (old == pixel)
        return 0;
    // Mark on enqueue. Each cell enters the queue at most once.
    int end = 0;
    queue[end++] = start;
    c->pixels[start] = pixel;
    for (int i = 0; i < end; ++i) {
        int p = queue[i];
        x = p % c->width;
        y = p / c->width;
        int neighbors[] = {p - 1, p + 1, p - c->width, p + c->width};
        bool valid[] = {x > b.left, x + 1 < b.right, y > b.top, y + 1 < b.bottom};
        for (int j = 0; j < 4; ++j) {
            int q = neighbors[j];
            if (valid[j] && c->pixels[q] == old) {
                c->pixels[q] = pixel;
                queue[end++] = q;
            }
        }
    }
    ++c->revision;
    return 0;
}

static int crop(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int w = dimension(L, 4), h = dimension(L, 5);
    int x = game_play_integer(L, 2, 0, c->width - w), y = game_play_integer(L, 3, 0, c->height - h);
    GameCanvas *out = allocate(L, w, h);
    for (int j = 0; j < h; ++j)
        memcpy(out->pixels + j * w, c->pixels + (y + j) * c->width + x, w * sizeof(uint32_t));
    return 1;
}

static int resize(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int w = dimension(L, 2), h = dimension(L, 3);
    GameCanvas *out = allocate(L, w, h);
    for (int y = 0; y < h; ++y) {
        const uint32_t *row = c->pixels + texture_coordinate(c->height, y, h) * c->width;
        for (int x = 0; x < w; ++x)
            out->pixels[y * w + x] = row[texture_coordinate(c->width, x, w)];
    }
    return 1;
}

static int transform(lua_State *L) {
    static const char *const modes[] = {"flip_x", "flip_y", "cw", "ccw", "half", NULL};
    enum { FLIP_X, FLIP_Y, CW, CCW, HALF };
    GameCanvas *c = game_canvas_check(L);
    game_text_string(L, 2, 6);
    int mode = luaL_checkoption(L, 2, NULL, modes);
    bool swap = mode == CW || mode == CCW;
    int w = c->width, h = c->height;
    GameCanvas *out = allocate(L, swap ? h : w, swap ? w : h);
    for (int y = 0; y < h; ++y) {
        int v = mode == FLIP_Y || mode == CW || mode == HALF ? h - 1 - y : y;
        for (int x = 0; x < w; ++x) {
            int u = mode == FLIP_X || mode == CCW || mode == HALF ? w - 1 - x : x;
            out->pixels[swap ? u * h + v : v * w + u] = c->pixels[y * w + x];
        }
    }
    return 1;
}

static unsigned product(unsigned a, unsigned b) {
    return (a * b + 127) / 255;
}

// Source over destination. Keep the full weight denominator until the last
// division so translucent colors survive a round trip through clear layers.
static uint32_t over(uint32_t dst, uint32_t src, unsigned alpha) {
    if (!alpha)
        return dst;
    if (alpha == 255 || !(dst >> 24))
        return (src & 0xffffff) | alpha << 24;
    if ((dst >> 24) == 255) {
        uint32_t result = 0xff000000;
        for (int shift = 0; shift <= 16; shift += 8) {
            unsigned channel =
                ((src >> shift) & 255) * alpha + ((dst >> shift) & 255) * (255 - alpha);
            result |= ((channel + 127) / 255) << shift;
        }
        return result;
    }
    unsigned a = 255 * alpha, b = (255 - alpha) * (dst >> 24), sum = a + b;
    uint32_t result = ((sum + 127) / 255) << 24;
    for (int shift = 0; shift <= 16; shift += 8) {
        unsigned channel = ((src >> shift) & 255) * a + ((dst >> shift) & 255) * b;
        result |= ((channel + sum / 2) / sum) << shift;
    }
    return result;
}

static int blit(lua_State *L) {
    GameCanvas *dst = game_canvas_check(L);
    const GameCanvas *src = luaL_checkudata(L, 2, CANVAS);
    int x = coordinate(L, 3), y = coordinate(L, 4);
    unsigned alpha = opacity(L, 5);
    static const char *const modes[] = {"over", "copy", "mask", "erase", NULL};
    enum { OVER, COPY, MASK, ERASE };
    if (!lua_isnoneornil(L, 6))
        game_text_string(L, 6, 5);
    int mode = luaL_checkoption(L, 6, "over", modes);
    int u = 0, v = 0, w = src->width, h = src->height;
    if (lua_gettop(L) > 6) {
        w = dimension(L, 9);
        h = dimension(L, 10);
        u = game_play_integer(L, 7, 0, src->width - w);
        v = game_play_integer(L, 8, 0, src->height - h);
    }
    CanvasClip b = intersect(dst->clip, x, y, w, h);
    if (b.right == b.left || (!alpha && (mode == OVER || mode == ERASE)))
        return 0;
    // Like memmove, visit the last row/column first when the corresponding
    // destination lies ahead of the source. No snapshot allocation is needed.
    bool bottom = dst == src && y > v, reverse = dst == src && y == v && x > u;
    int width = b.right - b.left;
    for (int j = 0; j < b.bottom - b.top; ++j) {
        int row = bottom ? b.bottom - 1 - j : b.top + j;
        uint32_t *d = dst->pixels + row * dst->width + b.left;
        const uint32_t *s = src->pixels + (v + row - y) * src->width + (u + b.left - x);
        if (mode == COPY && alpha == 255) {
            memmove(d, s, width * sizeof *d);
            continue;
        }
        for (int k = 0; k < width; ++k) {
            int i = reverse ? width - 1 - k : k;
            unsigned a = product(s[i] >> 24, alpha);
            if (mode == OVER)
                d[i] = over(d[i], s[i], a);
            else if (mode == COPY)
                d[i] = (s[i] & 0xffffff) | a << 24;
            else
                d[i] = (d[i] & 0xffffff) | product(d[i] >> 24, mode == MASK ? a : 255 - a) << 24;
        }
    }
    ++dst->revision;
    return 0;
}

// Five columns per glyph, top bit of the design in bit zero. Lowercase
// shares the capitals. No window, platform fonts or shaping state required.
static const uint8_t letters[][5] = {
    ['!'] = {0, 0, 95},
    ['"'] = {0, 7, 0, 7},
    ['#'] = {20, 127, 20, 127, 20},
    ['$'] = {36, 42, 127, 42, 18},
    ['%'] = {67, 35, 16, 76, 66},
    ['&'] = {54, 73, 85, 34, 80},
    [39] = {0, 0, 7},
    ['('] = {0, 28, 34, 65},
    [')'] = {0, 65, 34, 28},
    ['*'] = {20, 8, 62, 8, 20},
    ['+'] = {8, 8, 62, 8, 8},
    [','] = {0, 64, 48},
    ['-'] = {8, 8, 8, 8, 8},
    ['.'] = {0, 96, 96},
    ['/'] = {64, 32, 16, 8, 4},
    ['0'] = {62, 81, 73, 69, 62},
    ['1'] = {0, 66, 127, 64},
    ['2'] = {98, 81, 73, 73, 70},
    ['3'] = {34, 65, 73, 73, 54},
    ['4'] = {24, 20, 18, 127, 16},
    ['5'] = {39, 69, 69, 69, 57},
    ['6'] = {62, 73, 73, 73, 50},
    ['7'] = {1, 97, 17, 9, 7},
    ['8'] = {54, 73, 73, 73, 54},
    ['9'] = {38, 73, 73, 73, 62},
    [':'] = {0, 54, 54},
    [';'] = {0, 70, 54},
    ['<'] = {8, 20, 34, 65},
    ['='] = {20, 20, 20, 20, 20},
    ['>'] = {65, 34, 20, 8},
    ['?'] = {2, 1, 81, 9, 6},
    ['@'] = {62, 65, 93, 85, 30},
    ['A'] = {126, 9, 9, 9, 126},
    ['B'] = {127, 73, 73, 73, 54},
    ['C'] = {62, 65, 65, 65, 34},
    ['D'] = {127, 65, 65, 34, 28},
    ['E'] = {127, 73, 73, 73, 65},
    ['F'] = {127, 9, 9, 9, 1},
    ['G'] = {62, 65, 73, 73, 58},
    ['H'] = {127, 8, 8, 8, 127},
    ['I'] = {0, 65, 127, 65},
    ['J'] = {32, 64, 64, 64, 63},
    ['K'] = {127, 8, 20, 34, 65},
    ['L'] = {127, 64, 64, 64, 64},
    ['M'] = {127, 2, 12, 2, 127},
    ['N'] = {127, 4, 8, 16, 127},
    ['O'] = {62, 65, 65, 65, 62},
    ['P'] = {127, 9, 9, 9, 6},
    ['Q'] = {62, 65, 81, 33, 94},
    ['R'] = {127, 9, 25, 41, 70},
    ['S'] = {38, 73, 73, 73, 50},
    ['T'] = {1, 1, 127, 1, 1},
    ['U'] = {63, 64, 64, 64, 63},
    ['V'] = {31, 32, 64, 32, 31},
    ['W'] = {63, 64, 56, 64, 63},
    ['X'] = {99, 20, 8, 20, 99},
    ['Y'] = {3, 4, 120, 4, 3},
    ['Z'] = {97, 81, 73, 69, 67},
    ['['] = {0, 127, 65, 65},
    [92] = {4, 8, 16, 32, 64},
    [']'] = {0, 65, 65, 127},
    ['^'] = {4, 2, 1, 2, 4},
    ['_'] = {64, 64, 64, 64, 64},
    [96] = {0, 1, 2},
    ['{'] = {0, 8, 54, 65},
    ['|'] = {0, 0, 127},
    ['}'] = {0, 65, 54, 8},
    ['~'] = {8, 4, 8, 16, 8},
};

static int bitmap(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int left = coordinate(L, 2), y = coordinate(L, 3);
    const char *s = game_text_string(L, 4, SIZE_MAX);
    uint32_t pixel = color(L, 5);
    int x = left;
    for (; *s && y < c->clip.bottom; s = g_utf8_next_char(s)) {
        if (*s == '\n') {
            x = left;
            y += 8;
            continue;
        }
        if (x >= c->clip.right)
            continue;
        unsigned ch = (unsigned char)*s;
        if (ch >= 'a' && ch <= 'z')
            ch -= 'a' - 'A';
        if (ch < 32 || ch > 126)
            ch = '?';
        for (int i = 0; i < 5; ++i)
            for (int j = 0; j < 7; ++j)
                if (letters[ch][i] & (1 << j)) {
                    int px = x + i, py = y + j;
                    if (inside(c->clip, px, py)) {
                        uint32_t *d = &c->pixels[py * c->width + px];
                        *d = over(*d, pixel, pixel >> 24);
                    }
                }
        x += 6;
    }
    ++c->revision;
    return 0;
}

static int label(lua_State *L) {
    GameCanvas *c = game_canvas_check(L);
    int x = game_text_coordinate(L, 2), y = game_text_coordinate(L, 3);
    PangoLayout *layout = game_text_layout(L, 4);
    uint32_t pixel = color(L, 5);
    PangoRectangle ink;
    pango_layout_get_pixel_extents(layout, &ink, NULL);
    CanvasClip b = intersect(c->clip, x + ink.x, y + ink.y, ink.width, ink.height);
    if (b.right == b.left)
        return 0;
    cairo_surface_t *mask =
        cairo_image_surface_create(CAIRO_FORMAT_A8, b.right - b.left, b.bottom - b.top);
    cairo_t *cr = cairo_create(mask);
    cairo_move_to(cr, x - b.left, y - b.top);
    pango_cairo_show_layout(cr, layout);
    cairo_status_t status = cairo_status(cr);
    cairo_destroy(cr);
    cairo_surface_flush(mask);
    if (status != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(mask);
        return luaL_error(L, "render label: %s", cairo_status_to_string(status));
    }
    const uint8_t *row = cairo_image_surface_get_data(mask);
    for (int j = b.top; j < b.bottom; ++j) {
        for (int i = b.left; i < b.right; ++i) {
            uint32_t *d = &c->pixels[j * c->width + i];
            *d = over(*d, pixel, product(pixel >> 24, row[i - b.left]));
        }
        row += cairo_image_surface_get_stride(mask);
    }
    cairo_surface_destroy(mask);
    ++c->revision;
    return 0;
}

void game_canvas_register(lua_State *L) {
    static const luaL_Reg constructors[] = {{"canvas", create},
                                            {"canvas_rgba", rgba_input},
                                            {"canvas_indexed", indexed_input},
                                            {NULL, NULL}};
    static const luaL_Reg methods[] = {
        {"size", size},     {"rgba", rgba},   {"indexed", indexed}, {"get", get},
        {"point", point},   {"clip", clip},   {"fill", fill},       {"rect", rect},
        {"circle", circle}, {"arc", arc},     {"diamond", diamond}, {"line", line},
        {"flood", flood},   {"crop", crop},   {"resize", resize},   {"transform", transform},
        {"blit", blit},     {"text", bitmap}, {"label", label},     {NULL, NULL}};
    luaL_register(L, NULL, constructors);
    luaL_newmetatable(L, CANVAS);
    lua_pushliteral(L, "canvas");
    lua_setfield(L, -2, "__metatable");
    lua_newtable(L);
    luaL_register(L, NULL, methods);
    game_canvas_fx_register(L);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);
}
