#ifndef PIXELFALL_CHECKPOINT_H
#define PIXELFALL_CHECKPOINT_H

#include "sim.h"

// Checkpoint integrity over canonical bytes, also used for script payloads.
uint64_t checkpoint_checksum(const uint8_t *data, size_t size);

// Capture a bounded world with state hashing enabled. The caller frees the bytes.
// On failure or if the image exceeds limit bytes, return NULL and set *size to zero.
uint8_t *checkpoint_encode(const World *w, size_t limit, size_t *size);

// Restore a trusted image from the same build at or after first_tick. Reject a
// missing solver if require_solver is set. Return NULL on failure. The caller
// owns the restored world and must call sim_close before freeing it. Borrow
// the original game catalog for mask validation and subsequent ticks.
World *checkpoint_decode(const uint8_t *data, size_t size, uint64_t seed, uint64_t first_tick,
                         bool require_solver, const TextureCatalog *textures);

#endif
