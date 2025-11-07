#!/bin/zsh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

: "${PG_DB:=kvdb}"
: "${PG_USER:=$(whoami)}"
: "${PORT:=8081}"
: "${CACHE:=2000}"
: "${WORKERS:=16}"
: "${PG_CONN_HOST:=127.0.0.1}"
: "${PG_CONN_PORT:=5432}"

# ensure pg binaries in path when using Homebrew on macOS
if command -v brew >/dev/null 2>&1; then
  export PATH="$(brew --prefix)/opt/postgresql@16/bin:$PATH"
fi

if lsof -i tcp:$PORT >/dev/null 2>&1; then
  echo "❌ port $PORT is already in use. run scripts/kill_kvserver.sh or change PORT."
  exit 1
fi

./kvserver --port "$PORT" \
           --cache "$CACHE" \
           --workers "$WORKERS" \
           --db "host=$PG_CONN_HOST port=$PG_CONN_PORT dbname=$PG_DB user=$PG_USER"
