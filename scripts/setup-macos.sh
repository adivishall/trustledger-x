#!/usr/bin/env bash
# TrustLedger X setup for macOS (Apple Silicon or Intel): checks prerequisites
# and builds everything. Installs nothing; missing tools are listed with the
# Homebrew command to run yourself.   Usage: bash scripts/setup-macos.sh [--with-tests]
set -euo pipefail
[ "$(uname -s)" = Darwin ] || { echo "This is the macOS setup; on Linux/WSL2 use scripts/setup-linux.sh" >&2; exit 2; }
case "$(uname -m)" in arm64|x86_64) ;; *) echo "Unsupported architecture $(uname -m)" >&2; exit 2 ;; esac
exec bash "$(dirname "$0")/build-all.sh" "$@"
