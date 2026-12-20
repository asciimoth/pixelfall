#include "seed.h"

#include <errno.h>
#include <inttypes.h>
#include <string.h>

bool seed_parse(const char *text, uint64_t *value) {
    if (!*text || strspn(text, "0123456789") != strlen(text))
        return false;
    errno = 0;
    uintmax_t number = strtoumax(text, NULL, 10);
    if (errno || number > UINT64_MAX)
        return false;
    *value = number;
    return true;
}

// IDs are permanent within a parent. Adding a sibling never shifts a stream.
GameSeeds seed_systems(uint64_t game) {
    uint64_t cells = seed_word(game, 1);
    uint64_t rigid = seed_word(game, 2);
    uint64_t particles = seed_word(game, 3);
    uint64_t art = seed_word(game, 4);
    return (GameSeeds){
        .game = game,
        .map = seed_word(game, 5),
        .regions = seed_word(game, 6),
        .player = seed_word(game, 7),
        .view = seed_word(game, 8),
        .art = seed_word(art, 0), // Built-in images.
        .scan = seed_word(cells, 1),
        .drag = seed_word(cells, 2),
        .ignition = seed_word(cells, 3),
        .rise = seed_word(cells, 4),
        .hearth = seed_word(cells, 5),
        .crater = seed_word(cells, 6),
        .diffusion = seed_word(cells, 7),
        .pairs = seed_word(cells, 8),
        .stains = seed_word(cells, 9),
        .barrel = seed_word(rigid, 1),
        .spin = seed_word(rigid, 2),
        .blast = seed_word(rigid, 3),
        .kick = seed_word(rigid, 4),
        .leak = seed_word(rigid, 5),
        .arrow = seed_word(rigid, 6),
        .eviction = seed_word(rigid, 7),
        .bleed = seed_word(particles, 1),
        .splash = seed_word(particles, 2),
        .scatter = seed_word(particles, 3),
        .flash = seed_word(art, 1),
        .splatter = seed_word(art, 2),
    };
}
