#include "session.h"
#include "player.h"
#include "regions.h"
#include "rigid.h"
#include "texture.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

static void publish(Session *s, const Frame *frame) {
    Snapshot *v = &s->views[frame->tick % (DELAY + 1)];
    if (s->regions) {
        regions_draw(s, v, frame);
        s->verified = frame->tick;
        return;
    }
    const Snapshot *previous = frame->tick > s->start ? &s->views[s->verified % (DELAY + 1)] : NULL;
    v->active_tiles = sim_active_tiles(&s->world);
    v->active_cells = s->world.active;
    memcpy(v->cells, s->world.cells, sizeof v->cells);
    rigid_draw(&s->world, v->cells, &v->overlay);
    for (int i = 0; i < PLAYERS; ++i) {
        v->grips[i].id = rigid_grip(&s->world, i, &v->grips[i].x, &v->grips[i].y);
        KickPose pose = previous ? previous->kicks[i] : (KickPose){0};
        if (frame->slots[i].tool == KICK)
            pose = (KickPose){KICK_POSE_TICKS, s->world.players[i].facing_left};
        else if (pose.ticks_left > 1)
            --pose.ticks_left;
        else
            pose = (KickPose){0};
        v->kicks[i] = pose;
    }
    memcpy(v->players, s->world.players, sizeof v->players);
    v->frame = *frame;
    s->verified = frame->tick;
}

void session_start(Session *s) {
    s->latest = s->start = s->world.tick;
    memset(s->records, 0, sizeof s->records);
    memset(s->controls, 0, sizeof s->controls);
    // A checkpoint of this view must carry the same stroke origins as the world.
    Frame completed = {.tick = s->world.tick};
    memcpy(completed.slots, s->world.previous, sizeof completed.slots);
    publish(s, &completed);
}

void session_init(Session *s, uint64_t seed) {
    s->regions = NULL;
    s->camera = 0;
    sim_init(&s->world, seed);
    s->initial = s->world.digest;
    session_start(s);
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
    s->initial = w->digest;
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
    if (estimate < s->latest)
        estimate = s->latest;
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
    if ((unsigned)slot >= PLAYERS || !view->players[slot].spawned)
        return (Camera){0, SURFACE_Y};
    const Player *p = &view->players[slot];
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

const Record *session_find(const Session *s, uint64_t tick) {
    const Record *record = &s->records[tick % HISTORY];
    return tick && record->tick == tick ? record : NULL;
}

static bool unpack(Frame *frame, const uint8_t *data, size_t size) {
    return size >= 9 && size <= RECORD_BYTES && size == (size_t)data[0] + 9 &&
           frame_decode(frame, data + 1, data[0]);
}

bool session_receive(Session *s, const uint8_t *data, size_t size) {
    Frame f;
    if (!unpack(&f, data, size))
        return false;
    if (f.tick <= s->start)
        return true;
    const Record *prior = session_find(s, f.tick);
    if (prior)
        return !memcmp(prior->bytes, data, size);
    if (f.tick <= s->world.tick)
        return true; // a redundant copy older than retained history
    if (f.tick - s->world.tick > HISTORY) {
        fprintf(stderr, "History expired. Restart the connection.\n");
        return false;
    }
    Record *record = &s->records[f.tick % HISTORY];
    record->tick = f.tick;
    memcpy(record->bytes, data, size);
    if (f.tick > s->latest)
        s->latest = f.tick;
    return true;
}

static bool advance(Session *s, Record *record, bool host, const uint8_t hashes[TILES * 8]) {
    Frame f;
    uint8_t *data = record->bytes;
    if (!unpack(&f, data, data[0] + 9) ||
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
        return false;
    }
    publish(s, &f);
    return true;
}

bool session_advance(Session *s) {
    uint64_t next = s->world.tick + 1;
    return s->verified == s->world.tick && session_find(s, next) &&
           advance(s, &s->records[next % HISTORY], false, NULL);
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
    Record *r = &s->records[f.tick % HISTORY];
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
    s->latest = f.tick;
    return r;
}

enum {
    GRID_OFFSET = 16 + PLAYERS * PLAYER_BYTES,
    ACTIVITY_OFFSET = GRID_OFFSET + CELLS,
    WALL_BITS = ACTIVITY_OFFSET + 1 + TILES,
    WALL_OFFSET = WALL_BITS + 8 * TILE_WORDS
};

// Check the complete byte stream before passing an opaque image to Box2D.
// This detects accidental corruption. It does not authenticate the host.
static uint64_t checksum(const uint8_t *data, size_t size) {
    uint64_t hash = size;
    for (size_t i = 0; i < size; i += 8)
        hash = sim_mix(hash, frame_get(data + i, size - i < 8 ? size - i : 8));
    return hash;
}

uint8_t *session_checkpoint(const Session *s, size_t *size) {
    const World *w = &s->world;
    *size = 0;
    if (s->regions || !w->tick || s->verified != w->tick)
        return NULL;
    uint8_t frame[FRAME_BYTES];
    size_t n = frame_encode(frame, sizeof frame, &session_view(s, UINT64_MAX)->frame);
    static const uint8_t plain[TILE * TILE] = {0};
    TileSet painted = {0};
    size_t base = WALL_OFFSET + 1 + n;
    for (int i = 0; i < TILES; ++i)
        if (memcmp(w->wall[i], plain, sizeof plain)) {
            sim_mark(&painted, i);
            base += sizeof plain;
        }
    size_t extra = rigid_checkpoint_size(w);
    if (!n || (w->rigid && !extra) || extra > CHECKPOINT_LIMIT - base)
        return NULL;
    uint8_t *data = malloc(base + extra);
    if (!data)
        return NULL;
    frame_put(data + 8, w->digest, 8);
    for (int i = 0; i < PLAYERS; ++i)
        player_encode(data + 16 + i * PLAYER_BYTES, PLAYER_BYTES, &w->players[i]);
    memcpy(data + GRID_OFFSET, w->cells, CELLS);
    data[ACTIVITY_OFFSET] = w->activity.limited;
    memcpy(data + ACTIVITY_OFFSET + 1, w->activity.remaining, TILES);
    for (int i = 0; i < TILE_WORDS; ++i)
        frame_put(data + WALL_BITS + i * 8, painted.words[i], 8);
    size_t offset = WALL_OFFSET;
    for (int i = 0; i < TILES; ++i)
        if (sim_marked(&painted, i)) {
            memcpy(data + offset, w->wall[i], sizeof plain);
            offset += sizeof plain;
        }
    data[offset] = n;
    memcpy(data + offset + 1, frame, n);
    if (extra && !rigid_encode(w, data + base, extra)) {
        free(data);
        return NULL;
    }
    *size = base + extra;
    frame_put(data, checksum(data + 8, *size - 8), 8);
    return data;
}

bool session_join(Session *s, const uint8_t *data, size_t size) {
    if (s->regions || size <= WALL_OFFSET || size > CHECKPOINT_LIMIT ||
        frame_get(data, 8) != checksum(data + 8, size - 8))
        return false;
    TileSet painted;
    for (int i = 0; i < TILE_WORDS; ++i)
        painted.words[i] = frame_get(data + WALL_BITS + i * 8, 8);
    if (TILES % 64 && (painted.words[TILE_WORDS - 1] >> (TILES % 64)))
        return false;
    size_t offset = WALL_OFFSET;
    for (int i = 0; i < TILES; ++i)
        if (sim_marked(&painted, i))
            offset += TILE * TILE;
    if (offset >= size)
        return false;
    Frame frame;
    size_t n = data[offset], base = offset + 1 + n;
    if (base > size || !frame_decode(&frame, data + offset + 1, n) ||
        frame.tick > UINT64_MAX - HISTORY || frame.tick < s->verified ||
        (s->world.rigid && size == base))
        return false;
    World *staged = calloc(1, sizeof *staged);
    if (!staged)
        return false;
    bool ok = false;
    for (int i = 0; i < PLAYERS; ++i)
        if (!player_decode(&staged->players[i], data + 16 + i * PLAYER_BYTES, PLAYER_BYTES))
            goto done;
    memcpy(staged->cells, data + GRID_OFFSET, CELLS);
    if (data[ACTIVITY_OFFSET] > 1)
        goto done;
    Activity area = {.limited = data[ACTIVITY_OFFSET]};
    memcpy(area.remaining, data + ACTIVITY_OFFSET + 1, TILES);
    if (!sim_resume(staged, s->world.seed, frame.tick, area) ||
        (size > base && !rigid_decode(staged, data + base, size - base)) ||
        staged->digest != frame_get(data + 8, 8))
        goto done;
    offset = WALL_OFFSET;
    for (int i = 0; i < TILES; ++i) {
        if (!sim_marked(&painted, i))
            continue;
        for (int j = 0; j < TILE * TILE; ++j) {
            uint8_t texel = data[offset++];
            if (texel && (!sim_is_solid(staged->cells[i][j]) || !texture_color(texel)))
                goto done;
            staged->wall[i][j] = texel;
        }
    }
    memcpy(staged->previous, frame.slots, sizeof staged->previous);
    rigid_close(&s->world);
    s->world = *staged;
    staged->rigid = NULL;
    // The checkpoint is already the result of this frame. Publish it once
    // for the viewer without replaying its edits or inheriting held inputs.
    session_start(s);
    ok = true;
done:
    rigid_close(staged);
    free(staged);
    return ok;
}

bool session_header(Session *s, FILE *file, bool write) {
    if (s->regions)
        return false;
    enum { GRID_RECORDING = 2, BEAM_RECORDING = 3 };
    uint8_t header[28] = {'P', 'F', 'R', s->world.rigid ? BEAM_RECORDING : GRID_RECORDING};
    frame_put(header + 4, sim_fingerprint(), 8);
    frame_put(header + 12, s->world.seed, 8);
    frame_put(header + 20, s->world.digest, 8);
    if (write)
        return !s->world.tick && fwrite(header, 1, sizeof header, file) == sizeof header;
    uint8_t read[sizeof header];
    if (fread(read, 1, sizeof read, file) != sizeof read || memcmp(header, read, 3) ||
        (read[3] != GRID_RECORDING && read[3] != BEAM_RECORDING) || memcmp(header + 4, read + 4, 8))
        return false;
    rigid_close(&s->world);
    session_init(s, frame_get(read + 12, 8));
    if (read[3] == BEAM_RECORDING && !session_beam(s))
        return false;
    return s->world.digest == frame_get(read + 20, 8);
}

bool session_save(const Session *s, FILE *file) {
    const Record *r = session_find(s, s->world.tick);
    if (!r || s->verified != s->world.tick)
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
    s->records[next % HISTORY] = record;
    s->latest = next;
    return true;
}
