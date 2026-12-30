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

    for (size_t i = count; i > 0; --i) {
        result = rmdir(dirs[i - 1]);
        assert(!result);
    }
    result = rmdir(root);
    assert(!result);
    return 0;
}
