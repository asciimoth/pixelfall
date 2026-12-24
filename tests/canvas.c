#include "game_canvas.h"

#include <assert.h>
#include <fontconfig/fontconfig.h>
#include <lauxlib.h>
#include <pango/pangocairo.h>
#include <stdio.h>

typedef struct {
    lua_Alloc base;
    void *context;
    bool failed;
} Allocator;

static void *limited(void *context, void *ptr, size_t old, size_t size) {
    Allocator *a = context;
    if (size > old && size >= 128 * 16 * sizeof(uint32_t)) {
        a->failed = true;
        return NULL;
    }
    return a->base(a->context, ptr, old, size);
}

// Allow column sums but deny the output rows needed only for in-place blur.
static void retry_filter(lua_State *L) {
    int status = luaL_dostring(L, "local c, d = game.canvas(128, 128), game.canvas(128, 128);"
                                  "c:point(1, 1, 1); return c, d, function() c:blur(15) end,"
                                  "function() d:blur(15, c) end");
    assert(!status);
    const GameCanvas *c = game_canvas_test(L, -4), *d = game_canvas_test(L, -3);
    assert(c && d);
    uint64_t revision = c->revision, dest_revision = d->revision;
    Allocator a = {0};
    a.base = lua_getallocf(L, &a.context);
    lua_setallocf(L, limited, &a);
    status = lua_pcall(L, 0, 0, 0);
    assert(!status && !a.failed && d->revision != dest_revision && d->pixels[129] == 0x01000001);
    assert(c->revision == revision && c->pixels[129] == 0xff000001);
    lua_pushvalue(L, -1);
    status = lua_pcall(L, 0, 0, 0);
    lua_setallocf(L, a.base, a.context);
    assert(status && a.failed && c->revision == revision && c->pixels[129] == 0xff000001);
    lua_pop(L, 1);
    status = lua_pcall(L, 0, 0, 0);
    assert(!status && c->revision != revision && c->pixels[129] == 0x01000001);
    lua_pop(L, 2);
}

static void check(GameRole role) {
    // Exercise both bundled font formats and the real game-relative loader.
    Game game = {0};
    assert(game_load("demos/chat", role, &game));
    lua_State *L = game.lua;
    retry_filter(L);
    int status = luaL_dofile(L, "tests/canvas.lua");
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(L, -1));
    assert(!status);
    assert(game_bind_window(&game, NULL, NULL));
    assert(!luaL_dostring(L, "assert(not pcall(outside_window))"));
    game_close(&game);
}

int main(void) {
    check(GAME_HOST);
    check(GAME_CLIENT);
    // Release the process-wide font caches before leak checking.
    pango_cairo_font_map_set_default(NULL);
    FcFini();
}
