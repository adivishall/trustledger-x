#!/usr/bin/env bash
# =============================================================================
# start-local-trustledger.sh — run TrustLedger X as a local web application
# on this Mac only: http://127.0.0.1:18080 (the server never binds elsewhere).
#
#   scripts/start-local-trustledger.sh [--caffeinate]
#       [--data-dir DIR] [--build-dir DIR] [--static-dir DIR] [--port N]
#
# Defaults:
#   data   ~/Library/Application Support/TrustLedgerX/production-demo
#   build  <repo>/backend/build      (tetl-server, tlx)
#   static <repo>/frontend/dist      (built React dashboard)
#   port   18080
#
# Before starting it checks, and refuses on any failure:
#   * binaries and the dashboard build exist;
#   * the data directory is absolute, initialised (run init-local-trustledger.sh
#     once), outside this Git checkout and not the development backend/data;
#   * keys/pii.key, keys/org.key, keys/backup.key and the witness key exist
#     and are well-formed, and match the fingerprints recorded at
#     initialisation (<data-dir>.key-fingerprints.sha256);
#   * nothing under the data directory is readable by group/others;
#   * no process has the data directory open (single writer) and nothing is
#     listening on the port.
# Then it runs the server in the FOREGROUND with umask 077, a clean
# environment (env -i), TLX_REQUIRE_EXISTING_KEYS=1 (missing keys stop the
# server instead of being regenerated) and the device-attack simulation off.
# Ctrl+C (SIGINT) or scripts/stop-local-trustledger.sh (SIGTERM) stop it
# cleanly: in-flight requests finish, workers are joined, the database closes.
#
# --caffeinate keeps the Mac from idle-sleeping while the server runs (a
# temporary assertion that ends with the server; power settings unchanged).
# =============================================================================
set -euo pipefail
umask 077

die() { echo "start-local-trustledger: ERROR: $*" >&2; exit 1; }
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
STATIC_DIR="$REPO/frontend/dist"
PORT=18080
CAFFEINATE=0
while [ $# -gt 0 ]; do
  case "$1" in
    --data-dir) DATA_DIR="${2:-}"; shift 2 ;;
    --build-dir) BUILD_DIR="${2:-}"; shift 2 ;;
    --static-dir) STATIC_DIR="${2:-}"; shift 2 ;;
    --port) PORT="${2:-}"; shift 2 ;;
    --caffeinate) CAFFEINATE=1; shift ;;
    -h|--help) sed -n '2,32p' "$0"; exit 0 ;;
    *) die "unknown argument: $1 (see --help)" ;;
  esac
done

case "$PORT" in ''|*[!0-9]*) die "--port must be a number" ;; esac
[ "$PORT" -ge 1024 ] && [ "$PORT" -le 65535 ] || die "--port must be between 1024 and 65535"
for p in "$DATA_DIR" "$BUILD_DIR" "$STATIC_DIR"; do
  case "$p" in /*) ;; *) die "paths must be absolute: $p" ;; esac
done

# ---- application ------------------------------------------------------------------
[ -x "$BUILD_DIR/tetl-server" ] || die "$BUILD_DIR/tetl-server not found; build the backend first (docs/LOCAL_MAC_SETUP.md §2)"
[ -x "$BUILD_DIR/tlx" ] || die "$BUILD_DIR/tlx not found; build the backend first"
[ -f "$STATIC_DIR/index.html" ] || die "$STATIC_DIR/index.html not found; build the frontend first (npm run build)"
BUILD="$(cd "$BUILD_DIR" && pwd -P)"
STATIC="$(cd "$STATIC_DIR" && pwd -P)"

# ---- data directory ---------------------------------------------------------------
[ ! -L "$DATA_DIR" ] || die "$DATA_DIR is a symlink (refusing)"
[ -d "$DATA_DIR" ] || die "$DATA_DIR does not exist. Initialise it once with scripts/init-local-trustledger.sh"
DATA="$(cd "$DATA_DIR" && pwd -P)"
case "$DATA/" in "$REPO"/*) die "the data directory must be outside the Git checkout ($REPO)" ;; esac
case "$DATA/" in */backend/data/*) die "refusing a development data directory (backend/data)" ;; esac
case "$STATIC/" in "$DATA"/*) die "the dashboard directory must not be inside the data directory" ;; esac
case "$DATA/" in "$STATIC"/*) die "the data directory must not be inside the dashboard directory" ;; esac
[ -f "$DATA/trustledger.sqlite" ] || die "$DATA is not initialised (no trustledger.sqlite). Run scripts/init-local-trustledger.sh"

is_hex_key() { [ -f "$1" ] && head -n 1 "$1" | tr -d ' \r' | grep -Eqx '[0-9a-fA-F]{64}'; }
MISSING=""
for k in keys/pii.key keys/org.key keys/backup.key witnesses/witness-1/witness.key; do
  is_hex_key "$DATA/$k" || MISSING="$MISSING $k"
done
[ -z "$MISSING" ] || die "required key file(s) missing or malformed:$MISSING. Nothing was started or generated; restore the complete data directory from a backup (docs/BACKUP_AND_RESTORE.md)"

FPR="$DATA.key-fingerprints.sha256"
if [ -f "$FPR" ]; then
  if ! (cd "$DATA" && sha256 -c "$FPR" > /dev/null 2>&1); then
    die "key files differ from the fingerprints recorded at initialisation ($FPR). Refusing to start with replaced keys"
  fi
else
  echo "start-local-trustledger: note: no key fingerprint file ($FPR); key identity not compared" >&2
fi

LOOSE="$(find "$DATA" \( -perm -004 -o -perm -040 -o -perm -002 -o -perm -020 \) -print 2>/dev/null | head -5 || true)"
[ -z "$LOOSE" ] || die "these entries are accessible to other users (expected 0700/0600): $LOOSE"

# ---- exclusivity ---------------------------------------------------------------------
if command -v lsof >/dev/null 2>&1; then
  LISTENER="$(lsof -nP -iTCP:"$PORT" -sTCP:LISTEN 2>/dev/null | awk 'NR>1 {print $1" (pid "$2") "$9}' || true)"
  [ -z "$LISTENER" ] || die "port $PORT is already in use by: $LISTENER. Stop it first (scripts/stop-local-trustledger.sh)"
  HOLDERS="$(lsof -n +D "$DATA" 2>/dev/null | awk 'NR>1 {print $1" (pid "$2")"}' | sort -u || true)"
  [ -z "$HOLDERS" ] || die "the data directory is open in: $HOLDERS (only one TrustLedger X process may use it)"
else
  die "lsof is required for the port and single-writer checks (Ubuntu/WSL2: sudo apt install lsof)"
fi

# ---- run (foreground) ------------------------------------------------------------------
cd "$(dirname "$DATA")"
echo "TrustLedger X (local only)"
echo "  URL       : http://127.0.0.1:$PORT"
echo "  data      : $DATA"
echo "  dashboard : $STATIC"
echo "  stop      : Ctrl+C here, or scripts/stop-local-trustledger.sh"
if [ "$CAFFEINATE" = 1 ] && [ "$(uname -s)" != Darwin ]; then
  die "--caffeinate is macOS-only"
fi
if [ "$CAFFEINATE" = 1 ]; then
  # exec keeps this PID, so caffeinate -w follows the server and ends with it.
  # (Background jobs of a non-interactive shell ignore Ctrl+C, so it stays up
  # until the server has exited.)
  /usr/bin/caffeinate -i -s -w $$ &
  echo "  sleep     : prevented while the server runs (caffeinate -i -s)"
fi
exec /usr/bin/env -i \
  HOME="$HOME" \
  PATH=/usr/bin:/bin \
  TLX_DATA_DIR="$DATA" \
  TLX_STATIC_DIR="$STATIC" \
  TLX_REQUIRE_EXISTING_KEYS=1 \
  TETL_PORT="$PORT" \
  TETL_CORS_ORIGIN="http://127.0.0.1:$PORT" \
  TLX_ORG_NAME="TrustLedger X (local)" \
  "$BUILD/tetl-server"
