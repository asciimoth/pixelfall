#ifndef PIXELFALL_CHECKPOINT_H
#define PIXELFALL_CHECKPOINT_H

#include "sim.h"

// Capture a completed tick after tick zero. The caller frees the returned bytes.
// On failure or if the image exceeds limit bytes, return NULL and set *size to zero.
uint8_t *checkpoint_encode(const World *w, size_t limit, size_t *size);

// Restore a trusted image from the same build at or after first_tick. Reject a
// missing solver if require_solver is set. Return NULL on failure. The caller
// owns the restored world and must call rigid_close before freeing it.
World *checkpoint_decode(const uint8_t *data, size_t size, uint64_t seed, uint64_t first_tick,
                         bool require_solver);

#endif
