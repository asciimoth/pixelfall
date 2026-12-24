#include "map_loader.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Origin origin;
    unsigned remaining;
    int group;
} Pending;

struct MapLoader {
    const MapSource *source;
    MapBatch outside; // Startup groups can extend beyond the initial grid.
    bool station;
    uint64_t seed, delay_seed;
    LoadMode mode;
    Pending *pending;
    size_t count, capacity;
    bool due[]; // One flag per group plus the independent tile sentinel at zero.
};

void map_loader_dispose(MapBatch *batch) {
    for (size_t i = 0; i < batch->count; ++i)
        map_free_chunk(batch->chunks[i]);
    free(batch->chunks);
    *batch = (MapBatch){0};
}

bool map_loader_groups(const MapGroup *groups, size_t count) {
    if (count > INT_MAX || (count && !groups))
        return false;
    for (size_t i = 0; i < count; ++i) {
        const MapGroup *g = &groups[i];
        if (g->origin.x % TILE || g->origin.y % TILE || g->columns <= 0 || g->rows <= 0 ||
            g->columns > INT32_MAX / TILE || g->rows > INT32_MAX / TILE ||
            (size_t)g->columns > SIZE_MAX / sizeof(MapChunk *) / g->rows ||
            g->origin.x > INT32_MAX - (g->columns * TILE - 1) ||
            g->origin.y > INT32_MAX - (g->rows * TILE - 1))
            return false;
        for (size_t j = 0; j < i; ++j) {
            const MapGroup *a = &groups[j];
            int64_t dx = (int64_t)g->origin.x - a->origin.x;
            int64_t dy = (int64_t)g->origin.y - a->origin.y;
            if (dx < a->columns * TILE && dx > -g->columns * TILE && dy < a->rows * TILE &&
                dy > -g->rows * TILE)
                return false;
        }
    }
    return true;
}

static Pending pending(const MapLoader *loader, Origin origin, unsigned remaining) {
    const MapSource *source = loader->source;
    if (source)
        for (size_t i = 0; i < source->count; ++i) {
            const MapGroup *g = &source->groups[i];
            // Unsigned differences include both ends of the signed world.
            if ((uint32_t)origin.x - (uint32_t)g->origin.x < (unsigned)g->columns * TILE &&
                (uint32_t)origin.y - (uint32_t)g->origin.y < (unsigned)g->rows * TILE)
                return (Pending){origin, remaining, (int)i + 1};
        }
    return (Pending){origin, remaining, 0};
}

bool map_loader_queue(MapLoader *loader, MapRequest request) {
    if (request.origin.x % TILE || request.origin.y % TILE)
        return false;
    if (loader->count == loader->capacity) {
        size_t max = SIZE_MAX / sizeof(Pending);
        if (loader->capacity == max)
            return false;
        size_t capacity = loader->capacity ? loader->capacity : 16;
        capacity = capacity > max / 2 ? max : 2 * capacity;
        Pending *items = realloc(loader->pending, capacity * sizeof *items);
        if (!items)
            return false;
        loader->pending = items;
        loader->capacity = capacity;
    }
    unsigned delay = LOAD_TICKS;
    if (loader->mode == SLOW_CHUNKS)
        delay = SLOW_MIN + seed_word(loader->delay_seed, request.key) % (SLOW_MAX - SLOW_MIN + 1);
    unsigned remaining = request.age < delay ? delay - request.age : 0;
    loader->pending[loader->count++] = pending(loader, request.origin, remaining);
    return true;
}

static bool generate(MapLoader *loader, MapBatch *batch) {
    if (!loader->count)
        return true;
    const MapSource *source = loader->source;
    size_t groups = loader->source ? loader->source->count : 0;
    bool *due = loader->due;
    memset(due, 0, (groups + 1) * sizeof *due);
    size_t count = 0;
    for (size_t i = 0; i < loader->count; ++i) {
        const Pending *item = &loader->pending[i];
        if (item->remaining || due[item->group])
            continue;
        size_t tiles = 1;
        if (item->group) {
            const MapGroup *g = &loader->source->groups[item->group - 1];
            tiles = (size_t)g->columns * g->rows;
        }
        if (tiles > SIZE_MAX / sizeof *batch->chunks - count)
            return false;
        count += tiles;
        if (item->group)
            due[item->group] = true;
    }
    if (count) {
        batch->chunks = malloc(count * sizeof *batch->chunks);
        if (!batch->chunks)
            return false;
        while (batch->count < count) {
            MapChunk *chunk = calloc(1, sizeof *chunk);
            if (!chunk)
                return false;
            batch->chunks[batch->count++] = chunk;
        }
    }
    size_t kept = 0, next = 0;
    for (size_t i = 0; i < loader->count; ++i) {
        Pending item = loader->pending[i];
        // The earliest member supersedes every overlapping request.
        if (due[item.group])
            continue;
        if (item.remaining) {
            --item.remaining;
            loader->pending[kept++] = item;
            continue;
        }
        MapChunk **out = &batch->chunks[next++];
        (*out)->origin = item.origin;
        if (source && source->generate &&
            !source->generate(source, loader->seed, loader->station, out, 0))
            return false;
    }
    loader->count = kept;
    // Independent tiles keep request order. Groups follow in declaration order.
    for (size_t id = 1; id <= groups; ++id) {
        if (!due[id])
            continue;
        const MapGroup *g = &loader->source->groups[id - 1];
        MapChunk **out = batch->chunks + next;
        size_t size = (size_t)g->columns * g->rows;
        for (size_t i = 0; i < size; ++i)
            out[i]->origin = (Origin){g->origin.x + (int)(i % g->columns) * TILE,
                                      g->origin.y + (int)(i / g->columns) * TILE};
        if (source->generate && !source->generate(source, loader->seed, loader->station, out, id))
            return false;
        next += size;
    }
    return true;
}

bool map_loader_step(MapLoader *loader, const MapRequest *requests, size_t count, MapBatch *batch) {
    *batch = (MapBatch){0};
    if (count && (!requests || count > SIZE_MAX / sizeof *requests))
        return false;
    for (size_t i = 0; i < count; ++i)
        if (!map_loader_queue(loader, requests[i]))
            return false;
    if (generate(loader, batch))
        return true;
    map_loader_dispose(batch);
    return false;
}

MapLoader *map_loader_open(uint64_t seed, LoadMode mode, MapStart *start) {
    if (mode != ON_DEMAND && mode != SLOW_CHUNKS)
        return NULL;
    const MapSource *source = start ? start->source : NULL;
    if (source && !map_loader_groups(source->groups, source->count))
        return NULL;
    size_t flags = source ? source->count + 1 : 1;
    if (flags > (SIZE_MAX - sizeof(MapLoader)) / sizeof(bool))
        return NULL;
    MapLoader *loader = calloc(1, sizeof *loader + flags * sizeof(bool));
    if (!loader)
        return NULL;
    loader->seed = seed;
    loader->delay_seed = seed_word(seed, 5); // Independent chunk-delay stream.
    loader->station = start && start->station;
    loader->source = source;
    if (start)
        start->initial = (MapBatch){0};
    loader->mode = mode;
    if (!source || (!source->generate && !source->count))
        return loader;
    // Initial tiles are due immediately even under the simulated slow schedule.
    for (int t = 0; t < TILES; ++t)
        if (sim_marked(&start->loaded, t)) {
            MapRequest request = {.origin = {t % COLS * TILE, t / COLS * TILE}, .age = SLOW_MAX};
            if (!map_loader_queue(loader, request))
                goto fail;
        }
    if (map_loader_step(loader, NULL, 0, &start->initial))
        return loader;
fail:
    map_loader_close(loader);
    return NULL;
}

void map_loader_close(MapLoader *loader) {
    if (!loader)
        return;
    map_loader_dispose(&loader->outside);
    free(loader->pending);
    free(loader);
}

void map_loader_install(World *w, MapStart *start) {
    MapBatch *batch = &start->initial;
    size_t kept = 0;
    for (size_t i = 0; i < batch->count; ++i) {
        MapChunk *chunk = batch->chunks[i];
        Origin o = chunk->origin;
        if ((unsigned)o.x >= ROOM_W || (unsigned)o.y >= ROOM_H) {
            batch->chunks[kept++] = chunk;
            continue;
        }
        int t = sim_tile(o.x, o.y);
        w->activity.wait[t] = 0;
        if (w->activity.mode != RESIDENT) {
            w->pending_props[t] = chunk->props;
            chunk->props = NULL;
        }
        memcpy(w->cells[t], chunk->cells, sizeof chunk->cells);
        if (memcmp(chunk->wall, w->wall.pages[0], sizeof chunk->wall))
            memcpy(art_edit(&w->wall, t), chunk->wall, sizeof chunk->wall);
        map_free_chunk(chunk);
    }
    batch->count = kept;
    if (kept) {
        w->map->outside = *batch;
        *batch = (MapBatch){0};
    } else
        map_loader_dispose(batch);
}

bool map_loader_outside(MapLoader *loader, MapSink sink, void *context) {
    MapBatch *batch = &loader->outside;
    for (size_t i = 0; i < batch->count; ++i) {
        if (!sink(context, batch->chunks[i]))
            return false;
        batch->chunks[i] = NULL;
    }
    map_loader_dispose(batch);
    return true;
}
