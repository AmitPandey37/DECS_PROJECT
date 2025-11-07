#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include <curl/curl.h>

enum workload_type {
    WL_PUTALL = 0,
    WL_GETALL,
    WL_GETPOPULAR,
    WL_MIXED
};

enum http_method {
    HTTP_GET = 0,
    HTTP_POST,
    HTTP_DELETE
};

struct lg_config {
    const char *addr;
    enum workload_type workload;
    int duration_s;
    int popular_set;
    long timeout_ms;
    long keyspace;
};

struct program_options {
    struct lg_config cfg;
    int thread_count;
    int skip_warm;
    int prepare_only;
};

struct thread_ctx {
    const struct lg_config *cfg;
    long thread_index;
    long success;
    long fail;
    double latency_ms;
    int active;
};

struct http_request {
    enum http_method method;
    char url[512];
    char body[512];
    size_t body_len;
};

static long now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec * 1000L + tv.tv_usec / 1000L;
}

static size_t discard_write_cb(void *ptr, size_t size, size_t nmemb, void *userdata) {
    (void)ptr;
    (void)userdata;
    return size * nmemb;
}

static long wrap_index(long value, long limit) {
    if (limit <= 0) return value;
    long r = value % limit;
    return (r < 0) ? r + limit : r;
}

static long per_thread_base(const struct lg_config *cfg, long thread_idx) {
    if (cfg->keyspace > 0) {
        return thread_idx * cfg->keyspace;
    }
    return thread_idx * 1000000L;
}

static void build_request(const struct lg_config *cfg,
                          long seq,
                          long thread_idx,
                          struct http_request *req) {
    memset(req, 0, sizeof(*req));
    long base = per_thread_base(cfg, thread_idx);

    switch (cfg->workload) {
    case WL_PUTALL: {
        long key_id = base + wrap_index(seq, cfg->keyspace);
        req->method = HTTP_POST;
        snprintf(req->url, sizeof(req->url), "%s/create", cfg->addr);
        snprintf(req->body, sizeof(req->body), "key=k%ld&value=v%ld", key_id, key_id);
        req->body_len = strlen(req->body);
        break;
    }
    case WL_GETALL: {
        long key_id = base + wrap_index(seq, cfg->keyspace);
        req->method = HTTP_GET;
        snprintf(req->url, sizeof(req->url), "%s/read?key=k%ld", cfg->addr, key_id);
        break;
    }
    case WL_GETPOPULAR: {
        int pop = (cfg->popular_set > 0) ? cfg->popular_set : 1;
        int idx = (int)wrap_index(seq, pop);
        req->method = HTTP_GET;
        snprintf(req->url, sizeof(req->url), "%s/read?key=popular_%d", cfg->addr, idx);
        break;
    }
    case WL_MIXED: {
        long phase = seq % 3;
        long key_id = base + wrap_index(seq / 3, cfg->keyspace);
        if (phase == 0) {
            req->method = HTTP_POST;
            snprintf(req->url, sizeof(req->url), "%s/create", cfg->addr);
            snprintf(req->body, sizeof(req->body), "key=m%ld&value=x%ld", key_id, key_id);
            req->body_len = strlen(req->body);
        } else if (phase == 1) {
            req->method = HTTP_GET;
            snprintf(req->url, sizeof(req->url), "%s/read?key=m%ld", cfg->addr, key_id);
        } else {
            req->method = HTTP_DELETE;
            snprintf(req->url, sizeof(req->url), "%s/delete?key=m%ld", cfg->addr, key_id);
        }
        break;
    }
    }
}

static int execute_request(CURL *curl,
                           const struct lg_config *cfg,
                           const struct http_request *req,
                           double *latency_ms) {
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, cfg->timeout_ms);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, cfg->timeout_ms);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discard_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, NULL);
    curl_easy_setopt(curl, CURLOPT_URL, req->url);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 0L);
    curl_easy_setopt(curl, CURLOPT_POST, 0L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, NULL);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, 0L);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, NULL);

    switch (req->method) {
    case HTTP_POST:
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req->body);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)req->body_len);
        break;
    case HTTP_GET:
        curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
        break;
    case HTTP_DELETE:
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");
        break;
    }

    CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        return -1;
    }

    long code = 0;
    if (curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code) != CURLE_OK) {
        return -1;
    }
    if (code < 200 || code >= 300) {
        return -1;
    }

    if (latency_ms) {
        double elapsed = 0.0;
        if (curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME, &elapsed) == CURLE_OK) {
            *latency_ms = elapsed * 1000.0;
        }
    }
    return 0;
}

static int post_key_value(CURL *curl,
                          const struct lg_config *cfg,
                          const char *key,
                          const char *value) {
    struct http_request req;
    memset(&req, 0, sizeof(req));
    req.method = HTTP_POST;
    snprintf(req.url, sizeof(req.url), "%s/create", cfg->addr);
    snprintf(req.body, sizeof(req.body), "key=%s&value=%s", key, value);
    req.body_len = strlen(req.body);
    return execute_request(curl, cfg, &req, NULL);
}

static int warm_popular_keys(const struct lg_config *cfg) {
    if (cfg->popular_set <= 0) return -1;

    CURL *curl = curl_easy_init();
    if (!curl) return -1;

    fprintf(stderr, "[loadgen] pre-warming %d popular keys\n", cfg->popular_set);
    for (int i = 0; i < cfg->popular_set; ++i) {
        char key[64];
        char value[64];
        snprintf(key, sizeof(key), "popular_%d", i);
        snprintf(value, sizeof(value), "v%d", i);
        if (post_key_value(curl, cfg, key, value) != 0) {
            fprintf(stderr, "[loadgen] failed to warm %s\n", key);
            curl_easy_cleanup(curl);
            return -1;
        }
    }
    curl_easy_cleanup(curl);
    return 0;
}

static int warm_getall_dataset(const struct lg_config *cfg, int threads) {
    if (cfg->keyspace <= 0) return -1;

    CURL *curl = curl_easy_init();
    if (!curl) return -1;

    fprintf(stderr,
            "[loadgen] pre-warming getall dataset (%d threads x %ld keys)\n",
            threads,
            cfg->keyspace);

    for (int t = 0; t < threads; ++t) {
        long base = per_thread_base(cfg, t);
        for (long i = 0; i < cfg->keyspace; ++i) {
            long key_id = base + i;
            char key[64];
            char value[64];
            snprintf(key, sizeof(key), "k%ld", key_id);
            snprintf(value, sizeof(value), "v%ld", key_id);
            if (post_key_value(curl, cfg, key, value) != 0) {
                fprintf(stderr, "[loadgen] failed to warm %s\n", key);
                curl_easy_cleanup(curl);
                return -1;
            }
        }
    }

    curl_easy_cleanup(curl);
    return 0;
}

static int prepare_dataset(const struct lg_config *cfg, int threads) {
    if (cfg->workload == WL_GETPOPULAR) {
        return warm_popular_keys(cfg);
    }
    if (cfg->workload == WL_GETALL) {
        return warm_getall_dataset(cfg, threads);
    }
    return 0;
}

static void *worker(void *arg_) {
    struct thread_ctx *ctx = (struct thread_ctx *)arg_;
    const struct lg_config *cfg = ctx->cfg;
    long deadline = now_ms() + (long)cfg->duration_s * 1000L;
    long seq = 0;
    long local_success = 0;
    long local_fail = 0;
    double local_latency = 0.0;

    CURL *curl = curl_easy_init();
    if (!curl) {
        ctx->success = 0;
        ctx->fail = 0;
        ctx->latency_ms = 0.0;
        return NULL;
    }

    while (now_ms() < deadline) {
        struct http_request req;
        build_request(cfg, seq, ctx->thread_index, &req);

        double request_latency = 0.0;
        if (execute_request(curl, cfg, &req, &request_latency) == 0) {
            local_success++;
            local_latency += request_latency;
        } else {
            local_fail++;
        }
        seq++;
    }

    curl_easy_cleanup(curl);
    ctx->success = local_success;
    ctx->fail = local_fail;
    ctx->latency_ms = local_latency;
    return NULL;
}

static void print_usage(const char *prog) {
    fprintf(stderr,
            "usage: %s [--addr URL] [--threads N] [--duration SECONDS] "
            "[--workload putall|getall|getpopular|mixed] "
            "[--popular N] [--timeout MS] [--keyspace N] "
            "[--skip-warm] [--prepare-only]\n",
            prog);
}

static void set_default_options(struct program_options *opts) {
    opts->cfg.addr = "http://127.0.0.1:8080";
    opts->cfg.workload = WL_PUTALL;
    opts->cfg.duration_s = 10;
    opts->cfg.popular_set = 50;
    opts->cfg.timeout_ms = 5000;
    opts->cfg.keyspace = 8192;
    opts->thread_count = 4;
    opts->skip_warm = 0;
    opts->prepare_only = 0;
}

static int parse_workload(const char *name, enum workload_type *workload) {
    if (strcmp(name, "putall") == 0) {
        *workload = WL_PUTALL;
    } else if (strcmp(name, "getall") == 0) {
        *workload = WL_GETALL;
    } else if (strcmp(name, "getpopular") == 0) {
        *workload = WL_GETPOPULAR;
    } else if (strcmp(name, "getput") == 0 || strcmp(name, "mixed") == 0) {
        *workload = WL_MIXED;
    } else {
        return -1;
    }
    return 0;
}

static int parse_args(int argc, char *argv[], struct program_options *opts) {
    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--addr") == 0) || (strcmp(argv[i], "--server") == 0)) {
            if (i + 1 >= argc) return -1;
            opts->cfg.addr = argv[++i];
        } else if (strcmp(argv[i], "--threads") == 0) {
            if (i + 1 >= argc) return -1;
            opts->thread_count = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--duration") == 0) {
            if (i + 1 >= argc) return -1;
            opts->cfg.duration_s = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--workload") == 0) {
            if (i + 1 >= argc) return -1;
            if (parse_workload(argv[++i], &opts->cfg.workload) != 0) {
                return -1;
            }
        } else if (strcmp(argv[i], "--popular") == 0) {
            if (i + 1 >= argc) return -1;
            opts->cfg.popular_set = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--timeout") == 0) {
            if (i + 1 >= argc) return -1;
            opts->cfg.timeout_ms = atol(argv[++i]);
        } else if (strcmp(argv[i], "--keyspace") == 0) {
            if (i + 1 >= argc) return -1;
            opts->cfg.keyspace = atol(argv[++i]);
        } else if (strcmp(argv[i], "--skip-warm") == 0) {
            opts->skip_warm = 1;
        } else if (strcmp(argv[i], "--prepare-only") == 0) {
            opts->prepare_only = 1;
        } else {
            return -1;
        }
    }
    return 0;
}

static void summarize_results(const struct thread_ctx *ctxs,
                              int thread_count,
                              long elapsed_ms) {
    long total_success = 0;
    long total_fail = 0;
    double total_latency = 0.0;

    for (int i = 0; i < thread_count; ++i) {
        total_success += ctxs[i].success;
        total_fail += ctxs[i].fail;
        total_latency += ctxs[i].latency_ms;
    }

    double elapsed_s = (elapsed_ms > 0) ? (elapsed_ms / 1000.0) : 0.0;
    double throughput = (elapsed_s > 0.0) ? (total_success / elapsed_s) : 0.0;
    double avg_latency = (total_success > 0) ? (total_latency / total_success) : 0.0;

    printf("Successful requests: %ld\n", total_success);
    printf("Failed requests: %ld\n", total_fail);
    printf("Average throughput: %.2f req/s\n", throughput);
    printf("Average response time: %.2f ms\n", avg_latency);
}

int main(int argc, char *argv[]) {
    struct program_options opts;
    set_default_options(&opts);

    if (parse_args(argc, argv, &opts) != 0) {
        print_usage(argv[0]);
        return 1;
    }

    if (opts.thread_count <= 0) {
        fprintf(stderr, "threads must be positive\n");
        return 1;
    }
    if (!opts.prepare_only && opts.cfg.duration_s <= 0) {
        fprintf(stderr, "duration must be positive\n");
        return 1;
    }
    if (opts.cfg.timeout_ms <= 0) opts.cfg.timeout_ms = 5000;
    if (opts.cfg.keyspace <= 0) opts.cfg.keyspace = 8192;

    if (opts.cfg.workload == WL_GETPOPULAR && opts.cfg.popular_set <= 0) {
        fprintf(stderr, "popular set size must be > 0 for getpopular workload\n");
        return 1;
    }

    if (curl_global_init(CURL_GLOBAL_ALL) != 0) {
        fprintf(stderr, "curl_global_init failed\n");
        return 1;
    }

    if (!opts.skip_warm) {
        if (prepare_dataset(&opts.cfg, opts.thread_count) != 0) {
            fprintf(stderr, "dataset preparation failed\n");
            curl_global_cleanup();
            return 1;
        }
        if (opts.prepare_only) {
            curl_global_cleanup();
            return 0;
        }
    } else if (opts.prepare_only) {
        curl_global_cleanup();
        return 0;
    }

    pthread_t *ths = calloc((size_t)opts.thread_count, sizeof(*ths));
    struct thread_ctx *ctxs = calloc((size_t)opts.thread_count, sizeof(*ctxs));
    if (!ths || !ctxs) {
        fprintf(stderr, "allocation failure\n");
        free(ths);
        free(ctxs);
        curl_global_cleanup();
        return 1;
    }

    long start_ms = now_ms();
    for (int i = 0; i < opts.thread_count; ++i) {
        ctxs[i].cfg = &opts.cfg;
        ctxs[i].thread_index = i;
        ctxs[i].success = 0;
        ctxs[i].fail = 0;
        ctxs[i].latency_ms = 0.0;
        if (pthread_create(&ths[i], NULL, worker, &ctxs[i]) != 0) {
            fprintf(stderr, "failed to create thread %d\n", i);
            ctxs[i].active = 0;
        } else {
            ctxs[i].active = 1;
        }
    }

    for (int i = 0; i < opts.thread_count; ++i) {
        if (ctxs[i].active) {
            pthread_join(ths[i], NULL);
        }
    }
    long end_ms = now_ms();

    summarize_results(ctxs, opts.thread_count, end_ms - start_ms);

    free(ths);
    free(ctxs);
    curl_global_cleanup();
    return 0;
}
