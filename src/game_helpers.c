#include "game_helpers.h"
#include "game_assets.h"
#include "game_canvas.h"
#include "game_text.h"
#include "game_data.h"
#include "game_image.h"
#include "seed.h"
#include "texture.h"

#include <lauxlib.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void *game_helpers_grow(lua_State *L, void *items, size_t *capacity, size_t width) {
    size_t max = SIZE_MAX / width;
    if (*capacity == max)
        luaL_error(L, "array too large");
    size_t next = *capacity > max / 2 ? max : 2 * *capacity;
    if (!next)
        next = max < 16 ? max : 16;
    void *grown = realloc(items, next * width);
    if (!grown)
        luaL_error(L, "cannot grow array");
    *capacity = next;
    return grown;
}

// Lua strings may contain embedded zeros, unlike paths, option names and SDL titles.
const char *game_helpers_string(lua_State *L, int index) {
    if (lua_type(L, index) != LUA_TSTRING)
        return NULL;
    size_t size;
    const char *s = lua_tolstring(L, index, &size);
    return strlen(s) == size ? s : NULL;
}

char *game_helpers_copy(lua_State *L, const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (!copy)
        luaL_error(L, "cannot copy string");
    memcpy(copy, text, length);
    return copy;
}

// These modules export their Lua loaders without C headers.
int luaopen_utf8(lua_State *L);
int luaopen_lpeg(lua_State *L);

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

uint64_t game_helpers_count(lua_State *L, int index, uint64_t minimum) {
    uint64_t n;
    luaL_checktype(L, index, LUA_TNUMBER);
    luaL_argcheck(L, game_helpers_read_seed(L, index, &n) && n >= minimum, index,
                  "expected an exact integer in range");
    return n;
}

static uint64_t check_seed(lua_State *L, int index) {
    uint64_t seed;
    luaL_argcheck(L, game_helpers_read_seed(L, index, &seed), index,
                  "expected an exact unsigned integer or decimal seed string");
    return seed;
}

double game_helpers_number(lua_State *L, int index) {
    luaL_checktype(L, index, LUA_TNUMBER);
    double value = lua_tonumber(L, index);
    luaL_argcheck(L, isfinite(value), index, "expected a finite number");
    return value;
}

static int integer(lua_State *L, int index, int low, int high) {
    double value = game_helpers_number(L, index);
    luaL_argcheck(L, value >= low && value <= high && (int)value == value, index,
                  "expected an integer in range");
    return (int)value;
}

// Avoid rounding a 64-bit seed through a Lua number.
static int seed_mod(lua_State *L) {
    uint64_t seed;
    if (!game_helpers_read_seed(L, 1, &seed))
        return luaL_error(L, "invalid seed");
    uint64_t divisor = game_helpers_count(L, 2, 1);
    unsigned shift = lua_isnoneornil(L, 3) ? 0 : integer(L, 3, 0, 63);
    lua_pushnumber(L, (seed >> shift) % divisor);
    return 1;
}

static int clamp(lua_State *L) {
    double value = game_helpers_number(L, 1), low = game_helpers_number(L, 2);
    double high = game_helpers_number(L, 3);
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
    double a = game_helpers_number(L, 1), b = game_helpers_number(L, 2),
           t = game_helpers_number(L, 3);
    luaL_argcheck(L, t >= 0 && t <= 1, 3, "expected a weight from 0 to 1");
    lua_pushnumber(L, interpolate(a, b, t));
    return 1;
}

static int truncate(lua_State *L) {
    lua_pushnumber(L, trunc(game_helpers_number(L, 1)));
    return 1;
}

int game_helpers_push_seed(lua_State *L, uint64_t seed) {
    // Lobby reads and callbacks share this exact decimal representation.
    char digits[sizeof "18446744073709551615" - 1];
    size_t start = sizeof digits;
    do {
        digits[--start] = '0' + seed % 10;
        seed /= 10;
    } while (seed);
    lua_pushlstring(L, digits + start, sizeof digits - start);
    return 1;
}

static int word(lua_State *L) {
    uint64_t seed = check_seed(L, 1), index = check_seed(L, 2);
    return game_helpers_push_seed(L, seed_word(seed, index));
}

static int xy(lua_State *L) {
    uint64_t seed = check_seed(L, 1);
    int x = integer(L, 2, INT32_MIN, INT32_MAX), y = integer(L, 3, INT32_MIN, INT32_MAX);
    return game_helpers_push_seed(L, seed_xy(seed, x, y));
}

static double unit(uint64_t word) {
    return (word >> 11) * 0x1p-53;
}

static int random_draw(lua_State *L) {
    uint64_t seed = check_seed(L, 1), index = check_seed(L, 2);
    lua_pushnumber(L, unit(seed_word(seed, index)));
    return 1;
}

static int random_int(lua_State *L) {
    uint64_t seed = check_seed(L, 1), index = check_seed(L, 2);
    uint64_t bound = game_helpers_count(L, 3, 1);
    lua_pushnumber(L, seed_word(seed, index) % bound);
    return 1;
}

static int push_bytes(lua_State *L, const uint8_t *data, size_t size) {
    lua_pushlstring(L, (const char *)data, size);
    return 1;
}

static int random_bytes(lua_State *L) {
    uint64_t seed = check_seed(L, 1), index = check_seed(L, 2);
    size_t size = integer(L, 3, 0, INT_MAX);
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
    double x = game_helpers_number(L, 2), y = game_helpers_number(L, 3);
    luaL_argcheck(L, x >= INT32_MIN && x <= INT32_MAX, 2, "coordinate out of range");
    luaL_argcheck(L, y >= INT32_MIN && y <= INT32_MAX, 3, "coordinate out of range");
    lua_pushnumber(L, value_noise(seed, x, y));
    return 1;
}

typedef struct {
    int width, height;
} Size;

static Size dimensions(lua_State *L, int index) {
    // These helpers index byte strings with int. Only registered images
    // need to fit the 16-bit texel offset.
    int width = integer(L, index, 1, INT_MAX);
    int height = integer(L, index + 1, 1, INT_MAX / width);
    return (Size){width, height};
}

GameGridBounds game_helpers_grid_bounds(lua_State *L, int index) {
    Size size = dimensions(L, index + 2);
    int x = integer(L, index, INT32_MIN, INT32_MAX - (size.width - 1));
    int y = integer(L, index + 1, INT32_MIN, INT32_MAX - (size.height - 1));
    return (GameGridBounds){x, y, size.width, size.height};
}

static int noise_grid(lua_State *L) {
    uint64_t seed = check_seed(L, 1);
    GameGridBounds grid = game_helpers_grid_bounds(L, 2);
    double spacing = game_helpers_count(L, 6, 1);
    size_t count = grid.width * grid.height;
    uint8_t *out = lua_newuserdata(L, count);
    for (int j = 0; j < grid.height; ++j)
        for (int i = 0; i < grid.width; ++i)
            out[j * grid.width + i] =
                value_noise(seed, (grid.x + i) / spacing, (grid.y + j) / spacing) * 256;
    return push_bytes(L, out, count);
}

static const uint8_t *bytes(lua_State *L, int index, size_t *size) {
    luaL_checktype(L, index, LUA_TSTRING);
    return (const uint8_t *)lua_tolstring(L, index, size);
}

static int floor_divide(int value, int64_t divisor) {
    return value / divisor - (value % divisor < 0);
}

// Take the remainder before any conversion to a Lua number. Adjacent
// rectangles sample the same field even when their coordinates are negative.
static int random_grid(lua_State *L) {
    uint64_t seed = check_seed(L, 1);
    GameGridBounds grid = game_helpers_grid_bounds(L, 2);
    size_t length;
    const uint8_t *choices = NULL;
    if (lua_type(L, 6) == LUA_TNUMBER) {
        length = integer(L, 6, 1, 256);
    } else {
        choices = bytes(L, 6, &length);
        luaL_argcheck(L, length, 6, "expected a nonempty string of choices");
    }
    int bits = lua_isnoneornil(L, 7) ? 64 : integer(L, 7, 1, 64);
    int64_t step_x = lua_isnoneornil(L, 8) ? 1 : game_helpers_count(L, 8, 1);
    int64_t step_y = lua_isnoneornil(L, 9) ? 1 : game_helpers_count(L, 9, 1);
    uint64_t mask = UINT64_MAX >> (64 - bits);
    size_t count = grid.width * grid.height;
    uint8_t *out = lua_newuserdata(L, count);
    for (int j = 0; j < grid.height; ++j) {
        int row = floor_divide(grid.y + j, step_y);
        for (int i = 0; i < grid.width; ++i) {
            int col = floor_divide(grid.x + i, step_x);
            size_t value = (seed_xy(seed, col, row) & mask) % length;
            out[j * grid.width + i] = choices ? choices[value] : (uint8_t)value;
        }
    }
    return push_bytes(L, out, count);
}

static bool name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

// Leave one string for luaL_addvalue. Look up only the supplied data, without
// running __index or __tostring while expanding a template.
static void template_value(lua_State *L, const char *name, size_t length) {
    lua_pushlstring(L, name, length);
    lua_rawget(L, 2);
    int type = lua_type(L, -1);
    if (type == LUA_TBOOLEAN) {
        bool value = lua_toboolean(L, -1);
        lua_pop(L, 1);
        lua_pushstring(L, value ? "true" : "false");
    } else if (type != LUA_TSTRING && !(type == LUA_TNUMBER && isfinite(lua_tonumber(L, -1)))) {
        lua_pushlstring(L, name, length);
        luaL_error(L, "missing or invalid template field '%s'", lua_tostring(L, -1));
    }
}

static int text_template(lua_State *L) {
    luaL_checktype(L, 1, LUA_TSTRING);
    luaL_checktype(L, 2, LUA_TTABLE);
    size_t size;
    const char *text = lua_tolstring(L, 1, &size);

    luaL_Buffer out;
    luaL_buffinit(L, &out);
    for (size_t i = 0; i < size;) {
        char c = text[i++];
        if ((c == '{' || c == '}') && i < size && text[i] == c) {
            ++i;
        } else if (c == '{') {
            size_t start = i;
            if (i == size || !name_start(text[i]))
                return luaL_error(L, "invalid template field at byte %d", (int)start);
            ++i;
            while (i < size && (name_start(text[i]) || (text[i] >= '0' && text[i] <= '9')))
                ++i;
            if (i == size || text[i] != '}')
                return luaL_error(L, "invalid template field at byte %d", (int)start);
            template_value(L, text + start, i - start);
            luaL_addvalue(&out);
            ++i;
            continue;
        } else if (c == '}') {
            return luaL_error(L, "unmatched '}' at byte %d", (int)i);
        }
        luaL_addchar(&out, c);
    }
    luaL_pushresult(&out);
    return 1;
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

static int bytes_pack(lua_State *L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    size_t count = lua_objlen(L, 1);
    luaL_argcheck(L, count <= INT_MAX, 1, "too many bytes");
    uint8_t *out = lua_newuserdata(L, count);
    for (int i = 0; i < (int)count; ++i) {
        lua_rawgeti(L, 1, i + 1);
        double value = lua_tonumber(L, -1);
        if (lua_type(L, -1) != LUA_TNUMBER || !(value >= 0 && value <= UINT8_MAX) ||
            (int)value != value)
            return luaL_error(L, "expected an integer byte at position %d", i + 1);
        out[i] = (uint8_t)value;
        lua_pop(L, 1);
    }
    return push_bytes(L, out, count);
}

static int color(lua_State *L) {
    lua_pushinteger(L, texture_color(integer(L, 1, 0, UINT8_MAX)));
    return 1;
}

static int is_paint(lua_State *L) {
    lua_pushboolean(L, texture_is_paint(integer(L, 1, 0, UINT8_MAX)));
    return 1;
}

static const uint8_t *image(lua_State *L, int index, Size size) {
    size_t count;
    const uint8_t *pixels = bytes(L, index, &count);
    luaL_argcheck(L, count == (size_t)size.width * size.height, index, "wrong pixel count");
    return pixels;
}

static int resize(lua_State *L) {
    Size src = dimensions(L, 2), dst = dimensions(L, 4);
    const uint8_t *pixels = image(L, 1, src);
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
    const uint8_t *pixels = image(L, 1, src);
    int x = integer(L, 4, 0, src.width - dst.width);
    int y = integer(L, 5, 0, src.height - dst.height);
    size_t count = dst.width * dst.height;
    uint8_t *out = lua_newuserdata(L, count);
    for (int j = 0; j < dst.height; ++j)
        memcpy(out + j * dst.width, pixels + (y + j) * src.width + x, dst.width);
    return push_bytes(L, out, count);
}

static int palette_index(lua_State *L) {
    uint32_t rgb = integer(L, 1, 0, 0xffffff);
    int alpha = lua_isnoneornil(L, 2) ? 255 : integer(L, 2, 0, UINT8_MAX);
    lua_pushinteger(L, alpha < 128 ? 0 : game_image_index(rgb));
    return 1;
}

static Game *current_game(lua_State *L) {
    return lua_touserdata(L, lua_upvalueindex(1));
}

static Game *host_game(lua_State *L) {
    Game *game = current_game(L);
    if (game->role != GAME_HOST)
        luaL_error(L, "only the host can change the texture catalog");
    return game;
}

static const char *texture_name(lua_State *L, int index) {
    size_t length;
    const char *name = (const char *)bytes(L, index, &length);
    luaL_argcheck(L, length && length <= TEXTURE_NAME && !memchr(name, 0, length), index,
                  "expected a texture name of 1 to 63 bytes without NUL");
    return name;
}

static TextureId lookup(lua_State *L, const TextureCatalog *catalog) {
    if (lua_type(L, 1) == LUA_TSTRING)
        return texture_find(catalog, texture_name(L, 1));
    return integer(L, 1, 1, UINT16_MAX);
}

static int push_image(lua_State *L, const uint8_t *pixels, Size size) {
    push_bytes(L, pixels, size.width * size.height);
    lua_pushinteger(L, size.width);
    lua_pushinteger(L, size.height);
    return 3;
}

static int texture_rows(lua_State *L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    int transparent = 0;
    if (!lua_isnoneornil(L, 2)) {
        size_t length;
        const uint8_t *marker = bytes(L, 2, &length);
        luaL_argcheck(L, length == 1, 2, "expected one transparent byte");
        transparent = marker[0];
    }
    size_t height = lua_objlen(L, 1), width;
    luaL_argcheck(L, height >= 1 && height <= INT_MAX, 1, "row count out of range");
    lua_rawgeti(L, 1, 1);
    luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, 1, "expected rows of bytes");
    width = lua_objlen(L, -1);
    lua_pop(L, 1);
    luaL_argcheck(L, width >= 1 && width <= INT_MAX / height, 1, "image dimensions out of range");
    uint8_t *out = lua_newuserdata(L, width * height);
    for (int y = 0; y < (int)height; ++y) {
        size_t length;
        lua_rawgeti(L, 1, y + 1);
        if (lua_type(L, -1) != LUA_TSTRING)
            return luaL_error(L, "expected a string at row %d", y + 1);
        const uint8_t *row = (const uint8_t *)lua_tolstring(L, -1, &length);
        if (length != width)
            return luaL_error(L, "wrong length at row %d", y + 1);
        uint8_t *dst = out + y * width;
        for (size_t x = 0; x < width; ++x)
            dst[x] = row[x] == transparent ? 0 : row[x];
        lua_pop(L, 1);
    }
    return push_image(L, out, (Size){(int)width, (int)height});
}

static int read_texture(lua_State *L) {
    Game *game = current_game(L);
    Size size;
    const uint8_t *pixels = game_image_read(L, game, 1, IMAGE_GRID, &size.width, &size.height);
    return push_image(L, pixels, size);
}

static int add_image(lua_State *L, bool from_file) {
    Game *game = host_game(L);
    TextureCatalog *catalog = game->textures;
    const char *name = texture_name(L, 1);
    if (texture_find(catalog, name))
        return luaL_error(L, "duplicate texture name '%s'", name);
    if (texture_count(catalog) == TEXTURE_LIMIT)
        return luaL_error(L, "texture catalog full");
    int arg = from_file ? 3 : 5;
    if (game->frozen || lua_gettop(L) >= arg)
        return luaL_error(L, "shared images require automatic allocation during startup");
    TextureId id = texture_next_id(catalog);
    if (!id)
        return luaL_error(L, "shared image alias limit reached");
    Size size;
    const uint8_t *pixels;
    if (from_file) {
        pixels = game_image_read(L, game, 2, IMAGE_SHARED, &size.width, &size.height);
    } else {
        size = dimensions(L, 3);
        luaL_argcheck(L,
                      size.width <= UINT16_MAX && size.height <= UINT16_MAX &&
                          (size_t)size.width * size.height <= TEXTURE_PIXELS,
                      3, "invalid texture dimensions");
        pixels = image(L, 2, size);
    }
    if (!texture_register(catalog, id, name, size.width, size.height, pixels,
                          (size_t)size.width * size.height))
        return luaL_error(
            L, "cannot register texture '%s' (invalid palette ink or allocation failure)", name);
    lua_pushinteger(L, id);
    return 1;
}

static int add_texture(lua_State *L) {
    return add_image(L, false);
}

static int load_texture(lua_State *L) {
    return add_image(L, true);
}

static int push_texture(lua_State *L) {
    Game *game = host_game(L);
    TextureId id = lookup(L, game->textures);
    int slot = lua_isnoneornil(L, 2) ? 0 : integer(L, 2, 0, PLAYERS - 1);
    lua_pushboolean(L, texture_get(game->textures, id) && game->push_texture &&
                           game->push_texture(game->transport, slot, id));
    return 1;
}

static int request_texture(lua_State *L) {
    Game *game = current_game(L);
    if (game->role != GAME_CLIENT)
        return luaL_error(L, "only clients can request textures");
    TextureId id = integer(L, 1, 1, UINT16_MAX);
    bool available = !texture_dynamic(id) && !texture_marked(texture_retired(game->textures), id);
    if (available && !texture_get(game->textures, id))
        texture_mark(&game->wanted, id);
    lua_pushboolean(L, available);
    return 1;
}

static int remove_texture(lua_State *L) {
    Game *game = host_game(L);
    if (game->frozen)
        return luaL_error(L, "shared bindings are frozen");
    TextureCatalog *catalog = game->textures;
    TextureId id = lookup(L, catalog);
    const Texture *t = texture_get(catalog, id);
    if (t && atomic_load_explicit(&t->owners, memory_order_relaxed) != 1)
        return luaL_error(L, "shared image retained by a definition");
    if (t)
        for (int role = 1; role <= TEXTURE_WORLD_LAST; ++role)
            if (texture_binding(catalog, role) == id)
                texture_bind(catalog, role, 0);
    lua_pushboolean(L, texture_retire(catalog, id));
    return 1;
}

static int find_texture(lua_State *L) {
    TextureId id = texture_find(current_game(L)->textures, texture_name(L, 1));
    if (id)
        lua_pushinteger(L, id);
    else
        lua_pushnil(L);
    return 1;
}

static int get_texture(lua_State *L) {
    const TextureCatalog *catalog = current_game(L)->textures;
    const Texture *t = texture_get(catalog, lookup(L, catalog));
    if (!t) {
        lua_pushnil(L);
        return 1;
    }
    return push_image(L, t->pixels, (Size){t->width, t->height});
}

static int count_textures(lua_State *L) {
    lua_pushinteger(L, texture_count(current_game(L)->textures));
    return 1;
}

static int push_info(lua_State *L, const Texture *t) {
    if (!t) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, t->id);
    lua_pushstring(L, t->name);
    lua_pushinteger(L, t->width);
    lua_pushinteger(L, t->height);
    return 4;
}

static int texture_info(lua_State *L) {
    const TextureCatalog *catalog = current_game(L)->textures;
    return push_info(L, texture_get(catalog, lookup(L, catalog)));
}

static int at_texture(lua_State *L) {
    int position = integer(L, 1, 1, INT_MAX);
    return push_info(L, texture_at(current_game(L)->textures, position - 1));
}

static void open_extras(lua_State *L) {
    // Link native modules directly. Neither state needs a native search path.
    lua_pushcfunction(L, luaopen_utf8);
    lua_call(L, 0, 1);
    lua_setglobal(L, "utf8");
    lua_pushcfunction(L, luaopen_lpeg);
    lua_call(L, 0, 1);
    lua_setglobal(L, "lpeg");

    // Expose these LuaJIT extensions under their standard module names.
    static const char *const modules[] = {"table.new", "table.clear", "string.buffer"};
    lua_getfield(L, LUA_REGISTRYINDEX, "_LOADED");
    lua_getfield(L, LUA_REGISTRYINDEX, "_PRELOAD");
    for (size_t i = 0; i < sizeof modules / sizeof modules[0]; i++) {
        lua_getfield(L, -1, modules[i]);
        if (!lua_isfunction(L, -1))
            luaL_error(L, "LuaJIT build is missing the '%s' module", modules[i]);
        lua_pushstring(L, modules[i]);
        lua_call(L, 1, 1);
        lua_setfield(L, -3, modules[i]);
    }
    lua_pop(L, 2);
}

void game_helpers_indexed_value(lua_State *L, Game *game, const char *name,
                                const luaL_Reg methods[]) {
    // Userdata has no raw fields that could shadow a live value or bypass validation.
    int value = lua_gettop(L);
    lua_newuserdata(L, 0);
    lua_newtable(L);
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_pushlightuserdata(L, game);
    if (lua_isnil(L, value))
        luaL_setfuncs(L, methods, 1);
    else {
        lua_pushvalue(L, value);
        luaL_setfuncs(L, methods, 2);
    }
    lua_setmetatable(L, -2);
    lua_replace(L, value);
    lua_setfield(L, -2, name);
}

void game_helpers_indexed(lua_State *L, Game *game, const char *name, const luaL_Reg methods[]) {
    lua_pushnil(L);
    game_helpers_indexed_value(L, game, name, methods);
}

void game_helpers_register(lua_State *L, Game *game) {
    static const luaL_Reg mathx[] = {
        {"clamp", clamp},
        {"lerp", lerp},
        {"trunc", truncate},
        {NULL, NULL},
    };
    static const luaL_Reg rng[] = {
        {"seed_word", word},
        {"seed_mod", seed_mod},
        {"seed_xy", xy},
        {"random", random_draw},
        {"random_int", random_int},
        {"random_bytes", random_bytes},
        {"random_grid", random_grid},
        {"noise2d", noise2d},
        {"noise_grid", noise_grid},
        {NULL, NULL},
    };
    static const luaL_Reg data[] = {
        {"bytes_count", bytes_count},
        {"bytes_map", bytes_map},
        {"bytes_pack", bytes_pack},
        {NULL, NULL},
    };
    static const luaL_Reg texture[] = {
        {"color", color},           {"index", palette_index}, {"is_paint", is_paint},
        {"resize", resize},         {"crop", crop},           {"rows", texture_rows},
        {"read", read_texture},     {"add", add_texture},     {"load", load_texture},
        {"remove", remove_texture}, {"push", push_texture},   {"request", request_texture},
        {"find", find_texture},     {"get", get_texture},     {"count", count_textures},
        {"info", texture_info},     {"at", at_texture},       {NULL, NULL},
    };

    lua_newtable(L);
    luaL_register(L, NULL, mathx);
    game_register_namespace(L, game, "mathx");

    lua_newtable(L);
    luaL_register(L, NULL, rng);
    game_register_namespace(L, game, "rng");

    lua_newtable(L);
    luaL_register(L, NULL, data);
    game_data_register(L);
    game_register_namespace(L, game, "data");

    lua_newtable(L);
    lua_pushcfunction(L, text_template);
    lua_setfield(L, -2, "template");
    game_text_register(L, game);
    game_register_namespace(L, game, "text");

    lua_newtable(L);
    game_canvas_register(L);
    lua_pushlightuserdata(L, game);
    lua_pushcclosure(L, game_canvas_load, 1);
    lua_setfield(L, -2, "load");
    game_register_namespace(L, game, "canvas");

    lua_newtable(L);
    lua_pushlightuserdata(L, game);
    luaL_setfuncs(L, texture, 1);
    game_assets_bindings(L, game);
    game_register_namespace(L, game, "texture");

    open_extras(L);
}
