#!/bin/sh
# TrustLedger X — container entrypoint.
#
# First start (no database yet): create a fresh synthetic demo in
# $TLX_DATA_DIR with new keys. The five passwords come from
# TLX_DEMO_PASSWORD_ADMIN, _OPERATOR, _APPROVER1, _APPROVER2 and _AUDITOR
# (the host's secret settings); they are never printed or written to a file.
#
# Every start: run the server fail-closed (TLX_REQUIRE_EXISTING_KEYS=1), so a
# missing or replaced key stops it instead of silently creating new ones.
# Without a persistent disk the data resets whenever the container restarts.
set -eu
umask 077

DATA="${TLX_DATA_DIR:?TLX_DATA_DIR must be set}"
case "$DATA" in /*) ;; *) echo "entrypoint: TLX_DATA_DIR must be absolute" >&2; exit 1 ;; esac
export TETL_PORT="${PORT:-8080}"

if [ ! -f "$DATA/trustledger.sqlite" ]; then
  if [ -e "$DATA" ] && [ -n "$(ls -A "$DATA")" ]; then
    echo "entrypoint: $DATA is not empty but has no database; refusing to seed over it" >&2
    exit 1
  fi
  echo "entrypoint: first start, creating a fresh synthetic demo in $DATA"
  env -u TLX_REQUIRE_EXISTING_KEYS /app/bin/tlx seed-demo --public-demo --quiet --passwords-from-env
fi

# The server never needs the demo passwords: drop them from its environment.
unset TLX_DEMO_PASSWORD_ADMIN TLX_DEMO_PASSWORD_OPERATOR TLX_DEMO_PASSWORD_APPROVER1 \
      TLX_DEMO_PASSWORD_APPROVER2 TLX_DEMO_PASSWORD_AUDITOR
export TLX_REQUIRE_EXISTING_KEYS=1
exec /app/bin/tetl-server
