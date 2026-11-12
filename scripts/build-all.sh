#!/usr/bin/env bash
# TrustLedger X — check prerequisites, then build the C++ backend and the React
# frontend from this source tree. Used by setup-macos.sh and setup-linux.sh.
#
#   bash scripts/build-all.sh [--check-only] [--with-tests] [--jobs N]
#
# Never installs anything and never uses sudo: missing tools are listed with the
# command to install them. Outputs: backend/build/ and frontend/dist/.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
CHECK_ONLY=0
TESTS=0
JOBS="$( (command -v nproc >/dev/null && nproc) || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
while [ $# -gt 0 ]; do
  case "$1" in
    --check-only) CHECK_ONLY=1; shift ;;
    --with-tests) TESTS=1; shift ;;
    --jobs) JOBS="$2"; shift 2 ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

OS="$(uname -s)"
ARCH="$(uname -m)"
MISSING=()
need() { command -v "$1" >/dev/null 2>&1 || MISSING+=("$2"); }
ver_ge() { [ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -1)" = "$2" ]; }   # ver_ge HAVE WANT

echo "TrustLedger X build — $OS $ARCH"
case "$OS" in
  Darwin)
    need clang++ "Xcode Command Line Tools:  xcode-select --install"
    need cmake   "CMake 3.16+:               brew install cmake"
    need sqlite3 "SQLite CLI:                (ships with macOS)"
    need lsof    "lsof:                      (ships with macOS)"
    need node    "Node.js 20.19+ or 22.12+:  brew install node@22"
    need npm     "npm:                       comes with Node.js"
    if ! { [ -f /opt/homebrew/opt/openssl@3/include/openssl/evp.h ] || [ -f /usr/local/opt/openssl@3/include/openssl/evp.h ] || [ -n "${OPENSSL_ROOT_DIR:-}" ]; }; then
      MISSING+=("OpenSSL 3:                 brew install openssl@3")
    fi
    ;;
  Linux)
    need g++     "C++17 compiler:  sudo apt install build-essential"
    need cmake   "CMake 3.16+:     sudo apt install cmake"
    need sqlite3 "SQLite CLI:      sudo apt install sqlite3"
    need lsof    "lsof:            sudo apt install lsof"
    need node    "Node.js 20.19+ or 22.12+ (see docs/TEAMMATE_SETUP.md; Ubuntu's own nodejs package is often too old)"
    need npm     "npm:             comes with Node.js"
    [ -f /usr/include/openssl/evp.h ] || MISSING+=("OpenSSL 3 headers:  sudo apt install libssl-dev")
    [ -f /usr/include/sqlite3.h ] || MISSING+=("SQLite headers:     sudo apt install libsqlite3-dev")
    ;;
  *)
    echo "Unsupported OS '$OS'. On Windows use WSL2 with Ubuntu 22.04 or 24.04 (docs/TEAMMATE_SETUP.md)." >&2
    exit 2 ;;
esac
if command -v node >/dev/null 2>&1; then
  NODE_V="$(node -v | sed 's/^v//')"
  if ! { { ver_ge "$NODE_V" 20.19.0 && ! ver_ge "$NODE_V" 21.0.0; } || ver_ge "$NODE_V" 22.12.0; }; then
    MISSING+=("Node.js $NODE_V is too old: need 20.19+ or 22.12+")
  fi
fi
if command -v cmake >/dev/null 2>&1; then
  CMAKE_V="$(cmake --version | head -1 | awk '{print $3}')"
  ver_ge "$CMAKE_V" 3.16.0 || MISSING+=("CMake $CMAKE_V is too old: need 3.16+")
fi
if [ ${#MISSING[@]} -gt 0 ]; then
  echo "Missing prerequisites (nothing was built):"
  printf '  - %s\n' "${MISSING[@]}"
  exit 1
fi
echo "Prerequisites OK: cmake $(cmake --version | head -1 | awk '{print $3}'), node $(node -v), npm $(npm -v)"
[ "$CHECK_ONLY" = 1 ] && exit 0

echo "== backend (CMake Release build, $JOBS jobs)"
cmake -S "$REPO/backend" -B "$REPO/backend/build" -DCMAKE_BUILD_TYPE=Release > /dev/null
cmake --build "$REPO/backend/build" -j "$JOBS"
for b in tetl-server tlx tlx-verify tlx-tests tetl-tests; do [ -x "$REPO/backend/build/$b" ] || { echo "build did not produce $b" >&2; exit 1; }; done

echo "== frontend (npm ci + production build)"
( cd "$REPO/frontend" && npm ci --no-audit --no-fund && npm run build )
[ -f "$REPO/frontend/dist/index.html" ] || { echo "frontend build did not produce dist/index.html" >&2; exit 1; }

if [ "$TESTS" = 1 ]; then
  echo "== tests"
  ( cd "$REPO/backend/build" && ./tlx-tests | tail -1 && ./tetl-tests | tail -1 )
  if ver_ge "$(node -v | sed 's/^v//')" 22.18.0; then
    ( cd "$REPO/frontend" && npm test 2>&1 | grep -E '^# (tests|pass|fail)' )
  else
    echo "frontend unit tests skipped: they need Node 22.18+ (built-in TypeScript type stripping)"
  fi
fi
echo
echo "Build complete. Next: bash scripts/initialize-demo.sh"
