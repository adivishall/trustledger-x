#!/usr/bin/env bash
# TrustLedger X — stop the server on the given port (default 18080) gracefully
# (SIGTERM, never kill -9).   Usage: bash scripts/stop-local.sh [--port 18080]
set -euo pipefail
exec bash "$(dirname "$0")/stop-local-trustledger.sh" "$@"
