#ifndef PIXELFALL_SESSION_H
#define PIXELFALL_SESSION_H

#include "sim.h"
#include <stdio.h>

enum { HISTORY = 600, DELAY = 2, RECORD_BYTES = 1 + FRAME_BYTES + 8, PROTOCOL = 2 };
#define ROOM_SEED UINT64_C(57017)

// A length-prefixed frame followed by its expected post-step digest.
typedef struct {
    uint64_t tick;
    uint8_t bytes[RECORD_BYTES];
} Record;

typedef struct {
    Grid cells;
    Player players[PLAYERS];
    Frame frame;
} Snapshot;

typedef struct {
    Input latest;
    uint64_t sampled;
    uint32_t accepted;
} Control;

// Heap allocate. History slots are immutable until overwritten after HISTORY ticks.
// Only verified snapshots are published, including the initial tick.
typedef struct {
    World world;
    Snapshot views[DELAY + 1];
    Record records[HISTORY];
    Control controls[PLAYERS];
    uint64_t latest, verified, start, initial;
} Session;

void session_init(Session *s, uint64_t seed);
// Publish an independently validated join snapshot from s->world.
void session_start(Session *s);
// Supply a valid sample at the host, with sequential action IDs per connection.
// False for an invalid sample or out-of-order action. Retries update movement only.
bool session_input(Session *s, int slot, Input input);
// Seal, decode and apply one tick locally. Returns NULL on failure.
const Record *session_seal(Session *s);
// Validate one complete incoming record. False for a conflict or expired history.
bool session_receive(Session *s, const uint8_t *data, size_t size);
const Record *session_find(const Session *s, uint64_t tick);
// Apply the next buffered record. On failure the session must stop.
bool session_advance(Session *s);
// Borrow until the next step. Estimate may run ahead between packets, but the
// view always stops at the latest verified tick.
const Snapshot *session_view(const Session *s, uint64_t estimate);

// Caller owns the stream. Pass write=true for capture, false for playback.
// Header requires a fresh session. End a capture with session_finish.
bool session_header(Session *s, FILE *file, bool write);
bool session_save(const Session *s, FILE *file);
bool session_finish(FILE *file);
// Advance one recorded tick or report a clean end through done.
bool session_load(Session *s, FILE *file, bool *done);

#endif
