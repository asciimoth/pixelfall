#include "minimap.h"

#include <stdlib.h>
#include <string.h>

enum { SIDE = TILE / MAP_SCALE };
typedef uint8_t Samples[SIDE][SIDE];

typedef struct MapTile {
    struct MapTile *next;
    int col, row;
    Samples cells;
    bool missing;
} MapTile;

void minimap_close(Minimap *map) {
    for (int i = 0; i < MAP_BUCKETS; ++i) {
        MapTile *tile = map->buckets[i];
        while (tile) {
            MapTile *next = tile->next;
            free(tile);
            tile = next;
        }
        map->buckets[i] = NULL;
    }
    map->visible = (TileRect){0};
}

static MapTile **lookup(Minimap *map, int col, int row) {
    MapTile **link = &map->buckets[texture_noise(col, row) % MAP_BUCKETS];
    while (*link && ((*link)->col != col || (*link)->row != row))
        link = &(*link)->next;
    return link;
}

// The two sources have the same material and overlay layout inside a tile.
// A borrowed edge from another grid also carries its own loading ink.
static bool sample_tile(const Snapshot *full, const StreamView *local, int x, int y,
                        Samples samples) {
    const uint8_t *cells = NULL;
    const uint64_t *props = NULL, *drops = NULL;
    if (full) {
        int t = y * COLS + x;
        if (full->overlay.texel.slot[t] != LOADING_INK) {
            cells = full->cells[t];
            props = full->overlay.foreground + t * TILE;
            drops = full->overlay.airborne + t * TILE;
        }
    } else if (stream_contains(local->state.live, x, y)) {
        const StreamTile *tile = &local->tiles[stream_index(x, y)];
        if (tile->art != LOADING_INK) {
            cells = tile->cells;
            props = tile->foreground;
            drops = tile->airborne;
        }
    }
    if (!cells)
        return false;
    // One center sample per 8x8 block. Ignore props, flying particles and transient effects.
    for (int j = 0; j < SIDE; ++j) {
        int v = j * MAP_SCALE + MAP_SCALE / 2;
        uint64_t mask = props[v] | drops[v];
        for (int i = 0; i < SIDE; ++i) {
            int u = i * MAP_SCALE + MAP_SCALE / 2;
            uint8_t c = cells[v * TILE + u];
            samples[j][i] = (mask >> u & 1) || c > OIL ? AIR : c;
        }
    }
    return true;
}

static int floor_div(int n, int d) {
    return n / d - (n % d < 0);
}

bool minimap_update(Minimap *map, const Snapshot *full, const StreamView *local, Camera camera,
                    Viewport size) {
    Origin origin = full ? full->origin : local->state.origin;
    uint64_t tick = full ? full->frame.tick : local->state.frame.tick;
    Origin center = {origin.x / MAP_SCALE + floor_div(camera.left + size.width / 2, MAP_SCALE),
                     origin.y / MAP_SCALE + floor_div(camera.top + size.height / 2, MAP_SCALE)};
    if (center.x != map->center.x || center.y != map->center.y) {
        map->center = center;
        map->dirty = true;
    }

    TileRect rect = sim_rect(camera.left, camera.top, camera.left + size.width - 1,
                             camera.top + size.height - 1);
    int dx = origin.x / TILE, dy = origin.y / TILE;
    TileRect visible = {rect.left + dx, rect.top + dy, rect.right + dx, rect.bottom + dy};
    if (visible.left != map->visible.left || visible.top != map->visible.top ||
        visible.right != map->visible.right || visible.bottom != map->visible.bottom)
        map->dirty = true;
    else if (tick == map->tick)
        return true;

    for (int row = rect.top; row < rect.bottom; ++row)
        for (int col = rect.left; col < rect.right; ++col) {
            MapTile **link = lookup(map, col + dx, row + dy);
            MapTile *tile = *link;
            Samples samples;
            if (!sample_tile(full, local, col, row, samples)) {
                // Never overwrite history with a loading placeholder or a stale cache entry.
                if (tile && !tile->missing) {
                    tile->missing = true;
                    map->dirty = true;
                }
                continue;
            }
            if (!tile) {
                tile = malloc(sizeof *tile);
                if (!tile)
                    return false;
                *tile = (MapTile){.col = col + dx, .row = row + dy, .missing = true};
                *link = tile;
            }
            if (tile->missing || memcmp(tile->cells, samples, sizeof samples)) {
                memcpy(tile->cells, samples, sizeof samples);
                tile->missing = false;
                map->dirty = true;
            }
        }
    map->visible = visible;
    map->tick = tick;
    return true;
}

bool minimap_render(Minimap *map) {
    if (!map->dirty)
        return false;
    map->dirty = false;
    // A lighter rim along exposed surfaces keeps narrow ledges and pools readable.
    static const struct {
        uint32_t memory, body, rim;
    } palette[] = {
        [AIR] = {0x1b2942, 0x2c4264, 0x2c4264},   [ROCK] = {0x626e89, 0x889bb9, 0xc1d1e6},
        [WOOD] = {0x926043, 0xd97744, 0xffaa66},  [GRAIN] = {0x997649, 0xffbb4e, 0xffdf81},
        [WATER] = {0x265682, 0x288eee, 0x63d7ff}, [BLOOD] = {0x903e59, 0xe64c69, 0xff8193},
        [OIL] = {0x70633e, 0xb39841, 0xedd86c},
    };
    bool open[MAP_W] = {0};
    int left = map->center.x - MAP_W / 2, top = map->center.y - MAP_H / 2;
    for (int row = floor_div(top, SIDE); row * SIDE < top + MAP_H; ++row)
        for (int col = floor_div(left, SIDE); col * SIDE < left + MAP_W; ++col) {
            const MapTile *tile = *lookup(map, col, row);
            int x = col * SIDE - left, y = row * SIDE - top;
            bool current = tile && !tile->missing && stream_contains(map->visible, col, row);
            for (int j = y < 0 ? -y : 0; j < SIDE && y + j < MAP_H; ++j)
                for (int i = x < 0 ? -x : 0; i < SIDE && x + i < MAP_W; ++i) {
                    int u = x + i, v = y + j;
                    if (!tile) {
                        map->pixels[v][u] = (u + v) % 8 == 0 ? 0x17223a : 0x10182c;
                        open[u] = false;
                        continue;
                    }
                    uint8_t c = tile->cells[j][i];
                    map->pixels[v][u] = !current  ? palette[c].memory
                                        : open[u] ? palette[c].rim
                                                  : palette[c].body;
                    open[u] = c == AIR;
                }
        }
    return true;
}
