#define _GNU_SOURCE

#include "cache.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *key;
    char *value;
} cache_entry;

static cache_entry *entries = NULL;
static size_t capacity = 0;
static size_t count = 0;
static pthread_mutex_t cache_mutex = PTHREAD_MUTEX_INITIALIZER;

static void clear_entry(cache_entry *slot) {
    if (!slot) return;
    free(slot->key);
    free(slot->value);
    slot->key = NULL;
    slot->value = NULL;
}

static void reset_locked(void) {
    for (size_t i = 0; i < count; ++i) {
        clear_entry(&entries[i]);
    }
    free(entries);
    entries = NULL;
    count = 0;
    capacity = 0;
}

static ssize_t find_index_locked(const char *key) {
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].key && strcmp(entries[i].key, key) == 0) {
            return (ssize_t)i;
        }
    }
    return -1;
}

static void evict_oldest_locked(void) {
    if (count == 0) {
        return;
    }
    clear_entry(&entries[0]);
    if (count > 1) {
        memmove(&entries[0], &entries[1], (count - 1) * sizeof(cache_entry));
    }
    count--;
}

int cache_init(size_t cap) {
    cache_entry *fresh_entries = NULL;
    if (cap > 0) {
        fresh_entries = calloc(cap, sizeof(cache_entry));
        if (!fresh_entries) {
            return -1;
        }
    }

    pthread_mutex_lock(&cache_mutex);
    reset_locked();
    entries = fresh_entries;
    capacity = cap;
    pthread_mutex_unlock(&cache_mutex);
    return 0;
}

void cache_free(void) {
    pthread_mutex_lock(&cache_mutex);
    reset_locked();
    pthread_mutex_unlock(&cache_mutex);
}

char *cache_get(const char *key) {
    if (!key) return NULL;
    char *result = NULL;
    pthread_mutex_lock(&cache_mutex);
    ssize_t idx = find_index_locked(key);
    if (idx >= 0) {
        result = strdup(entries[idx].value);
    }
    pthread_mutex_unlock(&cache_mutex);
    return result;
}

void cache_set(const char *key, const char *value) {
    if (!key || !value) return;

    pthread_mutex_lock(&cache_mutex);
    if (capacity == 0) {
        pthread_mutex_unlock(&cache_mutex);
        return;
    }

    ssize_t idx = find_index_locked(key);
    if (idx >= 0) {
        free(entries[idx].value);
        entries[idx].value = strdup(value);
        pthread_mutex_unlock(&cache_mutex);
        return;
    }

    if (count >= capacity) {
        evict_oldest_locked();
    }

    entries[count].key = strdup(key);
    entries[count].value = strdup(value);
    count++;
    pthread_mutex_unlock(&cache_mutex);
}

void cache_delete(const char *key) {
    if (!key) return;

    pthread_mutex_lock(&cache_mutex);
    ssize_t idx = find_index_locked(key);
    if (idx >= 0) {
        clear_entry(&entries[idx]);
        if ((size_t)idx < count - 1) {
            memmove(&entries[idx], &entries[idx + 1], (count - idx - 1) * sizeof(cache_entry));
        }
        if (count > 0) {
            entries[count - 1].key = NULL;
            entries[count - 1].value = NULL;
            count--;
        }
    }
    pthread_mutex_unlock(&cache_mutex);
}
