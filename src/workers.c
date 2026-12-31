#define _GNU_SOURCE
#include "workers.h"

#include <pthread.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sched.h>
#endif
#include <stdlib.h>

struct Workers {
    pthread_t threads[WORKERS_MAX - 1];
    unsigned count;
    pthread_mutex_t mutex;
    pthread_cond_t ready, changed;
    WorkerJob *head, *tail;
    bool stop;
};

static void *run(void *context) {
    Workers *pool = context;
    pthread_mutex_lock(&pool->mutex);
    for (;;) {
        while (!pool->stop && !pool->head)
            pthread_cond_wait(&pool->ready, &pool->mutex);
        if (pool->stop)
            break;
        WorkerJob *job = pool->head;
        pool->head = job->next;
        if (!pool->head)
            pool->tail = NULL;
        pthread_mutex_unlock(&pool->mutex);
        job->task(job->context);
        pthread_mutex_lock(&pool->mutex);
        job->done = true;
        pthread_cond_broadcast(&pool->changed);
    }
    pthread_mutex_unlock(&pool->mutex);
    return NULL;
}

Workers *workers_open(unsigned count) {
    if (!count) {
#ifdef _WIN32
        DWORD_PTR process, system;
        int available = GetProcessAffinityMask(GetCurrentProcess(), &process, &system)
                            ? __builtin_popcountll(process)
                            : 1;
#else
        cpu_set_t cpus;
        int available = sched_getaffinity(0, sizeof cpus, &cpus) ? 1 : CPU_COUNT(&cpus);
#endif
        count = available < 5 ? available : 5;
    }
    if (count < 2 || count > WORKERS_MAX)
        return NULL;
    Workers *pool = calloc(1, sizeof *pool);
    if (!pool)
        return NULL;
    if (pthread_mutex_init(&pool->mutex, NULL))
        goto fail;
    if (pthread_cond_init(&pool->ready, NULL))
        goto destroy_mutex;
    if (pthread_cond_init(&pool->changed, NULL))
        goto destroy_ready;
    while (pool->count + 1 < count) {
        if (pthread_create(&pool->threads[pool->count], NULL, run, pool)) {
            workers_close(pool);
            return NULL;
        }
        ++pool->count;
    }
    return pool;

destroy_ready:
    pthread_cond_destroy(&pool->ready);
destroy_mutex:
    pthread_mutex_destroy(&pool->mutex);
fail:
    free(pool);
    return NULL;
}

unsigned workers_count(const Workers *pool) {
    return pool ? pool->count + 1 : 1;
}

void workers_close(Workers *pool) {
    if (!pool)
        return;
    pthread_mutex_lock(&pool->mutex);
    pool->stop = true;
    pthread_cond_broadcast(&pool->ready);
    pthread_mutex_unlock(&pool->mutex);
    for (unsigned i = 0; i < pool->count; ++i)
        pthread_join(pool->threads[i], NULL);
    pthread_cond_destroy(&pool->changed);
    pthread_cond_destroy(&pool->ready);
    pthread_mutex_destroy(&pool->mutex);
    free(pool);
}

void workers_submit(Workers *pool, WorkerJob *job, WorkerTask *task, void *context) {
    *job = (WorkerJob){.pool = pool, .task = task, .context = context};
    if (!pool) {
        task(context);
        return;
    }
    pthread_mutex_lock(&pool->mutex);
    if (pool->tail)
        pool->tail->next = job;
    else
        pool->head = job;
    pool->tail = job;
    pthread_cond_signal(&pool->ready);
    pthread_mutex_unlock(&pool->mutex);
}

bool workers_call(WorkerJob *job, WorkerCall *call, void *argument) {
    Workers *pool = job ? job->pool : NULL;
    if (!pool)
        return call(argument);
    pthread_mutex_lock(&pool->mutex);
    job->argument = argument;
    job->call = call;
    pthread_cond_broadcast(&pool->changed);
    while (job->call)
        pthread_cond_wait(&pool->changed, &pool->mutex);
    bool result = job->result;
    pthread_mutex_unlock(&pool->mutex);
    return result;
}

static void join(WorkerJob *job, bool discard) {
    Workers *pool = job->pool;
    if (!pool)
        return;
    pthread_mutex_lock(&pool->mutex);
    // Claim an unstarted job, even if earlier jobs are still running.
    WorkerJob *previous = NULL;
    for (WorkerJob *p = pool->head; p; p = p->next) {
        if (p == job) {
            if (previous)
                previous->next = p->next;
            else
                pool->head = p->next;
            if (pool->tail == p)
                pool->tail = previous;
            pthread_mutex_unlock(&pool->mutex);
            job->pool = NULL;
            if (!discard)
                job->task(job->context);
            return;
        }
        previous = p;
    }
    while (!job->done) {
        if (!job->call) {
            pthread_cond_wait(&pool->changed, &pool->mutex);
            continue;
        }
        bool result = false;
        if (!discard) {
            pthread_mutex_unlock(&pool->mutex);
            result = job->call(job->argument);
            pthread_mutex_lock(&pool->mutex);
        }
        job->result = result;
        job->call = NULL;
        pthread_cond_broadcast(&pool->changed);
    }
    pthread_mutex_unlock(&pool->mutex);
}

void workers_wait(WorkerJob *job) {
    join(job, false);
}

void workers_discard(WorkerJob *job) {
    join(job, true);
}
