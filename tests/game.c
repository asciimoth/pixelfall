#define _POSIX_C_SOURCE 200809L

#include "game.h"
#include "log.h"

#include <assert.h>
#include <lauxlib.h>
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
                     "  log('info', 'Closing')\n"
                     "end\n"
                     "log('debug', 'hidden')\n"
                     "log('Info', '100% %s', true, 1.25, nil, false)\n"
                     "local child = {key = 'a\\n\"b\\0c'}\n"
                     "log('warn', {child}, child)\n"
                     "local cycle = {}; cycle.self = cycle\n"
                     "log('error', cycle)\n"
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
    write_file(path, "game.title = 'Custom'\ngame.seeds = 42");
    ok = game_load(directory, GAME_HOST, &game);
    assert(!ok);
    rewind(logs);
    char line[4200];
    const char *expected[] = {
        " INFO 100% %s true 1.25 nil false\n",
        " WARN {[1] = {[\"key\"] = \"a\\n\\\"b\\000c\"}} {[\"key\"] = \"a\\n\\\"b\\000c\"}\n",
        " ERROR {[\"self\"] = <cycle>}\n",
        "...}}}}}}}}\n",
        "xxxxxx\n",
        "xxx...\n",
        "xxx...\n",
        " INFO after\\nlong line\n",
        " INFO Closing\n",
        "/init.lua:1: bad setting\n",
        "/init.lua: {[\"code\"] = 42}\n",
        "/init.lua:2: unknown game setting 'seeds'\n",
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
    char title[256];
} Window;

static const char *set_title(void *context, const char *title) {
    Window *window = context;
    if (!strcmp(title, "Rejected"))
        return "window error";
    ++window->changes;
    strcpy(window->title, title);
    return NULL;
}

static void check_runtime(const char *dir, const char *path, const char *module) {
    write_file(module, "return 'Playing'");
    write_file(path, "game.name = 'Test'\n"
                     "game.title = 'Loading'\n"
                     "local role\n"
                     "function game.on_role(value) role = value end\n"
                     "function game.on_window()\n"
                     "  assert(game.title == 'Loading')\n"
                     "  game.title = require('settings') .. ' ' .. role\n"
                     "  assert(not pcall(function() game.name = 'Other' end))\n"
                     "  assert(not pcall(function() game.seed = 42 end))\n"
                     "  assert(not pcall(function() game.title = '' end))\n"
                     "  assert(not pcall(function() game.title = 'Rejected' end))\n"
                     "  assert(game.title == 'Playing ' .. role)\n"
                     "end\n"
                     "function finish() game.title = role; game.title = nil end");
    Game host = {0}, client = {0};
    bool ok = game_load(dir, GAME_HOST, &host);
    assert(ok && !strcmp(host.title, "Loading"));
    ok = game_load(dir, GAME_CLIENT, &client);
    assert(ok && client.lua != host.lua);
    Window window = {0};
    ok = game_bind_window(&client, set_title, &window);
    assert(ok && window.changes == 1 && !strcmp(window.title, "Playing client"));
    assert(!strcmp(client.title, window.title) && !strcmp(host.title, "Loading"));
    int result = luaL_dostring(client.lua, "finish(); assert(game.title == nil)");
    assert(!result && window.changes == 3 && !strcmp(window.title, "Test"));
    assert(!strcmp(client.title, window.title) && !lua_gettop(client.lua));
    game_close(&client);
    result = luaL_dostring(host.lua, "game.title = string.rep('x', 255)");
    assert(!result && strlen(host.title) == 255 && window.changes == 3);
    game_close(&host);

    write_file(path, "game.name = 'Test'\n"
                     "function game.on_window() error('failed') end");
    ok = game_load(dir, GAME_HOST, &host);
    assert(ok);
    ok = game_bind_window(&host, set_title, &window);
    assert(!ok && !lua_gettop(host.lua));
    game_close(&host);
    assert(!host.lua);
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
    ok = game_load(dir, GAME_HOST, &game);
    assert(!ok);
    const char *invalid[] = {
        "",
        "game.title = 'A title'",
        "game.name = 'Test'; game.name = nil",
        "game.name = 5",
        "game.name = ''",
        "game.name = 'test\\0'",
        "game.name = string.rep('x', 256)",
        "game.title =",
        "error('failure')",
        "error({})",
        "return false",
        "return { seed = 42 }",
        "game.typo = nil",
        "game[1] = 1",
        "game.name = 'Test'; game.title = 5",
        "game.name = 'Test'; game.title = ''",
        "game.name = 'Test'; game.title = 'test\\0'",
        "game.name = 'Test'; game.title = string.rep('x', 256)",
        "game.name = 'Test'; game.title = 'Custom'; game.seed = -1",
        "game.name = 'Test'; game.seed = 1.5",
        "game.name = 'Test'; game.seed = 0/0",
        "game.name = 'Test'; game.seed = 2^53",
        "game.name = 'Test'; game.seed = '18446744073709551616'",
        "game.name = 'Test'; game.seed = '1\\0'",
        "game.name = 'Test'; game.seed = 42; game.seed = -1",
        "game.name = 'Test'; game.on_window = 42",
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
                     "  assert(ready and not game.title)\n"
                     "  game.title = role\n"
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
                       "game.title = title\n"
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
               "game.name = 'Test'; game.title = 'Custom'; game.name = 'X'; game.title = nil; "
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
    check_runtime(dir, path, module);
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
    return 0;
}
