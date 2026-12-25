#include "minimap.h"
#include "demo.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    X = (MAP_W - VIEW_W / MAP_SCALE) / 2,
    Y = (MAP_H - VIEW_H / MAP_SCALE) / 2,
    SIDE = TILE / MAP_SCALE
};

static void explore(Minimap *map, Snapshot *view) {
    Viewport size = session_viewport(VIEW_W);
    Camera home = {0};
    view->origin = (Origin){-TILE, -TILE};
    memset(view->cells[0], WATER, TILE * TILE);
    memset(view->cells[VIEW_W / TILE], ROCK, TILE * TILE);
    assert(minimap_update(map, view, NULL, home, size));
    assert(minimap_render(map, demo_materials()));
    uint32_t water = map->pixels[Y][X], air = map->pixels[Y][X + SIDE];
    uint32_t fog = map->pixels[Y][X + VIEW_W / MAP_SCALE];
    assert(water != air && fog != air && fog != water);
    assert(map->pixels[Y][X - SIDE] == fog);
    assert(!minimap_render(map, demo_materials()));

    // One cell of travel exposes the entire next chunk, even on a repeat draw.
    assert(minimap_update(map, view, NULL, (Camera){1, 0}, size));
    assert(minimap_render(map, demo_materials()));
    uint32_t rock = map->pixels[Y][X + VIEW_W / MAP_SCALE];
    assert(rock != air && rock != water && rock != fog);
    assert(map->pixels[Y][X + VIEW_W / MAP_SCALE + SIDE - 1] == rock);

    // The original chunk stays in memory while the host changes its material.
    Camera away = {TILE, 0};
    assert(minimap_update(map, view, NULL, away, size));
    assert(minimap_render(map, demo_materials()));
    uint32_t remembered = map->pixels[Y][X - SIDE];
    assert(remembered != water && remembered != air && remembered != fog);
    memset(view->cells[0], ROCK, TILE * TILE);
    ++view->frame.tick;
    assert(minimap_update(map, view, NULL, away, size));
    assert(!minimap_render(map, demo_materials()));

    // Cross the signed world, then return with the old chunk at a different grid index.
    view->origin = (Origin){INT32_MAX - ROOM_W + 1, INT32_MIN};
    assert(minimap_update(map, view, NULL, home, size));
    assert(minimap_render(map, demo_materials()));
    assert(map->pixels[Y][X - SIDE] == fog);
    view->origin = (Origin){-2 * TILE, -TILE};
    assert(minimap_update(map, view, NULL, (Camera){2 * TILE, 0}, size));
    assert(minimap_render(map, demo_materials()));
    assert(map->pixels[Y][X - SIDE] == remembered);
    view->overlay.texel.slot[1] = LOADING_INK;
    assert(minimap_update(map, view, NULL, away, size));
    assert(minimap_render(map, demo_materials()));
    assert(map->pixels[Y][X] == remembered);
    ++view->frame.tick;
    view->overlay.texel.slot[1] = 0;
    memset(view->cells[1], ROCK, TILE * TILE);
    assert(minimap_update(map, view, NULL, away, size));
    assert(minimap_render(map, demo_materials()));
    assert(map->pixels[Y][X] == rock);

    // A visible edit repaints the map once. Unchanged ticks need no upload.
    ++view->frame.tick;
    memset(view->cells[1], WATER, TILE * TILE);
    assert(minimap_update(map, view, NULL, away, size));
    assert(minimap_render(map, demo_materials()) && map->pixels[Y][X] == water);
    ++view->frame.tick;
    assert(minimap_update(map, view, NULL, away, size));
    assert(!minimap_render(map, demo_materials()));
}

static void layers(Minimap *map, Snapshot *view, StreamView *stream) {
    Viewport size = session_viewport(VIEW_W);
    Camera home = {0};
    view->origin = (Origin){0};
    stream->state.live = stream->state.cached = (TileRect){0, 0, VIEW_W / TILE, VIEW_H / TILE};
    for (int i = 0; i < 5; ++i) {
        StreamTile *tile = &stream->tiles[stream_index(i, 0)];
        memset(tile->cells, WATER, TILE * TILE);
        memcpy(view->cells[i], tile->cells, TILE * TILE);
        for (int j = 0; j < TILE; ++j) {
            int row = i * TILE + j;
            view->overlay.foreground[row] = tile->foreground[j] = i == 0 ? UINT64_MAX : 0;
            view->overlay.airborne[row] = tile->airborne[j] = i == 1 ? UINT64_MAX : 0;
            view->overlay.background[row] = tile->background[j] = i == 2 ? UINT64_MAX : 0;
        }
    }
    stream->tiles[stream_index(4, 0)].art = view->overlay.texel.slot[4] = LOADING_INK;
    assert(minimap_update(map, view, NULL, home, size));
    assert(minimap_render(map, demo_materials()));
    uint32_t air = map->pixels[Y][X + 5 * SIDE], water = map->pixels[Y][X + 3 * SIDE];
    assert(air != water);
    assert(map->pixels[Y][X] == air && map->pixels[Y][X + SIDE] == air);
    assert(map->pixels[Y][X + 2 * SIDE] == water);
    assert(map->pixels[Y][X + 4 * SIDE] == map->pixels[Y][X - SIDE]);
    // Independent viewers see the same terrain despite different texture layouts.
    Minimap *client = calloc(1, sizeof *client);
    assert(client && minimap_update(client, NULL, stream, home, size));
    assert(minimap_render(client, demo_materials()));
    assert(!memcmp(map->pixels, client->pixels, sizeof map->pixels));

    // A stale tile in the prefetch ring cannot replace a previous observation.
    ++stream->state.frame.tick;
    stream->state.live.left = 1;
    memset(stream->tiles[0].cells, ROCK, TILE * TILE);
    memset(stream->tiles[0].foreground, 0, sizeof stream->tiles[0].foreground);
    assert(minimap_update(client, NULL, stream, home, size));
    assert(minimap_render(client, demo_materials()));
    uint32_t history = client->pixels[Y][X];
    assert(history != air && history != client->pixels[Y][X - SIDE]);
    ++stream->state.frame.tick;
    stream->state.live.left = 0;
    assert(minimap_update(client, NULL, stream, home, size));
    assert(minimap_render(client, demo_materials()));
    assert(client->pixels[Y][X] != history && client->pixels[Y][X] != air);
    // Travel while hidden. Reusing the stream slot in another grid must not
    // change the original memory when the camera returns to its neighborhood.
    ++stream->state.frame.tick;
    stream->state.origin.x = ROOM_W;
    memset(stream->tiles[0].cells, WATER, TILE * TILE);
    assert(minimap_update(client, NULL, stream, home, size));
    ++stream->state.frame.tick;
    stream->state.origin.x = TILE;
    assert(minimap_update(client, NULL, stream, home, size));
    assert(minimap_render(client, demo_materials()));
    uint32_t old_rock = client->pixels[Y][X - SIDE];
    assert(old_rock != history && old_rock != water);
    stream->state.origin.x = ROOM_W + TILE;
    assert(minimap_update(client, NULL, stream, home, size));
    assert(minimap_render(client, demo_materials()));
    uint32_t old_water = client->pixels[Y][X - SIDE];
    assert(old_water != old_rock && old_water != history && old_water != water);
    minimap_close(client);
    free(client);
}

int main(void) {
    Minimap *map = calloc(1, sizeof *map);
    Snapshot *view = calloc(1, sizeof *view);
    StreamView *stream = calloc(1, sizeof *stream);
    assert(map && view && stream);
    explore(map, view);
    minimap_close(map);
    memset(view, 0, sizeof *view);
    layers(map, view, stream);
    minimap_close(map);
    free(stream);
    free(view);
    free(map);
}
