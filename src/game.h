#ifndef PIXELFALL_GAME_H
#define PIXELFALL_GAME_H

#include <stdbool.h>
#include <stdint.h>

enum { GAME_NAME_MAX = 255 };

typedef enum { GAME_HOST, GAME_CLIENT } GameRole;

typedef struct {
    char name[GAME_NAME_MAX + 1];
    char title[256];
    bool seeded;
    uint64_t seed;
} GameConfig;

// Run a trusted directory's init.lua once, then its optional on_role callback.
// Relative Lua paths use that directory until the VM closes. On success,
// config owns all settings. On failure, log the error and leave config alone.
bool game_load(const char *directory, GameRole role, GameConfig *config);

#endif
