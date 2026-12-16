#include "session.h"

#include <inttypes.h>
#include <string.h>

static void publish(Session *s, const Frame *frame) {
    Snapshot *v = &s->views[frame->tick % (DELAY + 1)];
    memcpy(v->cells, s->world.cells, sizeof v->cells);
    memcpy(v->players, s->world.players, sizeof v->players);
    v->frame = *frame;
    s->verified = frame->tick;
}

void session_start(Session *s) {
    s->latest = s->start = s->world.tick;
    memset(s->records, 0, sizeof s->records);
    memset(s->controls, 0, sizeof s->controls);
    publish(s, &(Frame){.tick = s->start});
}

void session_init(Session *s, uint64_t seed) {
    sim_init(&s->world, seed);
    s->initial = s->world.digest;
    session_start(s);
}

const Snapshot *session_view(const Session *s, uint64_t estimate) {
    if (estimate < s->latest)
        estimate = s->latest;
    uint64_t target = estimate - s->start > DELAY ? estimate - DELAY : s->start;
    if (target > s->verified)
        target = s->verified;
    return &s->views[target % (DELAY + 1)];
}

bool session_input(Session *s, int slot, Input input) {
    if ((unsigned)slot >= PLAYERS || !input.radius || !frame_valid_slot(input))
        return false;
    Control *c = &s->controls[slot];
    if (input.action) {
        if (input.action < c->accepted || input.action < c->latest.action)
            return true;
        // A sequenced retry carries current movement even after its one-shot
        // has fired. Never replay the tool while waiting for confirmation.
        if (input.action == c->accepted) {
            input.action = 0;
            input.tool = IDLE;
        } else if (input.action != c->accepted + 1)
            return false;
    }
    if (c->latest.action) {
        // Preserve the original tap location until the host seals it.
        c->latest.controls = (c->latest.controls & HIDE_CURSOR) | (input.controls & MOVEMENT);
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
    if (!unpack(&f, data, data[0] + 9) || !sim_step(&s->world, &f, false))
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
        if (c->latest.action) {
            c->accepted = c->latest.action;
            c->latest.action = 0;
            c->latest.tool = IDLE;
        }
    }
    Record *r = &s->records[f.tick % HISTORY];
    r->tick = f.tick;
    r->bytes[0] = frame_encode(r->bytes + 1, FRAME_BYTES, &f);
    if (!r->bytes[0] || !advance(s, r, true, NULL))
        return NULL;
    s->latest = f.tick;
    return r;
}

bool session_header(Session *s, FILE *file, bool write) {
    uint8_t header[28] = {'P', 'F', 'R', PROTOCOL};
    frame_put(header + 4, sim_fingerprint(), 8);
    frame_put(header + 12, s->world.seed, 8);
    frame_put(header + 20, s->world.digest, 8);
    if (write)
        return !s->world.tick && fwrite(header, 1, sizeof header, file) == sizeof header;
    uint8_t read[sizeof header];
    if (fread(read, 1, sizeof read, file) != sizeof read || memcmp(header, read, 12))
        return false;
    session_init(s, frame_get(read + 12, 8));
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
