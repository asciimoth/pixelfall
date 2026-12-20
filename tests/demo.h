#ifndef PIXELFALL_TEST_DEMO_H
#define PIXELFALL_TEST_DEMO_H

#include "game.h"
#include "session.h"

#include <stdlib.h>

// One read-only fixture per test executable, populated through the same Lua
// startup as the app. Tests that mutate the catalog own separate Game instances.
static Game demo;

static inline void demo_close(void) {
    game_close(&demo);
}

static inline const TextureCatalog *demo_textures(void) {
    if (!demo.lua && (!game_load("demo", GAME_HOST, &demo) || !game_start_world(&demo, ROOM_SEED) ||
                      atexit(demo_close)))
        abort();
    return demo.textures;
}

static inline void demo_session(Session *s, uint64_t seed) {
    if (!session_init(s, seed))
        abort();
    s->world.textures = demo_textures();
}

static inline uint8_t demo_spray(int x, int y) {
    return texture_resolve(demo_textures(), texture_ref(TEXTURE_SPRAY, y * SPRAY_W + x));
}

static inline uint8_t snapshot_ink(const Snapshot *s, int x, int y) {
    return texture_resolve(demo_textures(), session_texel(s, x, y));
}

#endif
