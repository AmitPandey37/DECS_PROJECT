#!/bin/zsh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

SERVER="${KV_SERVER:-http://127.0.0.1:8081}"
LOGDIR="${KV_LOGDIR:-$PROJECT_ROOT/logs}"
POPULAR_KEYS="${KV_POPULAR_KEYS:-256}"
KEYSPACE_PER_THREAD="${KV_KEYSPACE_PER_THREAD:-8192}"
LOADGEN="${KV_LOADGEN:-$PROJECT_ROOT/loadgen}"
DURATION="${KV_DURATION:-30}"

typeset -a THREAD_LEVELS
if [[ -n "${KV_THREAD_SET:-}" ]]; then
  THREAD_LEVELS=(${=KV_THREAD_SET})
else
  THREAD_LEVELS=(1 2 4 8 16)
fi

if [[ -n "${KV_MAX_THREADS:-}" ]]; then
  MAX_THREADS="${KV_MAX_THREADS}"
else
  MAX_THREADS="${THREAD_LEVELS[-1]}"
fi

mkdir -p "$LOGDIR"

if [[ ! -x "$LOADGEN" ]]; then
  echo "❌ load generator not found at $LOADGEN" >&2
  exit 1
fi

echo "== Preparing datasets =="
"$LOADGEN" --addr "$SERVER" \
           --workload getall \
           --threads "$MAX_THREADS" \
           --duration 1 \
           --keyspace "$KEYSPACE_PER_THREAD" \
           --prepare-only

"$LOADGEN" --addr "$SERVER" \
           --workload getpopular \
           --threads 1 \
           --duration 1 \
           --popular "$POPULAR_KEYS" \
           --prepare-only

run_one() {
  local workload="$1"
  local threads="$2"
  local duration="$3"
  local ts
  ts=$(date +%Y%m%d_%H%M%S)
  local log="$LOGDIR/${workload}_thr${threads}_$ts.log"

  echo "running: workload=$workload threads=$threads duration=${duration}s -> $log"
  "$LOADGEN" --addr "$SERVER" \
             --workload "$workload" \
             --threads "$threads" \
             --duration "$duration" \
             --keyspace "$KEYSPACE_PER_THREAD" \
             --popular "$POPULAR_KEYS" \
             --skip-warm | tee "$log"
}

for w in putall getall getpopular mixed; do
  for t in "${THREAD_LEVELS[@]}"; do
    run_one "$w" "$t" "$DURATION"
  done
done

echo "✅ All workloads done. Logs in: $LOGDIR"
