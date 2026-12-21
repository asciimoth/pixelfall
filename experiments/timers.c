#define _POSIX_C_SOURCE 200809L
#include "timers.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

// Favor the heap baseline by omitting its cancellation index. Ties use insertion order.
typedef struct {
    uint64_t due, order;
} Deadline;

static bool before(Deadline a, Deadline b) {
    return a.due < b.due || (a.due == b.due && a.order < b.order);
}

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static void compare(unsigned count, unsigned period, unsigned ticks) {
    Timers t = {0};
    Deadline heap[TIMER_LIMIT + 1];
    uint64_t serial = count, fired = 0;
    for (unsigned i = 1; i <= count; ++i) {
        heap[i] = (Deadline){period, i};
        if (!timers_add(&t, period, period, i))
            exit(EXIT_FAILURE);
    }
    double start = now();
    for (unsigned tick = 1; tick <= ticks; ++tick) {
        if (!timers_prepare(&t, tick))
            continue;
        bool final;
        uint64_t id;
        while (timers_pop(&t, &id, &final))
            ++fired;
    }
    double middle = now();
    for (unsigned tick = 1; tick <= ticks; ++tick)
        while (count && heap[1].due <= tick) {
            Deadline d = {tick + period, ++serial};
            unsigned i = 1;
            while (2 * i <= count) {
                unsigned child = 2 * i;
                if (child < count && before(heap[child + 1], heap[child]))
                    ++child;
                if (!before(heap[child], d))
                    break;
                heap[i] = heap[child];
                i = child;
            }
            heap[i] = d;
        }
    double end = now();
    if (serial - count != fired)
        exit(EXIT_FAILURE);
    printf("%u every %u, %u ticks, %.0f firings: wheel %.2f heap %.2f ns/tick\n", count, period,
           ticks, (double)fired, (middle - start) * 1e9 / ticks, (end - middle) * 1e9 / ticks);
    timers_close(&t);
}

int main(void) {
    compare(0, 1, 10000000);
    compare(50000, 20000000, 10000000);
    compare(1, 5, 10000000);
    compare(10000, 5, 2000);
    compare(10000, 300, 120000);
    return 0;
}
