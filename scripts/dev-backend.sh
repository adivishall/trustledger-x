#!/usr/bin/env bash
# Starts the TrustLedger X backend for local development / demos.
# Builds if needed, seeds demo data on first run, then serves on :8080.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT/backend"
if [ ! -x build/tetl-server ]; then
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build -j >/dev/null
fi
DEFAULT_DATA_DIR="$ROOT/backend/data/tlx"
export TLX_DATA_DIR="${TLX_DATA_DIR:-$DEFAULT_DATA_DIR}"
# Legacy TETL logger keeps working when its original key file exists — but only
# for the default instance, so a second instance (another TLX_DATA_DIR / port,
# e.g. a clean demo copy) never writes into the same legacy database.
if [ "$TLX_DATA_DIR" = "$DEFAULT_DATA_DIR" ] && [ -z "${TETL_DB_PATH:-}" ] && [ -f "$ROOT/backend/data/encryption.key" ]; then
  export TETL_ENCRYPTION_KEY_FILE="$ROOT/backend/data/encryption.key"
  export TETL_DB_PATH="$ROOT/backend/data/financial_log.sqlite"
  export TETL_DATA_DIR="$ROOT/backend/data"
fi
if [ ! -f "$TLX_DATA_DIR/trustledger.sqlite" ]; then
  ./build/tlx seed-demo
fi
[ -d "$ROOT/frontend/dist" ] && export TLX_STATIC_DIR="${TLX_STATIC_DIR:-$ROOT/frontend/dist}"
exec ./build/tetl-server
