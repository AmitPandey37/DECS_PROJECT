# Distributed KV Server & Load Generator

A compact key-value database server written in C plus a matching HTTP load
generator. The server exposes a simple REST API (`/create`, `/read`, `/delete`)
and can run either against the in-memory stub backend or a PostgreSQL instance.
The load generator produces repeatable workloads (PUT-all, GET-all, GET-popular,
mixed) and exports throughput/latency metrics suitable for benchmarking.

---

## Repository Layout

| Path | Description |
| ---- | ----------- |
| `src/` | All C sources (server, cache, thread pool, DB backends, loadgen). |
| `include/` | Public headers shared across modules. |
| `scripts/` | Operational helpers (setup, launching, workload sweeps, metrics). |
| `tools/` | Experiment automation + plotting utilities. |
| `logs/`, `metrics/`, `plots/`, `results.csv` | Default output folders (created on demand). |

Compiled binaries (`kvserver`, `loadgen`) live at the repo root for convenience.

---

## Architecture Overview

### HTTP Server (`src/server.c`)
* Accepts HTTP/1.1 requests, parses the method/path/query and dispatches to
  dedicated handlers for `/create`, `/read`, and `/delete`.
* Uses a fixed-size FIFO cache (`src/cache.c`) to short-circuit reads before
  touching the database backend.
* Leverages a minimal thread pool (`src/threadpool.c`) with a protected work
  queue so acceptor and worker lifecycles stay simple.
* Supports two storage backends (`src/kvdb_stub.c` for an in-memory log-backed
  store, `src/kvdb_pg.c` for PostgreSQL). Switching happens at build time with
  `make PG=1`.

### Load Generator (`src/loadgen.c`)
* Spawns configurable worker threads that continuously produce HTTP requests via
  libcurl.
* Ships four workloads:
  - `putall`: sequential writes across each thread's keyspace.
  - `getall`: deterministic GETs across the same keyspace.
  - `getpopular`: skewed GETs constrained to a small "popular" set.
  - `mixed`: repeating POST/GET/DELETE triplets per key.
* Tracks per-thread successes, failures, and latency sums before aggregating
  global throughput/response-time statistics.
* Pre-warms datasets for the read-heavy workloads so steady-state numbers are
  comparable across runs.

### Experiment Tooling
* `scripts/run_all_workloads.sh` sweeps thread counts against each workload and
  stores console output in timestamped logs.
* `scripts/full_pipeline.sh` (macOS/Linux) builds the PostgreSQL variant,
  starts the server, pre-warms datasets, runs a full workload × load matrix,
  captures process/IO metrics via `scripts/collect_metrics.sh`, and optionally
  renders plots (via `tools/plot_results.py`).
* `tools/run_all_experiments.py` + `tools/plot_results.py` provide a lighter
  Python-only workflow should you prefer to orchestrate experiments yourself.

---

## Prerequisites

* POSIX toolchain: `make`, `cc`, `pthread`, `curl` (development headers) and
  `libpq` if you plan to build the PostgreSQL backend.
* Optional: `python3`, `matplotlib`, `gnuplot` for analysis scripts.

macOS users can run `scripts/decs_setup_mac.sh` to install PostgreSQL via Homebrew,
create the `kvdb` database/table, and build the PG version automatically.

---

## Building

```bash
# Stub (in-memory) backend
make

# PostgreSQL backend (requires pg_config on PATH)
make clean
make kvserver PG=1
make loadgen
```

Object files are written under `build/`. Use `make clean` to wipe binaries plus
the build cache.

---

## Running the Server

### Stub backend
```bash
./kvserver --port 8080 --cache 2048 --workers 8
```

### PostgreSQL backend
```bash
PG_CONN="host=127.0.0.1 port=5432 dbname=kvdb user=$USER"
./kvserver --port 8081 --cache 2000 --workers 16 --db "$PG_CONN"
```

Helper scripts:
* `scripts/run_kvserver_pg.sh` – launches `kvserver` with environment-driven
  Postgres connection info (defaults shown above).
* `scripts/kill_kvserver.sh [port]` – terminates a server bound to a port.

---

## Running the Load Generator

```bash
./loadgen \
  --addr http://127.0.0.1:8081 \
  --threads 8 \
  --duration 60 \
  --workload mixed \
  --keyspace 8192 \
  --popular 256
```

Flags also support `--skip-warm`, `--prepare-only`, and `--timeout`.
See `loadgen --help` for the complete matrix.

For automated sweeps:
```bash
scripts/run_all_workloads.sh
```
Environment variables (`KV_SERVER`, `KV_THREAD_SET`, `KV_LOADGEN`, etc.) can
customize hosts, thread levels, durations, and output directories.

---

## Full Benchmark Pipeline

1. Start PostgreSQL or your preferred backend (see scripts above).
2. Run `scripts/full_pipeline.sh` – this will:
   - Build both binaries (PG-enabled server).
   - Launch `kvserver`, detect its PID, and pre-warm datasets.
   - Execute every workload × thread combination you configured via env vars.
   - Capture server/DB metrics (`metrics/<label>/...`).
   - Append consolidated results to `results.csv`.
   - Generate throughput/latency plots under `plots/`.
3. Inspect `logs/` for raw loadgen output and `metrics/` for time-series data.

If you only need the condensed automation, `python3 tools/run_all_experiments.py`
creates `results.csv`, after which `python3 tools/plot_results.py` produces PNGs.

---

## Development Tips

* Source files live in `src/`; headers in `include/`. Add new modules there and
  extend the `SERVER_SRCS` or `LOADGEN_SRCS` lists inside `Makefile` as needed.
* Run `make clean && make` after editing to ensure the build graph picks up
  file moves or header tweaks.
* The stub backend writes an append-only log (`stubdb.log`) to aid debugging.
* Cache size is bounded; bump `--cache` to avoid evictions skewing read-heavy
  workload stats.
* When toggling between stub and PG builds, always invoke `make clean` to avoid
  mixing object files compiled with different flags.

---


