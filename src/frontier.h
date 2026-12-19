#ifndef PIXELFALL_FRONTIER_H
#define PIXELFALL_FRONTIER_H

#include "session.h"

// Enable signed world input on a fresh playable session. The session owns
// its sleeping chunks and extra simulation grids until frontier_close.
bool frontier_open(Session *s);
void frontier_close(Session *s);
// Step one decoded frame. On allocation or simulation failure stop and close.
// Poll through the current tick in live play. Replay consumes exactly the recorded batches.
bool frontier_step(Session *s, const Frame *frame, uint64_t through, bool poll);
// Borrow the grid and latest published view for a slot until the next tick.
World *frontier_world(const Session *s, int slot);
const Snapshot *frontier_view(const Session *s, int slot);
// Resume a surviving grip in world coordinates, including across a partition.
bool frontier_resume_drag(const Session *s, int slot, Input *input);
// Publish the extra grids after verification, alongside the main view ring.
void frontier_publish(Session *s, Snapshot *host);

#endif
