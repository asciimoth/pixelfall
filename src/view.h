#ifndef PIXELFALL_VIEW_H
#define PIXELFALL_VIEW_H

#include "stream.h"

typedef struct View View;
typedef struct {
    const char *mode;
    const int *widths; // PLAYERS entries for minimap outlines, zero for the default.
    int slot;
    int focus; // Camera slot, -1 for a fixed station, PLAYERS for an empty replay.
    uint64_t view_seed;
    uint64_t verified, digest, bytes_sec;
    unsigned rtt, step_us, frozen, footprint;
    bool waiting, demo, hash_state;
} Stats;

// Owns SDL video, window and renderer until view_close. NULL means setup failed.
// Borrow the catalog and optional demand set through view_close. Add missing
// images to wanted for the next network pump. Hosts and solo viewers pass NULL.
// The window title is borrowed only during setup.
View *view_open(const char *title, const TextureCatalog *textures, TextureSet *wanted);
// GameSetTitle callback. Pass a live View as context. Returns NULL on success
// or a borrowed SDL error message on failure.
const char *view_set_title(void *context, const char *title);
void view_close(View *view);
// Requested world width in cells, before network confirmation.
int view_width(const View *view);

// Update held input and enqueue single stamps. False on queue overflow or SDL failure.
// A NULL callback suspends edits and cancels held gestures until a fresh press.
// A quit request on entry finishes the active paint stroke without polling new events.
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
