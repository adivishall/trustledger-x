#!/usr/bin/env bash
# TrustLedger X — create YOUR OWN synthetic demo data (run once per data directory).
#
#   bash scripts/initialize-demo.sh [--data-dir /absolute/new/dir]
#
# Default data directory (outside the source tree):
#   macOS:        ~/Library/Application Support/TrustLedgerX/demo
#   Linux/WSL2:   ~/.local/share/TrustLedgerX/demo
# Generates a new database, new PII/organisation/backup keys, a new witness key,
# new simulated devices and five users with RANDOM passwords, written only to
# <data-dir>/demo-credentials.txt (mode 0600). Nothing comes from anyone else's
# machine. Refuses a directory that is not empty (it never re-seeds).
# For a fresh start later, pass a NEW --data-dir (keep or delete the old one yourself).
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
case "$(uname -s)" in
  Darwin) BASE="$HOME/Library/Application Support/TrustLedgerX" ;;
  *) BASE="${XDG_DATA_HOME:-$HOME/.local/share}/TrustLedgerX" ;;
esac
DATA_DIR="${TLX_LOCAL_DATA_DIR:-$BASE/demo}"
while [ $# -gt 0 ]; do
  case "$1" in
    --data-dir) DATA_DIR="$2"; shift 2 ;;
    -h|--help) sed -n '2,14p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
exec bash "$REPO/scripts/init-local-trustledger.sh" --data-dir "$DATA_DIR"
