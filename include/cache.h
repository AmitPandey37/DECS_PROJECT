#ifndef CACHE_H
#define CACHE_H

#include <stddef.h>

int cache_init(size_t capacity);
void cache_free(void);
char *cache_get(const char *key);
void cache_set(const char *key, const char *value);
void cache_delete(const char *key);

#endif
