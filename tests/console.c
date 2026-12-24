#include "console.h"
#include "game_play.h"

#include <assert.h>
#include <glib.h>
#include <lauxlib.h>
#include <stdlib.h>
#include <string.h>

static const char *last(const Console *c, ConsoleKind kind) {
    assert(c->count);
    const ConsoleLine *line = &c->lines[(c->serial - 1) % CONSOLE_LINES];
    assert(line->kind == kind);
    return line->text;
}

static void submit(Game *game, const char *source) {
    Console *c = console_get(game);
    assert(c);
    console_insert(c, source);
    console_submit((GameLocal){.game = game}, false);
    assert(!lua_gettop(game->lua));
}

static void repl(void) {
    Game game = {.interactive = true};
    assert(game_load("tests/assets", GAME_HOST, &game));
    assert(!game.console);
    assert(!luaL_dostring(game.lua, "n = 5; print('before', n, nil, true)"));
    Console *c = game.console;
    assert(c && !game.console_open && !console_pending(&game));
    assert(!strcmp(last(c, CONSOLE_PRINT), "before\t5\tnil\ttrue"));
    assert(!luaL_dostring(game.lua, "print('a\\000b\\255c')"));
    assert(!strcmp(last(c, CONSOLE_PRINT), "a�b�c"));
    assert(!luaL_dostring(game.lua, "print(string.rep('猫', 3000))"));
    const char *long_line = last(c, CONSOLE_PRINT);
    assert(g_utf8_validate(long_line, -1, NULL) && g_str_has_suffix(long_line, "…"));
    assert(!luaL_dostring(game.lua, "print()"));
    assert(!*last(c, CONSOLE_PRINT));
    submit(&game, "n");
    submit(&game, "n + 2");
    console_run(&game);
    assert(!strcmp(c->lines[c->serial - 4].text, "n"));
    assert(!strcmp(c->lines[c->serial - 3].text, "5"));
    assert(!strcmp(c->lines[c->serial - 2].text, "n + 2"));
    assert(!strcmp(last(c, CONSOLE_RESULT), "7"));

    submit(&game, "n");
    submit(&game, "a = )");
    console_run(&game);
    assert(!strcmp(c->lines[c->serial - 3].text, "5"));
    assert(!strcmp(c->lines[c->serial - 2].text, "a = )"));
    assert(strstr(last(c, CONSOLE_ERROR), "console:1"));
    submit(&game, "function double(x)");
    assert(!console_pending(&game) && !strcmp(c->edit.text, "function double(x)\n"));
    submit(&game, "return x * 2 end");
    submit(&game, "n = double(n)");
    submit(&game, "n, false, nil, game.name");
    console_run(&game);
    assert(!strcmp(last(c, CONSOLE_RESULT), "10 false nil Asset tests"));
    submit(&game, "return {a=n}");
    console_run(&game);
    assert(!strcmp(last(c, CONSOLE_RESULT), "{[\"a\"] = 10}"));
    submit(&game, "local t = {}; for i=1,40 do t={t,t} end; return t");
    console_run(&game);
    assert(g_str_has_suffix(last(c, CONSOLE_RESULT), "…"));
    submit(&game, "a = )");
    assert(strstr(last(c, CONSOLE_ERROR), "console:1"));
    submit(&game, "error('bad')");
    console_run(&game);
    assert(strstr(last(c, CONSOLE_ERROR), "bad"));
    submit(&game, "error('bad\\000message')");
    console_run(&game);
    assert(strstr(last(c, CONSOLE_ERROR), "bad�message"));
    submit(&game, "error({})");
    console_run(&game);
    assert(strstr(last(c, CONSOLE_ERROR), "{}"));
    submit(&game, "print(setmetatable({}, {__tostring=function() return 'custom' end}))");
    console_run(&game);
    assert(!strcmp(last(c, CONSOLE_PRINT), "custom"));
    submit(&game, "error('next command must still run')");
    submit(&game, "n+1");
    console_run(&game);
    assert(!strcmp(last(c, CONSOLE_RESULT), "11"));
    assert(!lua_gettop(game.lua) && !game.window_callback && !game.local);

    for (int i = 0; i < CONSOLE_QUEUE; ++i)
        submit(&game, "n = n + 1");
    submit(&game, "n");
    assert(strstr(last(c, CONSOLE_ERROR), "full") && !strcmp(c->edit.text, "n"));
    console_run(&game);
    console_submit((GameLocal){.game = &game}, true);
    console_run(&game);
    assert(!strcmp(last(c, CONSOLE_RESULT), "26"));
    for (int i = 0; i < CONSOLE_LINES; ++i)
        console_write(c, CONSOLE_PRINT, "line");
    assert(c->count == CONSOLE_LINES);
    for (int i = 0; i < CONSOLE_LINES; ++i)
        assert(!strcmp(c->lines[i].text, "line"));
    game_close(&game);
}

static void editor(void) {
    Game game = {.interactive = true};
    assert(game_load("tests/assets", GAME_CLIENT, &game));
    Console *c = console_get(&game);
    assert(c);
    ConsoleEdit *e = &c->edit;
    console_insert(c, "a猫b");
    console_move(e, -1, false, false);
    console_move(e, -1, false, true);
    assert(e->cursor == 1 && e->anchor == 4);
    console_insert(c, " + ");
    assert(!strcmp(e->text, "a + b") && e->cursor == 4);
    console_move(e, -1, true, false);
    assert(e->cursor == 0);
    console_move(e, 1, true, false);
    assert(e->cursor == 4);
    console_insert(c, "\xff");
    assert(!strcmp(e->text, "a + b"));
    console_submit((GameLocal){.game = &game}, false);
    console_insert(c, "draft");
    console_move(e, -1, false, false);
    console_recall(c, 1);
    assert(!strcmp(e->text, "a + b"));
    console_recall(c, -1);
    assert(!strcmp(e->text, "draft") && e->cursor == 4);
    e->anchor = 0;
    char full[CONSOLE_BYTES + 1];
    memset(full, 'x', CONSOLE_BYTES);
    full[CONSOLE_BYTES] = 0;
    console_insert(c, full);
    assert(!strcmp(e->text, "draft"));
    e->cursor = 5;
    console_insert(c, full);
    assert(!strcmp(e->text, full));
    game_close(&game);
}

static void completion(void) {
    Game game = {.interactive = true};
    assert(game_load("tests/assets", GAME_HOST, &game));
    Console *c = console_get(&game);
    assert(c);
    assert(!luaL_dostring(game.lua, "foo = {test1=1, test2=2}; "
                                    "meta=setmetatable({}, {__index=function() called=true end})"));
    console_insert(c, "return net.lobb");
    console_complete(&game);
    assert(!strcmp(c->edit.text, "return net.lobby"));
    console_insert(c, ".tick");
    c->edit.cursor = c->edit.anchor = strlen("return net.lobb");
    console_complete(&game);
    assert(!strcmp(c->edit.text, "return net.lobby.tick"));
    assert(c->edit.cursor == (int)strlen("return net.lobby"));
    c->edit.anchor = 0;
    console_complete(&game);
    assert(!strcmp(c->edit.text, "return net.lobby.tick"));
    // Include unset callbacks and properties without invoking any of their getters.
    static const struct {
        const char *prefix, *result;
    } cases[] = {
        {"window.debug_r", "window.debug_render"},
        {"window.tit", "window.title"},
        {"window.on_d", "window.on_draw"},
        {"window.camera.f", "window.camera.follow"},
        {"game.on_t", "game.on_tick"},
        {"net.on_c", "net.on_client_message"},
        {"net.lobby.t", "net.lobby.tick"},
        {"net.lobby.h", "net.lobby.hz"},
        {"world.on_p", "world.on_prop"},
        {"world.lay", "world.layout"},
        {"text.lay", "text.layout"},
        {"texture.binding.sk", "texture.binding.sky"},
        {"asset.presentation.fl", "asset.presentation.flash_hold"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        c->edit = (ConsoleEdit){0};
        console_insert(c, cases[i].prefix);
        console_complete(&game);
        assert(!strcmp(c->edit.text, cases[i].result));
    }
    assert(!luaL_dostring(game.lua, "assert(window.title == nil and window.on_draw == nil)"));
    c->edit = (ConsoleEdit){0};
    console_insert(c, "foo.t");
    console_complete(&game);
    assert(!strcmp(c->edit.text, "foo.test"));
    console_complete(&game);
    assert(!strcmp(last(c, CONSOLE_HINT), "test1   test2"));
    assert(!luaL_dostring(game.lua, "obj=setmetatable({own=foo, shared=true}, "
                                    "{__index={other=foo, shared=false}})"));
    c->edit = (ConsoleEdit){0};
    console_insert(c, "obj.");
    console_complete(&game);
    assert(!strcmp(last(c, CONSOLE_HINT), "other   own   shared"));
    console_insert(c, "own.test1");
    console_move(&c->edit, -1, false, false);
    console_move(&c->edit, -1, false, true);
    console_complete(&game);
    assert(!strcmp(c->edit.text, "obj.own.test1"));
    c->edit = (ConsoleEdit){0};
    console_insert(c, "obj.own.te");
    console_complete(&game);
    assert(!strcmp(c->edit.text, "obj.own.test"));
    c->edit = (ConsoleEdit){0};
    console_insert(c, "meta.something.");
    console_complete(&game);
    assert(!luaL_dostring(game.lua, "assert(not called)"));
    assert(!lua_gettop(game.lua));
    game_close(&game);
}

static void live(void) {
    Game host = {.interactive = true}, client = {.interactive = true};
    assert(game_load("tests/assets", GAME_HOST, &host));
    assert(game_load("tests/assets", GAME_CLIENT, &client));
    assert(game_start_world(&host, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    assert(s && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, host.textures));
    game_play_attach(&host, s);
    assert(!s->script);
    assert(!host.console && !client.console);
    submit(&host, "window.debug_render");
    console_run(&host);
    assert(!strcmp(last(host.console, CONSOLE_RESULT), "false"));
    submit(&host, "window.debug_render = not window.debug_render");
    submit(&host, "window.debug_render = 1");
    console_run(&host);
    assert(strstr(last(host.console, CONSOLE_ERROR), "boolean"));
    assert(host.debug_render && !client.debug_render);
    submit(&host, "window.debug_render = false");
    console_run(&host);
    assert(!host.debug_render);
    submit(&host, "game.state = 'hello'; return net.lobby.tick, game.state, game.state");
    game_play_attach(&host, s);
    assert(session_seal(s) && s->script_state->size == 5);
    assert(!strcmp(last(host.console, CONSOLE_RESULT), "1 hello hello"));
    assert(luaL_dostring(host.lua, "return game.state"));
    lua_pop(host.lua, 1);
    submit(&host, "game.state");
    assert(session_seal(s));
    assert(!strcmp(last(host.console, CONSOLE_RESULT), "hello"));
    assert(!s->script && !s->script_state && !s->world.events && !s->world.damage.emit);
    submit(&host, "timer.after(1, function() fired = game.state end)");
    game_play_attach(&host, s);
    assert(session_seal(s) && s->script && s->script_state->timers.count == 1);
    assert(session_seal(s) && !s->script && !s->script_state);
    assert(!luaL_dostring(host.lua, "assert(fired == 'hello')"));
    // A published topic must survive idle ticks until its removal commits.
    submit(&host, "net.topic.greeting = game.state");
    game_play_attach(&host, s);
    assert(session_seal(s) && session_seal(s));
    assert(s->script_state && s->script_state->replica.count == 1);
    submit(&host, "local text = net.topic.greeting; net.topic.greeting = nil; return text");
    assert(session_seal(s) && s->script_state && !s->script_state->replica.count);
    assert(!strcmp(last(host.console, CONSOLE_RESULT), "hello"));
    assert(session_seal(s) && !s->script && !s->script_state);
    // A console-installed map callback can publish after the command queue empties.
    submit(&host, "world.map_generator {{kind='lua',generate=function() "
                  "net.topic.generated = game.state end}}; assert(world.chunk_request(960,0))");
    game_play_attach(&host, s);
    assert(session_seal(s) && session_seal(s));
    assert(s->script_state && s->script_state->replica.count == 1);
    submit(&host, "world.map_generator({}); net.topic.generated = nil");
    assert(session_seal(s) && session_seal(s) && !s->script_state);
    StreamView *view = calloc(1, sizeof *view);
    assert(view);
    view->state.frame.tick = 77;
    submit(&client, "net.lobby.slot, net.lobby.tick");
    assert(game_play_view(&client, view, 2, 5, &(GameUpdate){0}));
    assert(!strcmp(last(client.console, CONSOLE_RESULT), "2 77"));
    assert(!luaL_dostring(host.lua, "window.on_sample = function() return {left=true} end"));
    GameLocal local = {.game = &host};
    Input held;
    host.console_open = true;
    assert(game_local_sample(&local, 1, 0, false, true, &held));
    assert(held.radius && held.controls == HIDE_CURSOR);
    host.console_open = false;
    assert(game_local_sample(&local, 2, 0, false, true, &held));
    assert(held.controls == WALK_LEFT);
    free(view);
    session_close(s);
    free(s);
    game_close(&client);
    game_close(&host);
}

static void idle(void) {
    Game host = {.interactive = true, .debug = true}, client = {.interactive = true};
    assert(game_load("tests/assets", GAME_HOST, &host));
    assert(game_load("tests/assets", GAME_CLIENT, &client));
    assert(game_start_world(&host, ROOM_SEED));
    Session *s = calloc(1, sizeof *s);
    StreamView *view = calloc(1, sizeof *view);
    assert(s && view && session_init_assets(s, ROOM_SEED, true, ON_DEMAND, true, host.textures));
    game_play_attach(&host, s);
    for (int tick = 1; tick <= 3; ++tick) {
        assert(!game_play_pending(&host) && !game_play_pending(&client));
        assert(session_seal(s));
        view->state.frame.tick = s->verified;
        assert(game_play_view(&client, view, 1, 3, &(GameUpdate){0}));
        assert(!host.console && !client.console && !s->script && !s->script_state);
    }
    // Close before the command's delivery tick. A presentation command must
    // run once without permanently enabling script processing on the host.
    host.console_open = true;
    submit(&host, "window.debug_render = not window.debug_render");
    host.console_open = false;
    assert(game_play_pending(&host));
    game_play_attach(&host, s);
    assert(session_seal(s) && host.debug_render && !game_play_pending(&host));
    assert(!s->script && !s->script_context && !s->script_commit && !s->script_state);
    assert(!s->world.events && !s->world.damage.emit);
    assert(session_seal(s) && host.debug_render && !s->script);
    assert(!client.console);
    free(view);
    session_close(s);
    free(s);
    game_close(&host);
    game_close(&client);
    assert(!host.console && !client.console);
    assert(!console_get(&host));
}

int main(void) {
    idle();
    completion();
    editor();
    repl();
    live();
}
