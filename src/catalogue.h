#ifndef PIXELFALL_CATALOGUE_H
#define PIXELFALL_CATALOGUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    const char *name;
    char *path;
} CatalogueGame;

typedef struct {
    CatalogueGame *games;
    size_t count, capacity;
} Catalogue;

// True for explicit paths that run should pass straight to the game loader.
bool catalogue_is_path(const char *game);

// Fill an empty catalogue from the executable directory (NULL if unavailable), Linux
// defaults and PIXELFALL_PATH. Unreadable catalogues are skipped. Allocation failure
// returns false and releases all entries. Games are unique and sorted by directory name.
bool catalogue_list(Catalogue *catalogue, const char *executable_dir);

// Print the directory name and optional game.json metadata. Columns include the
// two-space indent. Zero disables wrapping. Return false on allocation or output failure.
bool catalogue_print_game(const CatalogueGame *game, FILE *out, unsigned columns);

// Return the winning absolute path or NULL if absent. All names and paths are
// borrowed until catalogue_close.
const char *catalogue_lookup(const Catalogue *catalogue, const char *name);
void catalogue_close(Catalogue *catalogue);

#endif
