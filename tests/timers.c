#include "timers.h"
#include <assert.h>
#include <stdlib.h>

int main(void) {
    Timers t = {0};
    uint64_t id;
    bool final;
    assert(!timers_add(&t, 0, 0, 1));
    uint64_t far = timers_add(&t, 2 * TIMER_BUCKETS + 1, 0, 1);
    uint64_t repeat = timers_add(&t, 1, TIMER_BUCKETS, 2);
    uint64_t last = timers_add(&t, 1, 0, 3);
    assert(timers_prepare(&t, 1));
    assert(timers_pop(&t, &id, &final) == 2 && !final && id == repeat);
    assert(timers_cancel(&t, last) == 3);
    assert(!timers_pop(&t, &id, &final));
    assert(timers_prepare(&t, TIMER_BUCKETS + 1));
    assert(timers_pop(&t, &id, &final) == 2 && !final);
    assert(timers_prepare(&t, 2 * TIMER_BUCKETS + 1));
    assert(timers_pop(&t, &id, &final) == 1 && id == far && final);
    assert(timers_cancel(&t, repeat) == 2 && !timers_cancel(&t, repeat));
    assert(!t.count);
    uint64_t period = UINT64_C(1) << 40;
    repeat = timers_add(&t, 1, period, 4);
    assert(repeat && timers_prepare(&t, 1));
    assert(timers_pop(&t, &id, &final) == 4 && !final && id == repeat);
    assert(timers_prepare(&t, period + 1));
    assert(timers_pop(&t, &id, &final) == 4 && !final && id == repeat);
    assert(timers_cancel(&t, repeat) == 4);
    for (int i = 1; i <= TIMER_LIMIT; ++i)
        assert(timers_add(&t, UINT64_MAX, 10, i));
    assert(!timers_add(&t, 1, 0, 1) && !timers_cancel(&t, far));
    assert(timers_prepare(&t, UINT64_MAX));
    for (int i = 1; i <= TIMER_LIMIT; ++i)
        assert(timers_pop(&t, &id, &final) == i && final);
    assert(!t.count && !timers_pop(&t, &id, &final));
    t.serial = TIMER_SERIAL_MAX - 1;
    assert(timers_add(&t, 1, 0, 1) && !timers_add(&t, 1, 0, 2));
    assert(timers_prepare(&t, 1));
    assert(timers_pop(&t, &id, &final) == 1 && final && id < (UINT64_C(1) << 53));
    timers_close(&t);
}
