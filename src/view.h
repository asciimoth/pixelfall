#ifndef PIXELFALL_VIEW_H
#define PIXELFALL_VIEW_H

#include "session.h"

typedef struct View View;
typedef struct {
    const char *mode;
    int slot, active;
    uint64_t latest, verified, digest, misses, bytes_sec;
    unsigned rtt, step_us;
    bool waiting, demo;
} Stats;

// Owns SDL video, window and renderer until view_close. NULL means setup failed.
View *view_open(void);
void view_close(View *view);
int view_hourglass(void);

// Update held input and enqueue single stamps. False on queue overflow or SDL failure.
// A NULL callback disables edits during replay and connection setup.
typedef bool (*Stamp)(void *context, Input input);
bool view_poll(View *view, Input *held, Stamp stamp, void *context, bool *quit);
// True while the pointer is over a room cell, outside the toolbar and letterbox.
bool view_aiming(const View *view);
// Snapshot and stats are borrowed for this call only. False on SDL failure.
bool view_draw(View *view, const Snapshot *snapshot, Input cursor, const Stats *stats);

#endif
