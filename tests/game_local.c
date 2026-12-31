#include "game_local.h"
#include "material_ids.h"
#include "game_data.h"
#include "game_input.h"
#include "game_play.h"
#include "game_text.h"

#include <assert.h>
#include <fontconfig/fontconfig.h>
#include <lauxlib.h>
#include <pango/pangocairo.h>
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
    for (int op = IDLE; op <= FILL_FLAG + material_catalog(game.textures)->count; ++op) {
        Input in = {INT32_MIN, INT32_MAX, op, UINT8_MAX, 0, WALK_RIGHT | MOVE_UP};
        if (frame_places_prop(op)) {
            manifest.placements[op] =
                (StreamPlacement){.width = 1, .height = 1, .allow_background = true};
            in.controls |= BACKGROUND_PROP;
        } else if (op >= DESPAWN && !frame_fills(op))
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
    assert(bare.render_world && !bare.frame_details && !bare.refresh_on_draw);
    run(&window,
        "assert(window.margin_top == 0 and window.margin_bottom == 0)\n"
        "window.margin_top = 1024; window.margin_bottom = 2^30-1-384-1024\n"
        "assert(not pcall(function() window.margin_bottom = window.margin_bottom + 1 end))\n"
        "assert(not pcall(function() window.margin_top = 1025 end))");
    assert(window.top == 1024 && window.top + window.bottom == INT32_MAX / 2 - VIEW_H);
    run(&window, "window.margin_top = nil; assert(window.margin_top == 0)\n"
                 "window.margin_top = 20; window.margin_bottom = 28\n"
                 "for _, k in ipairs{'render_world','frame_details','refresh_on_draw'} do\n"
                 "  assert(not pcall(function() window[k] = 1 end))\n"
                 "  window[k] = true; window[k] = nil\n"
                 "end");
    assert(window.render_world && !window.frame_details && !window.refresh_on_draw);
    run(&window, "window.render_world = false\n"
                 "window.frame_details = true\n"
                 "window.refresh_on_draw = true\n"
                 "function window.on_event() return true end\n"
                 "function window.on_sample() return {} end\n"
                 "window.camera.x, window.camera.y = 0, 0\n"
                 "function window.on_characters() end\n"
                 "function window.on_preview() end\n"
                 "function window.on_draw() end");
    assert(game_start_world(&bare, 1) && game_start_world(&window, 1));
    assert(!window.render_world && window.frame_details && window.refresh_on_draw);
    run(&window, "for _, k in ipairs{'render_world','frame_details','refresh_on_draw'} do\n"
                 "  assert(not pcall(function() window[k] = nil end))\n"
                 "end");
    run(&window, "assert(window.frame_metrics == false)\n"
                 "window.frame_metrics = true\n"
                 "assert(not pcall(function() window.frame_metrics = 1 end))\n"
                 "assert(window.frame_metrics and not window.debug_render)");
    assert(window.frame_metrics && !bare.frame_metrics);
    run(&window, "window.frame_metrics = nil; assert(window.frame_metrics == false)");
    assert(!window.frame_metrics && window.frame_details);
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
    run(&game, "local camera = window.camera\n"
               "assert(camera.follow == nil and camera.x == nil and camera.y == nil)\n"
               "calls = 0\n"
               "function window.on_characters(slot, spawned)\n"
               "  calls = calls + 1\n"
               "  if slot == -1 and spawned[5] then window.camera.follow = 4 end\n"
               "end");
    assert(game_local_characters(&game, -1, 16) && game.camera.mode == 5);
    for (int i = 0; i < 100; ++i)
        assert(game_local_characters(&game, -1, 16));
    run(&game, "local camera = window.camera\n"
               "assert(calls == 1 and camera.follow == 4 and camera.x == nil)\n"
               "camera.x = -2147483648\n"
               "assert(camera.follow == nil and camera.y == 0)\n"
               "camera.y = 2147483647\n"
               "for _, v in ipairs{1.5, -2147483649, 2147483648, '1', false} do\n"
               "  assert(not pcall(function() camera.x = v end))\n"
               "  assert(not pcall(function() camera.y = v end))\n"
               "end\n"
               "for _, v in ipairs{5, -1, 0.5, '1', false} do\n"
               "  assert(not pcall(function() camera.follow = v end))\n"
               "end\n"
               "assert(not pcall(function() camera['x\\0extra'] = 42 end))\n"
               "assert(not pcall(function() camera[{}] = 42 end))\n"
               "assert(not pcall(function() window.camera = {} end))\n"
               "assert(camera.x == -2147483648 and camera.y == 2147483647)");
    for (int i = 0; i < 100; ++i)
        assert(game_local_characters(&game, -1, 16));
    assert(game.camera.mode == CAMERA_FREE && game.camera.center.x == INT32_MIN &&
           game.camera.center.y == INT32_MAX);
    assert(game_local_characters(&game, 2, 16));
    assert(game_local_characters(&game, 2, 0));
    run(&game, "assert(calls == 3) window.on_characters = nil window.camera.follow = 0");
    assert(game_local_characters(&game, -1, 16) && game.camera.mode == 1);
    run(&game, "assert(window.camera.follow == 0 and window.camera.y == nil)\n"
               "window.camera.follow = nil\n"
               "assert(window.camera.follow == nil and window.camera.x == nil)");
    assert(!game.camera.mode);
    game_close(&game);
}

static void controller(GameRole role) {
    Game game = {0};
    assert(game_load("tests/assets", role, &game));
    if (role == GAME_HOST) {
        run(&game, "assert(not pcall(function() window.margin_bottom = -1 end))\n"
                   "window.margin_top = 12; window.margin_bottom = 4\n"
                   "asset.bind_placement(254, asset.prop{width=3, height=2})");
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
    run(&game, "assert(not pcall(function() window.margin_top = 0 end))\n"
               "assert(not pcall(window.press, {}))\n"
               "function window.on_event(e)\n"
               "  assert(e.key=='Escape' and e.left==-440 and e.world_top==-240)\n"
               "  assert(e.repeated == false and e.button == nil and e.dx == nil)\n"
               "  assert(not pcall(function() world.input[1] = {} end))\n"
               "  if not e.editable then assert(not pcall(window.press,{op='kick'})) return end\n"
               "  assert(not pcall(window.press,{op='place',prop=253}))\n"
               "  assert(not pcall(window.press,{op='place',prop=254,background=true}))\n"
               "  assert(not pcall(window.press,{op='fill',material='air'}))\n"
               "  assert(not pcall(window.press,{op='fill',material='oil\\0'}))\n"
               "  assert(not pcall(window.press,{op='jump\\0extra'}))\n"
               "  assert(not pcall(window.press,{op='place',prop=254,material='sand'}))\n"
               "  assert(not pcall(window.press,setmetatable({op='kick'},{})))\n"
               "  for _,op in ipairs{'idle','drag'} do\n"
               "    local ok,err=pcall(window.press,{op=op})\n"
               "    assert(not ok and err:find('window.on_sample',1,true),err)\n"
               "  end\n"
               "  assert(not pcall(window.press,{op='cut',tap=false}))\n"
               "  window.press{op='place',prop=254,x=e.world_x,y=19}\n"
               "  assert(not pcall(window.press,{op='kick'}))\n"
               "end\n"
               "function window.on_sample(s)\n"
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
    run(&game,
        "function window.on_event(e)\n"
        "  assert(e.world_x == -440 + math.floor(e.x))\n"
        "  assert(e.world_y == -240 + math.floor(e.y) - e.top)\n"
        "  assert(e.in_view == (e.x >= 0 and e.x < 640 and e.y >= e.top and e.y < e.top+384))\n"
        "end");
    event.size = (Viewport){VIEW_W, VIEW_H};
    event.x = -0.25f;
    event.y = game.top;
    assert(game_local_event(&local, &event, &quit));
    event.x = 0;
    assert(game_local_event(&local, &event, &quit));
    event.y = game.top - 0.25f;
    assert(game_local_event(&local, &event, &quit));
    event.y = game.top + VIEW_H - 0.25f;
    event.x = VIEW_W - 0.25f;
    assert(game_local_event(&local, &event, &quit));
    event.x = VIEW_W;
    assert(game_local_event(&local, &event, &quit));
    event.x = 0;
    event.y = game.top + VIEW_H;
    assert(game_local_event(&local, &event, &quit));
    run(&game, "window.on_sample=function() return {op='kick'} end");
    assert(!game_local_sample(&local, 1, 0, false, true, &held));
    assert(!game.local && !held.radius && !lua_gettop(game.lua));
    run(&game, "assert(not pcall(window.press, {op='kick'}))\n"
               "window.on_event=function(e) return e.key=='Z' end");
    event.key = "Z";
    assert(game_local_event(&local, &event, &quit) && quit);
    local.press = role == GAME_HOST ? record : NULL;
    run(&game, "window.on_event = function() assert(not pcall(net.send_host,'k','')) end");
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
    assert(replica_set(&snapshot, NULL, (MessageSpan){(const uint8_t *)"test", 4},
                       (MessageSpan){&number, 1}) == REPLICA_CHANGED);
    GameUpdate update = {.replica = &snapshot};
    assert(view && game_play_view(&game, view, 1, 3, &update));
    assert(!update.replica && !snapshot.single && !snapshot.pages);
    GameLocal local = {.game = &game, .press = record, .slot = 1};
    GameEvent event = {.kind = "key_down", .key = "Space"};
    bool quit = false;
    Input held;
    run(&game, "assert(not pcall(net.send_host, 'outside', ''))\n"
               "function window.on_event(e)\n"
               "  assert(net.topic.test == 17)\n"
               "  assert(not pcall(function() net.topic.test = 18 end))\n"
               "  assert(not pcall(net.send_host, '', ''))\n"
               "  assert(not pcall(net.send_host, 'k', string.rep('x', 8186)))\n"
               "  net.send_host('k', e.key)\n"
               "end\n"
               "function window.on_sample() net.send_host('s', 'a\\0b') end");
    assert(game_local_event(&local, &event, &quit));
    assert(game_local_sample(&local, 1, 0, false, true, &held) && !held.radius);
    assert(!local.pending && !quit);
    view->state.frame.tick += 10;
    assert(game_play_view(&game, view, 1, 3, &update));
    const uint8_t expected[] = {1,   6, 0, 'k', 0xa5, 'S',  'p', 'a', 'c',
                                'e', 1, 4, 0,   's',  0xa3, 'a', 0,   'b'};
    assert(update.reply.count == 2 && update.reply.size == sizeof expected);
    assert(!memcmp(update.reply.data, expected, sizeof expected));

    // A local request must not hitch a ride on the next role's acknowledgment.
    assert(game_local_event(&local, &event, &quit) && game_play_pending(&game));
    game_play_discard_requests(&game);
    assert(!game_play_pending(&game));
    assert(game_play_view(&game, view, 1, 3, &update) && !update.reply.count && !update.reply.size);

    // Each empty string and its one-byte topic occupy five bytes.
    run(&game, "function window.on_event()\n"
               "  for i=1,1638 do net.send_host('k','') end\n"
               "  assert(not pcall(net.send_host,'k',''))\n"
               "end");
    assert(game_local_event(&local, &event, &quit));
    assert(game_play_view(&game, view, 1, 3, &update) && update.reply.count == MESSAGE_BYTES / 5);
    run(&game, "function window.on_event()\n"
               "  net.send_host('k', string.rep('a', 4093))\n"
               "  assert(not pcall(net.send_host, 'k', string.rep('b', 4086)))\n"
               "  net.send_host('k', string.rep('b', 4085))\n"
               "end");
    assert(game_local_event(&local, &event, &quit));
    assert(game_play_view(&game, view, 1, 3, &update) && update.reply.size == MESSAGE_BYTES);
    assert(game_play_view(&game, view, 1, 3, &update) && !update.reply.size && !update.reply.count);
    game_close(&game);
    free(view);
}

// Input, named handlers and the fallback share a single ordered reply buffer.
static void view_requests(void) {
    Game game = {0};
    assert(game_load("tests/messaging/client", GAME_CLIENT, &game));
    Input last = {0};
    GameLocal local = {.game = &game, .press = record, .queue = &last, .slot = 1};
    GameEvent key = {.kind = "key_down", .key = "X"};
    bool quit = false;
    assert(!game_play_pending(&game));
    assert(game_local_event(&local, &key, &quit) && !quit && game_play_pending(&game));

    StreamView *view = calloc(1, sizeof *view);
    assert(view);
    view->state.frame.tick = 1;
    const uint8_t events[] = {3, 1, 0, 'a', 's', 'k', 42, 5, 1, 0, 'o', 't', 'h', 'e', 'r', 0xf6};
    GameUpdate update = {.events = {events, sizeof events}};
    assert(game_play_view(&game, view, 1, 3, &update) && !game_play_pending(&game));
    assert(update.reply.size == MESSAGE_BYTES && update.reply.count == 3);
    MessageSpan replies = {update.reply.data, update.reply.size};
    MessageEvent first;
    assert(messages_next(&replies, &first));
    assert(first.topic.size == 1 && first.topic.data[0] == 'k');
    game_data_decode(game.lua, first.payload);
    lua_setglobal(game.lua, "queued");
    run(&game, "assert(queued == ('X'):rep(8175))");
    const uint8_t tail[] = {1, 1, 0, 'a', 42, 1, 1, 0, 'b', 0xf6};
    assert(replies.size == sizeof tail && !memcmp(replies.data, tail, sizeof tail));

    view->state.frame.tick = 2;
    update.events = (MessageSpan){0};
    assert(game_play_view(&game, view, 1, 3, &update));
    const uint8_t next[] = {1, 1, 0, 'v', 0xf5};
    assert(update.reply.count == 1 && update.reply.size == sizeof next);
    assert(!memcmp(update.reply.data, next, sizeof next));
    view->station = true;
    view->state.frame.tick = 3;
    assert(game_play_view(&game, view, 1, 3, &update));
    assert(!update.reply.count && !update.reply.size);
    free(view);
    game_close(&game);
}

// A reader retains only its own decoded value, even if the rest of a snapshot changes.
static void topic_reader(void) {
    Game game = {0};
    assert(game_load("tests/assets", GAME_CLIENT, &game));
    StreamView *view = calloc(1, sizeof *view);
    assert(view);
    GameLocal local = {.game = &game};
    GameEvent event = {.kind = "refresh"};
    bool quit = false;
    run(&game, "assert(not pcall(net.topic_reader, ''))\n"
               "assert(not pcall(net.topic_reader, 't', 'extra'))\n"
               "local read = net.topic_reader('scores')\n"
               "local another = net.topic_reader('scores')\n"
               "assert(not pcall(read))\n"
               "local step, previous = 0\n"
               "function window.on_event()\n"
               "  step = step + 1\n"
               "  assert(not pcall(read, 1))\n"
               "  local value, changed = read()\n"
               "  assert(changed == (step ~= 3))\n"
               "  if step == 1 or step == 5 then assert(value == nil)\n"
               "  elseif step == 2 then\n"
               "    assert(value[1] == 42)\n"
               "    value[1] = 99\n"
               "    assert(another()[1] == 42 and net.topic.scores[1] == 42)\n"
               "  elseif step == 3 then assert(value == previous and value[1] == 99)\n"
               "  else assert(value[1] == 43 and value ~= previous) end\n"
               "  previous = value\n"
               "  collectgarbage()\n"
               "  local same, again = read()\n"
               "  assert(same == value and not again)\n"
               "end");
    assert(game_local_event(&local, &event, &quit));
    MessageSpan scores = {(const uint8_t *)"scores", 6}, other = {(const uint8_t *)"other", 5};
    uint8_t bytes[] = {0xc1, 42};
    MessageSpan value = {bytes, sizeof bytes};
    for (int step = 2; step <= 5; ++step) {
        Replica snapshot = {0};
        if (step == 4)
            ++bytes[1];
        MessageSpan topic = step == 3 ? other : scores;
        MessageSpan update_value = step == 5 ? (MessageSpan){0} : value;
        assert(replica_set(&snapshot, game_play_replica(&game), topic, update_value) ==
               REPLICA_CHANGED);
        GameUpdate update = {.replica = &snapshot};
        assert(game_play_view(&game, view, 1, 3, &update));
        assert(game_local_event(&local, &event, &quit));
    }
    free(view);
    game_close(&game);
}

static void demo_hover(void) {
    Game game = {0};
    assert(game_load("demos/default", GAME_CLIENT, &game));
    run(&game,
        "local cursors = require('cursors')\n"
        "local p = {slot=0}\n"
        "local function hover(material, layer, airborne)\n"
        "  local f = {slot=0, players={p}, pending={}, x=42.5, y=76.9, in_view=true,\n"
        "    world_x=-2, world_y=16, origin_x=-64, origin_y=0, grid_width=64, grid_height=64}\n"
        "  cursors.preview(f, {cell=function(x, y)\n"
        "    assert(x == 42 and y == 76)\n"
        "    return material, layer, nil, airborne\n"
        "  end})\n"
        "  return f.hover\n"
        "end\n"
        "assert(not hover() and not hover('air'))\n"
        "assert(hover('liquid_glass') == 'LIQUID GLASS')\n"
        "assert(hover('water', nil, true) == 'WATER DROP')\n"
        "assert(hover('wood', 'foreground') == 'WOOD PROP')\n"
        "assert(hover('air', 'background') == 'PROP')\n"
        "assert(hover('water', 'background') == 'WATER')\n"
        "p.x, p.y = 42, 76\n"
        "assert(hover('water') == 'PLAYER 1')\n"
        "require('controls').map = {x=40, y=60, w=20, h=20}\n"
        "assert(not hover('water'))");
    game_close(&game);
}

static void demo_pointer(void) {
    Game game = {0};
    assert(game_load("demos/default", GAME_CLIENT, &game));
    run(&game, "rawset(window, 'cursor_visible', true)\n"
               "local draw = require('cursors').draw\n"
               "local f = {slot=0, players={{slot=0, color=123}}, inside=true, time_ms=0,\n"
               "  x=42.5, y=76.9, width=640, height=384, top=20, hover='WATER'}\n"
               "local native, labels, rings = true, 0, 0\n"
               "local function skip() end\n"
               "local ui = {push_clip=skip, pop_clip=skip, rect=skip, outline=skip,\n"
               "  text=function() labels=labels+1 end,\n"
               "  cursor=function() return native end,\n"
               "  ring=function(x,y,r,color)\n"
               "    assert(x==43 and y==76 and r==1-rings)\n"
               "    assert(color==(r==1 and 0x111827 or 123))\n"
               "    rings=rings+1\n"
               "  end}\n"
               "draw(f, ui)\n"
               "f.time_ms=49; draw(f, ui)\n"
               "assert(window.cursor_visible and labels==0 and rings==0)\n"
               "f.time_ms=50; draw(f, ui)\n"
               "assert(labels==2)\n"
               "f.x=43; draw(f, ui)\n"
               "assert(labels==2)\n"
               "require('controls').index=7\n"
               "native=false; draw(f, ui)\n"
               "assert(not window.cursor_visible and rings==2 and labels==3)\n"
               "f.inside=false; draw(f, ui)\n"
               "assert(window.cursor_visible and rings==2)");
    game_close(&game);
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
    GameEvent toggle = {.kind = "key_down", .key = "F3", .size = e.size};
    assert(game.frame_details && !game.frame_metrics);
    assert(game_local_event(&local, &toggle, &quit) && game.frame_metrics);
    assert(game_local_event(&local, &toggle, &quit) && !game.frame_metrics);
    assert(game_local_event(&local, &toggle, &quit) && game.frame_metrics);
    // The header, map and metrics panel intercept wheel input like clicks.
    run(&game, "local s = require('controls')\n"
               "s.map = {x=460, y=26, w=168, h=104}\n"
               "s.panel = {x=4, y=140, w=632, h=42}");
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

    // Cut presses carry size and shape once. A held button cannot repeat the cut.
    e.kind = "key_down";
    e.key = "C";
    e.x = 500;
    e.y = 200;
    assert(game_local_event(&local, &e, &quit));
    for (int square = 0; square <= 1; ++square) {
        last = (Input){0};
        e.kind = "button_down";
        e.button = 1;
        e.shift = square;
        assert(game_local_event(&local, &e, &quit));
        assert(last.op == CUSTOM && last.radius == 16 + 16 * square + DEFAULT_RADIUS + 1);
        assert(last.x == 60 && last.y == -60);
        assert(game_local_sample(&local, 4 + square, 0, false, true, &held) && held.op == IDLE);
        e.kind = "button_up";
        assert(game_local_event(&local, &e, &quit));
    }
    game_close(&game);
}

static const char *toggle_text(void *window, bool active) {
    bool *enabled = window;
    *enabled = active;
    return NULL;
}

static const char *reject_text(void *window, bool active) {
    (void)window;
    (void)active;
    return "keyboard unavailable";
}

static int check_styles(lua_State *L) {
    PangoLayout *layout = game_text_layout(L, 1);
    assert(!strcmp(pango_layout_get_text(layout), "é猫"));
    PangoAttrList *attrs = pango_layout_get_attributes(layout);
    assert(attrs);
    PangoAttrIterator *it = pango_attr_list_get_iterator(attrs);
    for (int i = 0; i < 2; ++i) {
        int start, end;
        pango_attr_iterator_range(it, &start, &end);
        assert(start == (i ? 2 : 0) && end == (i ? 5 : 2));
        assert(pango_attr_iterator_get(it, PANGO_ATTR_WEIGHT));
        assert(pango_attr_iterator_get(it, PANGO_ATTR_STYLE));
        assert(!!pango_attr_iterator_get(it, PANGO_ATTR_UNDERLINE) == !i);
        assert(!!pango_attr_iterator_get(it, PANGO_ATTR_STRIKETHROUGH) == i);
        assert(pango_attr_iterator_next(it));
    }
    pango_attr_iterator_destroy(it);
    return 0;
}

static void text_events(GameRole role) {
    Game game = {0};
    assert(game_load("tests/assets", role, &game));
    run(&game, "assert(text.valid_utf8('café') and text.valid_utf8(''))\n"
               "assert(not text.valid_utf8('x\\0y') and not text.valid_utf8('\\255'))\n"
               "assert(not pcall(text.valid_utf8, 5))\n"
               "assert(not pcall(text.layout, 'setup'))\n"
               "assert(not pcall(function() window.text_input = 1 end))\n"
               "assert(not pcall(function() window.ime_ui = 'unknown' end))");
    if (role == GAME_HOST) {
        run(&game, "window.ime_ui = 'all'");
        assert(game.draw_composition && game.draw_candidates);
        assert(game_start_world(&game, 1));
    }
    bool enabled = false, quit = false;
    game.set_text_input = toggle_text;
    lua_pushcfunction(game.lua, check_styles);
    lua_setglobal(game.lua, "check_styles");
    run(&game, "function window.on_open() window.text_input = true end");
    assert(game_bind_window(&game, NULL, &enabled) && enabled);
    run(&game, "assert(not pcall(function() window.text_input = false end))\n"
               "function window.on_event(e)\n"
               "  assert(not pcall(function() window.ime_ui = 'native' end))\n"
               "  assert(e.focused and e.time_ms == 55 and e.caps_lock and not e.num_lock)\n"
               "  assert(e.kind == 'text_editing' and e.text == 'éö')\n"
               "  assert(e.repeated == nil and e.button == nil and e.dy == nil)\n"
               "  assert(e.start == 1 and e.length == 1)\n"
               "  assert(not pcall(function() window.text_input = false end))\n"
               "  assert(window.text_input)\n"
               "  local s = 'áé b'\n"
               "  local layout = text.layout(s, 14)\n"
               "  assert(layout:move(0, 'next') == 3)\n"
               "  assert(layout:move(3, 'previous') == 0)\n"
               "  assert(layout:move(0, 'word_end') == 5)\n"
               "  assert(layout:move(#s, 'word_start') == 6)\n"
               "  assert(not pcall(layout.caret, layout, 4))\n"
               "  assert(not pcall(layout.selection, layout, 3, 0))\n"
               "  assert(not pcall(text.layout, 'a\\0b'))\n"
               "  local long = string.rep('é', 3000)\n"
               "  local styles = {}\n"
               "  for i=1,256 do styles[i]={style='bold',first=2*i-2,last=2*i} end\n"
               "  local large = text.layout(long, 128, 40000, nil, styles)\n"
               "  assert(large:move(#long, 'previous') == #long-2)\n"
               "  assert(#large:selection(0, #long) > 1)\n"
               "  assert(not pcall(text.layout, 'x', 2097152))\n"
               "  assert(not pcall(text.layout, 'x', 12, 2097152))\n"
               "  assert(not pcall(text.layout, '', 0))\n"
               "  assert(not pcall(text.layout, 'x', 12, -1))\n"
               "  local function styled(spans) return text.layout('é猫',14,nil,nil,spans) end\n"
               "  check_styles(styled{{style='bold'}, {style='italic'},\n"
               "    {style='underline',last=2}, {style='strike',first=2}})\n"
               "  assert(not pcall(styled, {{style='color'}}))\n"
               "  assert(not pcall(styled, {{style='bold', first=1}}))\n"
               "  assert(not pcall(styled, {{style='italic', last=6}}))\n"
               "  assert(not pcall(styled, {{style='strike', first=2, last=2}}))\n"
               "  assert(not pcall(styled, {[2]={style='bold'}}))\n"
               "  assert(not pcall(styled, {[129]={style='bold'}}))\n"
               "  local x, y, h = layout:caret(3)\n"
               "  assert(x > 0 and h > 0 and layout:hit(x, y) == 3)\n"
               "  assert(layout:hit(-1, y) == 0 and #layout:selection(3, 3) == 0)\n"
               "  local spans = layout:selection(0, 3)\n"
               "  assert(#spans == 1 and spans[1].width == x and spans[1].height == h)\n"
               "  spans[1].width = 0\n"
               "  assert(layout:selection(0, 3)[1].width == x)\n"
               "  assert(#layout:selection(3, 3) == 0 and layout:selection(0, 3)[1].width == x)\n"
               "  local wrapped = text.layout('hello world', 14, 12, 'sans')\n"
               "  local _, height = wrapped:size()\n"
               "  assert(height > h and #wrapped:selection(0, 11) > 1)\n"
               "  local mixed = text.layout('Hi שלום')\n"
               "  assert(#mixed:selection(0, 5) >= 2)\n"
               "  saved = layout\n"
               "end");
    GameLocal local = {.game = &game};
    GameEvent e = {.kind = "text_editing",
                   .text = "éö",
                   .start = 1,
                   .length = 1,
                   .focused = true,
                   .time_ms = 55,
                   .caps_lock = true};
    game.set_text_input = reject_text;
    assert(game_local_event(&local, &e, &quit) && enabled && game.text_input);
    game.set_text_input = toggle_text;
    run(&game, "assert(not pcall(saved.size, saved))\n"
               "function window.on_event(e)\n"
               "  assert(e.kind == 'text_candidates' and e.horizontal)\n"
               "  assert(e.selected == 2 and e.candidates[2] == '好')\n"
               "  window.text_input = nil\n"
               "end");
    const char *choices[] = {"号", "好"};
    e = (GameEvent){.kind = "text_candidates",
                    .candidate_count = 2,
                    .candidates = choices,
                    .selected = 1,
                    .horizontal = true};
    assert(game_local_event(&local, &e, &quit) && !enabled && !game.text_input);
    assert(!quit && !game.window_callback);
    run(&game, "function window.on_event(e)\n"
               "  assert(e.focused and e.x == 4 and e.key == nil and e.text == nil)\n"
               "  if e.kind == 'motion' then\n"
               "    assert(e.dx == 0 and e.dy == 2 and e.button == nil)\n"
               "  elseif e.kind == 'button_up' then\n"
               "    assert(e.button == 1 and e.clicks == 2 and e.dy == nil)\n"
               "  else assert(e.kind == 'refresh' and e.dy == nil and e.clicks == nil) end\n"
               "end");
    e = (GameEvent){.kind = "motion", .focused = true, .x = 4, .dy = 2, .button = 1, .clicks = 2};
    assert(game_local_event(&local, &e, &quit));
    run(&game, "assert(not pcall(function() window.on_motion = 5 end))\n"
               "local original = window.on_event\n"
               "window.on_event = function() error('duplicate motion') end\n"
               "function window.on_motion(x, y, dx, dy)\n"
               "  assert(x == 4 and y == -1.5 and dx == 0.25 and dy == 2)\n"
               "  window.on_motion = nil; window.on_event = original\n"
               "end");
    e.y = -1.5f;
    e.dx = 0.25f;
    assert(game_local_event(&local, &e, &quit) && !game.watch_motion);
    e.dx = 0;
    assert(game_local_event(&local, &e, &quit));
    e.kind = "button_up";
    assert(game_local_event(&local, &e, &quit));
    e.kind = "refresh";
    assert(game_local_event(&local, &e, &quit));
    game_close(&game);
}

static void field(void) {
    Game game = {0};
    assert(game_load("demos/chat", GAME_CLIENT, &game));
    GameLocal local = {.game = &game};
    bool quit = false, enabled = false;
    game.set_text_input = toggle_text;
    assert(game_bind_window(&game, NULL, &enabled));
    run(&game, "window.on_event = dofile('tests/chat.lua')");
    assert(game_local_event(&local, &(GameEvent){.kind = "refresh"}, &quit));
    run(&game, "local Field = package.loaded.field\n"
               "function window.on_event()\n"
               "  local box = Field.new(12, 'Name')\n"
               "  box:focus(true)\n"
               "  box:bounds(0, 0, 240, 32)\n"
               "  local function key(k, ctrl, shift)\n"
               "    return box:event{kind='key_down', key=k, ctrl=ctrl, shift=shift}\n"
               "  end\n"
               "  local function type_text(s) box:event{kind='text',text=s} end\n"
               "  type_text('áb')\n"
               "  key('Left') key('Backspace') assert(box.text == 'b')\n"
               "  type_text('hé') assert(box.text == 'héb')\n"
               "  key('Home') key('Right',false,true) key('X',true)\n"
               "  assert(window.clipboard == 'h' and box.text == 'éb')\n"
               "  key('End') key('V',true) assert(box.text == 'ébh')\n"
               "  key('Z',true) assert(box.text == 'éb')\n"
               "  key('Z',true,true) assert(box.text == 'ébh')\n"
               "  key('Home') key('Delete') assert(box.text == 'bh')\n"
               "  key('A',true) window.clipboard = 'hi\\r\\nall' key('V',true) assert(box.text == "
               "'hi all')\n"
               "  local astronaut = utf8.char(0x1f469, 0x200d, 0x1f680)\n"
               "  assert(Field.single_line('x'..utf8.char(0x85,0x2028,0x2029)..'y') == 'x y')\n"
               "  key('A',true) window.clipboard = 'xy'..astronaut key('V',true) assert(box.text "
               "== 'xy')\n"
               "  key('A',true) window.clipboard = 'x'..astronaut key('V',true) assert(box.text == "
               "window.clipboard)\n"
               "  key('A',true) window.clipboard = string.rep('a',10)..'e'..utf8.char(0x301) "
               "key('V',true)\n"
               "  assert(box.text == string.rep('a',10))\n"
               "  key('A',true) type_text('hi all')\n"
               "  key('Backspace',true) assert(box.text == 'hi ')\n"
               "  box:event{kind='text_editing', text='世',start=1,length=0}\n"
               "  assert(not key('Return') and box.text == 'hi ')\n"
               "  type_text('世界') assert(box.text == 'hi 世界' and not box.preedit)\n"
               "  type_text('öä') assert(box.text == 'hi 世界ö')\n"
               "  assert(key('Return') == 'submit')\n"
               "  box:event{kind='button_down', x=8, y=8, button=1, clicks=1}\n"
               "  box:event{kind='motion', x=230, y=8, clicks=0}\n"
               "  assert(box.anchor == 0 and box.caret == #box.text)\n"
               "  box:event{kind='blur'} assert(not box.dragging)\n"
               // Remove the mock so the next cut encounters an unavailable clipboard.
               "  key('A',true) window.clipboard = nil\n"
               "  key('X',true) assert(box.text == 'hi 世界ö')\n"
               "  local second = Field.new(32, 'Other')\n"
               "  second:bounds(0, 40, 240, 32)\n"
               "  local click = {kind='button_down', button=1, clicks=1, x=8, y=48}\n"
               "  second:event(click) box:event(click)\n"
               "  assert(second.focused and not box.focused and window.text_input)\n"
               "  click.y = 8\n"
               "  second:event(click) box:event(click)\n"
               "  assert(box.focused and not second.focused and window.text_input)\n"
               "  box:focus(false) assert(not window.text_input)\n"
               "end");
    assert(game_local_event(&local, &(GameEvent){.kind = "refresh"}, &quit));
    game_close(&game);
}

static void host_requests(void) {
    Session *s = calloc(1, sizeof *s);
    FILE *file = tmpfile();
    assert(s && file);
    for (int replay = 0; replay < 2; ++replay) {
        Game game = {0};
        assert(game_load("tests/assets", GAME_HOST, &game));
        // Three bytes each for event and string headers, one for the topic.
        run(&game, "local text = string.rep('x', 65535 - 7)\n"
                   "function window.on_event()\n"
                   "  assert(not pcall(net.send_host, 'k', text .. 'x'))\n"
                   "  net.send_host('k', text)\n"
                   "  assert(not pcall(net.send_host, 'k', false))\n"
                   "end\n"
                   "function net.on_client_message(slot, topic, value)\n"
                   "  assert(slot == 0 and topic == 'k' and value == text)\n"
                   "  game.state = value\n"
                   "end");
        assert(game_start_world(&game, 1));
        assert(session_init_assets(s, 1, true, ON_DEMAND, true, game.textures));
        assert(session_header(s, file, !replay));
        game_play_attach(&game, s);
        bool done = false;
        if (!replay) {
            GameLocal local = {.game = &game, .press = record};
            assert(game_local_event(&local, &(GameEvent){.kind = "refresh"}, &done));
            assert(s->script_state->incoming[0].size == MESSAGE_BACKLOG_BYTES);
            assert(session_record(s, file) && session_finish(file));
            rewind(file);
        } else {
            assert(session_load(s, file, &done) && !done);
            assert(session_load(s, file, &done) && done);
        }
        assert(s->script_state->size == MESSAGE_BACKLOG_BYTES - 7 && !game_play_pending(&game));
        session_close(s);
        game_close(&game);
    }
    fclose(file);
    free(s);
}

static void chat(void) {
    Session *s = calloc(1, sizeof *s);
    FILE *file = tmpfile();
    assert(s && file);
    for (int replay = 0; replay < 2; ++replay) {
        Game game = {0};
        assert(game_load("demos/chat", GAME_HOST, &game) && !game.text_input);
        assert(game_start_world(&game, 1));
        bool enabled = false;
        game.set_text_input = toggle_text;
        assert(game_bind_window(&game, NULL, &enabled));
        assert(session_init_assets(s, 1, true, ON_DEMAND, true, game.textures));
        assert(session_header(s, file, !replay));
        game_play_attach(&game, s);
        bool quit = false;
        GameLocal local = {.game = &game};
        GameEvent e = {.kind = "text", .text = "  Hello!x"};
        if (!replay) {
            // Read-only input is ignored. Backspace and trimming apply to the sent line.
            assert(game_local_event(&local, &e, &quit));
            local.press = record;
            assert(game_local_event(&local, &e, &quit));
            e = (GameEvent){.kind = "key_down", .key = "Backspace"};
            assert(game_local_event(&local, &e, &quit));
            e.ctrl = true;
            e.key = "A";
            assert(game_local_event(&local, &e, &quit));
            e.key = "B";
            assert(game_local_event(&local, &e, &quit));
            e = (GameEvent){.kind = "key_down", .key = "Return"};
            assert(game_local_event(&local, &e, &quit) && game_play_pending(&game));
            assert(session_input(s, 1, (Input){.radius = 1}));
            Messages batch = {0};
            MessageSpan topic = {(const uint8_t *)"chat.submit", 11};
            const uint8_t invalid[] = {0xa2, 'x', '\n'};
            const uint8_t malformed[] = {0xa1, 0xff};
            const uint8_t separator[] = {0xa4, 'x', 0xe2, 0x80, 0xa8};
            // Nonbreaking and ideographic spaces surrounding é.
            const uint8_t valid[] = {0xa7, 0xc2, 0xa0, 0xc3, 0xa9, 0xe3, 0x80, 0x80};
            assert(messages_push(&batch, (MessageEvent){topic, {invalid, sizeof invalid}}));
            assert(messages_push(&batch, (MessageEvent){topic, {malformed, sizeof malformed}}));
            assert(messages_push(&batch, (MessageEvent){topic, {separator, sizeof separator}}));
            assert(messages_push(&batch, (MessageEvent){topic, {valid, sizeof valid}}));
            assert(messages_append(&s->script_state->incoming[1],
                                   (MessageSpan){batch.data, batch.size}));
            assert(session_record(s, file) && !game_play_pending(&game));
            assert(session_record(s, file)); // A quiet tick must not repeat the join notice.
            session_depart(s, 1);
            assert(session_record(s, file));
            // A different peer can inherit the same slot and see the old transcript.
            assert(session_input(s, 1, (Input){.radius = 1}));
            assert(messages_append(&s->script_state->incoming[1],
                                   (MessageSpan){batch.data, batch.size}));
            assert(session_record(s, file));
            assert(session_finish(file));
            rewind(file);
        } else {
            for (int tick = 0; tick < 4; ++tick)
                assert(session_load(s, file, &quit) && !quit);
            assert(session_load(s, file, &quit) && quit);
        }
        run(&game, "local function noop() end\n"
                   "rawset(window, 'cursor', 'default')\n"
                   "function window.on_event()\n"
                   "  local h = net.topic['chat.history']\n"
                   "  assert(#h == 6 and h[1].notice and h[1].text == 'Peer 1 joined')\n"
                   "  assert(h[2].slot == 0 and h[2].text == '**Hello!**')\n"
                   "  assert(h[3].slot == 1 and h[3].text == 'é')\n"
                   "  assert(h[4].notice and h[4].text == 'Peer 1 left')\n"
                   "  assert(h[5].notice and h[5].text == 'Peer 1 joined')\n"
                   "  assert(h[6].slot == 1 and h[6].text == 'é')\n"
                   "  local labels = {}\n"
                   "  local ui = {rect=noop, push_clip=noop, pop_clip=noop, label=noop,\n"
                   "              text=function(_, y, text)\n"
                   "    if y > 43 and text:match('^Peer 1') then labels[#labels+1] = text end\n"
                   "  end}\n"
                   "  window.on_draw({width=640, height=384, slot=1, x=0, y=0}, ui)\n"
                   "  assert(table.concat(labels, '/') == 'Peer 1/Peer 1 (you)')\n"
                   "end");
        assert(game_local_event(&local, &e, &quit));
        session_close(s);
        game_close(&game);
    }
    fclose(file);
    free(s);
}

// The debug font advances eight pixels per character. Check every line at
// the narrowest viewport and on both sides of the compact layout.
static void demo_labels(const char *path) {
    Game game = {0};
    assert(game_load(path, GAME_HOST, &game) && game_start_world(&game, 713));
    run(&game,
        "local function noop() end\n"
        "for _, w in ipairs{384, 425, 479, 480, 540, 640, 896} do\n"
        "  local ends = {}\n"
        "  local ui = {rect=noop, line=noop, text=function(x,y,s)\n"
        "    assert(x >= (ends[y] or 0) and x + #s*8 <= w, s)\n"
        "    ends[y] = x + #s*8\n"
        "  end}\n"
        "  window.on_draw({width=w, height=384, top=22, bottom=20, y=-1, slot=0,\n"
        "    mode='HOST', tick=1, players={{world_x=-2147483648, world_y=-2147483648}}}, ui)\n"
        "  assert(next(ends))\n"
        "end");
    game_close(&game);
}

static void circles(void) {
    Game game = {0};
    assert(game_load("demos/circles", GAME_HOST, &game) && !game.render_world);
    assert(game_start_world(&game, UINT64_MAX));
    assert(game_bind_window(&game, NULL, NULL));
    run(&game, "dofile('tests/circles.lua')");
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
    run(&game, "local p=asset.prop{width=5,height=5}\n"
               "function game.on_tick(tick)\n"
               "  if tick=='1' then\n"
               "    world.spawn(p, 150, 400)\n"
               "    world.spawn_material('wood',-2147483647,400,2147483647)\n"
               "    world.spawn_material('rock',100,400,34)\n"
               "  elseif tick=='2' then\n"
               "    assert(not pcall(world.cut,0,0,2^31))\n"
               "    world.cut(-2147483648,2147483647,2147483647)\n"
               "    world.cut(-2147483647,400,2147483647)\n"
               "    world.cut(100,400,33)\n"
               "    world.cut(170,400,23)\n"
               "  end\n"
               "end");
    assert(game_start_world(&game, 1));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, 1, true, RESIDENT, true, game.textures));
    game_play_attach(&game, s);
    assert(session_seal(s));
    PieceInfo piece;
    assert(rigid_piece(&s->world, 0, &piece));
    assert(s->world.cells[sim_tile(0, 400)][sim_index(0, 400)] == WOOD);
    assert(s->world.cells[sim_tile(0, 399)][sim_index(0, 399)] == AIR);
    assert(session_seal(s));
    assert(s->world.cells[sim_tile(0, 400)][sim_index(0, 400)] == AIR);
    assert(!rigid_piece(&s->world, 0, &piece));
    assert(!s->world.cells[sim_tile(133, 400)][sim_index(133, 400)]);
    assert(s->world.cells[sim_tile(134, 400)][sim_index(134, 400)] == ROCK);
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
    view_requests();
    host_requests();
    topic_reader();
    text_events(GAME_HOST);
    text_events(GAME_CLIENT);
    field();
    chat();
    demo_labels("demos/depths");
    demo_labels("demos/messages");
    circles();
    demo_hover();
    demo_pointer();
    demo_controls();
    grove_controls();
    cut();
    // Release the process-wide font caches before leak checking.
    pango_cairo_font_map_set_default(NULL);
    FcFini();
    return 0;
}
