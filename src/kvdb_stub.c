#include "kvdb.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct kv_node {
    char *key;
    char *value;
    struct kv_node *next;
} kv_node_t;

static kv_node_t *head = NULL;
static pthread_mutex_t db_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *db_log = NULL;

static char *dup_string(const char *src) {
    return src ? strdup(src) : NULL;
}

static kv_node_t *find_node(const char *key) {
    for (kv_node_t *node = head; node; node = node->next) {
        if (strcmp(node->key, key) == 0) {
            return node;
        }
    }
    return NULL;
}

static void free_node(kv_node_t *node) {
    if (!node) return;
    free(node->key);
    free(node->value);
    free(node);
}

static void log_operation(const char *op, const char *key, const char *value) {
    if (!db_log) return;
    if (value) {
        fprintf(db_log, "%s %s %s\n", op, key, value);
    } else {
        fprintf(db_log, "%s %s\n", op, key);
    }
    fflush(db_log);
}

int kvdb_init(const char *conninfo) {
    (void)conninfo;
    db_log = fopen("stubdb.log", "a+");
    return 0;
}

int kvdb_set(const char *key, const char *value) {
    if (!key || !value) {
        return -1;
    }
    pthread_mutex_lock(&db_lock);
    kv_node_t *node = find_node(key);
    if (node) {
        free(node->value);
        node->value = dup_string(value);
    } else {
        node = malloc(sizeof(*node));
        if (!node) {
            pthread_mutex_unlock(&db_lock);
            return -1;
        }
        node->key = dup_string(key);
        node->value = dup_string(value);
        node->next = head;
        head = node;
    }
    log_operation("SET", key, value);
    pthread_mutex_unlock(&db_lock);
    return 0;
}

char *kvdb_get(const char *key) {
    if (!key) return NULL;

    pthread_mutex_lock(&db_lock);
    kv_node_t *node = find_node(key);
    char *result = node ? dup_string(node->value) : NULL;
    pthread_mutex_unlock(&db_lock);
    return result;
}

int kvdb_delete(const char *key) {
    if (!key) {
        return -1;
    }

    pthread_mutex_lock(&db_lock);
    kv_node_t **cursor = &head;
    while (*cursor) {
        if (strcmp((*cursor)->key, key) == 0) {
            kv_node_t *victim = *cursor;
            *cursor = victim->next;
            log_operation("DEL", key, NULL);
            free_node(victim);
            pthread_mutex_unlock(&db_lock);
            return 0;
        }
        cursor = &(*cursor)->next;
    }
    pthread_mutex_unlock(&db_lock);
    return 0;
}

void kvdb_close(void) {
    pthread_mutex_lock(&db_lock);
    while (head) {
        kv_node_t *node = head;
        head = node->next;
        free_node(node);
    }
    if (db_log) {
        fclose(db_log);
        db_log = NULL;
    }
    pthread_mutex_unlock(&db_lock);
}
