#!/usr/bin/env bash
# TrustLedger X — isolated QA run (macOS).
#
#   bash scripts/qa/run-qa.sh [--keep] [--no-browser] [--build-dir DIR] [--static-dir DIR]
#
# Creates a NEW, uniquely named, disposable data directory under
#   ~/Library/Application Support/TrustLedgerX/qa-runs/
# seeds it with synthetic data (tlx seed-demo --public-demo --quiet, via
# init-local-trustledger.sh), starts the real server on 127.0.0.1:18180 with
# TLX_REQUIRE_EXISTING_KEYS=1, and runs:
#   1. api-acceptance.mjs     every workflow through the real HTTP API
#   2. ui-journeys.mjs        real React build in a browser, one session per role
#   3. ui-survey.mjs          every page x role x 3 screen sizes
#   4. restart-and-clone.mjs  persistence across a restart + cloned-device handling
#                             (the server is restarted with the attack-simulation
#                             flag for this disposable run ONLY)
# Browser suites need an installed Playwright: TLX_PLAYWRIGHT=/path/to/playwright/index.mjs
# (nothing is downloaded; without it they are reported as SKIPPED, never as passed).
#
# SAFETY: port 18080 and the real data directories (production-demo,
# restore-test-*, local-backups) are refused here AND in lib.mjs. Cleanup
# removes only the run directory this script created.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"
BUILD="$REPO/backend/build"
STATIC="$REPO/frontend/dist"
KEEP=0
BROWSER=1
PORT=18180
while [ $# -gt 0 ]; do
  case "$1" in
    --keep) KEEP=1; shift ;;
    --no-browser) BROWSER=0; shift ;;
    --build-dir) BUILD="$2"; shift 2 ;;
    --static-dir) STATIC="$2"; shift 2 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
die() { echo "run-qa: ERROR: $*" >&2; exit 2; }
[ "$PORT" != 18080 ] || die "refusing port 18080"
for f in tetl-server tlx tlx-verify; do [ -x "$BUILD/$f" ] || die "missing $BUILD/$f (build the backend first)"; done
[ -f "$STATIC/index.html" ] || die "missing $STATIC/index.html (build the frontend first)"
command -v node >/dev/null || die "node is required"

TLX_ROOT="$HOME/Library/Application Support/TrustLedgerX"
QA_ROOT="$TLX_ROOT/qa-runs"
mkdir -p "$TLX_ROOT" && chmod 700 "$TLX_ROOT" 2>/dev/null || true
[ -d "$QA_ROOT" ] || mkdir -m 700 "$QA_ROOT"
QA_ROOT="$(cd "$QA_ROOT" && pwd -P)"
RUN="$QA_ROOT/run-$(date -u +%Y%m%dT%H%M%SZ)-$$"

assert_disposable() {   # fails for anything that is not a run directory under qa-runs
  case "$1" in
    *production-demo*|*restore-test*|*local-backups*) die "REFUSING protected path: $1" ;;
  esac
  case "$1" in "$QA_ROOT"/run-*) ;; *) die "REFUSING: $1 is not under $QA_ROOT" ;; esac
}
assert_disposable "$RUN"
[ ! -e "$RUN" ] || die "$RUN already exists"
if lsof -nP -iTCP:"$PORT" -sTCP:LISTEN >/dev/null 2>&1; then die "port $PORT is in use; this script never stops a server it did not start"; fi

ARTIFACTS="${QA_ARTIFACTS:-$(mktemp -d "${TMPDIR:-/tmp}/tlx-qa-artifacts.XXXXXX")}"
mkdir -p "$ARTIFACTS"
SERVER_PID=""
stop_server() {
  if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    for _ in $(seq 1 100); do kill -0 "$SERVER_PID" 2>/dev/null || break; sleep 0.1; done
  fi
  SERVER_PID=""
}
STATUS=1
cleanup() {
  stop_server
  if [ "$KEEP" = 0 ] && [ "$STATUS" = 0 ] && [ -d "$RUN" ]; then
    assert_disposable "$RUN"
    rm -rf -- "$RUN" "$RUN.key-fingerprints.sha256"
    rmdir "$QA_ROOT" 2>/dev/null || true
    echo "run-qa: removed disposable data $RUN"
  elif [ -d "$RUN" ]; then
    echo "run-qa: kept QA data at $RUN (synthetic; delete it when done)"
  fi
}
trap cleanup EXIT

wait_ready() {
  for _ in $(seq 1 100); do
    if curl -s -o /dev/null "http://127.0.0.1:$PORT/api/v2/health"; then return 0; fi
    kill -0 "$SERVER_PID" 2>/dev/null || return 1
    sleep 0.1
  done
  return 1
}
check_server_identity() {   # the listener must be OUR server, on loopback, using the QA directory
  local pid; pid="$(lsof -t -nP -iTCP:"$PORT" -sTCP:LISTEN | head -1)"
  [ -n "$pid" ] || die "nothing is listening on $PORT"
  lsof -nP -a -p "$pid" -iTCP -sTCP:LISTEN | grep -q "127.0.0.1:$PORT" || die "listener is not bound to 127.0.0.1"
  ps eww -p "$pid" | tr ' ' '\n' | grep -q "^TLX_REQUIRE_EXISTING_KEYS=1$" || die "server is not fail-closed"
  lsof -a -p "$pid" 2>/dev/null | grep -q "$RUN/trustledger.sqlite" || die "server on $PORT is not using $RUN"
  if lsof -a -p "$pid" 2>/dev/null | grep -E -q "production-demo|restore-test|local-backups"; then die "server has a protected file open"; fi
}

echo "run-qa: QA data directory $RUN"
bash "$REPO/scripts/init-local-trustledger.sh" --data-dir "$RUN" --build-dir "$BUILD" > "$ARTIFACTS/init.log" 2>&1 || { tail -5 "$ARTIFACTS/init.log"; die "initialisation failed"; }
grep -E "integrity:" "$ARTIFACTS/init.log" || true

bash "$REPO/scripts/start-local-trustledger.sh" --data-dir "$RUN" --build-dir "$BUILD" --static-dir "$STATIC" --port "$PORT" > "$ARTIFACTS/server.log" 2>&1 &
SERVER_PID=$!
wait_ready || { tail -5 "$ARTIFACTS/server.log"; die "server did not start"; }
check_server_identity

export QA_DATA_DIR="$RUN" QA_BASE="http://127.0.0.1:$PORT" QA_ARTIFACTS="$ARTIFACTS" TLX_VERIFY="$BUILD/tlx-verify"
RESULTS=""
FAILED=0
run_suite() {   # name, file
  local name="$1" file="$2" rc=0
  node "$REPO/scripts/qa/$file" > "$ARTIFACTS/$name.log" 2>&1 || rc=$?
  local line; line="$(grep -E '^RESULT:|SKIPPED' "$ARTIFACTS/$name.log" | tail -1 || true)"
  if [ "$rc" = 3 ]; then RESULTS="$RESULTS\n  $name: SKIPPED (no Playwright)"; return; fi
  [ "$rc" = 0 ] || { FAILED=1; grep -E '^\s+FAIL' "$ARTIFACTS/$name.log" | head -20 || true; }
  RESULTS="$RESULTS\n  $name: ${line:-no result line} (exit $rc)"
}
run_suite api-acceptance api-acceptance.mjs
if [ "$BROWSER" = 1 ]; then
  run_suite ui-journeys ui-journeys.mjs
  run_suite ui-survey ui-survey.mjs
else
  RESULTS="$RESULTS\n  ui-journeys: SKIPPED (--no-browser)\n  ui-survey: SKIPPED (--no-browser)"
fi

# Restart on the same data with the cloned-device simulation enabled (disposable run only).
node "$REPO/scripts/qa/snapshot.mjs" > "$ARTIFACTS/snapshot.log" 2>&1 || die "could not snapshot the QA ledger before the restart"
[ -s "$ARTIFACTS/pre-restart.json" ] || die "snapshot.mjs wrote no pre-restart.json"
stop_server
if lsof -nP -iTCP:"$PORT" -sTCP:LISTEN >/dev/null 2>&1; then die "server did not stop"; fi
assert_disposable "$RUN"
( cd / && umask 077 && exec env -i HOME="$HOME" PATH=/usr/bin:/bin TLX_DATA_DIR="$RUN" TLX_STATIC_DIR="$STATIC" \
    TLX_REQUIRE_EXISTING_KEYS=1 TETL_PORT="$PORT" TETL_CORS_ORIGIN="http://127.0.0.1:$PORT" TLX_ORG_NAME="TrustLedger X (QA)" \
    TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1 "$BUILD/tetl-server" ) > "$ARTIFACTS/server-simulation.log" 2>&1 &
SERVER_PID=$!
wait_ready || { tail -5 "$ARTIFACTS/server-simulation.log"; die "server did not restart"; }
check_server_identity
run_suite restart-and-clone restart-and-clone.mjs
stop_server
grep -q "Closing the database" "$ARTIFACTS/server-simulation.log" && RESULTS="$RESULTS\n  shutdown: clean (SIGTERM)" || { RESULTS="$RESULTS\n  shutdown: NOT CLEAN"; FAILED=1; }

echo -e "run-qa: results$RESULTS"
echo "run-qa: logs and screenshots in $ARTIFACTS"
STATUS=$FAILED
exit "$FAILED"
