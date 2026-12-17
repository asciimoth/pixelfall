#ifndef PIXELFALL_WORK_H
#define PIXELFALL_WORK_H

#include <stdint.h>

// Up to 64 recurring low-priority jobs per set. One bit per stable job ID
// coalesces repeated requests. The caller owns the set and the job data.
typedef uint64_t WorkSet;

static inline unsigned work_count(WorkSet jobs) {
    return __builtin_popcountll(jobs);
}

// Enqueue an ID in the range 0 through 63.
static inline void work_add(WorkSet *jobs, unsigned id) {
    *jobs |= UINT64_C(1) << id;
}

// Remove the lowest ID from a nonempty set and return it.
static inline unsigned work_pop(WorkSet *jobs) {
    unsigned id = __builtin_ctzll(*jobs);
    *jobs &= *jobs - 1;
    return id;
}

// Starting rank for a circular slice of a nonempty list in stable ID order.
// A restored world resumes without saving a queue or a clock.
static inline unsigned work_start(unsigned count, uint64_t round, unsigned limit) {
    return count <= limit ? 0 : (round % count) * limit % count;
}

// Select at most limit jobs from a snapshot of ready IDs.
static inline WorkSet work_slice(WorkSet ready, uint64_t round, unsigned limit) {
    unsigned count = work_count(ready);
    if (count <= limit)
        return ready;
    unsigned skip = work_start(count, round, limit);
    WorkSet tail = ready;
    for (unsigned i = 0; i < skip; ++i)
        work_pop(&tail);
    WorkSet selected = 0;
    for (unsigned i = 0; i < limit; ++i) {
        if (!tail)
            tail = ready;
        work_add(&selected, work_pop(&tail));
    }
    return selected;
}

#endif
