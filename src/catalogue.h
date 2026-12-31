#ifndef PIXELFALL_CATALOGUE_H
#define PIXELFALL_CATALOGUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    const char *name;
    char *path;
    char *title, *description;
    char *glyph; // Optional PNG path relative to the game directory.
} CatalogueGame;

typedef struct {
    CatalogueGame *games;
    size_t count, capacity;
} Catalogue;

typedef struct {
    bool menu, coop;
    char name[256];
} CatalogueLaunch;

// Read opt-ins from a game directory. Only literal true enables a feature.
CatalogueLaunch catalogue_launch(const char *directory);

// True for explicit paths that run should pass straight to the game loader.
bool catalogue_is_path(const char *game);

// Fill an empty catalogue from the executable directory (NULL if unavailable), platform
// defaults and PIXELFALL_PATH. Unreadable catalogues are skipped. Allocation failure
// returns false and releases all entries. Games are unique and sorted by directory name.
bool catalogue_list(Catalogue *catalogue, const char *executable_dir);

// Read optional game.json fields for the winning entries. Missing or invalid
// fields stay NULL. Returns false on allocation failure. Free with catalogue_close.
bool catalogue_describe(Catalogue *catalogue);

// Print the ID and loaded metadata. Columns include the two-space indent.
// Zero disables wrapping. Return false on output failure.
bool catalogue_print_game(const CatalogueGame *game, FILE *out, unsigned columns);

// Return the winning absolute path or NULL if absent. All names and paths are
// borrowed until catalogue_close.
const char *catalogue_lookup(const Catalogue *catalogue, const char *name);
void catalogue_close(Catalogue *catalogue);

#endif
