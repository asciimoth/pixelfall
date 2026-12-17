#include "work.h"

#include <assert.h>

int main(void) {
    assert(!work_slice(0, 0, 3));
    assert(!work_slice(UINT64_MAX, UINT64_MAX, 0));
    assert(work_slice(UINT64_MAX, 1, 64) == UINT64_MAX);

    // Duplicate requests coalesce. Sparse IDs wrap in ready order.
    WorkSet ready = 0;
    work_add(&ready, 0);
    work_add(&ready, 23);
    work_add(&ready, 23);
    work_add(&ready, 63);
    assert(work_slice(ready, 0, 3) == ready);
    WorkSet jobs = work_slice(ready, 1, 2);
    unsigned first = work_pop(&jobs);
    unsigned second = work_pop(&jobs);
    assert(first == 0 && second == 63 && !jobs);

    // A budget that doesn't divide the job count still serves every job
    // equally over a complete cycle, including after a large tick jump.
    int runs[64] = {0};
    for (int round = 0; round < 64; ++round) {
        jobs = work_slice(UINT64_MAX, round, 5);
        assert(jobs == work_slice(UINT64_MAX, UINT64_MAX - 63 + round, 5));
        for (int i = 0; i < 5; ++i) {
            assert(jobs);
            ++runs[work_pop(&jobs)];
        }
        assert(!jobs);
    }
    for (int id = 0; id < 64; ++id)
        assert(runs[id] == 5);
}
