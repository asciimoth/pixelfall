#define _POSIX_C_SOURCE 200809L

#include "game.h"
#include "log.h"

#include <assert.h>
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
    GameConfig game;
    bool ok = game_load(directory, GAME_HOST, &game);
    assert(ok && !game.seeded && !strcmp(game.name, "Log test") && !strcmp(game.title, "Log test"));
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

int main(void) {
    char directory[] = "build/game test.XXXXXX";
    char *dir = mkdtemp(directory);
    assert(dir);
    char path[sizeof directory + 16], module[sizeof directory + 16], asset[sizeof directory + 16];
    snprintf(path, sizeof path, "%s/init.lua", dir);
    snprintf(module, sizeof module, "%s/settings.lua", dir);
    snprintf(asset, sizeof asset, "%s/title.txt", dir);

    GameConfig game = {.name = "unchanged", .title = "unchanged", .seed = 42, .seeded = true};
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
        assert(!ok && !strcmp(game.name, "unchanged") && !strcmp(game.title, "unchanged") &&
               game.seeded && game.seed == 42);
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
    ok = game_load(dir, GAME_CLIENT, &game);
    assert(ok && !strcmp(game.title, "client") && !game.seeded);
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
    write_file(module, "return { seed = 0 }");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && game.seeded && game.seed == 0 && !strcmp(game.title, "Test"));
    write_file(path,
               "game.name = 'Test'; game.title = 'Custom'; game.name = 'X'; game.title = nil; "
               "title = 'Global'; seed = 42; game.seed = 42; game.seed = nil");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && !strcmp(game.name, "X") && !game.seeded && !strcmp(game.title, "X"));
    write_file(path,
               "game.name = string.rep('n', 255); game.seed = 2^53-2; game.seed = game.seed + 1");
    ok = game_load(dir, GAME_HOST, &game);
    assert(ok && strlen(game.name) == GAME_NAME_MAX && game.seeded &&
           game.seed == UINT64_C(9007199254740991) && !strcmp(game.title, game.name));

    ok = log_set_level(NULL);
    assert(ok);
    ok = game_load("tests/helpers", GAME_HOST, &game);
    assert(ok && game.seeded && game.seed == UINT64_C(0xe220a8397b1dcdaf));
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
