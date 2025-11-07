#ifndef THREADPOOL_H
#define THREADPOOL_H

#include <pthread.h>
#include <stddef.h>

typedef void (*tp_work_fn)(void *arg);

typedef struct tp_work {
    tp_work_fn fn;
    void *arg;
    struct tp_work *next;
} tp_work_t;

typedef struct thread_pool {
    pthread_t *threads;
    size_t worker_count;
    tp_work_t *head;
    tp_work_t *tail;
    pthread_mutex_t lock;
    pthread_cond_t has_work;
    int shutting_down;
} thread_pool_t;

int tp_init(thread_pool_t *pool, size_t worker_count);
void tp_submit(thread_pool_t *pool, tp_work_fn fn, void *arg);
void tp_destroy(thread_pool_t *pool);

#endif
