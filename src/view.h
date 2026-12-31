#ifndef PIXELFALL_VIEW_H
#define PIXELFALL_VIEW_H

#include "game_local.h"
#include <SDL3/SDL_render.h>

typedef struct View View;
typedef struct {
    const char *mode;
    const Session *host; // Borrow live grids for local debug drawing only. NULL on clients.
    const int *widths;   // PLAYERS entries for minimap outlines, zero for the default.
    int slot;
    CameraRequest camera; // Confirmed override, independent of the viewer slot.
    int focus;            // Camera slot, -1 for a fixed station, PLAYERS for an empty replay.
    uint64_t view_seed;
    uint64_t local_tick; // Client presentation clock at HZ, independent of view arrivals.
    uint64_t verified, digest, bytes_sec;
    unsigned rtt, step_us, frozen, footprint;
    uint32_t unconfirmed; // Sent samples beyond the newest acknowledgment, even on a delayed draw.
    bool waiting, demo, hash_state;
    bool debug_render; // Fixed when selecting the snapshot, before any drawing callbacks.
} Stats;

// Open the launcher window. The renderer is borrowed until view_close.
// Returns NULL on failure.
View *view_open_launcher(SDL_Renderer **renderer);
// Attach an interactive game to the launcher window, or open a window if *view
// is NULL. On success or failure, detach or close any non-NULL *view before freeing game.
bool view_start(View **view, Game *game);
// Release the current game's presentation resources, retaining the native window.
void view_detach(View *view);
// Draw a menu without a world on invalidation. False on presentation failure.
bool view_menu(View *view);
void view_close(View *view);
// Requested world width in cells, before network confirmation.
int view_width(const View *view);

// Route input to the console or game in order. Events are read-only until a
// world has been drawn. The input queue and manifest live through the main loop.
// A quit request on entry delivers shutdown only. False on script, queue or SDL failure.
bool view_poll(View *view, GameLocal local, bool *quit);
// Snapshot and stats are borrowed for this call only. False on script or SDL failure.
bool view_draw(View *view, const Snapshot *snapshot, const Stats *stats);
// Present a confirmed cache with predicted local movement on a private copy.
// Slot zero connects. Slot -1 watches a script.
bool view_stream(View *view, const StreamView *stream, const Prediction *pending,
                 const Stats *stats);

#endif
