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
    write_file(path, "local log = pixelfall.log\n"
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
    bool ok = game_load(directory, &game);
    assert(ok && !game.seeded && !strcmp(game.title, "Pixelfall"));
    write_file(path, "error('bad setting')");
    ok = game_load(directory, &game);
    assert(!ok);
    write_file(path, "error({code = 42})");
    ok = game_load(directory, &game);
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
        "/main.lua:1: bad setting\n",
        "/main.lua: {[\"code\"] = 42}\n",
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
    snprintf(path, sizeof path, "%s/main.lua", dir);
    snprintf(module, sizeof module, "%s/settings.lua", dir);
    snprintf(asset, sizeof asset, "%s/title.txt", dir);

    GameConfig game = {.title = "unchanged", .seed = 42, .seeded = true};
    bool ok = log_set_level("off");
    assert(ok);
    ok = game_load(dir, &game);
    assert(!ok);
    const char *invalid[] = {
        "return {",
        "error('failure')",
        "error({})",
        "return false",
        "return { typo = 1 }",
        "return { 123 }",
        "return { title = 5 }",
        "return { title = '' }",
        "return { title = 'test\\0' }",
        "return { title = string.rep('x', 256) }",
        "return { seed = -1 }",
        "return { seed = 1.5 }",
        "return { seed = 0/0 }",
        "return { seed = 2^53 }",
        "return { seed = '18446744073709551616' }",
        "return { seed = '1\\0' }",
        "pixelfall.log('invalid', 'test')",
        "pixelfall.log('info')",
    };
    for (size_t i = 0; i < sizeof invalid / sizeof *invalid; ++i) {
        write_file(path, invalid[i]);
        ok = game_load(dir, &game);
        assert(!ok && !strcmp(game.title, "unchanged") && game.seeded && game.seed == 42);
    }
    write_file(asset, "Local game");
    write_file(module, "local file = assert(io.open('title.txt'))\n"
                       "local title = file:read('*a')\n"
                       "file:close()\n"
                       "return { title = title, seed = '18446744073709551615' }");
    write_file(path, "assert(jit.version); return require('settings')");
    ok = game_load(dir, &game);
    assert(ok && !strcmp(game.title, "Local game") && game.seeded && game.seed == UINT64_MAX);
    write_file(module, "return { seed = 0 }");
    ok = game_load(dir, &game);
    assert(ok && game.seeded && game.seed == 0 && !strcmp(game.title, "Pixelfall"));
    write_file(path, "return { seed = 2^53-1, title = string.rep('x', 255) }");
    ok = game_load(dir, &game);
    assert(ok && game.seeded && game.seed == UINT64_C(9007199254740991) &&
           strlen(game.title) == 255);

    ok = log_set_level(NULL);
    assert(ok);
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
