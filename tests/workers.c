#include "workers.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sched.h>

typedef struct {
    pthread_t owner;
    unsigned sequence;
} Log;

typedef struct {
    WorkerJob job;
    atomic_bool started;
    Log *log;
    unsigned first, second;
} Test;

static bool record(void *context) {
    Test *test = context;
    assert(pthread_equal(pthread_self(), test->log->owner));
    unsigned n = ++test->log->sequence;
    if (!test->first)
        test->first = n;
    else
        test->second = n;
    return true;
}

static void task(void *context) {
    Test *test = context;
    atomic_store(&test->started, true);
    if (workers_call(&test->job, record, test))
        assert(workers_call(&test->job, record, test));
}

int main(void) {
    assert(!workers_open(1) && !workers_open(WORKERS_MAX + 1) && workers_count(NULL) == 1);
    Log log = {.owner = pthread_self()};
    Test serial = {.log = &log};
    workers_submit(NULL, &serial.job, task, &serial);
    workers_wait(&serial.job);
    assert(serial.first == 1 && serial.second == 2);
    workers_close(NULL);

    Workers *pool = workers_open(3);
    assert(pool && workers_count(pool) == 3);
    for (int round = 0; round < 32; ++round) {
        Test tests[4] = {0};
        log.sequence = 0;
        for (int i = 0; i < 4; ++i) {
            tests[i].log = &log;
            workers_submit(pool, &tests[i].job, task, &tests[i]);
        }
        // Both workers are waiting for the owner. Joining queued jobs in
        // reverse order requires the caller to participate to make progress.
        while (!atomic_load(&tests[1].started))
            sched_yield();
        for (int i = 3; i >= 0; --i) {
            workers_wait(&tests[i].job);
            assert(tests[i].first == log.sequence - 1 && tests[i].second == log.sequence);
        }
        assert(log.sequence == 8);
    }
    // Two jobs are already running and the third is queued. Cancellation
    // must release blocked workers without allowing any further side effects.
    Test cancelled[3] = {0};
    log.sequence = 0;
    for (int i = 0; i < 3; ++i) {
        cancelled[i].log = &log;
        workers_submit(pool, &cancelled[i].job, task, &cancelled[i]);
    }
    while (!atomic_load(&cancelled[0].started) || !atomic_load(&cancelled[1].started))
        sched_yield();
    for (int i = 2; i >= 0; --i)
        workers_discard(&cancelled[i].job);
    assert(!atomic_load(&cancelled[2].started) && !log.sequence);
    workers_close(pool);
    return 0;
}
