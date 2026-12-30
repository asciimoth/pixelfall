#define _POSIX_C_SOURCE 200809L

#include "catalogue.h"
#include "log.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <yyjson.h>

bool catalogue_is_path(const char *game) {
    return game[0] == '.' || strpbrk(game, "/\\") ||
           (isalpha((unsigned char)game[0]) && game[1] == ':');
}

void catalogue_close(Catalogue *catalogue) {
    for (size_t i = 0; i < catalogue->count; ++i)
        free(catalogue->games[i].path);
    free(catalogue->games);
    *catalogue = (Catalogue){0};
}

static CatalogueGame *find_game(const Catalogue *catalogue, const char *name) {
    for (size_t i = 0; i < catalogue->count; ++i)
        if (!strcmp(catalogue->games[i].name, name))
            return &catalogue->games[i];
    return NULL;
}

const char *catalogue_lookup(const Catalogue *catalogue, const char *name) {
    const CatalogueGame *game = find_game(catalogue, name);
    return game ? game->path : NULL;
}

// Keep diagnostics separate from the names and paths printed on stdout.
static void warn_skip(const char *path, const char *reason) {
    if (log_enabled(LOG_WARN))
        fprintf(stderr, "Skipping %s: %s\n", path, reason);
}

static bool join(char *path, const char *dir, const char *name) {
    const char *separator = dir[strlen(dir) - 1] == '/' ? "" : "/";
    int length = snprintf(path, PATH_MAX, "%s%s%s", dir, separator, name);
    if (length < 0 || length >= PATH_MAX) {
        warn_skip(dir, "path too long");
        return false;
    }
    return true;
}

static bool add_game(Catalogue *catalogue, const char *dir, const char *name) {
    char path[PATH_MAX];
    if (!join(path, dir, name))
        return true;
    struct stat info;
    if (stat(path, &info) || (S_ISDIR(info.st_mode) && access(path, R_OK | X_OK))) {
        warn_skip(path, strerror(errno));
        return true;
    }
    if (!S_ISDIR(info.st_mode))
        return true;

    CatalogueGame *game = find_game(catalogue, name);
    if (!game && catalogue->count == catalogue->capacity) {
        if (catalogue->capacity > SIZE_MAX / 2 / sizeof *catalogue->games)
            return false;
        size_t capacity = catalogue->capacity ? catalogue->capacity * 2 : 16;
        CatalogueGame *games = realloc(catalogue->games, capacity * sizeof *games);
        if (!games)
            return false;
        catalogue->games = games;
        catalogue->capacity = capacity;
    }
    char *copy = strdup(path);
    if (!copy)
        return false;
    if (game)
        free(game->path);
    else
        game = &catalogue->games[catalogue->count++];
    *game = (CatalogueGame){.path = copy, .name = strrchr(copy, '/') + 1};
    return true;
}

static bool read_manifest(Catalogue *catalogue, const char *dir) {
    char path[PATH_MAX];
    if (!join(path, dir, "games.json"))
        return true;
    struct stat info;
    if (stat(path, &info)) {
        warn_skip(path, strerror(errno));
        return true;
    }
    if (!S_ISREG(info.st_mode)) {
        warn_skip(path, "expected a regular file");
        return true;
    }
    yyjson_read_err error;
    yyjson_doc *doc = yyjson_read_file(path, 0, NULL, &error);
    if (!doc) {
        warn_skip(path, error.msg);
        return error.code != YYJSON_READ_ERROR_MEMORY_ALLOCATION;
    }
    yyjson_val *games = yyjson_obj_get(yyjson_doc_get_root(doc), "games");
    size_t i, count;
    yyjson_val *item;
    bool valid = yyjson_is_arr(games);
    yyjson_arr_foreach(games, i, count, item) {
        const char *name = yyjson_get_str(item);
        if (!name || !*name || strlen(name) != yyjson_get_len(item) || !strcmp(name, ".") ||
            !strcmp(name, "..") || strpbrk(name, "/\\")) {
            valid = false;
            break;
        }
    }
    // Validate the whole list before letting any entry shadow an earlier game.
    bool ok = true;
    if (!valid)
        warn_skip(path, "expected a games array of subdirectory names");
    else {
        yyjson_arr_foreach(games, i, count, item) {
            if (!add_game(catalogue, dir, yyjson_get_str(item))) {
                ok = false;
                break;
            }
        }
    }
    yyjson_doc_free(doc);
    return ok;
}

static bool scan(Catalogue *catalogue, const char *dir) {
    if (dir[0] != '/') {
        warn_skip(dir, "expected an absolute catalogue path");
        return true;
    }
    struct dirent **entries;
    int count = scandir(dir, &entries, NULL, NULL);
    if (count < 0) {
        int error = errno;
        warn_skip(dir, strerror(error));
        return error != ENOMEM;
    }
    bool ok = true;
    for (int i = 0; i < count; ++i) {
        if (!strcmp(entries[i]->d_name, "games.json")) {
            ok = read_manifest(catalogue, dir);
            goto done;
        }
    }
    for (int i = 0; i < count && ok; ++i) {
        const char *name = entries[i]->d_name;
        if (strcmp(name, ".") && strcmp(name, ".."))
            ok = add_game(catalogue, dir, name);
    }
done:
    for (int i = 0; i < count; ++i)
        free(entries[i]);
    free(entries);
    return ok;
}

static bool scan_under(Catalogue *catalogue, const char *base, const char *suffix) {
    char path[PATH_MAX];
    return !base || !*base || !join(path, base, suffix) || scan(catalogue, path);
}

static int compare_games(const void *a, const void *b) {
    const CatalogueGame *left = a, *right = b;
    return strcmp(left->name, right->name);
}

bool catalogue_list(Catalogue *catalogue, const char *executable_dir) {
    const char *home = getenv("HOME");
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *paths = getenv("PIXELFALL_PATH");
    bool have_xdg = xdg && xdg[0] == '/';
    if (!scan_under(catalogue, executable_dir, "demos") ||
        !scan(catalogue, "/usr/share/pixelfall/games") ||
        !scan_under(catalogue, have_xdg ? xdg : home,
                    have_xdg ? "pixelfall/games" : ".local/share/pixelfall/games") ||
        !scan_under(catalogue, home, ".pixelfall/games"))
        goto failed;

    if (paths && *paths) {
        char *copy = strdup(paths);
        if (!copy)
            goto failed;
        char *rest;
        for (char *dir = strtok_r(copy, ";", &rest); dir; dir = strtok_r(NULL, ";", &rest)) {
            if (!scan(catalogue, dir)) {
                free(copy);
                goto failed;
            }
        }
        free(copy);
    }
    if (catalogue->count > 1)
        qsort(catalogue->games, catalogue->count, sizeof *catalogue->games, compare_games);
    return true;

failed:
    catalogue_close(catalogue);
    return false;
}
