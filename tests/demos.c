#include "game_data.h"
#include "game_local.h"
#include "game_play.h"
#include "rigid.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static Session *start(Game *game, const char *path) {
    Session *s = calloc(1, sizeof *s);
    assert(s && game_load(path, GAME_HOST, game) && game_start_world(game, 7));
    assert(session_init_assets(s, 7, true, ON_DEMAND, false, game->textures));
    game_play_attach(game, s);
    assert(session_seal(s));
    return s;
}

static void finish(Session *s, Game *game) {
    session_close(s);
    game_close(game);
    free(s);
}

static lua_State *topic(Game *game, const char *name) {
    MessageSpan key = {(const uint8_t *)name, strlen(name)};
    MessageSpan bytes = replica_get(game_play_replica(game), key);
    assert(bytes.size);
    lua_State *L = game->lua;
    game_data_decode(L, bytes);
    return L;
}

static int value(Game *game, const char *name, const char *field) {
    lua_State *L = topic(game, name);
    if (field)
        lua_getfield(L, -1, field);
    assert(lua_type(L, -1) == LUA_TNUMBER);
    int result = lua_tointeger(L, -1);
    lua_pop(L, field ? 2 : 1);
    return result;
}

static bool press(void *queue, Input in) {
    Session *s = queue;
    in.action = s->controls[0].accepted + 1;
    return session_input(s, 0, in);
}

static void click(Session *s, Game *game, int x, int y) {
    GameLocal local = {.game = game, .press = press, .queue = s};
    GameEvent e = {.kind = "button_down", .button = 1, .size = session_viewport(VIEW_W)};
    e.camera = session_free_camera((Origin){0}, game->camera.center);
    e.x = x - e.camera.left;
    e.y = y - e.camera.top + game->top;
    bool quit = false;
    assert(game_local_event(&local, &e, &quit) && !quit);
}

static void reservoirs(void) {
    Game game = {0};
    Session *s = start(&game, "demos/reservoirs");
    // Reverse both pumps and exercise the two limits on selectable depth.
    click(s, &game, 160, 448);
    click(s, &game, 288, 571);
    for (int i = 0; i < 480; ++i)
        assert(session_seal(s));
    assert(!s->world.players[0].spawned);
    assert(abs(value(&game, "depth.1", NULL) - 104) <= 1);
    assert(abs(value(&game, "depth.2", NULL) - 12) <= 1);
    assert(abs(value(&game, "depth.3", NULL) - 62) <= 1);
    assert(abs(value(&game, "depth.4", NULL) - 84) <= 1);
    assert(sim_at(&s->world, 160, 512) == WATER && sim_at(&s->world, 288, 512) == AIR);
    finish(s, &game);
}

static void salvage(void) {
    Game game = {0};
    Session *s = start(&game, "demos/salvage");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    assert(rigid_stats(&s->world).bodies == 3);
    for (int step = 2; step < 360; ++step) {
        Input held;
        assert(game_local_sample(&local, step, 0, true, false, &held));
        assert(session_input(s, 0, held) && session_seal(s));
    }
    assert(value(&game, "saved", NULL) == 3 && !rigid_stats(&s->world).bodies);
    bool quit = false;
    GameEvent restart = {.kind = "key_down", .key = "R"};
    assert(game_local_event(&local, &restart, &quit) && !quit && session_seal(s));
    assert(!value(&game, "saved", NULL) && rigid_stats(&s->world).bodies == 3);
    finish(s, &game);
}

static void gallery(void) {
    Game game = {0};
    Session *s = start(&game, "demos/gallery");
    click(s, &game, 456, 492);
    for (int i = 0; i < HZ; ++i)
        assert(session_seal(s));
    assert(value(&game, "score.0", NULL) == 1 && value(&game, "round", "number") == 2);
    assert(value(&game, "round", "lane") != 2);
    // The next fuse expires without an arrow. Advance without awarding points.
    for (int i = 0; i < 3 * HZ; ++i)
        assert(session_seal(s));
    assert(value(&game, "score.0", NULL) == 1 && value(&game, "round", "number") == 3);
    finish(s, &game);
}

static void courier(void) {
    Game game = {0};
    Session *s = start(&game, "demos/courier");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    // Without jumping the runner misses the first roof and returns to the depot.
    for (int i = 0; i < 100; ++i)
        assert(session_seal(s));
    assert(value(&game, "route.0", "falls") == 1);
    assert(!value(&game, "route.0", "deliveries"));
    // Automatic jumping must work in both directions.
    for (int i = 0; i < 720; ++i) {
        Input held;
        assert(game_local_sample(&local, 102 + i, 0, true, false, &held));
        assert(session_input(s, 0, held) && session_seal(s));
    }
    assert(value(&game, "route.0", "deliveries") == 2);
    assert(value(&game, "route.0", "falls") == 1);
    finish(s, &game);
}

static void spillway(void) {
    Game game = {0};
    Session *s = start(&game, "demos/spillway");
    click(s, &game, 128, 420); // Reinforced foot
    assert(session_seal(s));
    click(s, &game, 320, 420); // Oil outlet
    for (int i = 0; i < HZ; ++i)
        assert(session_seal(s));
    assert(value(&game, "level.1", NULL) == 1800);
    assert(value(&game, "level.2", NULL) < 1800);
    PieceInfo piece;
    int tanks = 0;
    for (int i = 0; rigid_piece(&s->world, i, &piece); ++i) {
        if (!piece.liquid)
            continue;
        ++tanks;
        assert(piece.anchored);
        assert(piece.pixels == 64 * 32 - (piece.liquid == OIL ? 11 : 0));
    }
    assert(tanks == 3);
    GameLocal local = {.game = &game, .press = press, .queue = s};
    GameEvent refill = {.kind = "key_down", .key = "R"};
    bool quit = false;
    assert(game_local_event(&local, &refill, &quit) && !quit);
    assert(session_seal(s) && session_seal(s));
    assert(value(&game, "level.2", NULL) == 1800);
    assert(rigid_stats(&s->world).bodies == 11);
    finish(s, &game);
}

static void sonar(void) {
    Game game = {0};
    Session *s = start(&game, "demos/sonar");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    // Ping the top left corner twice. The duplicate costs nothing.
    GameEvent ping = {
        .kind = "button_down", .button = 1, .size = session_viewport(VIEW_W), .x = 88, .y = 60};
    bool quit = false;
    for (int i = 0; i < 2; ++i)
        assert(game_local_event(&local, &ping, &quit) && !quit);
    assert(session_seal(s));
    lua_State *L = topic(&game, "board");
    lua_getfield(L, -1, "answer");
    assert(lua_isnil(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, -1, "pings");
    assert(lua_objlen(L, -1) == 1);
    lua_rawgeti(L, -1, 1);
    lua_getfield(L, -1, "range");
    assert(lua_tointeger(L, -1) == 12);
    lua_pop(L, 4);

    // The automatic solver can finish from that clue using the public board.
    for (int step = 1; step <= 2; ++step) {
        Input held;
        assert(game_local_sample(&local, step * HZ, 0, true, false, &held));
        assert(session_seal(s));
    }
    L = topic(&game, "board");
    lua_getfield(L, -1, "answer");
    lua_getfield(L, -1, "x");
    lua_getfield(L, -2, "y");
    assert(lua_tointeger(L, -2) == 6 && lua_tointeger(L, -1) == 6);
    lua_pop(L, 4);
    GameEvent next = {.kind = "key_down", .key = "R"};
    assert(game_local_event(&local, &next, &quit) && !quit && session_seal(s));
    assert(value(&game, "board", "round") == 2);
    finish(s, &game);
}

static void quilt(void) {
    Game game = {0};
    Session *s = start(&game, "demos/quilt");
    assert(rigid_stats(&s->world).bodies == 25);
    // Paint the first cell red and stitch the last patch. A second edit to
    // the same square in this tick must not overwrite the first placement.
    click(s, &game, 295, 630);
    click(s, &game, 108, 412);
    click(s, &game, 531, 611);
    click(s, &game, 110, 630);
    click(s, &game, 108, 412);
    click(s, &game, 531, 611);
    assert(session_seal(s));
    for (int i = 0; i < 2; ++i) {
        if (i) {
            click(s, &game, 492, 572);
            assert(session_seal(s));
        }
        assert(rigid_stats(&s->world).bodies == 25);
        lua_State *L = topic(&game, "patch.25");
        lua_getfield(L, -1, "pixels");
        size_t length;
        const char *pixels = lua_tolstring(L, -1, &length);
        assert(pixels && length == 64 && pixels[0] == (i ? 'N' : 'o'));
        // The private image handle is already released. Check the visible prop.
        Snapshot *v = &s->views[0];
        rigid_draw(&s->world, v->cells, &v->overlay);
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 40; ++x) {
                Texel texel = session_texel(v, 492 + x, 572 + y);
                assert(skin_resolve(&v->overlay.skins, game.textures, texel) ==
                       pixels[y / 5 * 8 + x / 5]);
            }
        lua_pop(L, 2);
    }
    finish(s, &game);
}

static void survey(void) {
    Game game = {0};
    Session *s = start(&game, "demos/survey");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    GameEvent drill = {
        .kind = "button_down", .button = 1, .size = session_viewport(VIEW_W), .x = 584, .y = 96};
    bool quit = false;
    // Request the eighth core twice while its four chunks are still cold.
    assert(s->world.activity.wait[sim_tile(1756, 384)] == COLD);
    for (int i = 0; i < 2; ++i)
        assert(game_local_event(&local, &drill, &quit) && !quit);
    assert(session_seal(s));
    lua_State *L = topic(&game, "core.8");
    lua_getfield(L, -1, "loading");
    assert(lua_toboolean(L, -1));
    lua_pop(L, 2);
    for (int i = 0; i < 10; ++i)
        assert(session_seal(s));
    L = topic(&game, "core.8");
    lua_getfield(L, -1, "cells");
    size_t length;
    const char *cells = lua_tolstring(L, -1, &length);
    assert(cells && length == 8 * 256);
    int oil = 0, water = 0;
    for (int i = 0; i < 8 * 256; ++i) {
        assert(cells[i] == sim_at(&s->world, 1756 + i % 8, 384 + i / 8));
        oil += cells[i] == OIL;
        water += cells[i] == WATER;
    }
    lua_pop(L, 2);
    assert(oil > 0 && water > 0);
    assert(value(&game, "core.8", "oil") == oil && value(&game, "core.8", "water") == water);
    assert(s->world.activity.wait[sim_tile(1692, 384)] == COLD);
    finish(s, &game);
}

static void halves(void) {
    Game game = {0};
    Session *s = start(&game, "demos/halves");
    GameLocal local = {.game = &game, .press = press, .queue = s};
    // The rim is out of bounds. One row lower leaves a very thin lid.
    click(s, &game, 194, 470);
    assert(!game_play_pending(&game));
    click(s, &game, 194, 471);
    click(s, &game, 194, 512);
    assert(session_seal(s) && session_seal(s));
    assert(value(&game, "round", "done") == 1 && rigid_stats(&s->world).bodies == 4);
    for (int step = 1; step <= 2; ++step) {
        Input held;
        assert(game_local_sample(&local, step * HZ, 0, true, false, &held));
        assert(session_seal(s) && session_seal(s));
    }
    assert(value(&game, "round", "done") == 3 && rigid_stats(&s->world).bodies == 6);
    lua_State *L = topic(&game, "round");
    lua_getfield(L, -1, "vases");
    for (int i = 1; i <= 3; ++i) {
        lua_rawgeti(L, -1, i);
        lua_getfield(L, -1, "lid");
        lua_getfield(L, -2, "base");
        int lid = lua_tointeger(L, -2), base = lua_tointeger(L, -1);
        assert(lid > 0 && base > 0);
        assert(i == 1 ? lid <= 24 && base > 500 : abs(lid - base) <= 24);
        lua_pop(L, 3);
    }
    lua_pop(L, 2);
    GameEvent next = {.kind = "key_down", .key = "R"};
    bool quit = false;
    assert(game_local_event(&local, &next, &quit) && !quit);
    assert(session_seal(s) && session_seal(s));
    assert(value(&game, "round", "number") == 2 && !value(&game, "round", "done"));
    assert(rigid_stats(&s->world).bodies == 3);
    finish(s, &game);
}

int main(void) {
    reservoirs();
    salvage();
    gallery();
    courier();
    spillway();
    sonar();
    quilt();
    survey();
    halves();
    return 0;
}
