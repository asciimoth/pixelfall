#ifndef PIXELFALL_TIMERS_H
#define PIXELFALL_TIMERS_H

#include <stdbool.h>
#include <stdint.h>

enum { TIMER_BUCKETS = 1024, TIMER_LIMIT = 65535 };
// IDs pack a 37-bit serial and 16-bit slot into an exact Lua number.
#define TIMER_SERIAL_MAX ((UINT64_C(1) << 37) - 1)

typedef struct {
    uint64_t earliest;
    unsigned first, last;
} TimerBucket;

// Zero initialize per game. The last bucket holds only this tick's ready timers.
typedef struct {
    TimerBucket buckets[TIMER_BUCKETS + 1];
    struct TimerEntry *entries;
    unsigned capacity, used, available, count;
    uint64_t serial;
} Timers;

// Schedule a positive deadline, in ticks. Period zero selects a one-shot.
// Return a positive, Lua-exact ID, or zero on allocation or range failure.
// The caller owns the positive callback reference until cancellation or final firing.
uint64_t timers_add(Timers *timers, uint64_t due, uint32_t period, int callback);
// Return the removed callback reference, or zero for a stale ID.
int timers_cancel(Timers *timers, uint64_t id);
// Call once per consecutive tick, then drain with timers_pop before advancing.
// Callbacks may cancel any timer and schedule new timers for future ticks.
bool timers_prepare(Timers *timers, uint64_t tick);
// Return zero if drained. Reschedule repeats before returning their callback.
// Set final on one-shots and when another period would overflow.
int timers_pop(Timers *timers, uint64_t *id, bool *final);
// Release storage after closing the callback owner.
void timers_close(Timers *timers);

#endif
