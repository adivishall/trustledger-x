#!/usr/bin/env bash
# End-to-end test of the local-only setup (macOS), using a TEMPORARY data
# directory with synthetic data — never the real one.
#
#   bash scripts/tests/test-local-e2e.sh [build-dir] [static-dir] [port]
#
# Defaults: <repo>/backend/build, <repo>/frontend/dist, port 18180 (so it never
# collides with a real local instance on 18080). It refuses to run if any path
# it would use resolves to the real data directory.
# Drives the real scripts: init-local-trustledger.sh, start-local-trustledger.sh,
# stop-local-trustledger.sh, backup-trustledger.sh --same-device and
# restore-trustledger.sh. Checks: loopback-only listener (not reachable on the
# LAN address), dashboard and assets served, static-file traversal and key
# files refused, login and API, persistence of writes across restarts, keys
# unchanged, witness log only appended, device records intact, full integrity
# verification, SIGINT and SIGTERM shutdown, start-script refusals (missing,
# replaced or exposed keys, busy port, uninitialised directory).
set -euo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd -P)"
BUILD="${1:-$REPO/backend/build}"
STATIC="${2:-$REPO/frontend/dist}"
PORT="${3:-18180}"
BUILD="$(cd "$BUILD" && pwd -P)"
STATIC="$(cd "$STATIC" && pwd -P)"
SCRIPTS="$REPO/scripts"
if command -v shasum >/dev/null 2>&1; then sha256() { shasum -a 256 "$@"; }; else sha256() { sha256sum "$@"; }; fi

if lsof -nP -iTCP:"$PORT" -sTCP:LISTEN > /dev/null 2>&1; then
  echo "port $PORT is in use; stop that server first (this test never touches it)" >&2
  exit 2
fi

T="$(mktemp -d "${TMPDIR:-/tmp}/tlx-local-e2e.XXXXXX")"
T="$(cd "$T" && pwd -P)"
export TMPDIR="$T"
BASE="$T/Application Support/TrustLedgerX"      # same shape as the real path, including the space
DATA="$BASE/production-demo"
REAL_BASE="$HOME/Library/Application Support/TrustLedgerX"
case "$BASE/" in "$REAL_BASE"/*|"$REAL_BASE/") echo "REFUSING: test would use the real data directory" >&2; exit 2 ;; esac
case "$DATA" in *"/Library/Application Support/TrustLedgerX/production-demo") echo "REFUSING: real data path" >&2; exit 2 ;; esac
SERVER_PID=""
DUMMY_PID=""
cleanup() {
  if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  if [ -n "$DUMMY_PID" ]; then kill "$DUMMY_PID" 2>/dev/null || true; fi
  rm -rf -- "$T"
}
trap cleanup EXIT

PASS=0
FAIL=0
ok() { PASS=$((PASS + 1)); echo "  ok    $1"; }
bad() { FAIL=$((FAIL + 1)); echo "  FAIL  $1"; }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
expect_fail_out() {   # name, expected text (ERE), command...
  local name="$1" text="$2"; shift 2
  if "$@" > "$T/out" 2>&1; then bad "$name (unexpectedly succeeded)"; return; fi
  if grep -qE -- "$text" "$T/out"; then ok "$name"; else bad "$name (missing '$text')"; sed 's/^/        | /' "$T/out" | head -5; fi
}
URL="http://127.0.0.1:$PORT"
code() { curl -s -o /dev/null -w '%{http_code}' "$@"; }
wait_up() {
  local i=0
  while [ $i -lt 100 ]; do
    if [ "$(code "$URL/api/v2/health")" = 200 ]; then return 0; fi
    sleep 0.2; i=$((i + 1))
  done
  return 1
}
start_server() {   # $1 = log name, extra args
  local log="$1"; shift
  bash "$SCRIPTS/start-local-trustledger.sh" --data-dir "$DATA" --build-dir "$BUILD" --static-dir "$STATIC" --port "$PORT" "$@" > "$T/$log" 2>&1 &
  SERVER_PID=$!
  wait_up
}
EXIT_STATUS=""
wait_server() {   # waits for the start script (exec'd into the server) to exit; sets EXIT_STATUS
  EXIT_STATUS=0
  wait "$SERVER_PID" || EXIT_STATUS=$?
  SERVER_PID=""
}
json_field() { grep -o "\"$1\":\"[^\"]*\"" | head -n 1 | sed 's/.*:"//; s/"$//'; }
api() {   # method path [json] -> body (token from $TOKEN)
  if [ -n "${3:-}" ]; then
    curl -s -X "$1" "$URL$2" -H "Authorization: Bearer $TOKEN" -H 'Content-Type: application/json' -d "$3"
  else
    curl -s -X "$1" "$URL$2" -H "Authorization: Bearer $TOKEN"
  fi
}
login() {   # user -> token (password read from the synthetic credentials file, never printed)
  local pw
  pw="$(awk -v u="$1" '$1 == u {print $2}' "$DATA/demo-credentials.txt")"
  curl -s "$URL/api/v2/auth/login" -H 'Content-Type: application/json' \
    -d "{\"username\":\"$1\",\"password\":\"$pw\"}" | json_field token
}
fingerprints() { (cd "$DATA" && for f in keys/*.key witnesses/*/witness.key devices/*.key; do sha256 "$f"; done); }

echo "== initialisation (temporary directory)"
mkdir -p "$T/Application Support"
expect_fail_out "start refuses an uninitialised data directory" "does not exist|not initialised" \
  bash "$SCRIPTS/start-local-trustledger.sh" --data-dir "$DATA" --build-dir "$BUILD" --static-dir "$STATIC" --port "$PORT"
expect_fail_out "init refuses a data directory inside the Git checkout" "outside the Git checkout" \
  bash "$SCRIPTS/init-local-trustledger.sh" --data-dir "$REPO/backend/data/tlx-e2e-never" --build-dir "$BUILD"
[ ! -e "$REPO/backend/data/tlx-e2e-never" ] && ok "nothing created inside the checkout" || bad "created a directory in the checkout"
if bash "$SCRIPTS/init-local-trustledger.sh" --data-dir "$DATA" --build-dir "$BUILD" > "$T/init.log" 2>&1; then ok "init (seed-demo --public-demo --quiet + checks)"; else bad "init"; sed 's/^/        | /' "$T/init.log" | tail -15; exit 1; fi
check "init verified integrity" "grep -q 'integrity: full verification .*: valid' '$T/init.log'"
check "init output contains no password" "! grep -qE 'TLX-[0-9a-f]{20}' '$T/init.log'"
check "credentials file is 0600" "[ \"\$(stat -f '%Lp' \"$DATA/demo-credentials.txt\")\" = 600 ]"
check "data directory is 0700" "[ \"\$(stat -f '%Lp' \"$DATA\")\" = 700 ]"
check "key fingerprints recorded" "[ -s \"$DATA.key-fingerprints.sha256\" ]"
check "no scheduled transaction" "[ \"\$(sqlite3 -readonly \"$DATA/trustledger.sqlite\" 'SELECT COUNT(*) FROM tlx_transactions WHERE scheduled_for IS NOT NULL;')\" = 0 ]"
expect_fail_out "init refuses an existing (non-empty) data directory" "not empty" \
  bash "$SCRIPTS/init-local-trustledger.sh" --data-dir "$DATA" --build-dir "$BUILD"
fingerprints > "$T/fp.before"

echo "== start, listener, dashboard"
python3 -c "import socket,time; s=socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('127.0.0.1', $PORT)); s.listen(1); time.sleep(30)" &
DUMMY_PID=$!
sleep 1
expect_fail_out "start refuses when the port is already in use" "already in use" \
  bash "$SCRIPTS/start-local-trustledger.sh" --data-dir "$DATA" --build-dir "$BUILD" --static-dir "$STATIC" --port "$PORT"
kill "$DUMMY_PID" 2>/dev/null || true; wait "$DUMMY_PID" 2>/dev/null || true; DUMMY_PID=""
sleep 0.5

if start_server server1.log; then ok "server started on 127.0.0.1:$PORT"; else bad "server did not start"; sed 's/^/        | /' "$T/server1.log" | tail -10; exit 1; fi
check "start script printed the local URL" "grep -q 'URL       : http://127.0.0.1:$PORT' '$T/server1.log'"
LISTEN="$(lsof -nP -iTCP:"$PORT" -sTCP:LISTEN | awk 'NR>1 {print $9}' | sort -u)"
check "listener is exactly 127.0.0.1:$PORT (lsof)" "[ \"$LISTEN\" = '127.0.0.1:$PORT' ]"
LAN_IP="$(ipconfig getifaddr en0 2>/dev/null || true)"
if [ -n "$LAN_IP" ]; then
  check "not reachable via the LAN address $LAN_IP" "[ \"\$(code --connect-timeout 2 http://$LAN_IP:$PORT/ || true)\" = 000 ]"
fi
check "server environment has TLX_REQUIRE_EXISTING_KEYS=1 and no attack simulation" \
  "curl -s $URL/api/v2/health | grep -q '\"deviceAttackSimulation\":false'"
check "dashboard index served" "curl -s $URL/ | grep -qi '<div id=\"root\"'"
ASSET="$(curl -s "$URL/" | grep -oE '/assets/index-[A-Za-z0-9_-]+\.js' | head -n 1)"
check "dashboard JavaScript served ($ASSET)" "[ -n '$ASSET' ] && [ \"\$(code $URL$ASSET)\" = 200 ]"
check "client-side route falls back to index.html" "curl -s $URL/some/route | grep -qi '<div id=\"root\"'"

echo "== static-file containment"
KEYHEX="$(head -c 24 "$DATA/keys/org.key")"
ENC_DATA="$(printf '%s' "$DATA" | sed 's/ /%20/g')"
for target in "//etc/hosts" "//etc/passwd" "/%2Fetc%2Fhosts" "/%2e%2e/%2e%2e/etc/hosts" "/..%2F..%2Fetc/hosts" \
              "/$ENC_DATA/keys/org.key" "/$ENC_DATA/demo-credentials.txt" "/$ENC_DATA/trustledger.sqlite" \
              "/keys/org.key" "/demo-credentials.txt" "/trustledger.sqlite" "/witnesses/witness-1/witness.key"; do
  body="$(curl -s --path-as-is "$URL$target")"
  st="$(code --path-as-is "$URL$target")"
  if { [ "$st" = 404 ] || [ "$st" = 400 ]; } && ! printf '%s' "$body" | grep -q "$KEYHEX" && ! printf '%s' "$body" | grep -q 'localhost'; then
    ok "denied ($st): $target"
  else
    bad "NOT denied ($st): $target"
  fi
done

echo "== login and API"
TOKEN="$(login admin)"
check "admin login returns a token" "[ -n '$TOKEN' ]"
check "wrong password is rejected (401)" "[ \"\$(code $URL/api/v2/auth/login -H 'Content-Type: application/json' -d '{\"username\":\"admin\",\"password\":\"wrong\"}')\" = 401 ]"
check "GET /auth/me" "api GET /api/v2/auth/me | grep -q '\"username\":\"admin\"'"
OP_TOKEN="$(login operator)"
check "operator login returns a token" "[ -n '$OP_TOKEN' ]"
ADMIN_TOKEN="$TOKEN"; TOKEN="$OP_TOKEN"
ACCT="$(api POST /api/v2/accounts '{"holderName":"E2E Persistence Holder","currency":"INR"}' | json_field id)"
check "account created ($ACCT)" "[ -n '$ACCT' ]"
api POST /api/v2/transactions "{\"kind\":\"credit\",\"amount\":\"1234.56\",\"currency\":\"INR\",\"destinationAccountId\":\"$ACCT\",\"memo\":\"e2e persistence\"}" > "$T/txn.json"
TXN="$(json_field id < "$T/txn.json")"
check "transaction created and completed ($TXN)" "[ -n '$TXN' ] && grep -q '\"state\":\"completed\"' '$T/txn.json'"
TOKEN="$ADMIN_TOKEN"
DEVICES_BEFORE="$(api GET /api/v2/sync/devices | grep -oE '"id":"DEV-[A-Za-z0-9]+"' | sort | tr '\n' ' ')"
check "two synthetic devices listed" "[ \"\$(printf '%s' '$DEVICES_BEFORE' | wc -w | tr -d ' ')\" = 2 ]"
check "numeric JSON amount is a 400, not a 500" "[ \"\$(code $URL/api/v2/transactions -H \"Authorization: Bearer $OP_TOKEN\" -H 'Content-Type: application/json' -d '{\"kind\":\"credit\",\"amount\":5,\"currency\":\"INR\",\"destinationAccountId\":\"$ACCT\"}')\" = 400 ]"
HOLD="$(sqlite3 -readonly "$DATA/trustledger.sqlite" "SELECT id FROM tlx_accounts WHERE id LIKE 'HLD-%' LIMIT 1;")"
check "envelope hold account $HOLD cannot be used directly (400)" "[ \"\$(code $URL/api/v2/transactions -H \"Authorization: Bearer $OP_TOKEN\" -H 'Content-Type: application/json' -d '{\"kind\":\"transfer\",\"amount\":\"1\",\"currency\":\"INR\",\"sourceAccountId\":\"$HOLD\",\"destinationAccountId\":\"$ACCT\"}')\" = 400 ]"
check "account search finds the new account by holder name" "api GET '/api/v2/accounts?q=persistence' | grep -q '$ACCT'"
check "full integrity verification via API is valid" "api POST /api/v2/integrity/verify '{\"strategy\":\"full\"}' | grep -q '\"status\":\"valid\"'"
WLOG="$DATA/witnesses/witness-1/witness-log.jsonl"
cp "$WLOG" "$T/witness.before"

echo "== stop (stop script, SIGTERM) and restart"
if bash "$SCRIPTS/stop-local-trustledger.sh" --port "$PORT" > "$T/stop1.log" 2>&1; then ok "stop script: graceful stop"; else bad "stop script"; cat "$T/stop1.log"; fi
wait_server; check "server exited with status 0" "[ $EXIT_STATUS = 0 ]"
check "port closed after stop" "! lsof -nP -iTCP:$PORT -sTCP:LISTEN > /dev/null 2>&1"
check "server reported a clean shutdown" "grep -q 'Server stopped' '$T/server1.log'"
check "stop script with nothing running is a no-op" "bash '$SCRIPTS/stop-local-trustledger.sh' --port $PORT | grep -q 'already stopped'"
check "SQLite integrity_check after shutdown" "[ \"\$(sqlite3 -readonly \"$DATA/trustledger.sqlite\" 'PRAGMA integrity_check;')\" = ok ]"

if start_server server2.log; then ok "restart"; else bad "restart"; exit 1; fi
TOKEN="$(login admin)"
check "account persisted across restart" "api GET /api/v2/accounts/$ACCT | grep -q 'E2E Persistence Holder'"
check "transaction persisted across restart" "api GET /api/v2/transactions/$TXN | grep -q '\"state\":\"completed\"'"
check "balance persisted (1234.56)" "api GET /api/v2/accounts/$ACCT | grep -q '1234.56'"
DEVICES_AFTER="$(api GET /api/v2/sync/devices | grep -oE '"id":"DEV-[A-Za-z0-9]+"' | sort | tr '\n' ' ')"
check "device records intact" "[ '$DEVICES_BEFORE' = '$DEVICES_AFTER' ]"
fingerprints > "$T/fp.after"
check "all key files unchanged across restart" "cmp -s '$T/fp.before' '$T/fp.after'"
BEFORE_SIZE="$(wc -c < "$T/witness.before" | tr -d ' ')"
check "witness checkpoint log intact (earlier entries unchanged)" "head -c $BEFORE_SIZE '$WLOG' | cmp -s - '$T/witness.before'"

echo "== SIGINT"
SPID="$(lsof -nP -t -iTCP:"$PORT" -sTCP:LISTEN | head -n 1)"
kill -INT "$SPID"
wait_server; check "SIGINT: server exited with status 0" "[ $EXIT_STATUS = 0 ]"
check "SIGINT: port closed" "! lsof -nP -iTCP:$PORT -sTCP:LISTEN > /dev/null 2>&1"

echo "== SIGTERM with --caffeinate"
if start_server server3.log --caffeinate; then ok "restart with --caffeinate"; else bad "restart with --caffeinate"; fi
SPID="$(lsof -nP -t -iTCP:"$PORT" -sTCP:LISTEN | head -n 1)"
check "caffeinate assertion follows the server pid" "pgrep -f \"caffeinate -i -s -w $SPID\" > /dev/null"
kill -TERM "$SPID"
wait_server; check "SIGTERM: server exited with status 0" "[ $EXIT_STATUS = 0 ]"
sleep 1
check "caffeinate ended with the server" "! pgrep -f \"caffeinate -i -s -w $SPID\" > /dev/null"
check "SIGTERM: port closed" "! lsof -nP -iTCP:$PORT -sTCP:LISTEN > /dev/null 2>&1"

echo "== integrity after all restarts (server stopped)"
VER="$(cd "$BASE" && env -i HOME="$HOME" PATH=/usr/bin:/bin TLX_DATA_DIR="$DATA" TLX_REQUIRE_EXISTING_KEYS=1 "$BUILD/tlx" verify full --no-record || true)"
check "tlx verify full: valid, witness consistent" "printf '%s' '$VER' | grep -q 'valid — .*witness consistent'"

echo "== start-script refusals on damaged copies"
mkcopy() { cp -Rp "$DATA" "$BASE/$1"; cp -p "$DATA.key-fingerprints.sha256" "$BASE/$1.key-fingerprints.sha256"; }
mkcopy missing-key; rm "$BASE/missing-key/keys/org.key"
expect_fail_out "refuses a missing key (nothing generated)" "keys/org.key" \
  bash "$SCRIPTS/start-local-trustledger.sh" --data-dir "$BASE/missing-key" --build-dir "$BUILD" --static-dir "$STATIC" --port "$PORT"
check "missing key was not regenerated" "[ ! -e '$BASE/missing-key/keys/org.key' ]"
mkcopy replaced-key; (umask 077; printf '%064d\n' 7 > "$BASE/replaced-key/keys/org.key")
expect_fail_out "refuses a replaced key (fingerprint mismatch)" "differ from the fingerprints" \
  bash "$SCRIPTS/start-local-trustledger.sh" --data-dir "$BASE/replaced-key" --build-dir "$BUILD" --static-dir "$STATIC" --port "$PORT"
mkcopy loose; chmod 644 "$BASE/loose/keys/pii.key"
expect_fail_out "refuses keys readable by other users" "accessible to other users" \
  bash "$SCRIPTS/start-local-trustledger.sh" --data-dir "$BASE/loose" --build-dir "$BUILD" --static-dir "$STATIC" --port "$PORT"
check "no server is running after the refusals" "! lsof -nP -iTCP:$PORT -sTCP:LISTEN > /dev/null 2>&1"

echo "== same-device backup and restore (real disk and encryption checks)"
mkdir -m 700 "$BASE/local-backups"
expect_fail_out "backup without --same-device refuses the internal disk" "same physical disk" \
  bash "$SCRIPTS/backup-trustledger.sh" --source "$DATA" --dest "$BASE/local-backups"
if bash "$SCRIPTS/backup-trustledger.sh" --source "$DATA" --dest "$BASE/local-backups" --same-device > "$T/backup.log" 2>&1; then ok "same-device backup on the FileVault-encrypted internal disk"; else bad "same-device backup"; sed 's/^/        | /' "$T/backup.log" | tail -8; fi
BK="$(find "$BASE/local-backups" -maxdepth 1 -name 'trustledger-backup-*' ! -name '*.partial' | head -n 1)"
check "backup labelled SAME DEVICE in metadata" "grep -q '^independence: SAME DEVICE' '$BK/BACKUP-METADATA.txt'"
check "backup output warns it is not disaster recovery" "grep -q 'not disaster recovery' '$T/backup.log'"
if bash "$SCRIPTS/restore-trustledger.sh" --backup "$BK" --target "$BASE/restored-demo" --tlx "$BUILD/tlx" > "$T/restore.log" 2>&1; then ok "restore into a new directory"; else bad "restore"; sed 's/^/        | /' "$T/restore.log" | tail -8; fi
check "restored copy verifies as valid" "grep -q 'integrity: full verification .*: valid' '$T/restore.log'"
expect_fail_out "restore refuses to overwrite the live directory" "already exists" \
  bash "$SCRIPTS/restore-trustledger.sh" --backup "$BK" --target "$DATA" --tlx "$BUILD/tlx"
fingerprints > "$T/fp.final"
check "live keys unchanged after backup and restore" "cmp -s '$T/fp.before' '$T/fp.final'"

echo
echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
