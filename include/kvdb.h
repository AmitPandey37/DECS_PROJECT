#ifndef KVDB_H
#define KVDB_H

int kvdb_init(const char *conninfo);
int kvdb_set(const char *key, const char *value);
char *kvdb_get(const char *key);
int kvdb_delete(const char *key);
void kvdb_close(void);

#endif
