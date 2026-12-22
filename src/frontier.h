#ifndef PIXELFALL_FRONTIER_H
#define PIXELFALL_FRONTIER_H

#include "session.h"

// Enable signed world input on a fresh playable session. The session owns
// its sleeping chunks and extra simulation grids until frontier_close.
bool frontier_open(Session *s);
void frontier_close(Session *s);
// Step one decoded frame. On allocation or simulation failure stop and close.
// Poll through the current tick in live play. Replay consumes exactly the recorded batches.
bool frontier_step(Session *s, Frame *frame, uint64_t through, bool poll);
// Queue an aligned chunk with no current grid owner. True includes loaded or pending chunks.
// False on allocation failure or if the tick's request budget is exhausted.
bool frontier_request_chunk(Session *s, Origin origin);
// Visit available sleeping chunks in deterministic storage order.
typedef void (*FrontierVisit)(void *context, Origin origin);
void frontier_chunks(const Session *s, FrontierVisit visit, void *context);
// Only CHUNK_READY sets the outputs. Borrow cells until the next step.
// NULL cells means the tile is filled with uniform.
typedef enum { CHUNK_MISSING, CHUNK_PENDING, CHUNK_READY } ChunkStatus;
ChunkStatus frontier_chunk(const Session *s, Origin origin, const uint8_t **cells,
                           uint8_t *uniform);
// Generated props still awaiting installation in a sleeping tile.
const MapProps *frontier_pending_props(const Session *s, int col, int row);
// Borrow the grid and latest published view for a slot until the next tick.
World *frontier_world(const Session *s, int slot);
const Snapshot *frontier_view(const Session *s, int slot);
// Select a published player grid for follow or free flight. Fall back to
// the supplied view when the requested target is unavailable.
const Snapshot *frontier_camera(const Session *s, const Snapshot *fallback, CameraRequest request);
// Resume a surviving grip in world coordinates, including across a partition.
bool frontier_resume_drag(const Session *s, int slot, Input *input);
// Publish the extra grids after verification, alongside the main view ring.
void frontier_publish(Session *s, Snapshot *host);

#endif
