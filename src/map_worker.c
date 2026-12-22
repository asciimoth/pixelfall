#include "map_worker.h"
#include "texture.h"

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// Allow a whole five-grid arrival, with room for detached masks. Once queued
// payloads reach this watermark the producer pauses before starting another
// batch. The bound is the watermark plus one complete batch.
enum { SLOTS = 64 };
typedef struct Packet {
    struct Packet *next;
    MapBatch result;
    Messages *mail; // Owned by the packet. Reuse request storage for the reply.
    size_t bytes;
    bool sent;    // This submission carried messages to the generator.
    bool delayed; // Further ticks are needed to deliver pending requests.
    bool stream;  // Large signed worlds can spread generation over several ticks.
    size_t count;
    MapRequest requests[];
} Packet;

typedef struct {
    atomic_size_t read, write;
    Packet *slots[SLOTS];
    Packet *first, *last; // Private to the producer, including when the ring is full.
} Queue;

typedef struct {
    Origin origin;
    unsigned remaining;
    int group;
} Pending;

struct MapWorker {
    pthread_t thread;
    MapStart *start; // Borrowed only until the startup semaphore is posted.
    sem_t wake, ready;
    atomic_bool stop, failed;
    Queue submissions, completions;
    atomic_size_t queued_bytes;
    const MapSource *source;
    void *generator;
    Messages replies; // Worker thread scratch only.
    // Simulation thread only. Empty ticks between bursts can be acknowledged
    // locally once the worker has finished every request in the previous burst.
    Messages *staged;
    MessageQueue inbox;
    size_t in_flight;
    uint64_t last_submission, last_request, next_result;
    uint64_t idle_begin, idle_end;
    bool delayed;
    uint64_t seed, delay_seed;
    LoadMode mode;
    Pending *pending;
    size_t count, capacity;
};

static void enqueue(Queue *queue, Packet *packet) {
    if (queue->last)
        queue->last->next = packet;
    else
        queue->first = packet;
    queue->last = packet;
}

// Release publishes the complete payload. The reverse release lets the
// producer reuse a slot as soon as the consumer owns its pointer.
static void flush(Queue *queue, sem_t *signal) {
    size_t write = atomic_load_explicit(&queue->write, memory_order_relaxed);
    while (queue->first &&
           write - atomic_load_explicit(&queue->read, memory_order_acquire) < SLOTS) {
        Packet *packet = queue->first;
        queue->first = packet->next;
        if (!queue->first)
            queue->last = NULL;
        packet->next = NULL;
        queue->slots[write % SLOTS] = packet;
        atomic_store_explicit(&queue->write, ++write, memory_order_release);
        sem_post(signal);
    }
}

static Packet *take(Queue *queue) {
    size_t read = atomic_load_explicit(&queue->read, memory_order_relaxed);
    if (read == atomic_load_explicit(&queue->write, memory_order_acquire))
        return NULL;
    Packet *packet = queue->slots[read % SLOTS];
    atomic_store_explicit(&queue->read, read + 1, memory_order_release);
    return packet;
}

void map_worker_dispose(MapBatch *batch) {
    for (size_t i = 0; i < batch->count; ++i)
        map_free_chunk(batch->chunks[i]);
    free(batch->chunks);
    *batch = (MapBatch){0};
}

static void free_packet(Packet *packet) {
    map_worker_dispose(&packet->result);
    free(packet->mail);
    free(packet);
}

static void discard(Queue *queue) {
    Packet *packet;
    while ((packet = take(queue))) {
        free_packet(packet);
    }
    while (queue->first) {
        packet = queue->first;
        queue->first = packet->next;
        free_packet(packet);
    }
}

bool map_worker_groups(const MapGroup *groups, size_t count) {
    if (count > MAP_GROUPS || (count && !groups))
        return false;
    for (size_t i = 0; i < count; ++i) {
        const MapGroup *g = &groups[i];
        if (g->origin.x % TILE || g->origin.y % TILE || g->columns <= 0 || g->rows <= 0 ||
            g->columns > MAP_GROUP_TILES / g->rows ||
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

static Pending pending(const MapWorker *worker, Origin origin, unsigned remaining) {
    const MapSource *source = worker->source;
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

static bool schedule(MapWorker *worker, const Packet *packet) {
    if (packet->count > SIZE_MAX / sizeof(Pending) - worker->count)
        return false;
    size_t needed = worker->count + packet->count;
    if (needed > worker->capacity) {
        Pending *items = realloc(worker->pending, needed * sizeof *items);
        if (!items)
            return false;
        worker->pending = items;
        worker->capacity = needed;
    }
    for (size_t i = 0; i < packet->count; ++i) {
        MapRequest request = packet->requests[i];
        unsigned delay = LOAD_TICKS;
        if (worker->mode == SLOW_CHUNKS)
            delay =
                SLOW_MIN + seed_word(worker->delay_seed, request.key) % (SLOW_MAX - SLOW_MIN + 1);
        unsigned remaining = request.age < delay ? delay - request.age : 0;
        worker->pending[worker->count++] = pending(worker, request.origin, remaining);
    }
    return true;
}

static bool charge_props(const MapProps *props, size_t *bytes) {
    if (props) {
        *bytes += sizeof *props + props->capacity * sizeof(MapProp);
        for (size_t i = 0; i < props->count; ++i)
            *bytes += rigid_piece_bytes(props->items[i].piece);
    }
    return *bytes <= MAP_RESULT_BYTES;
}

static bool generate(MapWorker *worker, MapBatch *batch, size_t *bytes, bool stream) {
    Messages *replies = worker->start && worker->start->restoring ? NULL : &worker->replies;
    bool due[MAP_GROUPS + 1] = {0};
    size_t count = 0, cutoff = worker->count;
    // Stop at the first ready request that won't fit, even if a later
    // single tile could use the space. Never split a structure group.
    // Startup and fixed-room checkpoints rely on the original deadlines.
    for (size_t i = 0; i < worker->count; ++i) {
        const Pending *item = &worker->pending[i];
        if (item->remaining || due[item->group])
            continue;
        size_t tiles = 1;
        if (item->group) {
            const MapGroup *g = &worker->source->groups[item->group - 1];
            tiles = g->columns * g->rows;
        }
        if (stream && count + tiles > MAP_BATCH_TILES) {
            cutoff = i;
            break;
        }
        count += tiles;
        if (item->group)
            due[item->group] = true;
    }
    size_t stride = sizeof *batch->chunks + sizeof(MapChunk);
    if (count > MAP_RESULT_BYTES / stride)
        return false;
    *bytes = count * stride;
    if (count) {
        batch->chunks = malloc(count * sizeof *batch->chunks);
        if (!batch->chunks)
            return false;
        while (batch->count < count) {
            if (atomic_load_explicit(&worker->stop, memory_order_relaxed))
                return false;
            MapChunk *chunk = calloc(1, sizeof *chunk);
            if (!chunk)
                return false;
            batch->chunks[batch->count++] = chunk;
        }
    }
    size_t kept = 0, next = 0;
    for (size_t i = 0; i < worker->count; ++i) {
        Pending item = worker->pending[i];
        // The earliest member supersedes every overlapping request.
        if (due[item.group])
            continue;
        if (item.remaining || i >= cutoff) {
            if (item.remaining)
                --item.remaining;
            worker->pending[kept++] = item;
            continue;
        }
        MapChunk **out = &batch->chunks[next++];
        (*out)->origin = item.origin;
        if (worker->generator && !worker->source->generate(worker->generator, out, 0, replies))
            return false;
        if (!charge_props((*out)->props, bytes))
            return false;
    }
    worker->count = kept;
    // Independent tiles keep request order. Groups follow in declaration order.
    for (int id = 1; id <= MAP_GROUPS; ++id) {
        if (!due[id])
            continue;
        const MapGroup *g = &worker->source->groups[id - 1];
        MapChunk **out = batch->chunks + next;
        int size = g->columns * g->rows;
        for (int i = 0; i < size; ++i)
            out[i]->origin =
                (Origin){g->origin.x + i % g->columns * TILE, g->origin.y + i / g->columns * TILE};
        if (!worker->source->generate(worker->generator, out, id, replies))
            return false;
        for (int i = 0; i < size; ++i)
            if (!charge_props(out[i]->props, bytes))
                return false;
        next += size;
    }
    return true;
}

static bool wait_for(sem_t *signal) {
    while (sem_wait(signal))
        if (errno != EINTR)
            return false;
    return true;
}

// Startup and restore use the same generator and grouping as delayed loads.
// The simulation claims just the loaded anchors, preserving checkpoint edits.
static bool prepare(MapWorker *worker) {
    MapStart *start = worker->start;
    if (!start || !worker->source)
        return true;
    worker->generator = worker->source->open(worker->source, worker->seed, start->station);
    if (!worker->generator)
        return false;
    size_t count = sim_count(&start->loaded);
    if (!count)
        return true;
    worker->pending = malloc(count * sizeof *worker->pending);
    if (!worker->pending)
        return false;
    worker->capacity = count;
    for (int t = 0; t < TILES; ++t)
        if (sim_marked(&start->loaded, t)) {
            Origin origin = {t % COLS * TILE, t / COLS * TILE};
            worker->pending[worker->count++] = pending(worker, origin, 0);
        }
    size_t bytes;
    return generate(worker, &start->initial, &bytes, false);
}

static bool process(MapWorker *worker, Packet *packet) {
    if (packet->mail) {
        MessageSpan requests = {packet->mail->data, packet->mail->size};
        if (!worker->source->receive(worker->generator, requests, &worker->replies))
            return false;
    }
    if (!schedule(worker, packet) ||
        !generate(worker, &packet->result, &packet->bytes, packet->stream))
        return false;
    Messages *replies = &worker->replies;
    if (replies->size && !packet->mail) {
        packet->mail = malloc(sizeof *packet->mail);
        if (!packet->mail)
            return false;
    }
    if (packet->mail) {
        *packet->mail = *replies;
        replies->size = replies->count = 0;
        packet->bytes += sizeof *packet->mail;
    }
    return packet->bytes <= MAP_RESULT_BYTES;
}

static void *run(void *context) {
    MapWorker *worker = context;
    if (!prepare(worker))
        goto failed;
    // Startup transfers the initial terrain events before handing the inbox
    // exclusively to the simulation thread.
    Messages *initial = &worker->replies;
    if (!messages_append(&worker->inbox, (MessageSpan){initial->data, initial->size}, MESSAGE_RAW))
        goto failed;
    initial->size = initial->count = 0;
    worker->start = NULL;
    sem_post(&worker->ready);
    // A wake means either a submission or newly available completion space.
    while (wait_for(&worker->wake)) {
        if (atomic_load(&worker->stop))
            goto done;
        flush(&worker->completions, &worker->ready);
        if (worker->completions.first || atomic_load(&worker->queued_bytes) >= MAP_RESULT_BYTES)
            continue;
        Packet *packet = take(&worker->submissions);
        if (!packet)
            continue;
        if (!process(worker, packet)) {
            free_packet(packet);
            break;
        }
        packet->delayed = worker->count != 0;
        atomic_fetch_add(&worker->queued_bytes, packet->bytes);
        enqueue(&worker->completions, packet);
        flush(&worker->completions, &worker->ready);
    }
failed:
    atomic_store(&worker->failed, true);
    sem_post(&worker->ready);
done:
    if (worker->generator)
        worker->source->close(worker->generator);
    return NULL;
}

MapWorker *map_worker_open(uint64_t seed, LoadMode mode, MapStart *start) {
    if (mode != ON_DEMAND && mode != SLOW_CHUNKS)
        return NULL;
    const MapSource *source = start ? start->source : NULL;
    if (source && (!source->open || !source->generate || !source->close ||
                   !map_worker_groups(source->groups, source->count)))
        return NULL;
    MapWorker *worker = calloc(1, sizeof *worker);
    if (!worker)
        return NULL;
    worker->seed = seed;
    worker->delay_seed = seed_word(seed, 5); // Independent chunk-delay stream.
    worker->start = start;
    worker->source = source;
    atomic_init(&worker->queued_bytes, 0);
    if (start)
        start->initial = (MapBatch){0};
    worker->mode = mode;
    atomic_init(&worker->stop, false);
    atomic_init(&worker->failed, false);
    atomic_init(&worker->submissions.read, 0);
    atomic_init(&worker->submissions.write, 0);
    atomic_init(&worker->completions.read, 0);
    atomic_init(&worker->completions.write, 0);
    if (sem_init(&worker->wake, 0, 0))
        goto fail;
    if (sem_init(&worker->ready, 0, 0))
        goto destroy_wake;
    if (pthread_create(&worker->thread, NULL, run, worker))
        goto destroy_ready;
    if (!wait_for(&worker->ready) || atomic_load(&worker->failed)) {
        map_worker_close(worker);
        if (start)
            map_worker_dispose(&start->initial);
        return NULL;
    }
    return worker;

destroy_ready:
    sem_destroy(&worker->ready);
destroy_wake:
    sem_destroy(&worker->wake);
fail:
    free(worker);
    return NULL;
}

void map_worker_close(MapWorker *worker) {
    if (!worker)
        return;
    atomic_store(&worker->stop, true);
    sem_post(&worker->wake);
    pthread_join(worker->thread, NULL);
    discard(&worker->completions);
    discard(&worker->submissions);
    free(worker->pending);
    free(worker->staged);
    sem_destroy(&worker->ready);
    sem_destroy(&worker->wake);
    free(worker);
}

bool map_worker_send(MapWorker *worker, const Messages *messages) {
    if (!worker || !worker->source || !worker->source->receive || worker->staged || !messages)
        return false;
    int count = messages_batch_count((MessageSpan){messages->data, messages->size}, MESSAGE_RAW);
    if (count <= 0 || (size_t)count != messages->count)
        return false;
    worker->staged = malloc(sizeof *messages);
    if (!worker->staged)
        return false;
    *worker->staged = *messages;
    return true;
}

MessageQueue *map_worker_inbox(MapWorker *worker) {
    return worker ? &worker->inbox : NULL;
}

bool map_worker_pending(const MapWorker *worker) {
    return worker && (worker->staged || worker->inbox.size || worker->in_flight);
}

static bool submit(MapWorker *worker, uint64_t tick, const MapRequest *requests, size_t count,
                   bool stream) {
    if (!tick || (worker->last_submission && tick != worker->last_submission + 1) ||
        (count && !requests) || count > (SIZE_MAX - sizeof(Packet)) / sizeof *requests ||
        atomic_load(&worker->failed))
        return false;
    for (size_t i = 0; i < count; ++i)
        if (requests[i].origin.x % TILE || requests[i].origin.y % TILE)
            return false;
    if (!worker->last_submission)
        worker->next_result = tick;
    // There can be only one unconsumed idle interval. A new request must
    // finish (in FIFO order, after that interval) before another can begin.
    if (!count && !worker->staged && worker->next_result > worker->last_request &&
        !worker->delayed) {
        if (!worker->last_submission || worker->idle_end != worker->last_submission)
            worker->idle_begin = tick;
        worker->idle_end = tick;
        worker->last_submission = tick;
        return true;
    }
    // Bound message storage even when terrain submissions spill past the ring.
    if (worker->staged && worker->in_flight == SLOTS)
        return false;
    Packet *packet = malloc(sizeof *packet + count * sizeof *requests);
    if (!packet)
        return false;
    *packet = (Packet){.count = count, .result.tick = tick, .stream = stream};
    if (count)
        memcpy(packet->requests, requests, count * sizeof *requests);
    if (worker->staged) {
        packet->mail = worker->staged;
        worker->staged = NULL;
        packet->sent = true;
        ++worker->in_flight;
    }
    if (count || packet->mail)
        worker->last_request = tick;
    worker->last_submission = tick;
    enqueue(&worker->submissions, packet);
    flush(&worker->submissions, &worker->wake);
    return true;
}

bool map_worker_submit(MapWorker *worker, uint64_t tick, const MapRequest *requests, size_t count) {
    return submit(worker, tick, requests, count, false);
}

bool map_worker_stream(MapWorker *worker, uint64_t tick, const MapRequest *requests, size_t count) {
    return submit(worker, tick, requests, count, true);
}

bool map_worker_receive(MapWorker *worker, bool wait, MapBatch *batch) {
    *batch = (MapBatch){0};
    flush(&worker->submissions, &worker->wake);
    if (atomic_load(&worker->failed))
        return false;
    if (!worker->next_result || worker->next_result > worker->last_submission)
        return true;
    if (worker->next_result >= worker->idle_begin && worker->next_result <= worker->idle_end) {
        batch->tick = worker->next_result++;
        return true;
    }
    if (wait) {
        if (!wait_for(&worker->ready))
            return false;
    } else if (sem_trywait(&worker->ready)) {
        return errno == EAGAIN || errno == EINTR;
    }
    Packet *packet = take(&worker->completions);
    if (!packet)
        return false;
    atomic_fetch_sub(&worker->queued_bytes, packet->bytes);
    if (packet->mail) {
        MessageSpan reply = {packet->mail->data, packet->mail->size};
        if (!messages_append(&worker->inbox, reply, MESSAGE_RAW)) {
            free_packet(packet);
            return false;
        }
        free(packet->mail);
    }
    if (packet->sent)
        --worker->in_flight;
    *batch = packet->result;
    worker->delayed = packet->delayed;
    worker->next_result = batch->tick + 1;
    free(packet);
    sem_post(&worker->wake);
    return true;
}

void map_worker_install(World *w, MapStart *start, bool initial) {
    MapBatch *batch = &start->initial;
    for (size_t i = 0; i < batch->count; ++i) {
        MapChunk *chunk = batch->chunks[i];
        Origin o = chunk->origin;
        if ((unsigned)o.x >= ROOM_W || (unsigned)o.y >= ROOM_H)
            continue;
        int t = sim_tile(o.x, o.y);
        if (!sim_marked(&start->loaded, t))
            continue;
        if (w->activity.mode != RESIDENT) {
            w->pending_props[t] = chunk->props;
            chunk->props = NULL;
        }
        if (initial) {
            memcpy(w->cells[t], chunk->cells, sizeof chunk->cells);
            if (memcmp(chunk->wall, w->wall.pages[0], sizeof chunk->wall))
                memcpy(art_edit(&w->wall, t), chunk->wall, sizeof chunk->wall);
        }
    }
    map_worker_dispose(batch);
}

bool map_worker_resident(World *w, bool station) {
    MapStart start = {.source = map_source(w->textures), .station = station};
    if (!start.source)
        return true;
    sim_include(&start.loaded,
                station ? sim_rect(0, 0, STATION_W, STATION_H) : (TileRect){0, 0, COLS, ROWS});
    MapWorker *worker = map_worker_open(w->seeds.map, ON_DEMAND, &start);
    if (!worker)
        return false;
    map_worker_install(w, &start, true);
    map_worker_close(worker);
    return true;
}
