#!/usr/bin/env bash
set -euo pipefail

# Simple cross-platform sampler for CPU and disk metrics.
#
# Usage:
#   ./collect_metrics.sh --duration 300 --server-pid <pid> [--db-pid <pid>] [--out metrics]
#
# Writes:
#   <out>/iostat.log       # system-level disk + cpu
#   <out>/server_ps.csv    # per-second server process stats
#   <out>/db_ps.csv        # per-second db process stats (if provided)

duration=300
server_pid=""
db_pid=""
out="metrics"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --duration) duration="$2"; shift 2;;
    --server-pid) server_pid="$2"; shift 2;;
    --db-pid) db_pid="$2"; shift 2;;
    --out) out="$2"; shift 2;;
    *) echo "unknown arg: $1" >&2; exit 1;;
  esac
done

if [[ -z "$server_pid" ]]; then
  echo "--server-pid is required" >&2
  exit 1
fi

mkdir -p "$out"

kernel=$(uname -s)

# Start iostat in background (Darwin vs Linux) if available
iostat_pid=""
if command -v iostat >/dev/null 2>&1; then
  if [[ "$kernel" == "Darwin" ]]; then
    iostat -w 1 >"$out/iostat.log" 2>&1 &
  else
    # Linux
    iostat -xy 1 >"$out/iostat.log" 2>&1 &
  fi
  iostat_pid=$!
else
  echo "iostat not available" >"$out/iostat.log"
fi

server_csv="$out/server_ps.csv"
db_csv="$out/db_ps.csv"
echo "ts,pid,pcpu,pmem,rss_kb,threads,command" > "$server_csv"
if [[ -n "$db_pid" ]]; then
  echo "ts,pid,pcpu,pmem,rss_kb,threads,command" > "$db_csv"
fi

start=$(date +%s)
end=$((start + duration))

while (( $(date +%s) < end )); do
  ts=$(date +%s)
  if kill -0 "$server_pid" 2>/dev/null; then
    if [[ "$kernel" == "Darwin" ]]; then
      ps -o pid=,pcpu=,pmem=,rss=,comm= -p "$server_pid" | awk -v t="$ts" '{printf "%s,%s,%.2f,%.2f,%s,NA,%s\n", t,$1,$2,$3,$4,$5}' >> "$server_csv"
    else
      ps -o pid=,pcpu=,pmem=,rss=,nlwp=,comm= -p "$server_pid" | awk -v t="$ts" '{printf "%s,%s,%.2f,%.2f,%s,%s,%s\n", t,$1,$2,$3,$4,$5,$6}' >> "$server_csv"
    fi
  fi
  if [[ -n "$db_pid" ]] && kill -0 "$db_pid" 2>/dev/null; then
    if [[ "$kernel" == "Darwin" ]]; then
      ps -o pid=,pcpu=,pmem=,rss=,comm= -p "$db_pid" | awk -v t="$ts" '{printf "%s,%s,%.2f,%.2f,%s,NA,%s\n", t,$1,$2,$3,$4,$5}' >> "$db_csv"
    else
      ps -o pid=,pcpu=,pmem=,rss=,nlwp=,comm= -p "$db_pid" | awk -v t="$ts" '{printf "%s,%s,%.2f,%.2f,%s,%s,%s\n", t,$1,$2,$3,$4,$5,$6}' >> "$db_csv"
    fi
  fi
  sleep 1
done

if [[ -n "$iostat_pid" ]]; then
  kill "$iostat_pid" 2>/dev/null || true
fi
echo "metrics written under: $out"
