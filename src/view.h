#ifndef PIXELFALL_VIEW_H
#define PIXELFALL_VIEW_H

#include "stream.h"

typedef struct View View;
typedef struct {
    const char *mode;
    int slot;
    int focus; // Camera slot, -1 for a fixed station, PLAYERS for an empty replay.
    uint64_t verified, digest, bytes_sec;
    unsigned rtt, step_us, frozen, footprint;
    bool waiting, demo;
} Stats;

// Owns SDL video, window and renderer until view_close. NULL means setup failed.
View *view_open(void);
void view_close(View *view);
int view_hourglass(void);

// Update held input and enqueue single stamps. False on queue overflow or SDL failure.
// A NULL callback suspends edits and cancels held gestures until a fresh press.
typedef bool (*Stamp)(void *context, Input input);
bool view_poll(View *view, Input *held, Stamp stamp, void *context, bool *quit);
// True while a room button is down, including after a single prop placement.
bool view_holding(const View *view);
// Snapshot and stats are borrowed for this call only. False on SDL failure.
bool view_draw(View *view, const Snapshot *snapshot, Input cursor, const Stats *stats);

// Present a confirmed local cache, with pending movement and tool previews
// applied to a private display copy. Slot zero connects. Slot -1 watches a script.
bool view_stream(View *view, const StreamView *stream, const Prediction *pending, Input cursor,
                 const Stats *stats);

#endif
