#include "game_files.h"
#include "seed.h"

#include <assert.h>
#include <glib.h>
#include <glib/gstdio.h>

int main(void) {
    uint64_t seed;
    bool ok = seed_random(&seed);
    assert(ok);

    GameDirectory invalid = game_directory_open("demos/default/init.lua");
    assert(invalid == -1);
    GameDirectory cwd = game_directory_open(".");
    GameDirectory root = game_directory_open("demos/default");
    assert(cwd >= 0 && root >= 0);
    const char *bad[] = {"",
                         ".",
                         "..",
                         "/init.lua",
                         "../default/init.lua",
                         "map/../init.lua",
                         "map//room.png",
                         "map/",
                         "map",
                         "init.lua/child",
                         "missing.png",
                         "..\\default\\init.lua",
                         "init.lua::$DATA",
                         "C:\\init.lua"};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
        FILE *file = game_open_file(root, bad[i]);
        assert(!file);
    }
    ok = game_directory_enter(root);
    assert(ok);
    FILE *file = game_open_file(root, "./map/room.png");
    assert(file);
    int first = fgetc(file);
    assert(first == 0x89);
    char *path = game_file_name(file);
    assert(path);
    ok = game_directory_enter(cwd);
    assert(ok);
    FILE *reopened = g_fopen(path, "rb");
    assert(reopened);
    first = fgetc(reopened);
    assert(first == 0x89);
    fclose(reopened);
    g_free(path);
    fclose(file);
    game_directory_close(root);
    game_directory_close(cwd);
}
