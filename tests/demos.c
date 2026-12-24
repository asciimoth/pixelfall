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

static int value(Game *game, const char *name, const char *field) {
    MessageSpan key = {(const uint8_t *)name, strlen(name)};
    MessageSpan bytes = replica_get(game_play_replica(game), key);
    assert(bytes.size);
    lua_State *L = game->lua;
    game_data_decode(L, bytes);
    if (field)
        lua_getfield(L, -1, field);
    assert(lua_type(L, -1) == LUA_TNUMBER);
    int result = lua_tointeger(L, -1);
    lua_pop(L, field ? 2 : 1);
    return result;
}

static bool press(void *queue, Input in) {
    return session_input(queue, 0, in);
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

int main(void) {
    reservoirs();
    salvage();
    gallery();
    return 0;
}
