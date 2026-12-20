#include "game_helpers.h"
#include "seed.h"
#include "texture.h"

#include <inttypes.h>
#include <lauxlib.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

bool game_helpers_read_seed(lua_State *L, int index, uint64_t *seed) {
    if (lua_type(L, index) == LUA_TNUMBER) {
        double value = lua_tonumber(L, index);
        if (!(value >= 0 && value < 0x1p53 && (uint64_t)value == value))
            return false;
        *seed = (uint64_t)value;
        return true;
    }
    if (lua_type(L, index) != LUA_TSTRING)
        return false;
    size_t size;
    const char *text = lua_tolstring(L, index, &size);
    return strlen(text) == size && seed_parse(text, seed);
}

static uint64_t check_seed(lua_State *L, int index) {
    uint64_t seed;
    luaL_argcheck(L, game_helpers_read_seed(L, index, &seed), index,
                  "expected an exact unsigned integer or decimal seed string");
    return seed;
}

static double number(lua_State *L, int index) {
    luaL_checktype(L, index, LUA_TNUMBER);
    double value = lua_tonumber(L, index);
    luaL_argcheck(L, isfinite(value), index, "expected a finite number");
    return value;
}

static int integer(lua_State *L, int index, int low, int high) {
    double value = number(L, index);
    luaL_argcheck(L, value >= low && value <= high && (int)value == value, index,
                  "expected an integer in range");
    return (int)value;
}

static int clamp(lua_State *L) {
    double value = number(L, 1), low = number(L, 2), high = number(L, 3);
    luaL_argcheck(L, low <= high, 3, "upper bound below lower bound");
    lua_pushnumber(L, value < low ? low : value > high ? high : value);
    return 1;
}

static double interpolate(double a, double b, double t) {
    // Opposite signs can overflow b - a even with finite endpoints.
    if ((a < 0) != (b < 0))
        return (1 - t) * a + t * b;
    return t <= 0.5 ? a + (b - a) * t : b + (a - b) * (1 - t);
}

static int lerp(lua_State *L) {
    double a = number(L, 1), b = number(L, 2), t = number(L, 3);
    luaL_argcheck(L, t >= 0 && t <= 1, 3, "expected a weight from 0 to 1");
    lua_pushnumber(L, interpolate(a, b, t));
    return 1;
}

static int push_seed(lua_State *L, uint64_t seed) {
    char text[sizeof "18446744073709551615"];
    snprintf(text, sizeof text, "%" PRIu64, seed);
    lua_pushstring(L, text);
    return 1;
}

static int word(lua_State *L) {
    uint64_t seed = check_seed(L, 1), index = check_seed(L, 2);
    return push_seed(L, seed_word(seed, index));
}

static int xy(lua_State *L) {
    uint64_t seed = check_seed(L, 1);
    int x = integer(L, 2, INT32_MIN, INT32_MAX), y = integer(L, 3, INT32_MIN, INT32_MAX);
    return push_seed(L, seed_xy(seed, x, y));
}

static double unit(uint64_t word) {
    return (word >> 11) * 0x1p-53;
}

static int random_draw(lua_State *L) {
    uint64_t seed = check_seed(L, 1), index = check_seed(L, 2);
    lua_pushnumber(L, unit(seed_word(seed, index)));
    return 1;
}

static int push_bytes(lua_State *L, const uint8_t *data, size_t size) {
    lua_pushlstring(L, (const char *)data, size);
    return 1;
}

static int random_bytes(lua_State *L) {
    uint64_t seed = check_seed(L, 1), index = check_seed(L, 2);
    size_t size = integer(L, 3, 0, TEXTURE_PIXELS);
    uint8_t *out = lua_newuserdata(L, size);
    for (size_t i = 0; i < size; ++i)
        out[i] = seed_word(seed, index + i) >> 56;
    return push_bytes(L, out, size);
}

static double smooth(double t) {
    return t * t * (3 - 2 * t);
}

// Floor before converting to unsigned so the lattice continues across zero.
// Unsigned neighbors also let the last signed coordinate be sampled safely.
static double value_noise(uint64_t seed, double x, double y) {
    int32_t col = floor(x), row = floor(y);
    uint32_t u = col, v = row;
    double t = smooth(x - col);
    double top = interpolate(unit(seed_xy(seed, u, v)), unit(seed_xy(seed, u + 1, v)), t);
    double bottom =
        interpolate(unit(seed_xy(seed, u, v + 1)), unit(seed_xy(seed, u + 1, v + 1)), t);
    return interpolate(top, bottom, smooth(y - row));
}

static int noise2d(lua_State *L) {
    uint64_t seed = check_seed(L, 1);
    double x = number(L, 2), y = number(L, 3);
    luaL_argcheck(L, x >= INT32_MIN && x <= INT32_MAX, 2, "coordinate out of range");
    luaL_argcheck(L, y >= INT32_MIN && y <= INT32_MAX, 3, "coordinate out of range");
    lua_pushnumber(L, value_noise(seed, x, y));
    return 1;
}

typedef struct {
    int width, height;
} Size;

static Size dimensions(lua_State *L, int index) {
    int width = integer(L, index, 1, UINT16_MAX);
    int height = integer(L, index + 1, 1, UINT16_MAX);
    luaL_argcheck(L, height <= TEXTURE_PIXELS / width, index + 1, "too many pixels");
    return (Size){width, height};
}

static int noise_grid(lua_State *L) {
    uint64_t seed = check_seed(L, 1);
    Size size = dimensions(L, 4);
    int x = integer(L, 2, INT32_MIN, INT32_MAX - (size.width - 1));
    int y = integer(L, 3, INT32_MIN, INT32_MAX - (size.height - 1));
    double spacing = integer(L, 6, 1, UINT16_MAX);
    size_t count = size.width * size.height;
    uint8_t *out = lua_newuserdata(L, count);
    for (int j = 0; j < size.height; ++j)
        for (int i = 0; i < size.width; ++i)
            out[j * size.width + i] = value_noise(seed, (x + i) / spacing, (y + j) / spacing) * 256;
    return push_bytes(L, out, count);
}

static const uint8_t *bytes(lua_State *L, int index, size_t *size) {
    luaL_checktype(L, index, LUA_TSTRING);
    return (const uint8_t *)lua_tolstring(L, index, size);
}

static int bytes_count(lua_State *L) {
    size_t size, count = 0;
    const uint8_t *data = bytes(L, 1, &size);
    uint8_t value = integer(L, 2, 0, UINT8_MAX);
    for (size_t i = 0; i < size; ++i)
        count += data[i] == value;
    lua_pushnumber(L, count);
    return 1;
}

static int bytes_map(lua_State *L) {
    size_t size, length;
    const uint8_t *data = bytes(L, 1, &size);
    const uint8_t *lookup = bytes(L, 2, &length);
    luaL_argcheck(L, length == 256, 2, "expected a 256-byte lookup table");
    luaL_Buffer out;
    luaL_buffinit(L, &out);
    for (size_t i = 0; i < size; ++i)
        luaL_addchar(&out, lookup[data[i]]);
    luaL_pushresult(&out);
    return 1;
}

static int color(lua_State *L) {
    lua_pushinteger(L, texture_color(integer(L, 1, 0, UINT8_MAX)));
    return 1;
}

static int is_paint(lua_State *L) {
    lua_pushboolean(L, texture_is_paint(integer(L, 1, 0, UINT8_MAX)));
    return 1;
}

static const uint8_t *image(lua_State *L, Size size) {
    size_t count;
    const uint8_t *pixels = bytes(L, 1, &count);
    luaL_argcheck(L, count == (size_t)size.width * size.height, 1, "wrong pixel count");
    return pixels;
}

static int resize(lua_State *L) {
    Size src = dimensions(L, 2), dst = dimensions(L, 4);
    const uint8_t *pixels = image(L, src);
    size_t count = dst.width * dst.height;
    uint8_t *out = lua_newuserdata(L, count);
    for (int y = 0; y < dst.height; ++y)
        for (int x = 0; x < dst.width; ++x)
            out[y * dst.width + x] =
                pixels[texture_offset(src.width, src.height, x, y, dst.width, dst.height)];
    return push_bytes(L, out, count);
}

static int crop(lua_State *L) {
    Size src = dimensions(L, 2), dst = dimensions(L, 6);
    const uint8_t *pixels = image(L, src);
    int x = integer(L, 4, 0, src.width - dst.width);
    int y = integer(L, 5, 0, src.height - dst.height);
    size_t count = dst.width * dst.height;
    uint8_t *out = lua_newuserdata(L, count);
    for (int j = 0; j < dst.height; ++j)
        memcpy(out + j * dst.width, pixels + (y + j) * src.width + x, dst.width);
    return push_bytes(L, out, count);
}

void game_helpers_register(lua_State *L) {
    static const luaL_Reg helpers[] = {
        {"clamp", clamp},
        {"lerp", lerp},
        {"seed_word", word},
        {"seed_xy", xy},
        {"random", random_draw},
        {"random_bytes", random_bytes},
        {"noise2d", noise2d},
        {"noise_grid", noise_grid},
        {"bytes_count", bytes_count},
        {"bytes_map", bytes_map},
        {"texture_color", color},
        {"texture_is_paint", is_paint},
        {"texture_resize", resize},
        {"texture_crop", crop},
        {NULL, NULL},
    };
    luaL_register(L, NULL, helpers);
}
