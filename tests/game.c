#define _XOPEN_SOURCE 700

#include "game.h"
#include "demo.h"
#include "game_text.h"
#include "log.h"
#include "rigid.h"

#include <assert.h>
#include <fontconfig/fontconfig.h>
#include <lauxlib.h>
#include <pango/pangocairo.h>
#include <png.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void write_file(const char *path, const char *source) {
    FILE *file = fopen(path, "w");
    assert(file);
    int result = fputs(source, file);
    assert(result >= 0);
    result = fclose(file);
    assert(!result);
}

static void check_logs(const char *directory, const char *path) {
    FILE *logs = tmpfile();
    assert(logs);
    int fd = dup2(fileno(logs), STDOUT_FILENO);
    assert(fd == STDOUT_FILENO);
    write_file(path, "game.name = 'Log test'\n"
                     "local log = game.log\n"
                     "guard = newproxy(true)\n"
                     "getmetatable(guard).__gc = function()\n"
                     "  assert(io.open('init.lua')):close()\n"
                     "  local id = texture.add('final', 'P', 1, 1)\n"
                     "  assert(texture.get(id) == 'P' and texture.remove(id))\n"
                     "  log('info', 'Closing')\n"
                     "end\n"
                     "log('debug', 'hidden')\n"
                     "log('Info', '100% %s', true, 1.25, nil, false)\n"
                     "log('info', 'a\\r\\tb\\\\c\\127', log, coroutine.create(log), guard)\n"
                     "log('info', {true, false})\n"
                     "local child = {key = 'a\\n\"b\\0c'}\n"
                     "log('warn', {child}, child)\n"
                     "local cycle = {}; cycle.self = cycle\n"
                     "log('error', cycle)\n"
                     "local key = {}; key[key] = true\n"
                     "log('info', {[key] = key})\n"
                     "local deep = {}; for i=1,100 do deep = {deep} end\n"
                     "log('info', deep)\n"
                     "log('info', string.rep('x', 4095))\n"
                     "log('info', string.rep('x', 4091) .. '€€')\n"
                     "log('info', string.rep('x', 10000))\n"
                     "log('info', 'after\\nlong line')\n");
    Game game = {0};
    bool ok = game_load(directory, GAME_HOST, &game);
    assert(ok && !game.seeded && !strcmp(game.name, "Log test") && !strcmp(game.title, "Log test"));
    game_close(&game);
    write_file(path, "error('bad setting')");
    ok = game_load(directory, GAME_HOST, &game);
    assert(!ok);
    write_file(path, "error({code = 42})");
    ok = game_load(directory, GAME_HOST, &game);
    assert(!ok);
    write_file(path, "window.title = 'Custom'\ngame.seeds = 42");
    ok = game_load(directory, GAME_HOST, &game);
    assert(!ok);
    write_file(path, "game.name = 'Test'; net = nil");
    ok = game_load(directory, GAME_CLIENT, &game);
    assert(!ok);
    write_file(path, "game.name = 'Test'; function game.on_world() world = net end");
    assert(game_load(directory, GAME_HOST, &game));
    assert(!game_start_world(&game, 0) && !lua_gettop(game.lua));
    game_close(&game);
    rewind(logs);
    char deep[1024] = " INFO ";
    for (int i = 0; i < 100; ++i)
        strcat(deep, "{[1] = ");
    strcat(deep, "{}");
    for (int i = 0; i < 100; ++i)
        strcat(deep, "}");
    strcat(deep, "\n");

    char long_line[10100] = " INFO ";
    memset(long_line + 6, 'x', 10000);
    strcpy(long_line + 10006, "\n");
    char line[sizeof long_line];
    const char *expected[] = {
        " INFO 100% %s true 1.25 nil false\n",
        " INFO a\\r\\tb\\\\c\\127 <function> <thread> <userdata>\n",
        " INFO {[1] = true, [2] = false}\n",
        " WARN {[1] = {[\"key\"] = \"a\\n\\\"b\\000c\"}} {[\"key\"] = \"a\\n\\\"b\\000c\"}\n",
        " ERROR {[\"self\"] = <cycle>}\n",
        " INFO {[{[<cycle>] = true}] = {[<cycle>] = true}}\n",
        deep,
        "xxxxxx\n",
        "xxx€€\n",
        long_line,
        " INFO after\\nlong line\n",
        " INFO Closing\n",
        "/init.lua:1: bad setting\n",
        "/init.lua: {[\"code\"] = 42}\n",
        "/init.lua:2: unknown game setting 'seeds'\n",
        "/init.lua: expected the net namespace\n",
        "/init.lua: expected the world namespace\n",
    };
    for (size_t i = 0; i < sizeof expected / sizeof *expected; ++i) {
        char *result = fgets(line, sizeof line, logs);
        assert(result && strstr(line, expected[i]));
    }
    int end = fgetc(logs);
    int error = ferror(logs);
    assert(end == EOF && !error);
    fclose(logs);
}

typedef struct {
    int changes;
    char title[1025];
} Window;

static const char *set_title(void *context, const char *title) {
    Window *window = context;
    if (!strcmp(title, "Rejected"))
        return "window error";
    ++window->changes;
    assert(strlen(title) < sizeof window->title);
    strcpy(window->title, title);
    return NULL;
}

static void check_client_libraries(const char *dir, const char *path) {
    // All bundled modules must already be cached before the first game file runs.
    write_file(path, "game.name = 'Libraries'\n"
                     "package.loaders = {}\n"
                     "assert(require('utf8') == utf8 and require('lpeg') == lpeg)\n"
                     "assert(require('table.new') == table.new)\n"
                     "assert(require('table.clear') == table.clear)\n"
                     "local buffer = require('string.buffer')\n"
                     "function game.on_role(role)\n"
                     "  local text = buffer.new():put(role):get()\n"
                     "  assert(lpeg.P('client'):match(text) == 7)\n"
                     "end");
    Game client = {0};
    bool ok = game_load(dir, GAME_CLIENT, &client);
    assert(ok && !lua_gettop(client.lua));
    game_close(&client);
}

static void check_runtime(const char *dir, const char *path, const char *module) {
    write_file(module, "return 'Playing'");
    write_file(path, "game.name = 'Test'\n"
                     "window.title = 'Loading'\n"
                     "local role, world_seed\n"
                     "function game.on_role(value) role = value end\n"
                     "function game.on_world(seed)\n"
                     "  assert(role == 'host' and not world_seed and not game.seed)\n"
                     "  assert(seed == '18446744073709551615')\n"
                     "  assert(not pcall(function() game.seed = seed end))\n"
                     "  world_seed = seed\n"
                     "  texture.add(require('settings'), 'P', 1, 1)\n"
                     "end\n"
                     "function window.on_open()\n"
                     "  assert((world_seed ~= nil) == (role == 'host'))\n"
                     "  assert(window.title == 'Loading')\n"
                     "  window.title = require('settings') .. ' ' .. role\n"
                     "  assert(not pcall(function() game.name = 'Other' end))\n"
                     "  assert(not pcall(function() game.seed = 42 end))\n"
                     "  assert(not pcall(function() window.title = '' end))\n"
                     "  assert(not pcall(function() window.title = 'Rejected' end))\n"
                     "  assert(window.title == 'Playing ' .. role)\n"
                     "end\n"
                     "function finish() window.title = role; window.title = nil end");
    Game host = {0}, client = {0};
    bool ok = game_load(dir, GAME_HOST, &host);
    assert(ok && !strcmp(host.title, "Loading"));
    ok = game_load(dir, GAME_CLIENT, &client);
    assert(ok && client.lua != host.lua);
    assert(!game_start_world(&client, 42) && !texture_count(client.textures));
    assert(game_start_world(&host, UINT64_MAX));
    assert(texture_find(host.textures, "Playing") && !lua_gettop(host.lua));
    Window window = {0};
    ok = game_bind_window(&client, set_title, &window);
    assert(ok && window.changes == 1 && !strcmp(window.title, "Playing client"));
    assert(!strcmp(client.title, window.title) && !strcmp(host.title, "Loading"));
    int result = luaL_dostring(client.lua, "finish(); assert(window.title == nil)");
    assert(!result && window.changes == 3 && !strcmp(window.title, "Test"));
    assert(!strcmp(client.title, window.title) && !lua_gettop(client.lua));
    game_close(&client);
    Window host_window = {0};
    assert(game_bind_window(&host, set_title, &host_window));
    assert(host_window.changes == 1 && !strcmp(host_window.title, "Playing host"));
    result = luaL_dostring(host.lua, "window.title = string.rep('x', 1024); collectgarbage()");
    assert(!result && strlen(host.title) == 1024 && !strcmp(host.title, host_window.title));
    assert(host_window.changes == 2 && window.changes == 3);
    game_close(&host);

    write_file(path, "game.name = 'Test'\n"
                     "function game.on_world() error('failed') end\n"
                     "function window.on_open() error('failed') end");
    ok = game_load(dir, GAME_HOST, &host);
    assert(ok);
    assert(!game_start_world(&host, 0) && !lua_gettop(host.lua));
    ok = game_bind_window(&host, set_title, &window);
    assert(!ok && !lua_gettop(host.lua));
    game_close(&host);
    assert(!host.lua);
    game_close(&host);
}

typedef struct {
    lua_Alloc base;
    void *context;
    bool failed;
} PngAllocator;

static void *reject_png_scratch(void *context, void *ptr, size_t old, size_t size) {
    PngAllocator *a = context;
    if (!ptr && size >= 4 * TEXTURE_PIXELS) {
        a->failed = true;
        return NULL;
    }
    return a->base(a->context, ptr, old, size);
}

// An allocation failure while the decoder owns the file must allow a retry.
static void retry_png(lua_State *L, const char *script) {
    PngAllocator allocator = {0};
    allocator.base = lua_getallocf(L, &allocator.context);
    lua_setallocf(L, reject_png_scratch, &allocator);
    int status = luaL_dostring(L, script);
    lua_setallocf(L, allocator.base, allocator.context);
    assert(status && allocator.failed);
    lua_pop(L, 1);
    assert(!luaL_dostring(L, script));
}

// Render the Lua layout to an in-memory alpha mask. The first row contains
// a multibyte glyph, a space and an unmapped letter that falls back to '?'.
static int check_glyphs(lua_State *L) {
    PangoLayout *layout = game_text_layout(L, 1);
    int scale = luaL_checkint(L, 4);
    int width, height;
    pango_layout_get_pixel_size(layout, &width, &height);
    assert(width == 6 * scale && height == 4 * scale);
    size_t count;
    const GameTextRect *r = game_text_ranges(L, 1, false, &count);
    assert(count == 1 && !r->x && r->y == 2 * scale);
    assert(r->width == 2 * scale && r->height == 2 * scale);

    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_A8, width, height);
    cairo_t *cr = cairo_create(surface);
    cairo_set_source_rgba(cr, 1, 1, 1, 1);
    pango_cairo_show_layout(cr, layout);
    assert(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    const uint8_t *pixels = cairo_image_surface_get_data(surface);
    const char *rows[] = {".#..##", "#....#", "#.....", ".#...."};
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x)
            assert(pixels[x] == (rows[y / scale][x / scale] == '#' ? 255 : 0));
        pixels += cairo_image_surface_get_stride(surface);
    }
    cairo_surface_destroy(surface);
    return 0;
}

static void check_pixel_fonts(const char *dir, const char *path) {
    char atlas[256];
    snprintf(atlas, sizeof atlas, "%s/grid.png", dir);
    write_file(path, "game.name = 'Grid'\n"
                     "function window.on_open()\n"
                     "  local font = text.pixel_font('grid.png', 'Aé?', 2, 2)\n"
                     "  local sample = 'é X\\nA'\n"
                     "  local small = text.layout(sample, nil, nil, font)\n"
                     "  local large = text.layout(sample, 4, nil, font)\n"
                     "  font = nil; collectgarbage()\n"
                     "  check_glyphs(small, #sample-1, #sample, 1)\n"
                     "  check_glyphs(large, #sample-1, #sample, 2)\n"
                     "end");
    // The same three cells encoded as opaque grayscale and as black ink on
    // transparent white. Reading the wrong channel changes the entire mask.
    const char *rows[] = {"#..#", ".##.", "##..", ".#.."};
    for (int alpha = 0; alpha <= 1; ++alpha) {
        uint8_t data[4 * 4 * 2];
        for (int i = 0; i < 16; ++i) {
            bool ink = rows[i / 4][i % 4] == '#';
            data[2 * i] = ink != alpha ? 255 : 0;
            data[2 * i + 1] = !alpha || ink ? 255 : 0;
        }
        png_image png = {
            .version = PNG_IMAGE_VERSION, .width = 4, .height = 4, .format = PNG_FORMAT_GA};
        assert(png_image_write_to_file(&png, atlas, 0, data, 0, NULL));
        Game game = {0};
        assert(game_load(dir, GAME_CLIENT, &game));
        lua_register(game.lua, "check_glyphs", check_glyphs);
        assert(game_bind_window(&game, NULL, NULL));
        game_close(&game);
    }
    assert(!unlink(atlas));
}

// Use a real RGBA image with both sides of the transparency threshold and
// a color one step away from the nearest palette entry.
static void check_textures(const char *dir, const char *path) {
    char asset[256], link[256], large[256];
    snprintf(asset, sizeof asset, "%s/stamp.png", dir);
    snprintf(link, sizeof link, "%s/link", dir);
    snprintf(large, sizeof large, "%s/large.png", dir);
    png_image image = {
        .version = PNG_IMAGE_VERSION, .width = 2, .height = 2, .format = PNG_FORMAT_RGBA};
    const uint8_t rgba[] = {56, 245, 234, 128, 56,  245, 235, 127,
                            33, 28,  51,  255, 255, 38,  133, 255};
    assert(png_image_write_to_file(&image, asset, 0, rgba, 0, NULL));
    image.width = 257;
    image.height = 256;
    image.format = PNG_FORMAT_GRAY;
    uint8_t *pixels = calloc(image.width, image.height);
    assert(pixels && png_image_write_to_file(&image, large, 0, pixels, 0, NULL));
    image.width = 65536;
    image.height = 1;
    char wide[256];
    snprintf(wide, sizeof wide, "%s/wide.png", dir);
    assert(png_image_write_to_file(&image, wide, 0, pixels, 0, NULL));
    free(pixels);
    assert(!symlink("../../demos/default/assets", link));
    write_file(path, "game.name = 'Test'\n"
                     "local expected = 'C\\0#P'\n"
                     "function game.on_role(role)\n"
                     "  assert(texture.count() == 0)\n"
                     "  if role == 'client' then\n"
                     "    assert(not pcall(texture.add, 'a', 'C', 1, 1))\n"
                     "    assert(not pcall(texture.load, 'a', 'stamp.png'))\n"
                     "    assert(not pcall(texture.remove, 7))\n"
                     "    assert(not pcall(texture.push, 7))\n"
                     "    assert(texture.binding.spray == nil)\n"
                     "    assert(not pcall(function() texture.binding.robe=nil end))\n"
                     "    assert(texture.request(7))\n"
                     "    return\n"
                     "  end\n"
                     "  local pixels, w, h = texture.read('large.png')\n"
                     "  assert(w == 257 and h == 256 and #pixels == w * h)\n"
                     "  local corner = texture.crop(pixels, w, h, 256, 255, 1, 1)\n"
                     "  assert(corner:byte() == texture.index(0))\n"
                     "  assert(not pcall(texture.load, 'a', 'large.png'))\n"
                     "  assert(not pcall(asset.image_load, 'large.png', 'a', true))\n"
                     "  local img = asset.image_load('large.png', 'a')\n"
                     "  local copy, iw, ih = img:pixels()\n"
                     "  assert(copy == pixels and iw == w and ih == h)\n"
                     "  assert(asset.unpublish('a')) img:release()\n"
                     "  for _, file in ipairs({'', '.', './', './/stamp.png', './../stamp.png',\n"
                     "    'init.lua', 'missing.png',\n"
                     "    'stamp.png\\0', 'link/fir.png',\n"
                     "    '../../demos/default/assets/fir.png'}) do\n"
                     "    assert(not pcall(texture.read, file))\n"
                     "    assert(not pcall(texture.load, 'a', file))\n"
                     "  end\n"
                     "  assert(texture.load('stamp', './stamp.png') == 1)\n"
                     "  assert(texture.get(1) == expected)\n"
                     "  function window.on_open()\n"
                     "    assert(io.open('stamp.png', 'rb')):close()\n"
                     "    local p, w, h = texture.read('stamp.png')\n"
                     "    assert(p == expected and w == 2 and h == 2)\n"
                     "    assert(texture.remove('stamp'))\n"
                     "    assert(not pcall(texture.load, 'stamp', 'stamp.png', 7))\n"
                     "    texture.add('stamp', texture.crop(p,w,h,0,1,2,1), 2, 1)\n"
                     "  end\n"
                     "end");
    Game host = {0}, client = {0};
    assert(game_load(dir, GAME_HOST, &host));
    assert(game_load(dir, GAME_CLIENT, &client));
    retry_png(client.lua, "local p,w,h = texture.read('wide.png'); "
                          "assert(w==65536 and h==1 and #p==w)");
    retry_png(host.lua, "local a=asset.image_load('large.png','retry'); "
                        "assert(asset.unpublish('retry')) a:release()");
    assert(!luaL_dostring(host.lua, "assert(not pcall(asset.image_load, 'wide.png'))"));
    assert(!texture_count(client.textures));
    assert(texture_marked(&client.wanted, 7));
    assert(texture_count(host.textures) == 1 && texture_find(host.textures, "stamp") == 1);
    // Call outside the startup directory, as a later handler might.
    assert(!luaL_dostring(host.lua, "assert(texture.read('stamp.png') == texture.get(1))"));
    char *absolute = realpath(asset, NULL);
    assert(absolute);
    lua_pushstring(host.lua, absolute);
    lua_setglobal(host.lua, "absolute");
    free(absolute);
    assert(!luaL_dostring(host.lua, "assert(not pcall(texture.read, absolute))"));
    // The callback and image loader must still use the same game directory
    // if its launch path changes after startup.
    char moved[256];
    snprintf(moved, sizeof moved, "%s-moved", dir);
    int result = rename(dir, moved);
    assert(!result);
    assert(game_bind_window(&host, NULL, NULL));
    result = rename(moved, dir);
    assert(!result);
    TextureId id = texture_find(host.textures, "stamp");
    assert(id == 2 && !texture_get(host.textures, 1));
    assert(texture_resolve(host.textures, texture_ref(id, 0)) == '#');
    assert(texture_resolve(host.textures, texture_ref(id, 1)) == 'P');
    assert(!luaL_dostring(host.lua, "texture.load('second', 'stamp.png')"));
    assert(texture_count(host.textures) == 2 && !texture_count(client.textures));
    game_close(&client);
    game_close(&host);

    // Partial startup and a retry must both start from an empty catalog.
    write_file(path, "game.name='Test'\n"
                     "texture.load('first', 'stamp.png')\n"
                     "texture.load('second', 'init.lua')");
    assert(!game_load(dir, GAME_HOST, &host) && !host.textures);
    write_file(path, "game.name='Test'\nassert(texture.load('first', 'stamp.png') == 1)");
    assert(game_load(dir, GAME_HOST, &host));
    game_close(&host);
    assert(!unlink(asset) && !unlink(link) && !unlink(large) && !unlink(wide));
}

// Register after the world starts. The server uses the same scaled mask
// and stencil as the preview. Retirement leaves already placed material intact.
static void check_world_textures(const char *dir, const char *path) {
    write_file(path, "dofile('../../tests/materials.lua') game.name = 'Paint'\n"
                     "function window.on_open()\n"
                     "  texture.add('mask', 'P\\0', 2, 1)\n"
                     "  asset.bind_placement(64,asset.prop{mask='mask',width=11,height=11})\n"
                     "  local b = texture.binding\n"
                     "  local id = texture.add('ink', 'J', 1, 1)\n"
                     "  b.spray = id b.robe = 'ink'\n"
                     "  assert(b.spray == id and b.robe == id)\n"
                     "  b.robe = nil assert(b.robe == nil)\n"
                     "  assert(not pcall(function() b.spray = 'absent' end))\n"
                     "  assert(b.spray == id)\n"
                     "end");
    Game game = {0};
    assert(game_load(dir, GAME_HOST, &game));
    World *w = calloc(1, sizeof *w);
    assert(w && demo_restore(w, 1, 0));
    w->textures = game.textures;
    Input bomb = {120, 30, PLACEMENT_FIRST, 1, 1, 0};
    assert(rigid_spawn(w, bomb) && !w->rigid);
    assert(game_bind_window(&game, NULL, NULL));
    assert(rigid_spawn(w, bomb));
    PieceInfo piece;
    assert(rigid_piece(w, 0, &piece) && piece.pixels == 11 * 5);
    int x = 40, y = 40;
    sim_write(w, x, y, ROCK);
    Input stamp = {x, y, SPRAY, 1, 1, 0};
    assert(sim_step(w, &(Frame){1, {stamp}}, false));
    assert(art_read(&w->wall, sim_tile(x, y))[sim_index(x, y)] == 'J');
    assert(!luaL_dostring(game.lua,
                          "assert(not pcall(texture.remove,'mask') and texture.remove('ink'))"));
    assert(!luaL_dostring(game.lua, "assert(texture.binding.spray == nil)"));
    bomb.x += 50;
    assert(rigid_spawn(w, bomb) && rigid_stats(w).bodies == 2);
    sim_write(w, x + 1, y, ROCK);
    stamp.action++;
    assert(sim_step(w, &(Frame){2, {stamp}}, false));
    assert(!art_read(&w->wall, sim_tile(x + 1, y))[sim_index(x + 1, y)]);
    sim_close(w);
    free(w);
    game_close(&game);
}

static void check_debug(const char *dir, const char *path) {
    write_file(path, "game.name = 'Debug test'\n"
                     "local debug_enabled = game.debug\n"
                     "assert(window.debug_render == false)\n"
                     "window.debug_render = true\n"
                     "assert(type(debug_enabled) == 'boolean')\n"
                     "assert(not pcall(function() game.debug = not debug_enabled end))\n"
                     "function game.on_role()\n"
                     "  assert(game.debug == debug_enabled)\n"
                     "  window.title = debug_enabled and 'Debug' or 'Default'\n"
                     "end");
    Game host = {.debug = true}, client = {0};
    assert(game_load(dir, GAME_HOST, &host));
    assert(game_load(dir, GAME_CLIENT, &client));
    assert(host.debug_render && client.debug_render);
    assert(!luaL_dostring(client.lua,
                          "window.debug_render = nil; assert(window.debug_render == false)"));
    assert(host.debug_render && !client.debug_render);
    assert(!strcmp(host.title, "Debug") && !strcmp(client.title, "Default"));
    game_close(&client);
    game_close(&host);
}

int main(void) {
    char directory[] = "build/game test.XXXXXX";
    char *dir = mkdtemp(directory);
    assert(dir);
    char path[sizeof directory + 16], module[sizeof directory + 16], asset[sizeof directory + 16];
    snprintf(path, sizeof path, "%s/init.lua", dir);
    snprintf(module, sizeof module, "%s/settings.lua", dir);
    snprintf(asset, sizeof asset, "%s/title.txt", dir);

    Game game = {0};
    bool ok = log_set_level("off");
    assert(ok);
    assert(!game_load(path, GAME_HOST, &game) && !game.lua && !game.textures);
    ok = game_load(dir, GAME_HOST, &game);
    assert(!ok);
    const char *invalid[] = {
        "",
        "window.title = 'A title'",
        "game.name = 'Test'; game.name = nil",
        "game.name = 5",
        "game.name = ''",
        "game.name = 'test\\0'",
        "game.name = string.rep('x', 256)",
        "window.title =",
        "error('failure')",
        "error({})",
        "return false",
        "return { seed = 42 }",
        "game.typo = nil",
        "game[1] = 1",
        "game.name = 'Test'; window.title = 5",
        "game.name = 'Test'; window.title = ''",
        "game.name = 'Test'; window.title = 'test\\0'",
        "game.name = 'Test'; window.title = 'Custom'; game.seed = -1",
        "game.name = 'Test'; game.seed = 1.5",
        "game.name = 'Test'; game.seed = 0/0",
        "game.name = 'Test'; game.seed = 2^53",
        "game.name = 'Test'; game.seed = '18446744073709551616'",
        "game.name = 'Test'; game.seed = '1\\0'",
        "game.name = 'Test'; game.seed = 42; game.seed = -1",
        "game.name = 'Test'; window.on_open = 42",
        "game.name = 'Test'; game.on_world = 42",
        "game.name = 'Test'; game.on_role = true",
        "game.name = 'Test'; game.on_role = function() error('failed') end",
        "game.name = 'Test'; game.on_role = function() game.seed = -1 end",
        "game.name = 'Test'; game.log = nil",
        "game.name = 'Test'; game.log('invalid', 'test')",
        "game.name = 'Test'; game.log('info')",
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        write_file(path, invalid[i]);
        ok = game_load(dir, GAME_HOST, &game);
        assert(!ok && !game.lua);
    }
    write_file(path, "local ready = false\n"
                     "function game.on_role(role)\n"
                     "  assert(ready and not window.title)\n"
                     "  window.title = role\n"
                     "  if role == 'host' then game.seed = 42 end\n"
                     "end\n"
                     "game.name = 'Test'; ready = true");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && !strcmp(game.title, "host") && game.seeded && game.seed == 42);
    game_close(&game);
    ok = game_load(dir, GAME_CLIENT, &game);
    assert(ok && !strcmp(game.title, "client") && !game.seeded);
    game_close(&game);
    write_file(asset, "Local game");
    write_file(module, "local file = assert(io.open('title.txt'))\n"
                       "local title = file:read('*a')\n"
                       "file:close()\n"
                       "game.log('info', 'Loading settings')\n"
                       "window.title = title\n"
                       "return { seed = '18446744073709551615' }");
    write_file(path, "game.name = 'Test'; game.seed = require('settings').seed\n"
                     "assert(jit.version and _G.title == nil and _G.seed == nil)");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && !strcmp(game.name, "Test") && !strcmp(game.title, "Local game") && game.seeded &&
           game.seed == UINT64_MAX);
    game_close(&game);
    write_file(module, "return { seed = 0 }");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && game.seeded && game.seed == 0 && !strcmp(game.title, "Test"));
    game_close(&game);
    write_file(path,
               "game.name = 'Test'; window.title = 'Custom'; game.name = 'X'; window.title = nil; "
               "title = 'Global'; seed = 42; game.seed = 42; game.seed = nil");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && !strcmp(game.name, "X") && !game.seeded && !strcmp(game.title, "X"));
    game_close(&game);
    write_file(path,
               "game.name = string.rep('n', 255); game.seed = 2^53-2; game.seed = game.seed + 1");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && strlen(game.name) == GAME_NAME_MAX && game.seeded &&
           game.seed == UINT64_C(9007199254740991) && !strcmp(game.title, game.name));

    game_close(&game);
    write_file(path, "game.name = 'Test'; function game.on_world() game = nil end");
    assert(game_load(dir, GAME_HOST, &game));
    assert(!game_start_world(&game, 0) && !lua_gettop(game.lua));
    game_close(&game);
    check_debug(dir, path);
    check_client_libraries(dir, path);
    check_runtime(dir, path, module);
    check_pixel_fonts(dir, path);
    check_textures(dir, path);
    check_world_textures(dir, path);
    ok = log_set_level(NULL);
    assert(ok);
    ok = game_load("tests/helpers", GAME_HOST, &game);
    assert(ok && game.seeded && game.seed == UINT64_C(0xe220a8397b1dcdaf));
    game_close(&game);
    check_logs(dir, path);
    int result = unlink(path);
    assert(!result);
    result = unlink(module);
    assert(!result);
    result = unlink(asset);
    assert(!result);
    result = rmdir(dir);
    assert(!result);
    // Release the process-wide font caches before leak checking.
    pango_cairo_font_map_set_default(NULL);
    FcFini();
    return 0;
}
