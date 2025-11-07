#include "kvdb.h"

#include <libpq-fe.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static PGconn *pg_conn = NULL;
static pthread_mutex_t pg_lock = PTHREAD_MUTEX_INITIALIZER;

static void log_pg_error(const char *context) {
    if (!pg_conn) {
        fprintf(stderr, "[kvdb_pg] %s: connection not initialized\n", context);
        return;
    }
    fprintf(stderr, "[kvdb_pg] %s: %s\n", context, PQerrorMessage(pg_conn));
}

static int ensure_connection_locked(const char *conninfo) {
    if (pg_conn) {
        return 0;
    }

    pg_conn = PQconnectdb(conninfo);
    if (!pg_conn || PQstatus(pg_conn) != CONNECTION_OK) {
        log_pg_error("connect");
        if (pg_conn) {
            PQfinish(pg_conn);
            pg_conn = NULL;
        }
        return -1;
    }

    PGresult *res = PQexec(
        pg_conn,
        "CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT)"
    );
    if (!res || PQresultStatus(res) != PGRES_COMMAND_OK) {
        log_pg_error("create table");
        PQclear(res);
        PQfinish(pg_conn);
        pg_conn = NULL;
        return -1;
    }
    PQclear(res);
    return 0;
}

static PGresult *exec_params_locked(const char *sql,
                                    int param_count,
                                    const char *const *params) {
    if (!pg_conn) {
        return NULL;
    }
    return PQexecParams(pg_conn,
                        sql,
                        param_count,
                        NULL,
                        params,
                        NULL,
                        NULL,
                        0);
}

int kvdb_init(const char *conninfo) {
    if (!conninfo) {
        return -1;
    }
    int rc;
    pthread_mutex_lock(&pg_lock);
    rc = ensure_connection_locked(conninfo);
    pthread_mutex_unlock(&pg_lock);
    return rc;
}

char *kvdb_get(const char *key) {
    if (!key) {
        return NULL;
    }
    char *result = NULL;
    const char *params[] = { key };

    pthread_mutex_lock(&pg_lock);
    PGresult *res = exec_params_locked(
        "SELECT v FROM kv WHERE k = $1",
        1,
        params);

    if (res && PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) == 1) {
        const char *val = PQgetvalue(res, 0, 0);
        result = strdup(val);
    }
    if (res) {
        PQclear(res);
    }
    pthread_mutex_unlock(&pg_lock);
    return result;
}

int kvdb_set(const char *key, const char *value) {
    if (!key || !value) {
        return -1;
    }

    int rc = -1;
    const char *params[] = { key, value };

    pthread_mutex_lock(&pg_lock);
    PGresult *res = exec_params_locked(
        "INSERT INTO kv (k, v) VALUES ($1, $2) "
        "ON CONFLICT (k) DO UPDATE SET v = EXCLUDED.v",
        2,
        params);

    if (res && PQresultStatus(res) == PGRES_COMMAND_OK) {
        rc = 0;
    } else {
        log_pg_error("set");
    }
    if (res) {
        PQclear(res);
    }
    pthread_mutex_unlock(&pg_lock);
    return rc;
}

int kvdb_delete(const char *key) {
    if (!key) {
        return -1;
    }

    int rc = -1;
    const char *params[] = { key };

    pthread_mutex_lock(&pg_lock);
    PGresult *res = exec_params_locked(
        "DELETE FROM kv WHERE k = $1",
        1,
        params);

    if (res && PQresultStatus(res) == PGRES_COMMAND_OK) {
        rc = 0;
    } else {
        log_pg_error("delete");
    }
    if (res) {
        PQclear(res);
    }
    pthread_mutex_unlock(&pg_lock);
    return rc;
}

void kvdb_close(void) {
    pthread_mutex_lock(&pg_lock);
    if (pg_conn) {
        PQfinish(pg_conn);
        pg_conn = NULL;
    }
    pthread_mutex_unlock(&pg_lock);
}
