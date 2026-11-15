#!/usr/bin/env bash
# =============================================================================
# init-local-trustledger.sh — ONE-TIME initialisation of the local data
# directory with synthetic demo data.
#
#   scripts/init-local-trustledger.sh [--data-dir DIR] [--build-dir DIR]
#
# Default data directory: ~/Library/Application Support/TrustLedgerX/production-demo
#
# What it does:
#   1. Refuses unless the data directory is new (does not exist) or an empty
#      directory, is absolute, outside this Git checkout and not a development
#      backend/data directory. An existing database is never seeded and an
#      existing credentials file is never overwritten.
#   2. Runs `tlx seed-demo --public-demo --quiet` (clean environment, umask
#      077). This generates SYNTHETIC accounts, transactions, approvals,
#      a dispute, two simulated offline devices and five demo users with
#      random passwords, plus all keys (PII, organisation, backup, witness,
#      devices). --public-demo creates NO automatically scheduled payment;
#      --quiet writes the passwords only to demo-credentials.txt (0600).
#   3. Verifies: every required key exists and is well-formed; permissions are
#      0700 (directories) / 0600 (files); SQLite integrity_check and
#      foreign_key_check pass; no scheduled transaction exists; `tlx status`
#      and a full `tlx verify` pass with TLX_REQUIRE_EXISTING_KEYS=1.
#   4. Records SHA-256 fingerprints of the key files next to the data
#      directory (<data-dir>.key-fingerprints.sha256) so the start script can
#      refuse to run if a key is ever replaced. Fingerprints are hashes; the
#      key contents are never printed.
#
# It does not start the server. If a check fails, the new directory is left
# in place for inspection (move it aside; never re-seed it).
# =============================================================================
set -euo pipefail
umask 077

die() { echo "init-local-trustledger: ERROR: $*" >&2; exit 1; }
note() { echo "init-local-trustledger: $*"; }
if command -v shasum >/dev/null 2>&1; then sha256() { shasum -a 256 "$@"; }
elif command -v sha256sum >/dev/null 2>&1; then sha256() { sha256sum "$@"; }
else die "need shasum or sha256sum"; fi

# Default data location (outside the source tree). macOS keeps the original
# path; Linux/WSL2 follows the XDG convention. TLX_LOCAL_DATA_DIR overrides it.
default_data_dir() {
  if [ -n "${TLX_LOCAL_DATA_DIR:-}" ]; then echo "$TLX_LOCAL_DATA_DIR"; return; fi
  case "$(uname -s)" in
    Darwin) echo "$HOME/Library/Application Support/TrustLedgerX/production-demo" ;;
    *) echo "${XDG_DATA_HOME:-$HOME/.local/share}/TrustLedgerX/production-demo" ;;
  esac
}
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
DATA_DIR="$(default_data_dir)"
BUILD_DIR="$REPO/backend/build"
while [ $# -gt 0 ]; do
  case "$1" in
    --data-dir) DATA_DIR="${2:-}"; shift 2 ;;
    --build-dir) BUILD_DIR="${2:-}"; shift 2 ;;
    -h|--help) sed -n '2,31p' "$0"; exit 0 ;;
    *) die "unknown argument: $1 (see --help)" ;;
  esac
done
case "$DATA_DIR" in /*) ;; *) die "--data-dir must be absolute" ;; esac
case "$BUILD_DIR" in /*) ;; *) die "--build-dir must be absolute" ;; esac
TLX="$BUILD_DIR/tlx"
[ -x "$TLX" ] || die "$TLX not found; build the backend first"
command -v sqlite3 >/dev/null 2>&1 || die "sqlite3 is required for the database checks"

PARENT="$(dirname "$DATA_DIR")"
NAME="$(basename "$DATA_DIR")"
if [ ! -d "$PARENT" ]; then
  mkdir -p "$(dirname "$PARENT")"
  mkdir -m 700 "$PARENT"
  note "created $PARENT (mode 0700)"
fi
PARENT="$(cd "$PARENT" && pwd -P)"
DATA="$PARENT/$NAME"
case "$DATA/" in "$REPO"/*) die "the data directory must be outside the Git checkout ($REPO)" ;; esac
case "$DATA/" in */backend/data/*) die "refusing a development data directory (backend/data)" ;; esac
[ ! -L "$DATA" ] || die "$DATA is a symlink (refusing)"
if [ -e "$DATA" ]; then
  [ -d "$DATA" ] || die "$DATA exists and is not a directory"
  [ -z "$(ls -A "$DATA")" ] || die "$DATA is not empty: it is already initialised or holds other data. This script never seeds an existing database or overwrites credentials"
fi
FPR="$DATA.key-fingerprints.sha256"
[ ! -e "$FPR" ] || die "$FPR already exists (an earlier initialisation?); refusing"

# ---- 1. seed ------------------------------------------------------------------------
note "creating synthetic demo data in $DATA (public-demo mode, passwords not printed)"
( cd "$PARENT" && /usr/bin/env -i HOME="$HOME" PATH=/usr/bin:/bin TLX_DATA_DIR="$DATA" "$TLX" seed-demo --public-demo --quiet )

# ---- 2. keys ------------------------------------------------------------------------
is_hex_key() { [ -f "$1" ] && head -n 1 "$1" | tr -d ' \r' | grep -Eqx '[0-9a-fA-F]{64}'; }
PROBLEMS=""
for k in keys/pii.key keys/org.key keys/backup.key witnesses/witness-1/witness.key; do
  is_hex_key "$DATA/$k" || PROBLEMS="$PROBLEMS $k"
done
[ -f "$DATA/witnesses/witness-1/witness.pub" ] || PROBLEMS="$PROBLEMS witnesses/witness-1/witness.pub"
[ -f "$DATA/witnesses/witness-1/witness-log.jsonl" ] || PROBLEMS="$PROBLEMS witnesses/witness-1/witness-log.jsonl"
DEVICES=0
for k in "$DATA"/devices/*.key; do
  [ -e "$k" ] || continue
  DEVICES=$((DEVICES + 1))
  is_hex_key "$k" || PROBLEMS="$PROBLEMS devices/$(basename "$k")"
  [ -f "${k%.key}.sqlite" ] || PROBLEMS="$PROBLEMS devices/$(basename "${k%.key}").sqlite"
done
[ -z "$PROBLEMS" ] || die "missing or malformed after initialisation:$PROBLEMS"
note "keys OK: pii, org, backup, witness-1 (+ public key, checkpoint log), $DEVICES device key(s) with logs"

# ---- 3. permissions -------------------------------------------------------------------
BAD="$( { find "$DATA" -type d ! -perm 700 -print; find "$DATA" -type f ! -perm 600 -print; } || true)"
[ -z "$BAD" ] || die "unexpected permissions (want 0700/0600): $BAD"
note "permissions OK: directories 0700, files 0600"

# ---- 4. database checks (read-only) ------------------------------------------------------
sql() { sqlite3 -readonly "$1" "$2"; }
for db in "$DATA/trustledger.sqlite" "$DATA"/devices/*.sqlite; do
  [ -e "$db" ] || continue
  [ "$(sql "$db" 'PRAGMA integrity_check;')" = "ok" ] || die "SQLite integrity_check failed for $db"
  [ -z "$(sql "$db" 'PRAGMA foreign_key_check;')" ] || die "SQLite foreign_key_check failed for $db"
done
SCHED="$(sql "$DATA/trustledger.sqlite" 'SELECT COUNT(*) FROM tlx_transactions WHERE scheduled_for IS NOT NULL;')"
[ "$SCHED" = 0 ] || die "found $SCHED scheduled transaction(s); public-demo seeding must create none"
note "SQLite integrity_check and foreign_key_check OK; no scheduled transactions"

# ---- 5. TrustLedger X verification (fail-closed) -----------------------------------------
run_tlx() { ( cd "$PARENT" && /usr/bin/env -i HOME="$HOME" PATH=/usr/bin:/bin TLX_DATA_DIR="$DATA" TLX_REQUIRE_EXISTING_KEYS=1 "$TLX" "$@" ); }
run_tlx status | sed 's/^/  /'
VERIFY="$(run_tlx verify full)" || die "integrity verification failed: $VERIFY"
note "integrity: $VERIFY"

# ---- 6. key fingerprints --------------------------------------------------------------------
( cd "$DATA" && { ls keys/*.key witnesses/*/witness.key devices/*.key 2>/dev/null || true; } | LC_ALL=C sort | while IFS= read -r f; do sha256 "$f"; done ) > "$FPR"
note "recorded key fingerprints in $FPR ($(wc -l < "$FPR" | tr -d ' ') keys; hashes only)"

case "$(uname -s)" in Darwin) VIEW="open -e" ;; *) VIEW="less" ;; esac
cat <<EOF

Initialisation complete.
  Data directory : $DATA
  Credentials    : $DATA/demo-credentials.txt  (mode 0600; 5 users: admin, operator, approver1, approver2, auditor)

Next steps:
  1. Open the credentials file privately, save the passwords in your password manager, then delete the file:
       $VIEW "$DATA/demo-credentials.txt"
  2. Start the application:  scripts/start-local-trustledger.sh --data-dir "$DATA"
  3. Open http://127.0.0.1:18080
EOF
