#ifndef PIXELFALL_WORKERS_H
#define PIXELFALL_WORKERS_H

#include <stdbool.h>

// Includes the calling thread. NULL is the serial implementation.
enum { WORKERS_MAX = 8 };
typedef struct Workers Workers;
typedef void WorkerTask(void *context);
typedef bool WorkerCall(void *argument);

// Caller-owned storage. Private fields, valid only between submit and wait.
typedef struct WorkerJob {
    Workers *pool;
    struct WorkerJob *next;
    WorkerTask *task;
    WorkerCall *call;
    void *context, *argument;
    bool done, result;
} WorkerJob;

// Request 1..WORKERS_MAX threads, or zero for automatic selection.
// Returns NULL for one thread or on failure. Close after all waits.
Workers *workers_open(unsigned count);
unsigned workers_count(const Workers *pool);
void workers_close(Workers *pool);

// Only the owner submits and waits. Keep job and context alive until wait
// returns. Independent jobs can finish in any order. The owner helps on wait.
void workers_submit(Workers *pool, WorkerJob *job, WorkerTask *task, void *context);
void workers_wait(WorkerJob *job);

// Instead of waiting normally after a failed tick, skip an unstarted job or
// drain a running job without invoking its owner callbacks. Still joins it.
void workers_discard(WorkerJob *job);

// Synchronously return the owner's result, or false if the job was discarded.
// A NULL job runs the call directly. Wait in stable order to serialize effects.
bool workers_call(WorkerJob *job, WorkerCall *call, void *argument);

#endif
