#ifndef PIXELFALL_SEED_H
#define PIXELFALL_SEED_H

#include <stdbool.h>
#include <stdint.h>

// Parse unsigned decimal digits only. False on invalid input or overflow.
bool seed_parse(const char *text, uint64_t *value);

// Read a new unsigned seed from the operating system. False on failure.
bool seed_random(uint64_t *value);

// SplitMix64 with random access. The zero-based draw index can also be a
// stable child ID. All arithmetic wraps modulo 2^64. Zero is a valid seed.
static inline uint64_t seed_word(uint64_t parent, uint64_t index) {
    uint64_t v = parent + (index + 1) * UINT64_C(0x9e3779b97f4a7c15);
    v = (v ^ (v >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    v = (v ^ (v >> 27)) * UINT64_C(0x94d049bb133111eb);
    return v ^ (v >> 31);
}

// Pack both coordinates losslessly, including negative world positions.
static inline uint64_t seed_xy(uint64_t parent, uint32_t x, uint32_t y) {
    return seed_word(parent, (uint64_t)y << 32 | x);
}

static inline uint64_t seed_event(uint64_t rule, uint64_t tick, uint64_t key) {
    return seed_word(seed_word(rule, tick), key);
}

// Immutable per world. Only game is persisted. Cache independent rule seeds
// so the inner loops need only the tick and a stable object or cell key.
typedef struct {
    uint64_t game, map, regions, player, view;
    uint64_t scan, drag, ignition, rise, hearth, crater, diffusion, pairs, lifetime,
        ignition_scatter, conduction, mix;
    uint64_t barrel, spin, blast, kick, leak, arrow, crack;
    uint64_t splash, scatter;
    uint64_t splatter;
} GameSeeds;

GameSeeds seed_systems(uint64_t game);

#endif
