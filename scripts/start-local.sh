#!/usr/bin/env bash
# TrustLedger X — start the application on http://127.0.0.1:<port> (default 18080)
# using the demo data created by initialize-demo.sh. Runs in the foreground;
# stop with Ctrl+C or scripts/stop-local.sh.
#
#   bash scripts/start-local.sh [--port 18080] [--data-dir DIR]
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
case "$(uname -s)" in
  Darwin) BASE="$HOME/Library/Application Support/TrustLedgerX" ;;
  *) BASE="${XDG_DATA_HOME:-$HOME/.local/share}/TrustLedgerX" ;;
esac
DATA_DIR="${TLX_LOCAL_DATA_DIR:-$BASE/demo}"
PORT=18080
while [ $# -gt 0 ]; do
  case "$1" in
    --port) PORT="$2"; shift 2 ;;
    --data-dir) DATA_DIR="$2"; shift 2 ;;
    -h|--help) sed -n '2,7p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
exec bash "$REPO/scripts/start-local-trustledger.sh" --data-dir "$DATA_DIR" --port "$PORT"
