#define _GNU_SOURCE

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "cache.h"
#include "kvdb.h"
#include "threadpool.h"

#define BACKLOG 64
#define REQ_BUFSZ 8192

struct client_task { int fd; };

typedef struct server_config {
    int port;
    size_t cache_capacity;
    size_t worker_count;
    const char *conninfo;
} server_config_t;

static void server_cleanup(void) {
    cache_free();
    kvdb_close();
}

static int send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

static void send_response(int fd, int status, const char *body) {
    const char *status_str;
    switch (status) {
        case 200: status_str = "200 OK"; break;
        case 201: status_str = "201 Created"; break;
        case 400: status_str = "400 Bad Request"; break;
        case 404: status_str = "404 Not Found"; break;
        case 405: status_str = "405 Method Not Allowed"; break;
        default: status_str = "500 Internal Server Error"; break;
    }

    char header[512];
    int content_length = body ? (int)strlen(body) : 0;
    int header_len = snprintf(header, sizeof(header),
                              "HTTP/1.1 %s\r\n"
                              "Content-Length: %d\r\n"
                              "Content-Type: text/plain\r\n"
                              "Connection: close\r\n"
                              "\r\n",
                              status_str, content_length);
    if (header_len > 0) {
        send_all(fd, header, (size_t)header_len);
    }
    if (body && content_length > 0) {
        send_all(fd, body, (size_t)content_length);
    }
}

static char *url_decode(const char *str) {
    size_t len = strlen(str);
    char *out = malloc(len + 1);
    char *dst = out;
    for (const char *src = str; *src; src++) {
        if (*src == '+') {
            *dst++ = ' ';
        } else if (*src == '%' && src[1] && src[2]) {
            char hex[3] = { src[1], src[2], '\0' };
            *dst++ = (char)strtol(hex, NULL, 16);
            src += 2;
        } else {
            *dst++ = *src;
        }
    }
    *dst = '\0';
    return out;
}

static void parse_query(const char *query, char **key_out) {
    *key_out = NULL;
    if (!query) return;
    const char *p = strstr(query, "key=");
    if (!p) return;
    p += 4;
    const char *end = strchr(p, '&');
    size_t len = end ? (size_t)(end - p) : strlen(p);
    char *enc = strndup(p, len);
    *key_out = url_decode(enc);
    free(enc);
}

static void parse_body(const char *body, char **key_out, char **value_out) {
    *key_out = NULL;
    *value_out = NULL;
    if (!body) return;
    const char *p = strstr(body, "key=");
    if (p) {
        p += 4;
        const char *end = strchr(p, '&');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char *enc = strndup(p, len);
        *key_out = url_decode(enc);
        free(enc);
    }
    p = strstr(body, "value=");
    if (p) {
        p += 6;
        const char *end = strchr(p, '&');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char *enc = strndup(p, len);
        *value_out = url_decode(enc);
        free(enc);
    }
}

static char *request_body(char *raw) {
    char *payload = strstr(raw, "\r\n\r\n");
    return payload ? (payload + 4) : NULL;
}

static void handle_read_route(int fd, char *query) {
    char *key = NULL;
    parse_query(query, &key);
    if (!key) {
        send_response(fd, 400, "Missing key parameter");
        return;
    }

    char *cached_value = cache_get(key);
    if (cached_value) {
        printf("[CACHE HIT] key=%s\n", key);
        fflush(stdout);
        send_response(fd, 200, cached_value);
        free(cached_value);
        free(key);
        return;
    }

    printf("[CACHE MISS] key=%s\n", key);
    fflush(stdout);
    char *db_value = kvdb_get(key);
    if (db_value) {
        cache_set(key, db_value);
        send_response(fd, 200, db_value);
        free(db_value);
    } else {
        send_response(fd, 404, "Not Found");
    }
    free(key);
}

static void handle_create_route(int fd, const char *body) {
    char *key = NULL;
    char *value = NULL;
    parse_body(body, &key, &value);
    if (!key || !value) {
        send_response(fd, 400, "Missing key or value");
    } else if (kvdb_set(key, value) == 0) {
        cache_set(key, value);
        send_response(fd, 201, "Created");
    } else {
        send_response(fd, 500, "Database error");
    }
    free(key);
    free(value);
}

static void handle_delete_route(int fd, char *query) {
    char *key = NULL;
    parse_query(query, &key);
    if (!key) {
        send_response(fd, 400, "Missing key parameter");
        return;
    }
    if (kvdb_delete(key) == 0) {
        cache_delete(key);
        send_response(fd, 200, "Deleted");
    } else {
        send_response(fd, 500, "Database error");
    }
    free(key);
}

static void dispatch_request(int fd, const char *method, char *path, char *query, char *body) {
    if (strcmp(method, "GET") == 0 && strcmp(path, "/read") == 0) {
        handle_read_route(fd, query);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/create") == 0) {
        handle_create_route(fd, body);
    } else if ((strcmp(method, "DELETE") == 0 || strcmp(method, "POST") == 0) &&
               strcmp(path, "/delete") == 0) {
        handle_delete_route(fd, query);
    } else {
        send_response(fd, 405, "Method Not Allowed");
    }
}

static void handle_client_task(void *arg) {
    struct client_task *ct = (struct client_task *)arg;
    int fd = ct->fd;
    free(ct);

    char buffer[REQ_BUFSZ];
    ssize_t n = recv(fd, buffer, sizeof(buffer) - 1, 0);
    if (n <= 0) {
        close(fd);
        return;
    }
    buffer[n] = '\0';

    char method[16];
    char resource[256];
    if (sscanf(buffer, "%15s %255s", method, resource) != 2) {
        send_response(fd, 400, "Bad Request");
        close(fd);
        return;
    }

    char *query = strchr(resource, '?');
    char *path = resource;
    if (query) {
        *query++ = '\0';
    }

    char *body = request_body(buffer);
    dispatch_request(fd, method, path, query, body);
    close(fd);
}

static void set_default_config(server_config_t *cfg) {
    cfg->port = 8080;
    cfg->cache_capacity = 1024;
    cfg->worker_count = 8;
    cfg->conninfo = "host=127.0.0.1 port=5432 dbname=kvdb";
}

static void print_usage(const char *prog) {
    fprintf(stderr,
            "Usage: %s [--port N] [--cache N] [--db CONN] [--workers N]\n",
            prog);
}

static int parse_args(int argc, char **argv, server_config_t *cfg) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            cfg->port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--cache") == 0 && i + 1 < argc) {
            cfg->cache_capacity = (size_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) {
            cfg->conninfo = argv[++i];
        } else if (strcmp(argv[i], "--workers") == 0 && i + 1 < argc) {
            cfg->worker_count = (size_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return -1;
        } else {
            print_usage(argv[0]);
            return -1;
        }
    }
    if (cfg->worker_count == 0) cfg->worker_count = 1;
    if (cfg->cache_capacity == 0) cfg->cache_capacity = 1;
    if (cfg->port <= 0) cfg->port = 8080;
    return 0;
}

int main(int argc, char *argv[]) {
    server_config_t cfg;
    set_default_config(&cfg);
    if (parse_args(argc, argv, &cfg) != 0) {
        return 1;
    }

    if (cache_init(cfg.cache_capacity) != 0) {
        fprintf(stderr, "cache_init failed\n");
        return 1;
    }
    if (kvdb_init(cfg.conninfo) != 0) {
        fprintf(stderr, "kvdb_init failed\n");
        return 1;
    }
    atexit(server_cleanup);

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) {
        perror("socket");
        return 1;
    }

    int opt = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(cfg.port);

    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }
    if (listen(sfd, BACKLOG) < 0) {
        perror("listen");
        return 1;
    }

    printf("Server listening on %d with %zu workers\n", cfg.port, cfg.worker_count);

    thread_pool_t pool;
    if (tp_init(&pool, cfg.worker_count) != 0) {
        fprintf(stderr, "thread pool init failed\n");
        return 1;
    }

    for (;;) {
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) {
            perror("accept");
            continue;
        }
        struct client_task *ct = malloc(sizeof(*ct));
        if (!ct) {
            close(cfd);
            continue;
        }
        ct->fd = cfd;
        tp_submit(&pool, handle_client_task, ct);
    }

    return 0;
}
