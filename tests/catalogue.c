#define _POSIX_C_SOURCE 200809L

#include "catalogue.h"
#include "log.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void check_path(const Catalogue *catalogue, const char *name, const char *expected) {
    const char *path = catalogue_lookup(catalogue, name);
    assert(path && !strcmp(path, expected));
}

static void write_metadata(const char *json) {
    FILE *file = fopen("extra/pf-test/game.json", "w");
    assert(file);
    int result = fputs(json, file);
    assert(result >= 0);
    result = fclose(file);
    assert(!result);
}

static void check_listing(const char *json, unsigned columns, const char *expected) {
    CatalogueGame game = {.name = "pf-test", .path = "extra/pf-test"};
    write_metadata(json);
    char *text = NULL;
    size_t length;
    FILE *out = open_memstream(&text, &length);
    assert(out);
    Catalogue catalogue = {.games = &game, .count = 1};
    bool ok = catalogue_describe(&catalogue);
    assert(ok);
    assert(!game.glyph);
    ok = catalogue_print_game(&game, out, columns);
    free(game.title);
    free(game.description);
    assert(ok);
    int result = fclose(out);
    assert(!result);
    assert(!strcmp(text, expected));
    free(text);
    result = unlink("extra/pf-test/game.json");
    assert(!result);
}

int main(void) {
    assert(!catalogue_is_path("default"));
    assert(!catalogue_is_path("world.one"));
    assert(catalogue_is_path("."));
    assert(catalogue_is_path(".."));
    assert(catalogue_is_path("./world"));
    assert(catalogue_is_path("../world"));
    assert(catalogue_is_path("/games/world"));
    assert(catalogue_is_path("games/world"));
    assert(catalogue_is_path("C:\\games\\world"));
    assert(catalogue_is_path("d:world"));
    assert(catalogue_is_path("\\\\host\\games\\world"));

    char root[] = "/tmp/pixelfall.XXXXXX";
    char *dir = mkdtemp(root);
    assert(dir);
    int result = chdir(root);
    assert(!result);
    const char *dirs[] = {"demos",
                          "demos/pf-test",
                          ".local",
                          ".local/share",
                          ".local/share/pixelfall",
                          ".local/share/pixelfall/games",
                          ".local/share/pixelfall/games/pf-test",
                          "extra",
                          "extra/pf-test"};
    size_t count = sizeof dirs / sizeof *dirs;
    for (size_t i = 0; i < count; ++i) {
        result = mkdir(dirs[i], 0700);
        assert(!result);
    }

    bool ok = log_set_level("off");
    assert(ok);
    result = setenv("HOME", root, 1);
    assert(!result);
    result = unsetenv("XDG_DATA_HOME");
    assert(!result);
    result = unsetenv("PIXELFALL_PATH");
    assert(!result);
    Catalogue catalogue = {0};
    ok = catalogue_list(&catalogue, root);
    assert(ok);
    char expected[PATH_MAX];
    snprintf(expected, sizeof expected, "%s/.local/share/pixelfall/games/pf-test", root);
    check_path(&catalogue, "pf-test", expected);
    assert(!catalogue_lookup(&catalogue, "./pf-test"));
    catalogue_close(&catalogue);

    char paths[PATH_MAX];
    snprintf(paths, sizeof paths, "extra;;%s/extra/;", root);
    result = setenv("PIXELFALL_PATH", paths, 1);
    assert(!result);
    ok = catalogue_list(&catalogue, root);
    assert(ok);
    const char *unchanged = getenv("PIXELFALL_PATH");
    assert(unchanged && !strcmp(paths, unchanged));
    snprintf(expected, sizeof expected, "%s/extra/pf-test", root);
    check_path(&catalogue, "pf-test", expected);
    for (size_t i = 1; i < catalogue.count; ++i)
        assert(strcmp(catalogue.games[i - 1].name, catalogue.games[i].name) < 0);
    catalogue_close(&catalogue);

    CatalogueLaunch settings = catalogue_launch("extra/pf-test");
    assert(!settings.menu && !settings.coop);
    write_metadata("{\"menu\":true,\"coop\":false}");
    settings = catalogue_launch("extra/pf-test");
    assert(settings.menu && !settings.coop);
    write_metadata("{\"menu\":1,\"coop\":true}");
    settings = catalogue_launch("extra/pf-test");
    assert(!settings.menu && settings.coop);
    write_metadata("{\"coop\":\"true\"}");
    settings = catalogue_launch("extra/pf-test");
    assert(!settings.coop);

    CatalogueGame game = {.name = "pf-test", .path = "extra/pf-test"};
    Catalogue single = {.games = &game, .count = 1};
    write_metadata("{\"glyph\":\"assets/sun.png\"}");
    ok = catalogue_describe(&single);
    assert(ok && game.glyph && !strcmp(game.glyph, "assets/sun.png"));
    write_metadata("{}");
    ok = catalogue_describe(&single);
    assert(ok && !game.glyph);
    check_listing("{\"glyph\":12,\"name\":\"Stone\"}", 0, "pf-test (Stone)\n");
    check_listing("{\"glyph\":\"a\\u0000b\"}", 0, "pf-test\n");
    check_listing("{\"glyph\":\"  \"}", 0, "pf-test\n");

    const char *json = "{\"name\":\"The Depths\",\"description\":\"Dig deep into rock.\\nFly!\"}";
    check_listing(json, 0, "pf-test (The Depths)\n  Dig deep into rock.\n  Fly!\n");
    check_listing(json, 10, "pf-test (The Depths)\n  Dig deep\n  into\n  rock.\n  Fly!\n");
    check_listing("{\"name\":\"A \\\"title\\\"\"}", 8, "pf-test (A \"title\")\n");
    check_listing("{\"description\":\"水 ée\\u0301 rocks\"}", 7,
                  "pf-test\n  水 ée\u0301\n  rocks\n");
    check_listing("{\"description\":\"Dig  deep\\r\\nFly\"}", 7, "pf-test\n  Dig\n  deep\n  Fly\n");
    check_listing("{\"description\":\"abcde\"}", 5, "pf-test\n  abc\n  de\n");
    check_listing("{\"description\":\"水é\"}", 2, "pf-test\n  水\n  é\n");
    check_listing("{\"name\":false,\"description\":\"Dig\"}", 0, "pf-test\n  Dig\n");
    check_listing("{\"name\":\"\",\"description\":\"  \"}", 0, "pf-test\n");
    check_listing("{\"name\":\"a\\u0000b\",\"description\":\"\\u001b[2J\"}", 0, "pf-test\n");
    check_listing("{", 0, "pf-test\n");
    check_listing("[]", 0, "pf-test\n");

    for (size_t i = count; i > 0; --i) {
        result = rmdir(dirs[i - 1]);
        assert(!result);
    }
    result = rmdir(root);
    assert(!result);
    return 0;
}
