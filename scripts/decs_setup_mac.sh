#!/bin/zsh
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

: "${PG_FORMULA:=postgresql@16}"
: "${PG_DB:=kvdb}"
: "${PG_USER:=$(whoami)}"
: "${PG_SERVICE:=postgresql@16}"

BREW_PREFIX="$(brew --prefix "$PG_FORMULA")"
PG_BIN="$BREW_PREFIX/bin"

echo "[1/5] ensuring $PG_FORMULA is installed"
if ! brew list "$PG_FORMULA" >/dev/null 2>&1; then
  brew install "$PG_FORMULA"
fi

echo "[2/5] starting brew service $PG_SERVICE (ok if already running)"
brew services start "$PG_SERVICE" >/dev/null 2>&1 || true

echo "[3/5] creating database '$PG_DB' (idempotent)"
"$PG_BIN/psql" postgres <<SQL
CREATE DATABASE $PG_DB;
SQL

echo "[4/5] creating kv table if missing"
"$PG_BIN/psql" "$PG_DB" <<SQL
CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT);
SQL

echo "[5/5] building kvserver (PG) + loadgen"
export PATH="$PG_BIN:$PATH"
make clean
make kvserver PG=1
make loadgen

echo
echo "✅ Setup done."
echo "Run kvserver with:"
echo "  ./kvserver --port 8081 --cache 2000 --workers 16 \\"
echo "    --db \"host=127.0.0.1 port=5432 dbname=$PG_DB user=$PG_USER\""
