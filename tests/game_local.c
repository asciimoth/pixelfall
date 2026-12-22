#include "game_local.h"
#include "game_input.h"
#include "game_play.h"

#include <assert.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

static bool record(void *queue, Input in) {
    Input *last = queue;
    if (last->radius)
        return false;
    *last = in;
    return true;
}

static void run(Game *game, const char *code) {
    int status = luaL_dostring(game->lua, code);
    if (status)
        fprintf(stderr, "%s\n", lua_tostring(game->lua, -1));
    assert(!status);
}

// Lua must be able to read back every displayed operation. Omit tap to
// verify the default independently of the explicit flag produced by push.
static void samples(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_CLIENT, &game));
    lua_State *L = game.lua;
    StreamManifest manifest = {0};
    for (int op = IDLE; op <= PLACEMENT_LAST; ++op) {
        Input in = {INT32_MIN, INT32_MAX, op, MAX_RADIUS, 0, WALK_RIGHT | MOVE_UP};
        if (frame_places_prop(op)) {
            manifest.placements[op] =
                (StreamPlacement){.width = 1, .height = 1, .allow_background = true};
            in.controls |= BACKGROUND_PROP;
        } else if (op >= DESPAWN)
            continue;
        if (!frame_valid_slot(in))
            in.action = 1;
        assert(frame_valid_slot(in));
        game_input_push(L, in, (Origin){0}, false);
        lua_getfield(L, 1, "tap");
        assert(lua_isboolean(L, -1) && lua_toboolean(L, -1) == (int)in.action);
        lua_pop(L, 1);
        lua_pushnil(L);
        lua_setfield(L, 1, "tap");
        Input out = game_input_read(L, 1, &game, &manifest, false);
        assert(out.op == in.op && out.radius == in.radius && out.action == in.action);
        assert(out.x == in.x && out.y == in.y && out.controls == in.controls);
        lua_pop(L, 1);
        assert(!lua_gettop(L));
    }
    game_close(&game);
}

// A local interface must leave both the recording format and rules unchanged.
static void presentation_only(void) {
    Game bare = {0}, window = {0};
    assert(game_load("tests/assets", GAME_HOST, &bare));
    assert(game_load("tests/assets", GAME_HOST, &window));
    run(&window, "game.margins(20,28)\n"
                 "function game.on_event() return true end\n"
                 "function game.on_sample() return {} end\n"
                 "game.camera('fixed', 0, 0)\n"
                 "function game.on_characters() end\n"
                 "function game.on_preview() end\n"
                 "function game.on_draw() end");
    assert(game_start_world(&bare, 1) && game_start_world(&window, 1));
    assert(texture_rules(bare.textures) == texture_rules(window.textures));
    Session *s = calloc(1, sizeof *s);
    assert(s);
    game_play_attach(&window, s);
    assert(!s->script && !s->script_state);
    free(s);
    game_close(&window);
    game_close(&bare);
}

static void camera(GameRole role) {
    Game game = {0};
    assert(game_load("tests/assets", role, &game));
    if (role == GAME_HOST)
        assert(game_start_world(&game, 1));
    assert(!game.camera.mode);
    run(&game, "calls = 0\n"
               "function game.on_characters(slot, spawned)\n"
               "  calls = calls + 1\n"
               "  if slot == -1 and spawned[5] then game.camera('follow', 4) end\n"
               "end");
    assert(game_local_characters(&game, -1, 16) && game.camera.mode == 5);
    for (int i = 0; i < 100; ++i)
        assert(game_local_characters(&game, -1, 16));
    run(&game, "assert(calls == 1)\n"
               "game.camera('fixed', -2147483648, 2147483647)\n"
               "assert(not pcall(game.camera, 'fixed', 1, 1.5))\n"
               "assert(not pcall(game.camera, 'fixed', -2147483649, 0))\n"
               "assert(not pcall(game.camera, 'follow', 5))\n"
               "assert(not pcall(game.camera, 'follow', -1))\n"
               "assert(not pcall(game.camera, 'default', 0))\n"
               "assert(not pcall(game.camera, 'fixed\\0extra', 2, 3))\n"
               "assert(not pcall(game.camera, 'unknown'))");
    for (int i = 0; i < 100; ++i)
        assert(game_local_characters(&game, -1, 16));
    assert(game.camera.mode == CAMERA_FREE && game.camera.center.x == INT32_MIN &&
           game.camera.center.y == INT32_MAX);
    assert(game_local_characters(&game, 2, 16));
    assert(game_local_characters(&game, 2, 0));
    run(&game, "assert(calls == 3) game.on_characters = nil game.camera('follow', 0)");
    assert(game_local_characters(&game, -1, 16) && game.camera.mode == 1);
    run(&game, "game.camera('default')");
    assert(!game.camera.mode);
    game_close(&game);
}

static void controller(GameRole role) {
    Game game = {0};
    assert(game_load("tests/assets", role, &game));
    if (role == GAME_HOST) {
        run(&game, "assert(not pcall(game.margins, 2, -1))\n"
                   "game.margins(12, 4)\n"
                   "game.bind_placement(254, game.prop{width=3, height=2})");
        assert(game_start_world(&game, 1));
        assert(game.top == 12 && game.bottom == 4);
    }
    StreamManifest manifest = {0};
    manifest.placements[254].width = 3;
    Input last = {0}, held;
    GameLocal local = {.game = &game,
                       .queue = &last,
                       .slot = 1,
                       .manifest = role == GAME_CLIENT ? &manifest : NULL};
    GameEvent event = {.kind = "key_down",
                       .key = "Escape",
                       .origin = {-640, -640},
                       .camera = {200, 400},
                       .x = 2.5,
                       .y = 4};
    bool quit = false;
    assert(game_local_event(&local, &event, &quit) && !quit);
    assert(game_local_sample(&local, 1, 0, false, true, &held) && !held.radius);
    run(&game, "assert(not pcall(game.margins, 0, 0) and not pcall(game.press, {}))\n"
               "function game.on_event(e)\n"
               "  assert(e.key=='Escape' and e.left==-440 and e.world_top==-240)\n"
               "  assert(not pcall(game.input, 1, {}))\n"
               "  if not e.editable then assert(not pcall(game.press,{op='kick'})) return end\n"
               "  assert(not pcall(game.press,{op='place',prop=253}))\n"
               "  assert(not pcall(game.press,{op='place',prop=254,background=true}))\n"
               "  assert(not pcall(game.press,{op='fill',material='air'}))\n"
               "  assert(not pcall(game.press,{op='idle'}))\n"
               "  assert(not pcall(game.press,{op='cut',tap=false}))\n"
               "  game.press{op='place',prop=254,x=e.left+math.floor(e.x),y=19}\n"
               "  assert(not pcall(game.press,{op='kick'}))\n"
               "end\n"
               "function game.on_sample(s)\n"
               "  assert(s.slot==1 and s.step==11 and s.pending==1)\n"
               "  return {x=-22,y=42,hide_cursor=true,right=true,op='fill',material='water'}\n"
               "end");
    assert(game_local_event(&local, &event, &quit) && !quit && !last.radius);
    local.press = record;
    assert(game_local_event(&local, &event, &quit) && !quit && last.action);
    assert(last.op == 254 && last.x == -438 && last.y == 19);
    assert(game_local_sample(&local, 11, -640, false, true, &held));
    assert(held.op == POUR_WATER && !held.action && held.x == -22 && held.y == 42);
    assert(held.controls == (WALK_RIGHT | HIDE_CURSOR));
    run(&game, "game.on_sample=function() return {op='kick'} end");
    assert(!game_local_sample(&local, 1, 0, false, true, &held));
    assert(!game.local && !held.radius && !lua_gettop(game.lua));
    run(&game, "assert(not pcall(game.press, {op='kick'}))\n"
               "game.on_event=function(e) return e.key=='Z' end");
    event.key = "Z";
    assert(game_local_event(&local, &event, &quit) && quit);
    local.press = role == GAME_HOST ? record : NULL;
    run(&game, "game.on_event = function() assert(not pcall(game.send_host,'k','')) end");
    assert(game_local_event(&local, &event, &quit));
    game_close(&game);
}

// Local-only games still send a batch on the next acknowledgment.
static void requests(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_CLIENT, &game));
    StreamView *view = calloc(1, sizeof *view);
    Replica snapshot = {0};
    uint8_t number = 17;
    assert(replica_set(&snapshot, (MessageSpan){(const uint8_t *)"test", 4},
                       (MessageSpan){&number, 1}));
    GameUpdate update = {.replica = &snapshot};
    assert(view && game_play_view(&game, view, 1, 3, &update));
    assert(!update.replica && !snapshot.items);
    GameLocal local = {.game = &game, .press = record, .slot = 1};
    GameEvent event = {.kind = "key_down", .key = "Space"};
    bool quit = false;
    Input held;
    run(&game, "assert(not pcall(game.send_host, 'outside', ''))\n"
               "function game.on_event(e)\n"
               "  assert(game.replica('test') == 17 and not pcall(game.replica, 'test', 18))\n"
               "  assert(not pcall(game.send_host, '', ''))\n"
               "  assert(not pcall(game.send_host, 'k', string.rep('x', 4097)))\n"
               "  game.send_host('k', e.key)\n"
               "end\n"
               "function game.on_sample() game.send_host('s', 'a\\0b') end");
    assert(game_local_event(&local, &event, &quit));
    assert(game_local_sample(&local, 1, 0, false, true, &held) && !held.radius);
    assert(!local.pending && !quit);
    view->state.frame.tick += 10;
    assert(game_play_view(&game, view, 1, 3, &update));
    const uint8_t expected[] = {1,   6, 0, 'k', 0x45, 'S',  'p', 'a', 'c',
                                'e', 1, 4, 0,   's',  0x43, 'a', 0,   'b'};
    assert(update.reply.count == 2 && update.reply.size == sizeof expected);
    assert(!memcmp(update.reply.data, expected, sizeof expected));

    // A stalled view must bound both the number of calls and total bytes.
    run(&game, "function game.on_event()\n"
               "  for i=1,32 do game.send_host('k','') end\n"
               "  assert(not pcall(game.send_host,'k',''))\n"
               "end");
    assert(game_local_event(&local, &event, &quit));
    assert(game_play_view(&game, view, 1, 3, &update) && update.reply.count == MESSAGE_COUNT);
    run(&game, "function game.on_event()\n"
               "  game.send_host('k', string.rep('a', 4093))\n"
               "  assert(not pcall(game.send_host, 'k', string.rep('b', 4086)))\n"
               "  game.send_host('k', string.rep('b', 4085))\n"
               "end");
    assert(game_local_event(&local, &event, &quit));
    assert(game_play_view(&game, view, 1, 3, &update) && update.reply.size == MESSAGE_BYTES);
    assert(game_play_view(&game, view, 1, 3, &update) && !update.reply.size && !update.reply.count);
    game_close(&game);
    free(view);
}

// Exercise the demo's gestures without relying on SDL event timing.
static void demo_controls(void) {
    Game game = {0};
    assert(game_load("demos/default", GAME_CLIENT, &game));
    Input last = {0}, held;
    GameLocal local = {.game = &game, .queue = &last, .press = record, .slot = 1};
    GameEvent e = {.kind = "wheel",
                   .size = {VIEW_W, VIEW_H},
                   .origin = {-640, -640},
                   .camera = {200, 400},
                   .x = 80,
                   .y = 10,
                   .dy = 1};
    bool quit = false;
    // The header, map and metrics panel intercept wheel input like clicks.
    run(&game, "local s = require('controls')\n"
               "s.map = {x=460, y=26, w=168, h=104}\n"
               "s.metrics, s.panel = true, {x=4, y=140, w=632, h=42}");
    assert(game_local_event(&local, &e, &quit));
    e.x = 500;
    e.y = 100;
    assert(game_local_event(&local, &e, &quit));
    e.y = 160;
    assert(game_local_event(&local, &e, &quit));
    assert(game_local_sample(&local, 1, 0, false, true, &held));
    assert(held.radius == DEFAULT_RADIUS && (held.controls & HIDE_CURSOR));
    e.y = 200;
    assert(game_local_event(&local, &e, &quit));
    e.kind = "button_down";
    e.button = 2;
    assert(game_local_event(&local, &e, &quit));
    assert(last.op == GRAB && last.radius == DEFAULT_RADIUS + 1);
    assert(last.x == 60 && last.y == -60);

    // A key event between leaving the window and captured motion has no new target.
    e.kind = "leave";
    e.x = e.y = -1;
    assert(game_local_event(&local, &e, &quit));
    e.kind = "key_down";
    e.key = "A";
    assert(game_local_event(&local, &e, &quit));
    assert(game_local_sample(&local, 2, 0, false, true, &held));
    assert(held.op == DRAG && held.x == last.x && held.y == last.y);
    assert(held.controls == (WALK_LEFT | HIDE_CURSOR));
    e.kind = "blur";
    assert(game_local_event(&local, &e, &quit));
    assert(game_local_sample(&local, 3, 0, false, true, &held));
    assert(held.op == IDLE && held.controls == HIDE_CURSOR && !quit);
    game_close(&game);
}

static void grove_controls(void) {
    Game game = {0};
    assert(game_load("demos/grove", GAME_HOST, &game));
    assert(game_start_world(&game, 42));
    Input last = {0};
    GameLocal local = {.game = &game, .queue = &last, .press = record};
    GameEvent e = {.kind = "key_down",
                   .key = "Tab",
                   .shift = true,
                   .size = {VIEW_W, VIEW_H},
                   .camera = {0, 310}};
    bool quit = false;
    assert(game_local_event(&local, &e, &quit) && !quit);

    // The header takes no clicks. The world starts immediately below it.
    e.kind = "button_down";
    e.button = 1;
    e.x = 284.5;
    e.y = game.top - 1;
    assert(game_local_event(&local, &e, &quit) && !last.radius);
    e.y = game.top + 196;
    assert(game_local_event(&local, &e, &quit) && !quit);
    assert(last.op == 64 && last.action && last.x == 284 && last.y == 506);
    game_close(&game);
}

static void cut(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_HOST, &game));
    run(&game, "local p=game.prop{width=5,height=5}\n"
               "function game.on_tick(tick)\n"
               "  if tick=='1' then\n"
               "    game.spawn(p, 150, 400)\n"
               "    game.spawn_material('rock',100,400,3)\n"
               "  elseif tick=='2' then\n"
               "    assert(not pcall(game.cut,0,0,17))\n"
               "    game.cut(-2147483648,2147483647,16)\n"
               "    game.cut(100,400,2)\n"
               "    game.cut(150,400,6)\n"
               "  end\n"
               "end");
    assert(game_start_world(&game, 1));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, 1, true, RESIDENT, true, game.textures));
    game_play_attach(&game, s);
    assert(session_seal(s));
    PieceInfo piece;
    assert(rigid_piece(&s->world, 0, &piece));
    assert(session_seal(s));
    assert(!rigid_piece(&s->world, 0, &piece));
    assert(!s->world.cells[sim_tile(102, 400)][sim_index(102, 400)]);
    assert(s->world.cells[sim_tile(103, 400)][sim_index(103, 400)] == ROCK);
    session_close(s);
    free(s);
    game_close(&game);
}

int main(void) {
    samples();
    presentation_only();
    camera(GAME_HOST);
    camera(GAME_CLIENT);
    controller(GAME_HOST);
    controller(GAME_CLIENT);
    requests();
    demo_controls();
    grove_controls();
    cut();
    return 0;
}
