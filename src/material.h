#ifndef PIXELFALL_MATERIAL_H
#define PIXELFALL_MATERIAL_H

#include "frame.h"

// The grid stores one byte per material ID. Zero is empty and the last two
// values represent closed edges and foreground masks during collision queries.
enum {
    AIR,
    BARRIER = 255,
    PROP_STEP = 254,
    MATERIAL_WORDS = MATERIAL_LIMIT / 64 + 1,
    TAG_LIMIT = 64,
    NAME_BYTES = 48,
    CONTACT_LIMIT = 64,
    CRACK_LIMIT = 16,
    SHARD_MIN_PIXELS = 4
};
_Static_assert(MATERIAL_LIMIT + 1 == PROP_STEP, "material IDs precede collision markers");
_Static_assert(CONTACT_LIMIT <= 64, "one bit per contact rule");
// The timer byte stores heat above a phase-specific base. The overlap lets
// newly melted conductors lose heat before they solidify again.
enum { HEAT_RESERVE = 16, FLAME_HEAT = 2, HEAT_PER_SHADE = 32, MELT_HEAT = 255, LIQUID_BASE = 160 };
typedef enum { EMPTY, SOLID, POWDER, LIQUID, GAS, SOURCE, EXPLOSIVE } MaterialKind;
typedef enum { PATTERN_PLAIN, PATTERN_BRICK, PATTERN_PLANK } MaterialPattern;
typedef enum { CONTACT_NONE, CONTACT_BURN, CONTACT_QUENCH, CONTACT_ERASE } ContactEffect;

typedef struct {
    uint8_t kind, lifetime, pool, density;
    uint8_t burn, ignition, hit, melt, cool, expire;
    uint8_t stain, edge, stain_odds, alpha, pattern;
    uint8_t heat_cost;
    bool conduct, hot, quench, reactive, floating, neighbors, prop_source;
    uint32_t color, surface;
} Material;

typedef struct {
    uint8_t self, other, odds; // Zero odds disables the pair. BARRIER keeps that input.
} Reaction;

typedef struct {
    uint64_t targets;
    uint8_t effect, odds;
    bool player;
} Contact;

// Bit zero is unused. Use a fixed set so large groups and cross-tile mixing
// require no allocations or shifts wider than a machine word.
typedef struct {
    uint64_t words[MATERIAL_WORDS];
} MaterialSet;

static inline void material_add(MaterialSet *set, uint8_t c) {
    set->words[c / 64] |= UINT64_C(1) << (c % 64);
}

// Material IDs index cells, names and interactions directly.
// The first two distinct density groups also have packed row masks.
typedef struct {
    Material cells[256];
    // Prop hits use the solid shell even when a pixel is burning.
    struct {
        uint8_t hardness; // Minimum damage amount for a native carve.
        uint8_t crack;    // Target fragment count. Zero disables cracking.
        uint8_t shard_material;
        uint16_t shard_min_pixels;
        uint16_t detach_min_pixels; // Zero keeps unsupported terrain fixed.
        bool no_cut_prop;           // Keep this solid in terrain unless a cut supplies a fallback.
        bool deform;                // Move the pixel instead of deleting it.
        bool liquid_only;           // A cold shell can only act on liquid neighbors.
    } props[256];
    Reaction pairs[MATERIAL_LIMIT + 1][MATERIAL_LIMIT + 1];
    uint64_t tags[MATERIAL_LIMIT + 1], players[PLAYERS];
    uint64_t slippery, wash; // Optional tag bits for friction and washing off oil.
    MaterialSet mixes[MATERIAL_LIMIT + 1];
    uint32_t map_colors[MATERIAL_LIMIT + 1]; // RGB plus one, or zero when unassigned.
    uint64_t contact_rules[MATERIAL_LIMIT + 1];
    Contact contacts[CONTACT_LIMIT];
    char names[MATERIAL_LIMIT + 1][NAME_BYTES], tag_names[TAG_LIMIT][NAME_BYTES];
    uint8_t liquids[MATERIAL_LIMIT];
    uint8_t count, tag_count, contact_count, liquid_count;
    uint8_t solid, prop, powder, liquid, secondary, lighter, flame, vapor;
    bool detachable; // At least one solid requests support checks.
    uint64_t hash, network_hash;
} Materials;

// Borrow the immutable catalog through texture_destroy. NULL selects empty space.
typedef struct TextureCatalog TextureCatalog;
const Materials *material_catalog(const TextureCatalog *catalog);
// Copy validated definitions into a live catalog during startup.
void material_install(TextureCatalog *catalog, const Materials *materials);

static inline bool material_valid_age(const Material *a, uint8_t age) {
    if (a->conduct)
        return a->kind == LIQUID || age < MELT_HEAT;
    return !age || age < a->lifetime;
}

static inline bool material_solid(const Materials *m, uint8_t c) {
    return m->cells[c].kind == SOLID;
}
static inline bool material_cut_shell(const Materials *m, uint8_t c) {
    return material_solid(m, c) && !m->props[c].no_cut_prop;
}
static inline bool material_powder(const Materials *m, uint8_t c) {
    return m->cells[c].kind == POWDER;
}
static inline bool material_liquid(const Materials *m, uint8_t c) {
    return m->cells[c].kind == LIQUID;
}
static inline uint8_t material_pool(const Materials *m, uint8_t c) {
    return m->cells[c].pool;
}
static inline bool material_buoyant(const Materials *m, uint8_t c) {
    return material_liquid(m, c) && m->cells[c].density >= 100;
}
static inline bool material_light(const Materials *m, uint8_t c) {
    return material_liquid(m, c) && m->cells[c].density < 100;
}
static inline bool material_blocks(const Materials *m, uint8_t c) {
    return material_solid(m, c) || material_powder(m, c);
}
static inline bool material_slippery(const Materials *m, uint8_t c) {
    return c <= m->count && (m->tags[c] & m->slippery);
}
static inline bool material_flame(const Materials *m, uint8_t c) {
    return m->flame && c == m->flame;
}
#endif
