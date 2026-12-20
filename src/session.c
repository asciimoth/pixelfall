#include "session.h"
#include "checkpoint.h"
#include "frontier.h"
#include "regions.h"
#include "rigid.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

KickPose session_kick(KickPose previous, Input input, bool facing_left) {
    if (input.tool == KICK)
        return (KickPose){KICK_POSE_TICKS, facing_left};
    if (previous.ticks_left <= 1)
        return (KickPose){0};
    --previous.ticks_left;
    return previous;
}

void session_capture(const World *w, Snapshot *v, const Snapshot *previous, TileSet *pending) {
    v->origin = w->origin;
    v->neighbor_count = 0;
    v->active_tiles = sim_active_tiles(w);
    v->loaded_tiles = (TileSet){0};
    for (int t = 0; t < TILES; ++t)
        if (!w->activity.wait[t])
            sim_mark(&v->loaded_tiles, t);
    v->active_cells = w->active;
    *pending = rigid_refresh(w, v->cells, &v->overlay, pending);
    v->frame.tick = w->tick;
    memcpy(v->frame.slots, w->previous, sizeof w->previous);
    for (int i = 0; i < PLAYERS; ++i) {
        v->grips[i] = rigid_grip(w, i);
        KickPose pose = previous ? previous->kicks[i] : (KickPose){0};
        v->kicks[i] = w->players[i].spawned
                          ? session_kick(pose, v->frame.slots[i], w->players[i].facing_left)
                          : (KickPose){0};
    }
    memcpy(v->players, w->players, sizeof v->players);
}

static void publish(Session *s, const Input slots[PLAYERS]) {
    uint64_t tick = s->world.tick;
    int slot = tick % (DELAY + 1);
    Snapshot *v = &s->views[slot];
    if (s->headless) {
        v->frame.tick = tick;
        for (int i = 0; i < PLAYERS; ++i)
            v->frame.slots[i] = slots[i].tool == DESPAWN ? (Input){0} : slots[i];
    } else if (s->regions) {
        regions_draw(s, v, 0);
    } else {
        const Snapshot *previous = NULL;
        if (tick == s->start) {
            TileSet all = {0};
            sim_include(&all, (TileRect){0, 0, COLS, ROWS});
            for (int i = 0; i <= DELAY; ++i)
                s->pending[i] = all;
        } else {
            previous = &s->views[s->verified % (DELAY + 1)];
            // Each delayed view keeps its own stale tiles. Reuse never writes into
            // the other verified views.
            for (int i = 0; i <= DELAY; ++i)
                for (int j = 0; j < TILE_WORDS; ++j)
                    s->pending[i].words[j] |= s->world.redraw.words[j];
        }
        s->world.redraw = (TileSet){0};
        session_capture(&s->world, v, previous, &s->pending[slot]);
        if (s->frontier)
            frontier_publish(s, v);
    }
    s->verified = tick;
}

void session_start(Session *s) {
    s->start = s->world.tick;
    memset(s->controls, 0, sizeof s->controls);
    // A checkpoint of this view must carry the same stroke origins as the world.
    publish(s, s->world.previous);
}

void session_close(Session *s) {
    frontier_close(s);
    regions_close(s);
    sim_close(&s->world);
}

bool session_init_room(Session *s, uint64_t seed, bool headless, LoadMode mode, bool hash_state) {
    for (int i = 0; i <= DELAY; ++i)
        art_reset(&s->views[i].overlay.texel);
    s->headless = headless;
    s->poll_map = false;
    s->frontier = NULL;
    s->regions = NULL;
    if (!sim_init_room(&s->world, seed, mode, hash_state))
        return false;
    session_start(s);
    return true;
}

bool session_init(Session *s, uint64_t seed) {
    return session_init_room(s, seed, false, ON_DEMAND, true);
}

bool session_init_headless(Session *s, uint64_t seed) {
    return session_init_room(s, seed, true, ON_DEMAND, true);
}

bool session_beam(Session *s) {
    World *w = &s->world;
    if (s->regions || w->tick || !rigid_open(w))
        return false;
    for (int y = SURFACE_Y + 71; y < SURFACE_Y + 84; ++y)
        for (int x = 465; x < 600; ++x)
            sim_write(w, x, y, WATER);
    for (int y = SURFACE_Y + 38; y < SURFACE_Y + 44; ++y)
        for (int x = 480; x < 486; ++x) {
            sim_write(w, x, y, ROCK);
            sim_write(w, x + 98, y, ROCK);
        }
    if (!rigid_add(w, 480, SURFACE_Y + 28, 104, 10, 0, 0)) {
        rigid_close(w);
        return false;
    }
    session_start(s);
    return true;
}

bool session_beam_demo(Session *s) {
    uint64_t tick = s->world.tick + 1;
    for (int slot = 0; slot < 2; ++slot) {
        Input in = {.radius = 4, .controls = MOVE_DOWN | HIDE_CURSOR};
        if (tick == 2)
            in = (Input){slot ? 380 : 260, SURFACE_Y + 127, CUT, 4, 1, MOVE_DOWN};
        if (!slot && tick == 75)
            in = (Input){507, SURFACE_Y + 33, IGNITE, 4, 2, MOVE_DOWN};
        if (!slot && tick == 80)
            in = (Input){536, SURFACE_Y + 31, CUT, 4, 3, MOVE_DOWN};
        if (tick == 92)
            in = (Input){slot ? 581 : 482, SURFACE_Y + 41, ERASE, 5, slot ? 2 : 4, MOVE_DOWN};
        if (!session_input(s, slot, in))
            return false;
    }
    return true;
}

const Snapshot *session_view(const Session *s, uint64_t estimate) {
    if (estimate < s->verified)
        estimate = s->verified;
    uint64_t target = estimate - s->start > DELAY ? estimate - DELAY : s->start;
    if (target > s->verified)
        target = s->verified;
    return &s->views[target % (DELAY + 1)];
}

int session_focus(const Snapshot *view, int slot) {
    // A recording from a headless host can have only remote players.
    if (slot == -1)
        for (slot = 0; slot < PLAYERS; ++slot)
            if (view->frame.slots[slot].radius && view->players[slot].spawned)
                break;
    return slot;
}

Camera session_camera(const Snapshot *view, int slot) {
    slot = session_focus(view, slot);
    return session_follow((unsigned)slot < PLAYERS ? &view->players[slot] : NULL);
}

Camera session_follow(const Player *p) {
    if (!p || !p->spawned)
        return (Camera){0, SURFACE_Y};
    return (Camera){p->x / SUBCELL + PLAYER_W / 2 - VIEW_W / 2,
                    p->y / SUBCELL + PLAYER_H / 2 - VIEW_H / 2};
}

static Minimap map_layer(const Frame *frame, const Player players[PLAYERS], TileSet active,
                         TileSet loaded) {
    Minimap map = {.active = active, .loaded = loaded};
    for (int i = 0; i < PLAYERS; ++i) {
        if (!frame->slots[i].radius || !players[i].spawned)
            continue;
        map.slots |= 1u << i;
        map.centers[i] =
            (Origin){players[i].x / SUBCELL + PLAYER_W / 2, players[i].y / SUBCELL + PLAYER_H / 2};
    }
    return map;
}

void session_add_neighbor(Snapshot *host, const Snapshot *v) {
    Minimap map = map_layer(&v->frame, v->players, v->active_tiles, v->loaded_tiles);
    host->neighbors[host->neighbor_count++] = (MapLayer){v->origin, map};
}

static void project(Minimap *chart, const Minimap *layer, int64_t dx, int64_t dy) {
    // Include centers up to half a viewport beyond the chart for clipped outlines.
    if (dx < -ROOM_W - VIEW_MAX_W / 2 || dx > ROOM_W + VIEW_MAX_W / 2 ||
        dy < -ROOM_H - VIEW_MAX_H / 2 || dy > ROOM_H + VIEW_MAX_H / 2)
        return;
    for (int i = 0; i < PLAYERS; ++i) {
        if (!(layer->slots & (1u << i)))
            continue;
        chart->slots |= 1u << i;
        chart->centers[i] = (Origin){layer->centers[i].x + dx, layer->centers[i].y + dy};
    }
    for (int word = 0; word < TILE_WORDS; ++word) {
        WorkSet installed = layer->loaded.words[word];
        while (installed) {
            int t = 64 * word + work_pop(&installed);
            int x = t % COLS + dx / TILE, y = t / COLS + dy / TILE;
            if ((unsigned)x >= COLS || (unsigned)y >= ROWS)
                continue;
            sim_mark(&chart->loaded, y * COLS + x);
            if (sim_marked(&layer->active, t))
                sim_mark(&chart->active, y * COLS + x);
        }
    }
}

Minimap session_local_map(const Frame *frame, const Player players[PLAYERS], TileSet active,
                          TileSet loaded, Camera chart) {
    Minimap map = {0}, layer = map_layer(frame, players, active, loaded);
    project(&map, &layer, -chart.left, -chart.top);
    return map;
}

Minimap session_minimap(const Snapshot *v, Camera chart) {
    Minimap map = session_local_map(&v->frame, v->players, v->active_tiles, v->loaded_tiles, chart);
    for (int i = 0; i < v->neighbor_count; ++i) {
        const MapLayer *layer = &v->neighbors[i];
        project(&map, &layer->map, (int64_t)layer->origin.x - v->origin.x - chart.left,
                (int64_t)layer->origin.y - v->origin.y - chart.top);
    }
    return map;
}

bool session_input(Session *s, int slot, Input input) {
    if ((unsigned)slot >= PLAYERS || !input.radius ||
        !(s->frontier ? frame_valid_slot(input) : frame_local_slot(input)))
        return false;
    Control *c = &s->controls[slot];
    if (input.action) {
        if (input.action < c->accepted || input.action < c->latest.action)
            return true;
        // A retry carries fresh movement. Keep a live drag at its last target
        // without replaying the action or picking up a released piece.
        if (input.action == c->accepted) {
            input.controls &= ~BACKGROUND_PROP;
            if (c->latest.tool == DRAG || c->latest.tool == PAINT) {
                uint8_t controls = input.controls;
                input = c->latest;
                input.controls = controls;
            } else {
                input.action = 0;
                input.tool = IDLE;
            }
        } else if (input.action != c->accepted + 1)
            return false;
    }
    if (c->latest.action) {
        // Preserve the original tap location until the host seals it.
        c->latest.controls = (c->latest.controls & ~MOVEMENT) | (input.controls & MOVEMENT);
    } else {
        c->latest = input;
    }
    c->sampled = s->world.tick;
    return true;
}

void session_depart(Session *s, int slot) {
    const World *w = s->frontier ? frontier_world(s, slot) : &s->world;
    s->controls[slot] = (Control){.departing = w->players[slot].spawned};
}

static bool advance(Session *s, const Frame *frame, uint64_t map_tick, bool poll) {
    if (s->regions)
        return regions_step(s, frame, false);
    if (s->frontier)
        return frontier_step(s, frame, map_tick, poll);
    return sim_step(&s->world, frame, false);
}

enum { RECORD_BYTES = 1 + FRAME_BYTES + 8 };

static bool write_record(const Session *s, uint8_t data[RECORD_BYTES], FILE *file) {
    frame_put(data + 1 + data[0], s->world.digest, 8);
    size_t n = data[0] + 9;
    if (fwrite(data, 1, n, file) != n)
        return false;
    if (s->frontier) {
        uint8_t progress[8];
        frame_put(progress, s->world.map_tick, 8);
        if (fwrite(progress, 1, sizeof progress, file) != sizeof progress)
            return false;
    }
    uint8_t hashes[TILES * 8];
    for (int i = 0; i < TILES; ++i)
        frame_put(hashes + i * 8, s->world.tile_hashes[i], 8);
    return fwrite(hashes, 1, sizeof hashes, file) == sizeof hashes;
}

static bool seal(Session *s, uint8_t data[RECORD_BYTES]) {
    if (s->verified != s->world.tick || s->world.tick == UINT64_MAX)
        return false;
    Frame frame = {.tick = s->world.tick + 1};
    for (int i = 0; i < PLAYERS; ++i) {
        Control *c = &s->controls[i];
        if (s->world.tick - c->sampled > 2)
            c->latest = (Input){0};
        frame.slots[i] = c->departing ? (Input){.tool = DESPAWN} : c->latest;
    }
    if (data) {
        data[0] = frame_encode(data + 1, FRAME_BYTES, &frame);
        if (!data[0] || !frame_decode(&frame, data + 1, data[0]))
            return false;
    }
    if (!advance(s, &frame, frame.tick, s->poll_map))
        return false;
    publish(s, frame.slots);
    // A keyboard action can interrupt a drag for one frame. Resume it only
    // if the anchor survived all players' edits and the ensuing fracture.
    for (int i = 0; i < PLAYERS; ++i) {
        Control *c = &s->controls[i];
        // A replacement connection can already have queued its first input.
        // Apply it on the tick after removing the old avatar.
        if (c->departing) {
            c->departing = false;
            continue;
        }
        if (c->latest.action) {
            c->accepted = c->latest.action;
            c->latest.action = 0;
            c->latest.controls &= ~BACKGROUND_PROP;
            // Keep the brush down across retries until release or the sample timeout.
            if (c->latest.tool == PAINT)
                continue;
            bool held = s->frontier ? frontier_resume_drag(s, i, &c->latest)
                                    : rigid_resume_drag(&s->world, i, &c->latest);
            if (!held)
                c->latest.tool = IDLE;
        }
    }
    return true;
}

bool session_seal(Session *s) {
    return seal(s, NULL);
}

bool session_record(Session *s, FILE *file) {
    uint8_t data[RECORD_BYTES];
    return file && s->world.hash_state && !s->regions && seal(s, data) &&
           write_record(s, data, file);
}

uint8_t *session_checkpoint(const Session *s, size_t *size) {
    if (s->regions || s->frontier || !s->world.tick || s->verified != s->world.tick) {
        *size = 0;
        return NULL;
    }
    return checkpoint_encode(&s->world, CHECKPOINT_LIMIT, size);
}

bool session_join(Session *s, const uint8_t *data, size_t size) {
    if (s->regions || s->frontier || size > CHECKPOINT_LIMIT)
        return false;
    World *staged =
        checkpoint_decode(data, size, s->world.seed, s->verified, s->world.rigid != NULL);
    if (!staged)
        return false;
    if (staged->tick == UINT64_MAX) {
        sim_close(staged);
        free(staged);
        return false;
    }
    sim_close(&s->world);
    memcpy(&s->world, staged, offsetof(World, wall));
    art_clone(&s->world.wall, &staged->wall);
    free(staged);
    // Publish the completed frame without replaying its edits or inheriting held inputs.
    session_start(s);
    return true;
}

bool session_header(Session *s, FILE *file, bool write) {
    if (s->regions)
        return false;
    uint8_t header[28];
    if (write) {
        if (!s->world.hash_state || s->world.tick)
            return false;
        memcpy(header, "PFR", 3);
        // Bit 7 selects signed world coordinates, bit 0 the beam, bits 1-6 the load schedule.
        header[3] = 2 * s->world.activity.mode + (s->world.rigid != NULL) + (s->frontier ? 128 : 0);
        frame_put(header + 4, sim_fingerprint(), 8);
        frame_put(header + 12, s->world.seed, 8);
        frame_put(header + 20, s->world.digest, 8);
        return fwrite(header, 1, sizeof header, file) == sizeof header;
    }
    if (fread(header, 1, sizeof header, file) != sizeof header || memcmp(header, "PFR", 3) ||
        (header[3] & 127) / 2 > SLOW_CHUNKS || frame_get(header + 4, 8) != sim_fingerprint())
        return false;
    session_close(s);
    if (!session_init_room(s, frame_get(header + 12, 8), s->headless, (header[3] & 127) / 2, true))
        return false;
    if ((header[3] & 1) && !session_beam(s))
        return false;
    if ((header[3] & 128) && !frontier_open(s))
        return false;
    return s->world.digest == frame_get(header + 20, 8);
}

bool session_finish(FILE *file) {
    return fputc(0, file) != EOF && fflush(file) == 0;
}

bool session_load(Session *s, FILE *file, bool *done) {
    uint8_t hashes[TILES * 8];
    uint64_t next = s->world.tick + 1;
    uint8_t data[RECORD_BYTES];
    *done = false;
    if (!s->world.hash_state || s->verified != s->world.tick || fread(data, 1, 1, file) != 1)
        return false;
    if (!data[0]) {
        *done = fgetc(file) == EOF && !ferror(file);
        return *done;
    }
    size_t frame_size = data[0], n = frame_size + 8;
    if (frame_size > FRAME_BYTES || fread(data + 1, 1, n, file) != n)
        return false;
    uint64_t map_tick = next;
    if (s->frontier) {
        uint8_t progress[8];
        if (fread(progress, 1, sizeof progress, file) != sizeof progress)
            return false;
        map_tick = frame_get(progress, 8);
        if (map_tick < s->world.map_tick || map_tick > next)
            return false;
    }
    Frame frame;
    if (fread(hashes, 1, sizeof hashes, file) != sizeof hashes ||
        !frame_decode(&frame, data + 1, frame_size) || frame.tick != next ||
        !advance(s, &frame, map_tick, false))
        return false;
    for (int i = 0; i < TILES; ++i) {
        if (s->world.tile_hashes[i] != frame_get(hashes + i * 8, 8)) {
            fprintf(stderr, "First differing tile (%d,%d), material/lifetime at tick %" PRIu64 "\n",
                    i % COLS, i / COLS, frame.tick);
            return false;
        }
    }
    uint64_t expected = frame_get(data + 1 + frame_size, 8);
    if (expected != s->world.digest) {
        fprintf(stderr,
                "Digest mismatch at tick %" PRIu64 " expected %016" PRIx64 " got %016" PRIx64 "\n",
                frame.tick, expected, s->world.digest);
        fprintf(stderr, "Sealed frame ");
        for (size_t i = 1; i <= frame_size; ++i)
            fprintf(stderr, "%02x", data[i]);
        fputc('\n', stderr);
        return false;
    }
    publish(s, frame.slots);
    return true;
}
