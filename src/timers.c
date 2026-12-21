#include "timers.h"
#include <stdlib.h>

typedef struct TimerEntry {
    uint64_t id, due;
    uint32_t period;
    int callback;
    unsigned prev, next, bucket;
} TimerEntry;

static void append(Timers *t, unsigned i, unsigned bucket) {
    TimerEntry *e = &t->entries[i];
    TimerBucket *b = &t->buckets[bucket];
    e->bucket = bucket;
    e->prev = b->last;
    e->next = 0;
    if (b->last)
        t->entries[b->last].next = i;
    else
        b->first = i;
    b->last = i;
    if (!b->earliest || e->due < b->earliest)
        b->earliest = e->due;
}

static void detach(Timers *t, unsigned i) {
    TimerEntry *e = &t->entries[i];
    TimerBucket *b = &t->buckets[e->bucket];
    if (e->prev)
        t->entries[e->prev].next = e->next;
    else
        b->first = e->next;
    if (e->next)
        t->entries[e->next].prev = e->prev;
    else
        b->last = e->prev;
    // A cancelled minimum can cause one early visit. Never scan here.
}

static void recycle(Timers *t, unsigned i) {
    t->entries[i] = (TimerEntry){.next = t->available};
    t->available = i;
    // Restart allocation in canonical slot order after draining. Only the
    // serial needs to survive a checkpoint, regardless of cancellation order.
    if (!--t->count)
        t->used = t->available = 0;
}

uint64_t timers_add(Timers *t, uint64_t due, uint32_t period, int callback) {
    if (!due || callback <= 0 || t->serial >= TIMER_SERIAL_MAX)
        return 0;
    if (!t->available && t->used == t->capacity) {
        if (t->capacity == TIMER_LIMIT)
            return 0;
        unsigned n = t->capacity ? 2 * t->capacity + 1 : 15;
        _Static_assert(TIMER_LIMIT + 1 <= SIZE_MAX / sizeof(TimerEntry), "bounded timer pool");
        TimerEntry *entries = realloc(t->entries, (n + 1) * sizeof *entries);
        if (!entries)
            return 0;
        t->entries = entries;
        t->capacity = n;
    }
    unsigned i;
    if (t->available) {
        i = t->available;
        t->available = t->entries[i].next;
    } else
        i = ++t->used;
    uint64_t id = (++t->serial << 16) | i;
    t->entries[i] = (TimerEntry){.id = id, .due = due, .period = period, .callback = callback};
    ++t->count;
    append(t, i, due % TIMER_BUCKETS);
    return id;
}

int timers_cancel(Timers *t, uint64_t id) {
    unsigned i = id & TIMER_LIMIT;
    if (!i || i > t->used || t->entries[i].id != id)
        return 0;
    int callback = t->entries[i].callback;
    detach(t, i);
    recycle(t, i);
    return callback;
}

bool timers_prepare(Timers *t, uint64_t tick) {
    TimerBucket *b = &t->buckets[tick % TIMER_BUCKETS];
    if (!b->first || b->earliest > tick)
        return false;
    b->earliest = 0;
    for (unsigned i = b->first, next; i; i = next) {
        TimerEntry *e = &t->entries[i];
        next = e->next;
        if (e->due == tick) {
            detach(t, i);
            append(t, i, TIMER_BUCKETS);
        } else if (!b->earliest || e->due < b->earliest)
            b->earliest = e->due;
    }
    return t->buckets[TIMER_BUCKETS].first != 0;
}

int timers_pop(Timers *t, uint64_t *id, bool *final) {
    unsigned i = t->buckets[TIMER_BUCKETS].first;
    if (!i)
        return 0;
    TimerEntry *e = &t->entries[i];
    int callback = e->callback;
    *id = e->id;
    detach(t, i);
    *final = !e->period || e->due > UINT64_MAX - e->period;
    if (*final)
        recycle(t, i);
    else {
        e->due += e->period;
        append(t, i, e->due % TIMER_BUCKETS);
    }
    return callback;
}

void timers_close(Timers *t) {
    free(t->entries);
    *t = (Timers){0};
}
