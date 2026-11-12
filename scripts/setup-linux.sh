#!/usr/bin/env bash
# TrustLedger X setup for Ubuntu/Debian Linux and Windows WSL2 (Ubuntu): checks
# prerequisites and builds everything. Never runs sudo; missing packages are
# listed with the apt command to run yourself.   Usage: bash scripts/setup-linux.sh [--with-tests]
set -euo pipefail
[ "$(uname -s)" = Linux ] || { echo "This is the Linux setup; on macOS use scripts/setup-macos.sh" >&2; exit 2; }
if [ -r /etc/os-release ]; then
  . /etc/os-release
  case "${ID:-}${ID_LIKE:-}" in *ubuntu*|*debian*) ;; *) echo "note: tested on Ubuntu 24.04; '$PRETTY_NAME' may need different package names" ;; esac
fi
exec bash "$(dirname "$0")/build-all.sh" "$@"
