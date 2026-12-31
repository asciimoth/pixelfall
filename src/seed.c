#include "seed.h"

#include <errno.h>
#include <inttypes.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <sys/random.h>
#endif

bool seed_random(uint64_t *value) {
#ifdef _WIN32
    return BCryptGenRandom(NULL, (PUCHAR)value, sizeof *value, BCRYPT_USE_SYSTEM_PREFERRED_RNG) ==
           0;
#else
    ssize_t n;
    do {
        n = getrandom(value, sizeof *value, 0);
    } while (n < 0 && errno == EINTR);
    return n == sizeof *value;
#endif
}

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
        .scan = seed_word(cells, 1),
        .drag = seed_word(cells, 2),
        .ignition = seed_word(cells, 3),
        .rise = seed_word(cells, 4),
        .hearth = seed_word(cells, 5),
        .crater = seed_word(cells, 6),
        .diffusion = seed_word(cells, 7),
        .pairs = seed_word(cells, 8),
        .lifetime = seed_word(cells, 9),
        .ignition_scatter = seed_word(cells, 10),
        .conduction = seed_word(cells, 11),
        .mix = seed_word(cells, 12),
        .barrel = seed_word(rigid, 1),
        .spin = seed_word(rigid, 2),
        .blast = seed_word(rigid, 3),
        .kick = seed_word(rigid, 4),
        .leak = seed_word(rigid, 5),
        .arrow = seed_word(rigid, 6),
        .crack = seed_word(rigid, 7),
        .splash = seed_word(particles, 2),
        .scatter = seed_word(particles, 3),
        .splatter = seed_word(art, 2),
    };
}
