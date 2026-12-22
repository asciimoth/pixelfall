#ifndef PIXELFALL_PARTICLE_H
#define PIXELFALL_PARTICLE_H

#include "sim.h"

enum { DROPS = 16384 };
typedef struct {
    uint64_t id;
    int x, y, vx, vy; // position in cells, velocity in cells per tick
    uint8_t material, retries;
} Drop;
typedef struct {
    Drop items[DROPS];
    int count;
    uint64_t next;
} Particles;

// Create one sand or liquid unit in bounds with velocity in [-8, 8] per axis.
// False leaves the queue unchanged.
bool particle_spawn(World *w, Particles *p, Drop launch);
// Transfer one in-bounds sand or liquid cell into the ordered queue.
// Supply an in-bounds launch position and velocity in cells per tick
// (up to 8 per axis). False leaves the cell in place.
bool particle_eject(World *w, Particles *p, int x, int y, Drop launch);
// Scatter loose material around a cleared crater. A full queue leaves
// remaining cells in place. Existing drops are redirected without copying.
// Supply a reach in cells up to MAX_BLAST_REACH and a deterministic seed.
void particle_blast(World *w, Particles *p, int cx, int cy, int reach, uint64_t seed);
// Move the connected patch of the same liquid or sand under final rigid coverage
// at (x,y) to nearby air. A sealed cavity queues it for retry. Borrows
// component and visited scratch. Call sim_clear_visits before the first
// displacement and after any intervening edits to cells or masks.
// False if the retry queue fills.
bool particle_displace(World *w, Particles *p, int x, int y);
// Advance only the first n (pre-step) drops, 0 <= n <= count. Borrows the
// world's visited and component scratch. Compaction preserves ID order.
void particle_step(World *w, Particles *p, int n);
uint64_t particle_digest(const Particles *p);

#endif
