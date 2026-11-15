#!/usr/bin/env bash
# =============================================================================
# stop-local-trustledger.sh — gracefully stop the local TrustLedger X server.
#
#   scripts/stop-local-trustledger.sh [--port N] [--timeout SECONDS]
#
# Finds the process LISTENING on 127.0.0.1:<port> (default 18080), checks that
# it is tetl-server (any other program is left alone), sends SIGTERM, waits
# for it to exit (default up to 30 s) and verifies the port is closed.
# SIGTERM makes the server stop accepting, let in-flight requests finish
# (5 s grace), join every worker and close the database. It never uses
# SIGKILL; if the server does not stop, it says so and exits non-zero.
# =============================================================================
set -euo pipefail
die() { echo "stop-local-trustledger: ERROR: $*" >&2; exit 1; }
PORT=18080
TIMEOUT=30
while [ $# -gt 0 ]; do
  case "$1" in
    --port) PORT="${2:-}"; shift 2 ;;
    --timeout) TIMEOUT="${2:-}"; shift 2 ;;
    -h|--help) sed -n '2,13p' "$0"; exit 0 ;;
    *) die "unknown argument: $1" ;;
  esac
done
case "$PORT" in ''|*[!0-9]*) die "--port must be a number" ;; esac
case "$TIMEOUT" in ''|*[!0-9]*) die "--timeout must be a number of seconds" ;; esac
command -v lsof >/dev/null 2>&1 || die "lsof is required (Ubuntu/WSL2: sudo apt install lsof)"

PIDS="$(lsof -nP -t -iTCP:"$PORT" -sTCP:LISTEN 2>/dev/null | sort -u || true)"
if [ -z "$PIDS" ]; then
  echo "stop-local-trustledger: nothing is listening on port $PORT (already stopped)."
  exit 0
fi
for pid in $PIDS; do
  name="$(basename "$(ps -o comm= -p "$pid" 2>/dev/null || echo unknown)")"
  [ "$name" = "tetl-server" ] || die "port $PORT belongs to '$name' (pid $pid), not TrustLedger X; not stopping it"
done
for pid in $PIDS; do
  echo "stop-local-trustledger: sending SIGTERM to tetl-server (pid $pid)"
  kill -TERM "$pid"
done
waited=0
while :; do
  alive=""
  for pid in $PIDS; do kill -0 "$pid" 2>/dev/null && alive="$alive $pid"; done
  [ -n "$alive" ] || break
  if [ "$waited" -ge "$TIMEOUT" ]; then
    die "tetl-server (pid$alive) is still running after ${TIMEOUT}s. It was NOT force-killed; check its terminal, then run this script again"
  fi
  sleep 1
  waited=$((waited + 1))
done
if lsof -nP -iTCP:"$PORT" -sTCP:LISTEN > /dev/null 2>&1; then
  die "the server exited but something is listening on port $PORT again"
fi
echo "stop-local-trustledger: stopped cleanly; port $PORT is closed."
