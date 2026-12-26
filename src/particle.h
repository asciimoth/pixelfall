#ifndef PIXELFALL_PARTICLE_H
#define PIXELFALL_PARTICLE_H

#include "sim.h"

enum { DROPS = 16384 };
typedef struct {
    uint64_t id;
    int x, y, vx, vy;               // position in cells, velocity in cells per tick
    uint8_t material, retries, age; // Active grid age pauses during flight.
} Drop;
typedef struct {
    Drop items[DROPS];
    int count;
    uint64_t next;
} Particles;

// Collision markers can behave like powder but never travel as matter.
// Check the same constraints on launch and checkpoint restore.
static inline bool particle_valid(const Materials *m, Drop d) {
    return (unsigned)d.x < ROOM_W && (unsigned)d.y < ROOM_H && d.vx >= INT8_MIN &&
           d.vx <= INT8_MAX && d.vy >= INT8_MIN && d.vy <= INT8_MAX && d.material <= m->count &&
           (material_powder(m, d.material) || material_liquid(m, d.material)) &&
           material_valid_age(&m->cells[d.material], d.age);
}

// Create one powder or liquid unit in bounds with signed 8-bit velocity per axis.
// False leaves the queue unchanged.
bool particle_spawn(World *w, Particles *p, Drop launch);
// Convert one rigid pixel to a fresh particle at rest. False leaves the queue unchanged.
bool particle_release(World *w, Particles *p, int x, int y, uint8_t material);
// Deposit new particles from first onward wherever their launch cells are open.
void particle_settle(World *w, Particles *p, int first);
// Transfer one in-bounds powder or liquid cell into the ordered queue.
// Supply an in-bounds launch position and signed 8-bit velocity in cells per tick.
// False leaves the cell in place.
bool particle_eject(World *w, Particles *p, int x, int y, Drop launch);
// Scatter loose material around a cleared crater. A full queue leaves
// remaining cells in place. Existing drops are redirected without copying.
// Supply a reach in cells up to MAX_BLAST_REACH and a deterministic seed.
void particle_blast(World *w, Particles *p, int cx, int cy, int reach, uint64_t seed);
// Move the connected patch of the same liquid or powder under final rigid coverage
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
