#ifndef PIXELFALL_TEST_DEMO_H
#define PIXELFALL_TEST_DEMO_H

#include "game.h"
#include "material_ids.h"
#include "game_play.h"
#include "session.h"

#include <stdlib.h>

// Keys assigned by the demo's Lua configuration.
#define SPAWN_BEAM(size) (64 + (size) - 1)
#define SPAWN_BOX(size) (80 + (size) - 1)
#define SPAWN_BOAT(size) (96 + (size) - 1)
#define SPAWN_BARREL(size) (112 + (size) - 1)
#define SPAWN_FIR(size) (128 + (size) - 1)
#define SPAWN_BOMB 144
#define SPAWN_STONE(size) (145 + (size) - 1)
#define SPAWN_TROLLEY 161
#define SPAWN_ICE(size) (162 + (size) - 1)
#define SPAWN_BOTTLE(liquid, size) (178 + (liquid) * BOTTLE_SIZES + (size) - 1)
enum { MAX_RADIUS = 16, BOMB_SIZE = 11, BOTTLE_SIZES = 15, BOTTLE_SAMPLE_SIZE = 6 };
enum {
    TEXTURE_GRAIN = TEXTURE_WORLD_LAST + 1,
    TEXTURE_BARREL,
    TEXTURE_FIR,
    TEXTURE_BOMB,
    TEXTURE_ARROW
};

// One read-only fixture per test executable, populated through the same Lua
// startup as the app. Tests that mutate the catalog own separate Game instances.
static Game demo;

static inline void demo_close(void) {
    game_close(&demo);
}

static inline const TextureCatalog *demo_textures(void) {
    if (!demo.lua && (!game_load("demos/default", GAME_HOST, &demo) ||
                      !game_start_world(&demo, ROOM_SEED) || atexit(demo_close)))
        abort();
    return demo.textures;
}

static inline const Materials *demo_materials(void) {
    return material_catalog(demo_textures());
}
static inline bool demo_restore(World *w, uint64_t seed, uint64_t tick) {
    return sim_resume_assets(w, seed, tick, (Activity){0}, demo_textures());
}
static inline TextureId demo_id(TextureId role) {
    static const char *const names[] = {"grain", "barrel", "fir", "bomb", "arrow"};
    if (role >= TEXTURE_GRAIN && role <= TEXTURE_ARROW)
        return texture_find(demo_textures(), names[role - TEXTURE_GRAIN]);
    return texture_binding(demo_textures(), role);
}

static inline PropShape demo_shape(Input in) {
    return rigid_prop_shape(in, prop_placement(demo_textures(), in.op));
}

static inline void demo_world(World *w, uint64_t seed) {
    if (!sim_init_assets(w, seed, RESIDENT, true, demo_textures()))
        abort();
}

// Opt in explicitly for physics fixtures which need carving or event counts.
typedef struct {
    unsigned players[PLAYERS];
    unsigned player_kinds[DAMAGE_MANUAL + 1], prop_kinds[DAMAGE_MANUAL + 1];
} DemoHits;

static inline bool demo_hit(void *context, World *w, const DamageEvent *event, bool *carve) {
    (void)w;
    DemoHits *hits = context;
    if (event->slot < 0) {
        *carve = true;
        if (hits)
            ++hits->prop_kinds[event->kind];
    } else if (hits) {
        ++hits->players[event->slot];
        ++hits->player_kinds[event->kind];
    }
    return true;
}

static inline void demo_damage(World *w) {
    unsigned all = (1u << DAMAGE_MANUAL) - 1;
    w->damage = (DamageSink){.players = all, .props = all, .emit = demo_hit};
}

static inline void demo_track_damage(World *w, DemoHits *hits) {
    demo_damage(w);
    *hits = (DemoHits){0};
    w->damage.context = hits;
}

// Isolated simulation tests use fixed poses without sharing a gameplay VM
// between the live, reference and replay sessions.
static inline Origin demo_position(int slot) {
    const int x[] = {303, 331, 317, 289, 345};
    return (Origin){x[slot], SURFACE_Y + 113};
}

static inline void demo_place(World *w, int slot) {
    sim_place_player(w, slot, (Player){0}, demo_position(slot));
}

static inline bool demo_characters(void *context, Session *s, World *const grids[], int count,
                                   RigidStore *cold, Frame *frame, CharacterEdit edits[PLAYERS]) {
    (void)context;
    (void)s;
    (void)cold;
    for (int i = 0; i < PLAYERS; ++i) {
        bool present = false;
        for (int j = 0; j < count; ++j)
            present |= grids[j]->players[i].spawned;
        if (frame->slots[i].radius && (!present || frame->slots[i].op == CUSTOM))
            edits[i] = (CharacterEdit){.place = true, .position = demo_position(i)};
    }
    return true;
}

static inline void demo_bind(Session *s) {
    s->script = demo_characters;
}

static inline bool demo_replay(Session *s, FILE *file) {
    if (!session_header(s, file, false))
        return false;
    demo_bind(s);
    return true;
}

static inline bool demo_room(Session *s, uint64_t seed, bool headless, LoadMode mode, bool hash) {
    if (!session_init_assets(s, seed, headless, mode, hash, demo_textures()))
        return false;
    demo_bind(s);
    return true;
}

static inline void demo_session(Session *s, uint64_t seed) {
    if (!demo_room(s, seed, false, ON_DEMAND, true))
        abort();
}

static inline uint8_t demo_spray(int x, int y) {
    return texture_resolve(demo_textures(), texture_ref(demo_id(TEXTURE_SPRAY), y * SPRAY_W + x));
}

static inline uint8_t snapshot_ink(const Snapshot *s, int x, int y) {
    return skin_resolve(&s->overlay.skins, demo_textures(), session_texel(s, x, y));
}

#endif
