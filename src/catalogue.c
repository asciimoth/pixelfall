#define _POSIX_C_SOURCE 200809L

#include "catalogue.h"
#include "log.h"

#include <ctype.h>
#include <errno.h>
#include <glib.h>
#include <glib/gstdio.h>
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
    for (size_t i = 0; i < catalogue->count; ++i) {
        free(catalogue->games[i].title);
        free(catalogue->games[i].description);
        free(catalogue->games[i].glyph);
        free(catalogue->games[i].path);
    }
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
    const char *separator = G_IS_DIR_SEPARATOR(dir[strlen(dir) - 1]) ? "" : G_DIR_SEPARATOR_S;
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
    GStatBuf info;
    if (g_stat(path, &info) || (S_ISDIR(info.st_mode) && g_access(path, R_OK | X_OK))) {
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
    *game = (CatalogueGame){.path = copy, .name = copy + strlen(copy) - strlen(name)};
    return true;
}

// Skipped files leave doc empty. Only allocation failure stops the listing.
static bool read_json(const char *path, bool optional, yyjson_doc **doc) {
    *doc = NULL;
    GStatBuf info;
    if (g_stat(path, &info)) {
        if (!optional || errno != ENOENT)
            warn_skip(path, strerror(errno));
        return true;
    }
    if (!S_ISREG(info.st_mode)) {
        warn_skip(path, "expected a regular file");
        return true;
    }
    yyjson_read_err error;
    FILE *file = g_fopen(path, "rb");
    if (!file) {
        warn_skip(path, strerror(errno));
        return true;
    }
    *doc = yyjson_read_fp(file, 0, NULL, &error);
    fclose(file);
    if (!*doc) {
        warn_skip(path, error.msg);
        return error.code != YYJSON_READ_ERROR_MEMORY_ALLOCATION;
    }
    return true;
}

static const char *metadata_text(yyjson_val *root, const char *key, bool multiline) {
    yyjson_val *value = yyjson_obj_get(root, key);
    const char *text = yyjson_get_str(value);
    if (!text || strlen(text) != yyjson_get_len(value))
        return NULL;
    bool visible = false;
    for (const char *p = text; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_iscntrl(c) && !(multiline && (*p == '\n' || *p == '\r' || *p == '\t')))
            return NULL;
        if (!g_unichar_isspace(c))
            visible = true;
    }
    return visible ? text : NULL;
}

CatalogueLaunch catalogue_launch(const char *directory) {
    CatalogueLaunch launch = {0};
    char path[PATH_MAX];
    yyjson_doc *doc = NULL;
    if (join(path, directory, "game.json") && read_json(path, true, &doc) && doc) {
        yyjson_val *root = yyjson_doc_get_root(doc);
        launch.menu = yyjson_is_true(yyjson_obj_get(root, "menu"));
        launch.coop = yyjson_is_true(yyjson_obj_get(root, "coop"));
        const char *name = metadata_text(root, "name", false);
        if (name && strlen(name) < sizeof launch.name)
            strcpy(launch.name, name);
        yyjson_doc_free(doc);
    }
    return launch;
}

static void print_description(FILE *out, const char *text, unsigned columns) {
    size_t width = columns == 0 ? SIZE_MAX : columns > 2 ? columns - 2 : 1;
    while (*text) {
        if (columns)
            text += strspn(text, " \t");
        const char *end = text, *space = NULL;
        size_t used = 0;
        while (*end && *end != '\n' && *end != '\r') {
            if (*end == ' ' || *end == '\t')
                space = end;
            gunichar c = g_utf8_get_char(end);
            size_t cells = g_unichar_iszerowidth(c) ? 0 : g_unichar_iswide(c) ? 2 : 1;
            // Prefer a word boundary, but always fit at least one character.
            if (cells && used + cells > width && end != text) {
                if (space)
                    end = space;
                while (end > text && (end[-1] == ' ' || end[-1] == '\t'))
                    --end;
                break;
            }
            used += cells;
            end = g_utf8_next_char(end);
        }
        fputs("  ", out);
        for (const char *p = text; p < end; ++p)
            fputc(*p == '\t' ? ' ' : *p, out);
        fputc('\n', out);
        text = end + strspn(end, " \t");
        if (*text == '\r')
            ++text;
        if (*text == '\n')
            ++text;
    }
}

static bool describe(CatalogueGame *game) {
    char path[PATH_MAX];
    yyjson_doc *doc = NULL;
    if (join(path, game->path, "game.json") && !read_json(path, true, &doc))
        return false;
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (doc && !yyjson_is_obj(root))
        warn_skip(path, "expected a game object");
    const char *name = metadata_text(root, "name", false);
    const char *description = metadata_text(root, "description", true);
    const char *glyph = metadata_text(root, "glyph", false);
    free(game->title);
    free(game->description);
    free(game->glyph);
    game->title = name ? strdup(name) : NULL;
    game->description = description ? strdup(description) : NULL;
    game->glyph = glyph ? strdup(glyph) : NULL;
    bool ok =
        (!name || game->title) && (!description || game->description) && (!glyph || game->glyph);
    yyjson_doc_free(doc);
    return ok;
}

bool catalogue_describe(Catalogue *catalogue) {
    for (size_t i = 0; i < catalogue->count; ++i)
        if (!describe(&catalogue->games[i]))
            return false;
    return true;
}

bool catalogue_print_game(const CatalogueGame *game, FILE *out, unsigned columns) {
    fputs(game->name, out);
    if (game->title)
        fprintf(out, " (%s)", game->title);
    fputc('\n', out);
    if (game->description)
        print_description(out, game->description, columns);
    return !ferror(out);
}

static bool read_manifest(Catalogue *catalogue, const char *dir) {
    char path[PATH_MAX];
    if (!join(path, dir, "games.json"))
        return true;
    yyjson_doc *doc;
    if (!read_json(path, false, &doc))
        return false;
    if (!doc)
        return true;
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
    if (!g_path_is_absolute(dir)) {
        warn_skip(dir, "expected an absolute catalogue path");
        return true;
    }
    GError *error = NULL;
    GDir *entries = g_dir_open(dir, 0, &error);
    if (!entries) {
        bool ok = !g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOMEM);
        warn_skip(dir, error->message);
        g_error_free(error);
        return ok;
    }
    const char *name;
    while ((name = g_dir_read_name(entries))) {
        if (!strcmp(name, "games.json")) {
            g_dir_close(entries);
            return read_manifest(catalogue, dir);
        }
    }
    g_dir_rewind(entries);
    bool ok = true;
    while (ok && (name = g_dir_read_name(entries)))
        ok = add_game(catalogue, dir, name);
    g_dir_close(entries);
    return ok;
}

static bool scan_under(Catalogue *catalogue, const char *base, const char *suffix) {
    char path[PATH_MAX];
    if (!base || !*base || !join(path, base, suffix))
        return true;
    // A fresh installation may have no user or system catalogue yet.
    GStatBuf info;
    if (g_stat(path, &info) && errno == ENOENT)
        return true;
    return scan(catalogue, path);
}

static int compare_games(const void *a, const void *b) {
    const CatalogueGame *left = a, *right = b;
    return strcmp(left->name, right->name);
}

bool catalogue_list(Catalogue *catalogue, const char *executable_dir) {
    if (!scan_under(catalogue, executable_dir, "demos"))
        goto failed;
#ifdef _WIN32
    if (!scan_under(catalogue, g_getenv("LOCALAPPDATA"), "Pixelfall\\games"))
        goto failed;
#else
    const char *home = getenv("HOME");
    const char *xdg = getenv("XDG_DATA_HOME");
    bool have_xdg = xdg && xdg[0] == '/';
    if (!scan(catalogue, "/usr/share/pixelfall/games") ||
        !scan_under(catalogue, have_xdg ? xdg : home,
                    have_xdg ? "pixelfall/games" : ".local/share/pixelfall/games") ||
        !scan_under(catalogue, home, ".pixelfall/games"))
        goto failed;
#endif
    const char *paths = g_getenv("PIXELFALL_PATH");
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
