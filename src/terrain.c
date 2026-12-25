#include "terrain.h"

#include <string.h>

// Work locally even for plots extending beyond the signed ends of the world.
// The first grid line is at or before local zero, with its signed lattice index.
static int grid(int origin, int scale, int *index) {
    int offset = origin % scale;
    *index = origin / scale - (offset < 0);
    return offset < 0 ? -offset - scale : -offset;
}

static int min(int a, int b) {
    return a < b ? a : b;
}

static int max(int a, int b) {
    return a > b ? a : b;
}

typedef struct {
    MapChunk *chunk;
    TileRect clip;
    const Terrain *terrain;
} Plot;

static void box(const Plot *p, bool wall, int left, int top, int right, int bottom) {
    left = max(left, p->clip.left);
    right = min(right, p->clip.right);
    if (left >= right)
        return;
    for (int y = max(top, p->clip.top); y < min(bottom, p->clip.bottom); ++y) {
        int start = y * TILE + left;
        memset(p->chunk->cells + start, wall ? p->terrain->material : AIR, right - left);
        for (int i = 0; i < right - left; ++i)
            p->chunk->wall[start + i] = wall ? p->terrain->ink : 0;
    }
}

// Cubic smoothstep. Two stages of interpolation of an 8-bit sample fit in int.
enum { ONE = 1024 };
static int weight(int offset, int scale) {
    int u = offset * ONE / scale;
    return u * u * (3 * ONE - 2 * u) / (ONE * ONE);
}

static void landscape(const Plot *p, uint64_t seed) {
    const Terrain *t = p->terrain;
    TileRect clip = p->clip;
    MapChunk *c = p->chunk;
    int64_t base = (int64_t)t->surface - c->origin.y;
    if (base - t->amplitude >= clip.bottom)
        return;
    if (base + t->amplitude <= clip.top) {
        box(p, true, clip.left, clip.top, clip.right, clip.bottom);
        return;
    }
    int col;
    int x = grid(c->origin.x, t->scale, &col);
    int a = (int)(seed_word(seed, col) & 65535) - 32768;
    for (; x < clip.right; x += t->scale) {
        int b = (int)(seed_word(seed, ++col) & 65535) - 32768;
        for (int i = max(x, clip.left); i < min(x + t->scale, clip.right); ++i) {
            int u = weight(i - x, t->scale);
            int value = a * (ONE - u) + b * u;
            int64_t y = base + (int64_t)t->amplitude * value / (32768 * ONE);
            if (y >= clip.bottom)
                continue;
            for (int j = y < clip.top ? clip.top : (int)y; j < clip.bottom; ++j) {
                int k = j * TILE + i;
                c->cells[k] = t->material;
                c->wall[k] = t->ink;
            }
        }
        a = b;
    }
}

// Thresholds use the same fixed point units as the interpolated noise. Cache
// one ramp per axis. Taking the smaller value at a corner gives the distance
// to the nearest edge, independent of which chunk owns the sample.
static void ramp(int values[TILE], int start, int end, int origin, int64_t lo, int64_t hi, int fade,
                 int threshold) {
    for (int i = start; i < end; ++i) {
        int64_t pos = (int64_t)origin + i;
        int64_t distance = pos - lo < hi - 1 - pos ? pos - lo : hi - 1 - pos;
        values[i] = distance >= fade ? threshold : (int)(threshold * distance / fade);
    }
}

static void caves(const Plot *p, uint64_t seed, TerrainBounds bounds) {
    const Terrain *t = p->terrain;
    TileRect clip = p->clip;
    MapChunk *c = p->chunk;
    int col, row, scale = t->scale;
    int x0 = grid(c->origin.x, scale, &col);
    int y0 = grid(c->origin.y, scale, &row);
    int horizontal[TILE], vertical[TILE];
    for (int i = clip.left; i < clip.right; ++i)
        horizontal[i] = weight((i - x0) % scale, scale);
    for (int j = clip.top; j < clip.bottom; ++j)
        vertical[j] = weight((j - y0) % scale, scale);
    int threshold = t->threshold * ONE * ONE;
    int fade = t->fade;
    int64_t ox = c->origin.x, oy = c->origin.y;
    bool edge = fade && (ox - bounds.left < fade || oy - bounds.top < fade ||
                         bounds.right - ox - TILE < fade || bounds.bottom - oy - TILE < fade);
    int ramp_x[TILE], ramp_y[TILE];
    if (edge) {
        ramp(ramp_x, clip.left, clip.right, c->origin.x, bounds.left, bounds.right, fade,
             threshold);
        ramp(ramp_y, clip.top, clip.bottom, c->origin.y, bounds.top, bounds.bottom, fade,
             threshold);
    }
    // Visit one lattice square at a time. The inner loop only interpolates
    // between two endpoints, even for a cave extending across many tiles.
    for (int y = y0; y < clip.bottom; y += scale, ++row) {
        int a = seed_xy(seed, col, row) & 255;
        int b = seed_xy(seed, col, row + 1) & 255;
        for (int x = x0, n = col; x < clip.right; x += scale, ++n) {
            int d = seed_xy(seed, n + 1, row) & 255;
            int e = seed_xy(seed, n + 1, row + 1) & 255;
            if (!edge && max(max(a, b), max(d, e)) < t->threshold)
                box(p, true, x, y, x + scale, y + scale);
            else if (min(min(a, b), min(d, e)) < t->threshold)
                for (int j = max(y, clip.top); j < min(y + scale, clip.bottom); ++j) {
                    int v = vertical[j];
                    int left = a * (ONE - v) + b * v;
                    int right = d * (ONE - v) + e * v;
                    for (int i = max(x, clip.left); i < min(x + scale, clip.right); ++i) {
                        int limit = edge ? min(ramp_x[i], ramp_y[j]) : threshold;
                        if (left * ONE + (right - left) * horizontal[i] < limit) {
                            int k = j * TILE + i;
                            c->cells[k] = t->material;
                            c->wall[k] = t->ink;
                        }
                    }
                }
            a = d;
            b = e;
        }
    }
}

// Every row connects end to end. A pair of vertical neighbors shares the
// same shaft decision, with at least one shaft for every three columns.
static bool shaft(uint64_t seed, int col, int row) {
    return col % 3 == 0 || seed_xy(seed, col, row) % 4 == 0;
}

static void dungeon(const Plot *p, uint64_t seed) {
    int col, row, scale = p->terrain->scale;
    int x0 = grid(p->chunk->origin.x, scale, &col);
    int y0 = grid(p->chunk->origin.y, scale, &row);
    int size = p->terrain->passage, start = (scale - size) / 2;
    for (int y = y0; y < p->clip.bottom; y += scale, ++row)
        for (int x = x0, n = col; x < p->clip.right; x += scale, ++n) {
            uint64_t room = seed_xy(seed, n, row);
            int dx = scale / 8 + room % (scale / 8);
            int dy = scale / 8 + (room >> 16) % (scale / 8);
            int left = x + dx, right = x + scale - dx;
            int top = y + dy, bottom = y + scale - dy;
            int u = x + start, v = y + start;
            bool up = shaft(seed, n, row - 1), down = shaft(seed, n, row);

            box(p, true, left - 4, top - 4, right + 4, bottom + 4);
            box(p, true, x, v - 3, x + scale, v + size + 3);
            box(p, true, u - 3, up ? y : top, u + size + 3, down ? y + scale : bottom);
            // Stepped vault, then passages through any intervening masonry.
            box(p, false, left, top + 6, right, bottom);
            box(p, false, left + 3, top + 3, right - 3, top + 6);
            box(p, false, left + 7, top, right - 7, top + 3);
            box(p, false, x, v, x + scale, v + size);
            if (up || down)
                box(p, false, u, up ? y : v, u + size, down ? y + scale : v + size);
        }
}

static void buildings(const Plot *p, uint64_t seed) {
    int scale = p->terrain->scale;
    int64_t base = (int64_t)p->terrain->surface - p->chunk->origin.y;
    enum { STOREY = 26 };
    if (base <= p->clip.top || base - STOREY * p->terrain->floors - scale >= p->clip.bottom)
        return;
    int floor = (int)base;
    int col;
    int x = grid(p->chunk->origin.x, scale, &col);
    for (; x < p->clip.right; x += scale, ++col) {
        uint64_t house = seed_word(seed, col);
        int inset = scale / 8 + house % (scale / 8);
        int left = x + inset, right = x + scale - inset;
        int floors = 1 + (house >> 16) % p->terrain->floors;
        int top = floor - floors * STOREY;
        box(p, true, left, top, right, floor);
        for (int i = 0; i < floors; ++i) {
            int y = floor - i * STOREY;
            box(p, false, left + 3, y - STOREY + 3, right - 3, y - 3);
            if (!i) {
                // An entrance faces the street. Leave the far wall as a
                // support and keep the threshold level with the ground.
                bool open_left = (house >> 33) & 1;
                box(p, false, open_left ? left : left + 3, y - 15, open_left ? right - 3 : right,
                    y);
            } else {
                int ladder = i % 2 ? left + 4 : right - 14;
                box(p, false, ladder, y - 3, ladder + 10, y + 3);
                box(p, false, left, y - 17, left + 3, y - 10);
                box(p, false, right - 3, y - 17, right, y - 10);
            }
        }
        // Gable and an off-center chimney. Limit iteration to visible courses.
        int roof = (right - left) / 4;
        int stack = (house >> 32) & 1 ? left + 4 : right - 10;
        box(p, true, stack, top - roof - 2, stack + 6, top);
        for (int j = max(0, top - p->clip.bottom); j < min(roof, top - p->clip.top); ++j)
            box(p, true, left - 4 + 2 * j, top - j - 1, right + 4 - 2 * j, top - j);
    }
}

// A seeded, off-center basin. Sample the same profile on both sides of a
// chunk seam. The outer three columns form a raised rim on each side.
static int bed(uint64_t seed, int x, int width, int depth) {
    if (x < 3 || x >= width - 3)
        return -2;
    int center = width * (44 + seed % 13) / 100;
    int radius = x < center ? center - 2 : width - 3 - center;
    int u = (x - center) * ONE / radius;
    int shape = ONE - u * u / ONE;
    int scale = 8 + width / 12;
    int i = x / scale, v = weight(x % scale, scale);
    int a = seed_word(seed, i) % 436, b = seed_word(seed, i + 1) % 436;
    int noise = (a * (ONE - v) + b * v) / ONE;
    return max(1, (int)((int64_t)depth * shape * (ONE - noise) / (ONE * ONE)));
}

static void reservoir(const Plot *p, uint64_t seed, TerrainBounds bounds) {
    MapChunk *c = p->chunk;
    int width = (int)(bounds.right - bounds.left), height = (int)(bounds.bottom - bounds.top);
    int level = (int)(bounds.top - c->origin.y) + height / 3;
    int depth = height / 2;
    int x = (int)(c->origin.x - bounds.left) + p->clip.left;
    int prev = bed(seed, x - 1, width, depth), floor = bed(seed, x, width, depth);
    for (int i = p->clip.left; i < p->clip.right; ++i, ++x) {
        int next = bed(seed, x + 1, width, depth);
        // Extend rock below both neighboring beds to seal even diagonal
        // leaks at a steep drop. Leave the terrain beneath the shell intact.
        int shell = 3 + (int)(seed_word(seed, x / 4) % (height / 12));
        int end = level + max(floor, max(prev, next)) + shell;
        int start = level - (floor < 0 ? 2 : 2 + (height / 3 - 2) * floor / depth);
        int sand = floor - p->terrain->sand;
        for (int j = max(start, p->clip.top); j < min(end, p->clip.bottom); ++j) {
            int k = j * TILE + i;
            int y = j - level;
            c->cells[k] = y >= floor  ? p->terrain->lining
                          : y < 0     ? AIR
                          : y >= sand ? p->terrain->sediment
                                      : p->terrain->material;
            c->wall[k] = y >= floor ? p->terrain->ink : 0;
        }
        prev = floor;
        floor = next;
    }
}

static int local_edge(int64_t offset) {
    return offset < 0 ? 0 : offset > TILE ? TILE : (int)offset;
}

TileRect terrain_clip(TerrainBounds bounds, Origin origin) {
    return (TileRect){local_edge(bounds.left - origin.x), local_edge(bounds.top - origin.y),
                      local_edge(bounds.right - origin.x), local_edge(bounds.bottom - origin.y)};
}

void terrain_generate(const Terrain *terrain, uint64_t seed, MapChunk *chunk,
                      TerrainBounds bounds) {
    TileRect clip = terrain_clip(bounds, chunk->origin);
    if (clip.left >= clip.right || clip.top >= clip.bottom)
        return;
    Plot plot = {chunk, clip, terrain};
    switch (terrain->kind) {
    case TERRAIN_LANDSCAPE:
        landscape(&plot, seed);
        break;
    case TERRAIN_CAVES:
        caves(&plot, seed, bounds);
        break;
    case TERRAIN_DUNGEON:
        dungeon(&plot, seed);
        break;
    case TERRAIN_BUILDING:
        buildings(&plot, seed);
        break;
    case TERRAIN_RESERVOIR:
        reservoir(&plot, seed, bounds);
        break;
    }
}

// A masked prop (e.g. a cart) may have a gap below its pivot. Require
// contact under at least one occupied pixel on the bottom row.
static bool supported(const PropDef *prop, const uint8_t *floor) {
    if (!prop->mask)
        return true;
    for (int x = 0; x < prop->width; ++x)
        if (material_solid(prop->materials, floor[x]) &&
            texture_sample(prop->mask, x, prop->height - 1, prop->width, prop->height))
            return true;
    return false;
}

static bool vacant(const MapChunk *chunk, int left, int bottom, int width, int height) {
    for (int j = bottom - 1; j >= bottom - height; --j)
        for (int i = left; i < left + width; ++i)
            if (chunk->cells[j * TILE + i] != AIR)
                return false;
    return true;
}

// Search only the generated tile, so neither discovery order nor earlier
// edits in neighboring tiles can change the choice. The center column is
// cheap to scan. Check the full footprint only at a possible landing.
bool terrain_scatter(MapChunk *chunk, TerrainBounds bounds, const PropDef *prop, int chance,
                     uint64_t seed) {
    TileRect r = terrain_clip(bounds, chunk->origin);
    int width = r.right - r.left - prop->width + 1;
    int h = prop->height;
    uint64_t sample = seed_xy(seed, chunk->origin.x, chunk->origin.y);
    if (width <= 0 || r.bottom - r.top <= h || (int)(sample % 100) >= chance)
        return true;
    int trials = min(width, 12);
    int offset = (int)(seed_word(sample, 0) % width);
    for (int attempt = 0; attempt < trials; ++attempt) {
        int left = r.left + (offset + attempt * width / trials) % width;
        int x = left + prop->width / 2;
        for (int y = r.top + h; y < r.bottom; ++y) {
            int k = y * TILE + x;
            if (!material_solid(prop->materials, chunk->cells[k]) || chunk->cells[k - TILE] != AIR)
                continue;
            if (!vacant(chunk, left, y, prop->width, h) ||
                !supported(prop, chunk->cells + y * TILE + left))
                continue;
            int pivot = prop->bottom ? y - 1 : y - h + h / 2;
            MapProp placement = {0};
            placement.piece =
                rigid_make_prop(prop, x, pivot, seed_word(sample, 1), &placement.bounds);
            return map_append_prop(&chunk->props, placement);
        }
    }
    return true;
}
