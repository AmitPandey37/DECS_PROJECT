#!/bin/zsh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

# ===== Configuration (override via env vars) =====
PORT=${KV_PORT:-8081}
SERVER_URL=${KV_SERVER:-http://127.0.0.1:${PORT}}
CONNINFO=${KV_CONNINFO:-host=127.0.0.1 port=5432 dbname=kvdb user=$(whoami)}
CACHE_CAP=${KV_CACHE:-2048}
WORKERS=${KV_WORKERS:-16}

DURATION=${KV_DURATION:-300}
KEYSPACE=${KV_KEYSPACE_PER_THREAD:-8192}
POPULAR=${KV_POPULAR_KEYS:-256}

if [[ -n "${KV_THREAD_SET:-}" ]]; then
  THREAD_LEVELS=(${=KV_THREAD_SET})
else
  THREAD_LEVELS=(4 8 16 32 64)
fi

if [[ -n "${KV_WORKLOADS:-}" ]]; then
  WORKLOADS=(${=KV_WORKLOADS})
else
  WORKLOADS=(putall getall getpopular mixed)
fi

RESULTS_CSV=${KV_RESULTS:-results.csv}
METRICS_ROOT=${KV_METRICS_DIR:-metrics}
LOG_ROOT=${KV_LOGDIR:-logs}
mkdir -p "$LOG_ROOT" "$METRICS_ROOT"

LOADGEN=${KV_LOADGEN:-$PROJECT_ROOT/loadgen}
COLLECT=${KV_COLLECT:-$PROJECT_ROOT/scripts/collect_metrics.sh}
PLOTS=${KV_PLOTS:-plots}
mkdir -p "$PLOTS"

DB_PID=${KV_DB_PID:-}

# ===== Helpers =====
function require_cmd() {
  if ! command -v "$1" >/dev/null 2>&1; then
    printf '❌ required command "%s" not found in PATH\n' "$1" >&2
    exit 1
  fi
}

require_cmd make
require_cmd curl
require_cmd python3

if [[ ! -x "$COLLECT" ]]; then
  printf '❌ metrics collector %s not executable\n' "$COLLECT" >&2
  exit 1
fi

# ===== Build artefacts =====
printf '🔧 Building kvserver (PostgreSQL) and loadgen...\n'
make clean >/dev/null
make kvserver PG=1 >/dev/null
make loadgen >/dev/null

# ===== Start server =====
timestamp=$(date +%Y%m%d_%H%M%S)
SERVER_LOG="$LOG_ROOT/kvserver_${timestamp}.log"
printf '🚀 Starting kvserver on port %s (log: %s)\n' "$PORT" "$SERVER_LOG"
./kvserver --port "$PORT" --cache "$CACHE_CAP" --workers "$WORKERS" --db "$CONNINFO" >"$SERVER_LOG" 2>&1 &
SERVER_PID=$!

function cleanup() {
  if kill -0 "$SERVER_PID" >/dev/null 2>&1; then
    printf '\n🛑 Stopping kvserver (pid=%s)\n' "$SERVER_PID"
    kill "$SERVER_PID" >/dev/null 2>&1 || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
}
trap cleanup EXIT INT TERM

# Wait for port to open
printf '⌛ Waiting for server to accept connections...\n'
for i in {1..30}; do
  if curl -s -o /dev/null "$SERVER_URL/read?key=__health_probe"; then
    break
  fi
  sleep 1
done

if ! kill -0 "$SERVER_PID" >/dev/null 2>&1; then
  printf '❌ kvserver terminated unexpectedly, inspect %s\n' "$SERVER_LOG" >&2
  exit 1
fi

# ===== Detect DB PID (optional) =====
if [[ -z "$DB_PID" ]]; then
  if command -v pgrep >/dev/null 2>&1; then
    DB_PID=$(pgrep -n -u "$(whoami)" postgres || true)
    if [[ -n "$DB_PID" ]]; then
      printf 'ℹ️  Using detected postgres pid=%s for metrics\n' "$DB_PID"
    else
      printf '⚠️  Could not auto-detect postgres PID; DB metrics will be skipped.\n'
    fi
  else
    printf '⚠️  pgrep unavailable; set KV_DB_PID to collect DB metrics.\n'
  fi
else
  printf 'ℹ️  Using provided KV_DB_PID=%s for metrics\n' "$DB_PID"
fi

# ===== Pre-warm datasets =====
typeset -i MAX_THREADS=0
for t in "${THREAD_LEVELS[@]}"; do
  if (( t > MAX_THREADS )); then
    MAX_THREADS=$t
  fi
done
printf '🔥 Pre-warming dataset for getall (threads=%s, keyspace=%s)\n' "$MAX_THREADS" "$KEYSPACE"
"$LOADGEN" --addr "$SERVER_URL" --threads "$MAX_THREADS" --duration 1 --workload getall --keyspace "$KEYSPACE" --prepare-only >/dev/null

printf '🔥 Pre-warming dataset for getpopular (popular=%s)\n' "$POPULAR"
"$LOADGEN" --addr "$SERVER_URL" --threads 1 --duration 1 --workload getpopular --popular "$POPULAR" --prepare-only >/dev/null

# ===== Results header =====
printf 'workload,threads,success,fail,throughput,resp_ms\n' > "$RESULTS_CSV"

# Estimate total runtime for info
total_runs=$(( ${#THREAD_LEVELS[@]} * ${#WORKLOADS[@]} ))
est_minutes=$(( (DURATION * total_runs) / 60 ))
printf '🧪 Running %d workloads (≈%d minutes)\n' "$total_runs" "$est_minutes"

# ===== Experiment loop =====
for workload in "${WORKLOADS[@]}"; do
  for threads in "${THREAD_LEVELS[@]}"; do
    run_label="${workload}_thr${threads}_${timestamp}"
    run_log="$LOG_ROOT/${run_label}.log"
    metrics_dir="$METRICS_ROOT/${run_label}"
    mkdir -p "$metrics_dir"

    printf '\n▶️  workload=%s threads=%s duration=%ss\n' "$workload" "$threads" "$DURATION"

    COLLECT_ARGS=(--duration "$DURATION" --server-pid "$SERVER_PID" --out "$metrics_dir")
    if [[ -n "$DB_PID" ]]; then
      COLLECT_ARGS+=(--db-pid "$DB_PID")
    fi
    "$COLLECT" "${COLLECT_ARGS[@]}" &
    COLLECT_PID=$!

    set +e
    "$LOADGEN" --addr "$SERVER_URL" \
                --threads "$threads" \
                --duration "$DURATION" \
                --workload "$workload" \
                --keyspace "$KEYSPACE" \
                --popular "$POPULAR" \
                --skip-warm | tee "$run_log"
    lg_status=$?
    set -e

    wait "$COLLECT_PID" || true

    if (( lg_status != 0 )); then
      printf '❌ loadgen failed for %s (status=%s)\n' "$run_label" "$lg_status" >&2
      continue
    fi

    # Parse loadgen output
    success=$(grep "Successful requests:" "$run_log" | awk -F': ' 'END{print $2+0}')
    fail=$(grep "Failed requests:" "$run_log" | awk -F': ' 'END{print $2+0}')
    throughput=$(grep "Average throughput:" "$run_log" | awk '{print $(NF-1)+0}')
    resp=$(grep "Average response time:" "$run_log" | awk '{print $(NF-1)+0}')

    printf '%s,%s,%s,%s,%s,%s\n' "$workload" "$threads" "$success" "$fail" "$throughput" "$resp" >> "$RESULTS_CSV"
  done
done

# ===== Plots =====
if python3 -c "import matplotlib" >/dev/null 2>&1; then
  printf '\n📈 Generating plots...\n'
  KV_RESULTS="$RESULTS_CSV" KV_PLOTS="$PLOTS" python3 tools/plot_results.py
else
  printf '\n⚠️  matplotlib not installed; skipping plot generation.\n'
fi

printf '\n✅ Full experiment complete.\n'
printf '   Results CSV: %s\n' "$RESULTS_CSV"
printf '   Plots dir : %s\n' "$PLOTS"
printf '   Metrics   : %s\n' "$METRICS_ROOT"
