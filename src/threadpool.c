#include "threadpool.h"

#include <stdio.h>
#include <stdlib.h>

static tp_work_t *tp_pop_work_locked(thread_pool_t *pool) {
    tp_work_t *job = pool->head;
    if (!job) {
        return NULL;
    }
    pool->head = job->next;
    if (!pool->head) {
        pool->tail = NULL;
    }
    job->next = NULL;
    return job;
}

static void tp_flush_queue(thread_pool_t *pool) {
    tp_work_t *job = pool->head;
    pool->head = pool->tail = NULL;
    while (job) {
        tp_work_t *next = job->next;
        free(job);
        job = next;
    }
}

static void *tp_worker(void *arg) {
    thread_pool_t *pool = (thread_pool_t *)arg;
    for (;;) {
        pthread_mutex_lock(&pool->lock);
        while (!pool->shutting_down && pool->head == NULL) {
            pthread_cond_wait(&pool->has_work, &pool->lock);
        }
        if (pool->shutting_down && pool->head == NULL) {
            pthread_mutex_unlock(&pool->lock);
            break;
        }
        tp_work_t *job = tp_pop_work_locked(pool);
        pthread_mutex_unlock(&pool->lock);
        if (!job) {
            continue;
        }
        job->fn(job->arg);
        free(job);
    }
    return NULL;
}

int tp_init(thread_pool_t *pool, size_t worker_count) {
    if (!pool || worker_count == 0) {
        return -1;
    }
    pool->threads = NULL;
    pool->worker_count = worker_count;
    pool->head = pool->tail = NULL;
    pool->shutting_down = 0;

    if (pthread_mutex_init(&pool->lock, NULL) != 0) {
        return -1;
    }
    if (pthread_cond_init(&pool->has_work, NULL) != 0) {
        pthread_mutex_destroy(&pool->lock);
        return -1;
    }

    pool->threads = calloc(worker_count, sizeof(pthread_t));
    if (!pool->threads) {
        pthread_cond_destroy(&pool->has_work);
        pthread_mutex_destroy(&pool->lock);
        return -1;
    }

    for (size_t i = 0; i < worker_count; ++i) {
        if (pthread_create(&pool->threads[i], NULL, tp_worker, pool) != 0) {
            fprintf(stderr, "pthread_create failed\n");
            pool->shutting_down = 1;
            pthread_cond_broadcast(&pool->has_work);
            for (size_t j = 0; j < i; ++j) {
                pthread_join(pool->threads[j], NULL);
            }
            free(pool->threads);
            pool->threads = NULL;
            pthread_cond_destroy(&pool->has_work);
            pthread_mutex_destroy(&pool->lock);
            return -1;
        }
    }

    return 0;
}

void tp_submit(thread_pool_t *pool, tp_work_fn fn, void *arg) {
    if (!pool || !fn) {
        return;
    }
    tp_work_t *job = malloc(sizeof(*job));
    if (!job) {
        return;
    }
    job->fn = fn;
    job->arg = arg;
    job->next = NULL;

    pthread_mutex_lock(&pool->lock);
    if (pool->shutting_down) {
        pthread_mutex_unlock(&pool->lock);
        free(job);
        return;
    }
    if (pool->tail) {
        pool->tail->next = job;
        pool->tail = job;
    } else {
        pool->head = pool->tail = job;
    }
    pthread_cond_signal(&pool->has_work);
    pthread_mutex_unlock(&pool->lock);
}

void tp_destroy(thread_pool_t *pool) {
    if (!pool) return;

    pthread_mutex_lock(&pool->lock);
    pool->shutting_down = 1;
    pthread_cond_broadcast(&pool->has_work);
    pthread_mutex_unlock(&pool->lock);

    if (pool->threads) {
        for (size_t i = 0; i < pool->worker_count; ++i) {
            pthread_join(pool->threads[i], NULL);
        }
        free(pool->threads);
        pool->threads = NULL;
    }

    pthread_mutex_lock(&pool->lock);
    tp_flush_queue(pool);
    pthread_mutex_unlock(&pool->lock);

    pthread_cond_destroy(&pool->has_work);
    pthread_mutex_destroy(&pool->lock);
}
