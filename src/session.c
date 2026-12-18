#include "session.h"
#include "checkpoint.h"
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

static void publish(Session *s, const Frame *frame) {
    s->verified_digest = s->world.digest;
    int slot = frame->tick % (DELAY + 1);
    Snapshot *v = &s->views[slot];
    if (s->headless) {
        v->frame = *frame;
        s->verified = frame->tick;
        return;
    }
    if (s->regions) {
        regions_draw(s, v, 0);
        s->verified = frame->tick;
        return;
    }
    const Snapshot *previous = frame->tick > s->start ? &s->views[s->verified % (DELAY + 1)] : NULL;
    v->active_tiles = sim_active_tiles(&s->world);
    v->loaded_tiles = (TileSet){0};
    for (int t = 0; t < TILES; ++t)
        if (!s->world.activity.wait[t])
            sim_mark(&v->loaded_tiles, t);
    v->active_cells = s->world.active;
    // Each delayed view keeps its own stale tiles. Reuse never writes into
    // the other verified views.
    for (int i = 0; i <= DELAY; ++i)
        for (int j = 0; j < TILE_WORDS; ++j)
            s->pending[i].words[j] |= s->world.redraw.words[j];
    s->world.redraw = (TileSet){0};
    s->pending[slot] = rigid_refresh(&s->world, v->cells, &v->overlay, &s->pending[slot]);
    for (int i = 0; i < PLAYERS; ++i) {
        v->grips[i].id = rigid_grip(&s->world, i, &v->grips[i].x, &v->grips[i].y);
        KickPose pose = previous ? previous->kicks[i] : (KickPose){0};
        v->kicks[i] = session_kick(pose, frame->slots[i], s->world.players[i].facing_left);
    }
    memcpy(v->players, s->world.players, sizeof v->players);
    v->frame = *frame;
    s->verified = frame->tick;
}

void session_start(Session *s) {
    s->start = s->world.tick;
    TileSet all = {0};
    sim_include(&all, (TileRect){0, 0, COLS, ROWS});
    for (int i = 0; i <= DELAY; ++i)
        s->pending[i] = all;
    s->record.tick = 0;
    memset(s->controls, 0, sizeof s->controls);
    // A checkpoint of this view must carry the same stroke origins as the world.
    Frame completed = {.tick = s->world.tick};
    memcpy(completed.slots, s->world.previous, sizeof completed.slots);
    publish(s, &completed);
}

void session_init_room(Session *s, uint64_t seed, bool headless, LoadMode mode) {
    s->headless = headless;
    s->regions = NULL;
    sim_init_room(&s->world, seed, mode);
    session_start(s);
}

void session_init(Session *s, uint64_t seed) {
    session_init_room(s, seed, false, ON_DEMAND);
}

void session_init_headless(Session *s, uint64_t seed) {
    session_init_room(s, seed, true, ON_DEMAND);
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

Camera session_camera(const Snapshot *view, int slot) {
    // A recording from a headless host can have only remote players.
    if (slot == -1)
        for (slot = 0; slot < PLAYERS; ++slot)
            if (view->frame.slots[slot].radius)
                break;
    return session_follow((unsigned)slot < PLAYERS ? &view->players[slot] : NULL);
}

Camera session_follow(const Player *p) {
    if (!p || !p->spawned)
        return (Camera){0, SURFACE_Y};
    return (Camera){p->x / SUBCELL + PLAYER_W / 2 - VIEW_W / 2,
                    p->y / SUBCELL + PLAYER_H / 2 - VIEW_H / 2};
}

bool session_input(Session *s, int slot, Input input) {
    if ((unsigned)slot >= PLAYERS || !input.radius || !frame_valid_slot(input))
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

static bool advance(Session *s, Record *record, bool host, const uint8_t hashes[TILES * 8]) {
    Frame f;
    uint8_t *data = record->bytes;
    if (data[0] > FRAME_BYTES || !frame_decode(&f, data + 1, data[0]) ||
        !(s->regions ? regions_step(s, &f, false) : sim_step(&s->world, &f, false)))
        return false;
    uint8_t *hash = data + 1 + data[0];
    if (host)
        frame_put(hash, s->world.digest, 8);
    // File replay has additional tile checks. Finish all verification before
    // publishing so a failed tick cannot replace the last good view.
    if (hashes) {
        for (int i = 0; i < TILES; ++i) {
            if (s->world.tiles[i].hash != frame_get(hashes + i * 8, 8)) {
                fprintf(stderr,
                        "First differing tile (%d,%d), material/lifetime at tick %" PRIu64 "\n",
                        i % COLS, i / COLS, s->world.tick);
                return false;
            }
        }
    }
    if (frame_get(hash, 8) != s->world.digest) {
        fprintf(stderr,
                "Digest mismatch at tick %" PRIu64 " expected %016" PRIx64 " got %016" PRIx64 "\n",
                f.tick, frame_get(hash, 8), s->world.digest);
        fprintf(stderr, "Sealed frame ");
        for (unsigned i = 1; i <= data[0]; ++i)
            fprintf(stderr, "%02x", data[i]);
        fputc('\n', stderr);
        return false;
    }
    publish(s, &f);
    return true;
}

const Record *session_seal(Session *s) {
    if (s->verified != s->world.tick || s->world.tick == UINT64_MAX)
        return NULL;
    Frame f = {.tick = s->world.tick + 1};
    for (int i = 0; i < PLAYERS; ++i) {
        Control *c = &s->controls[i];
        if (s->world.tick - c->sampled > 2)
            c->latest = (Input){0};
        f.slots[i] = c->latest;
    }
    Record *r = &s->record;
    r->tick = f.tick;
    r->bytes[0] = frame_encode(r->bytes + 1, FRAME_BYTES, &f);
    if (!r->bytes[0] || !advance(s, r, true, NULL))
        return NULL;
    // A keyboard action can interrupt a drag for one frame. Resume it only
    // if the anchor survived all players' edits and the ensuing fracture.
    for (int i = 0; i < PLAYERS; ++i) {
        Control *c = &s->controls[i];
        if (c->latest.action) {
            c->accepted = c->latest.action;
            c->latest.action = 0;
            c->latest.controls &= ~BACKGROUND_PROP;
            // Keep the brush down across retries until release or the sample timeout.
            if (c->latest.tool != PAINT && !rigid_resume_drag(&s->world, i, &c->latest))
                c->latest.tool = IDLE;
        }
    }
    return r;
}

uint8_t *session_checkpoint(const Session *s, size_t *size) {
    if (s->regions || !s->world.tick || s->verified != s->world.tick) {
        *size = 0;
        return NULL;
    }
    return checkpoint_encode(&s->world, CHECKPOINT_LIMIT, size);
}

bool session_join(Session *s, const uint8_t *data, size_t size) {
    return session_join_until(s, data, size, 0) == JOIN_VERIFIED;
}

JoinResult session_join_until(Session *s, const uint8_t *data, size_t size, uint64_t limit) {
    if (s->regions || size > CHECKPOINT_LIMIT)
        return JOIN_INVALID;
    World *staged =
        checkpoint_decode(data, size, s->world.seed, s->verified, s->world.rigid != NULL);
    if (!staged)
        return JOIN_INVALID;
    bool late = limit && staged->tick > limit;
    if (late || staged->tick == UINT64_MAX) {
        if (late)
            fprintf(stderr, "Room at tick %" PRIu64 ", past requested tick %" PRIu64 "\n",
                    staged->tick, limit);
        rigid_close(staged);
        free(staged);
        return late ? JOIN_TOO_LATE : JOIN_INVALID;
    }
    rigid_close(&s->world);
    memcpy(&s->world, staged, offsetof(World, component));
    free(staged);
    // Publish the completed frame without replaying its edits or inheriting held inputs.
    session_start(s);
    return JOIN_VERIFIED;
}

bool session_header(Session *s, FILE *file, bool write) {
    if (s->regions)
        return false;
    // Low bit selects the beam, upper bits select the deterministic load schedule.
    uint8_t scene = 2 * s->world.activity.mode + (s->world.rigid != NULL);
    uint8_t header[28] = {'P', 'F', 'R', scene};
    frame_put(header + 4, sim_fingerprint(), 8);
    frame_put(header + 12, s->world.seed, 8);
    frame_put(header + 20, s->world.digest, 8);
    if (write)
        return !s->world.tick && fwrite(header, 1, sizeof header, file) == sizeof header;
    uint8_t read[sizeof header];
    if (fread(read, 1, sizeof read, file) != sizeof read || memcmp(header, read, 3) ||
        read[3] / 2 > SLOW_CHUNKS || memcmp(header + 4, read + 4, 8))
        return false;
    rigid_close(&s->world);
    session_init_room(s, frame_get(read + 12, 8), s->headless, read[3] / 2);
    if ((read[3] & 1) && !session_beam(s))
        return false;
    return s->world.digest == frame_get(read + 20, 8);
}

bool session_save(const Session *s, FILE *file) {
    const Record *r = &s->record;
    if (!r->tick || r->tick != s->world.tick || s->verified != s->world.tick)
        return false;
    size_t n = r->bytes[0] + 9;
    uint8_t hashes[TILES * 8];
    for (int i = 0; i < TILES; ++i)
        frame_put(hashes + i * 8, s->world.tiles[i].hash, 8);
    return fwrite(r->bytes, 1, n, file) == n &&
           fwrite(hashes, 1, sizeof hashes, file) == sizeof hashes;
}

bool session_finish(FILE *file) {
    return fputc(0, file) != EOF && fflush(file) == 0;
}

bool session_load(Session *s, FILE *file, bool *done) {
    uint8_t hashes[TILES * 8];
    uint64_t next = s->world.tick + 1;
    Record record = {.tick = next};
    uint8_t *data = record.bytes;
    *done = false;
    if (s->verified != s->world.tick || fread(data, 1, 1, file) != 1)
        return false;
    if (!data[0]) {
        *done = fgetc(file) == EOF && !ferror(file);
        return *done;
    }
    size_t n = data[0] + 8;
    if (n >= sizeof record.bytes || fread(data + 1, 1, n, file) != n ||
        fread(hashes, 1, sizeof hashes, file) != sizeof hashes ||
        !advance(s, &record, false, hashes))
        return false;
    s->record = record;
    return true;
}
