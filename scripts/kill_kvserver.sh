#!/bin/zsh
PORT="${1:-8081}"

PID=$(lsof -ti tcp:$PORT)
if [ -z "$PID" ]; then
  echo "no kvserver found on port $PORT"
  exit 0
fi

echo "killing kvserver on port $PORT (pid=$PID)"
kill "$PID" || true
