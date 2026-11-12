#!/usr/bin/env bash
# =============================================================================
# restore-trustledger.sh — restore a full backup made by backup-trustledger.sh
# into a NEW directory and prove it is complete and consistent.
#
#   scripts/restore-trustledger.sh --backup <backup-dir> --target <new-dir> \
#       --tlx <path/to/tlx> [--tighten-permissions]
#
# Order of operations (the script stops on the first failure):
#   1. The backup must be complete (MANIFEST.sha256, BACKUP-METADATA.txt,
#      data/; not a ".partial" directory) and every file must match the
#      manifest — checked IN PLACE before anything is copied.
#   2. --target must not exist (never overwritten); its parent must exist.
#      The copy is made in "<target>.partial", removed if any later step fails.
#   3. The copy is verified against the manifest again.
#   4. File-level checks BEFORE any TrustLedger X binary touches the copy:
#      keys/pii.key, keys/org.key, keys/backup.key and every witness.key and
#      device .key are 64-hex; witness.pub present; every device key has its
#      log database and vice versa. (A binary started on an incomplete copy
#      would otherwise generate replacement keys.)
#   5. Permissions: directories 0700, files 0600. Violations fail the restore
#      unless --tighten-permissions is given (which changes the NEW copy only).
#   6. Integrity: runs `tlx status` and `tlx verify full --no-record` on the
#      copy with TLX_REQUIRE_EXISTING_KEYS=1 (fail-closed: missing witness
#      logs or device state stop it). --no-record keeps the restored copy
#      byte-identical to the backup. --skip-integrity-check exists for
#      machines without a build; the result is then reported as NOT VERIFIED.
#   7. "<target>.partial" is renamed to <target>.
#
# The backup directory is only read. No running server is touched or
# re-pointed: the script prints the environment to use, nothing more.
# =============================================================================
set -euo pipefail
umask 077
# SHA-256 tool: shasum (macOS, perl) or sha256sum (GNU coreutils); same output format.
if command -v shasum >/dev/null 2>&1; then sha256() { shasum -a 256 "$@"; }
elif command -v sha256sum >/dev/null 2>&1; then sha256() { sha256sum "$@"; }
else echo "need shasum or sha256sum" >&2; exit 1; fi

die() { echo "restore-trustledger: ERROR: $*" >&2; exit 1; }
note() { echo "restore-trustledger: $*"; }

BACKUP=""
TARGET=""
TLX_BIN="${TLX_BIN:-}"
TIGHTEN=0
SKIP_INTEGRITY=0
while [ $# -gt 0 ]; do
  case "$1" in
    --backup) BACKUP="${2:-}"; shift 2 ;;
    --target) TARGET="${2:-}"; shift 2 ;;
    --tlx) TLX_BIN="${2:-}"; shift 2 ;;
    --tighten-permissions) TIGHTEN=1; shift ;;
    --skip-integrity-check) SKIP_INTEGRITY=1; shift ;;
    -h|--help) sed -n '2,32p' "$0"; exit 0 ;;
    *) die "unknown argument: $1 (see --help)" ;;
  esac
done
[ -n "$BACKUP" ] || die "--backup <backup-dir> is required"
[ -n "$TARGET" ] || die "--target <new-data-dir> is required"
case "$TARGET" in /*) ;; *) die "--target must be an absolute path" ;; esac
[ -d "$BACKUP" ] || die "backup $BACKUP is not a directory"
BK="$(cd "$BACKUP" && pwd -P)"
case "$BK" in *.partial) die "$BK is an incomplete backup (.partial)" ;; esac
[ -f "$BK/MANIFEST.sha256" ] || die "incomplete backup: MANIFEST.sha256 missing"
[ -f "$BK/BACKUP-METADATA.txt" ] || die "incomplete backup: BACKUP-METADATA.txt missing"
[ -d "$BK/data" ] || die "incomplete backup: data/ missing"
grep -q '^format: trustledger-x-full-backup/1$' "$BK/BACKUP-METADATA.txt" || die "unknown backup format"
if [ "$SKIP_INTEGRITY" != 1 ]; then
  [ -n "$TLX_BIN" ] || die "--tlx <path to the tlx binary> is required for the integrity check (or pass --skip-integrity-check)"
  [ -x "$TLX_BIN" ] || die "$TLX_BIN is not executable"
fi

[ ! -e "$TARGET" ] || die "$TARGET already exists (this script never overwrites; choose a new path)"
[ ! -e "$TARGET.partial" ] || die "$TARGET.partial already exists"
PARENT="$(dirname "$TARGET")"
[ -d "$PARENT" ] || die "parent directory $PARENT does not exist"
TGT="$(cd "$PARENT" && pwd -P)/$(basename "$TARGET")"
case "$TGT/" in "$BK"/*) die "target must not be inside the backup" ;; esac
SRC_DIR="$(sed -n 's/^source_data_dir: //p' "$BK/BACKUP-METADATA.txt")"
[ "$TGT" != "$SRC_DIR" ] || die "target is the original live data directory"

WORK="$(mktemp -d "${TMPDIR:-/tmp}/tlx-restore-work.XXXXXX")"
PARTIAL=""
cleanup() {
  status=$?
  rm -rf -- "$WORK"
  if [ $status -ne 0 ] && [ -n "$PARTIAL" ] && [ -d "$PARTIAL" ]; then
    case "$PARTIAL" in "$TGT.partial") rm -rf -- "$PARTIAL"; note "removed incomplete $PARTIAL" ;; esac
  fi
  exit $status
}
trap cleanup EXIT

verify_manifest() {   # $1 = data directory to check
  (cd "$1" && find . -type f -print | LC_ALL=C sort) > "$WORK/present.txt"
  sed 's/^[0-9a-f]\{64\}  //' "$BK/MANIFEST.sha256" | LC_ALL=C sort > "$WORK/listed.txt"
  if ! cmp -s "$WORK/present.txt" "$WORK/listed.txt"; then
    echo "files differ from the manifest:" >&2
    diff "$WORK/listed.txt" "$WORK/present.txt" | sed -n '1,20p' >&2 || true
    return 1
  fi
  if ! (cd "$1" && sha256 -c "$BK/MANIFEST.sha256" > "$WORK/check.txt" 2>&1); then
    grep -v ': OK$' "$WORK/check.txt" | sed -n '1,20p' >&2 || true
    return 1
  fi
}

# ---- 1. verify the backup in place -------------------------------------------------
verify_manifest "$BK/data" || die "the backup does not match its manifest (corrupted, incomplete or modified); nothing was restored"
note "backup verified: $(wc -l < "$BK/MANIFEST.sha256" | tr -d ' ') files match MANIFEST.sha256"
IND="$(sed -n 's/^independence: //p' "$BK/BACKUP-METADATA.txt")"
[ -z "$IND" ] || note "backup independence: $IND"

# ---- 2. copy into <target>.partial ----------------------------------------------------
mkdir "$TGT.partial"
PARTIAL="$TGT.partial"
rmdir "$PARTIAL"   # ditto/cp create it with the source's mode
if [ "$(uname -s)" = "Darwin" ]; then ditto "$BK/data" "$PARTIAL"; else cp -Rp "$BK/data" "$PARTIAL"; fi
[ -d "$PARTIAL" ] || die "copy failed"

# ---- 3. verify the copy ------------------------------------------------------------------
verify_manifest "$PARTIAL" || die "the restored copy does not match the manifest"

# ---- 4. file-level completeness (before any binary runs) ----------------------------------
PROBLEMS=""
add_problem() { PROBLEMS="$PROBLEMS
  - $1"; }
is_hex_key() { [ -f "$1" ] && head -n 1 "$1" | tr -d ' \r' | grep -Eqx '[0-9a-fA-F]{64}'; }
[ -f "$PARTIAL/trustledger.sqlite" ] || add_problem "trustledger.sqlite missing"
for k in pii org backup; do
  if [ ! -f "$PARTIAL/keys/$k.key" ]; then add_problem "keys/$k.key missing"
  elif ! is_hex_key "$PARTIAL/keys/$k.key"; then add_problem "keys/$k.key malformed"; fi
done
WITNESSES=0
if [ -d "$PARTIAL/witnesses" ]; then
  for w in "$PARTIAL"/witnesses/*/; do
    [ -d "$w" ] || continue
    WITNESSES=$((WITNESSES + 1))
    name="witnesses/$(basename "$w")"
    if ! is_hex_key "$w/witness.key"; then add_problem "$name/witness.key missing or malformed"; fi
    [ -f "$w/witness.pub" ] || add_problem "$name/witness.pub missing"
    [ -f "$w/witness-log.jsonl" ] || note "warning: $name has no witness-log.jsonl (fine only if it never cosigned; the integrity step decides)"
  done
fi
[ "$WITNESSES" -gt 0 ] || add_problem "no witness state (witnesses/*/witness.key)"
DEVICES=0
if [ -d "$PARTIAL/devices" ]; then
  for k in "$PARTIAL"/devices/*.key; do
    [ -e "$k" ] || continue
    DEVICES=$((DEVICES + 1))
    is_hex_key "$k" || add_problem "devices/$(basename "$k") malformed"
    [ -f "${k%.key}.sqlite" ] || add_problem "devices/$(basename "${k%.key}").sqlite missing"
  done
  for d in "$PARTIAL"/devices/*.sqlite; do
    [ -e "$d" ] || continue
    [ -f "${d%.sqlite}.key" ] || add_problem "devices/$(basename "${d%.sqlite}").key missing"
  done
fi
[ -z "$PROBLEMS" ] || die "the backup is incomplete:$PROBLEMS"
note "keys present: pii, org, backup; witnesses: $WITNESSES; devices: $DEVICES"

# ---- 5. permissions -------------------------------------------------------------------------
BAD="$( { find "$PARTIAL" -type d ! -perm 700 -print; find "$PARTIAL" -type f ! -perm 600 -print; } | sed "s|^$PARTIAL|.|" || true)"
if [ -n "$BAD" ]; then
  if [ "$TIGHTEN" = 1 ]; then
    find "$PARTIAL" -type d -exec chmod 700 {} +
    find "$PARTIAL" -type f -exec chmod 600 {} +
    note "tightened permissions of the NEW copy (directories 0700, files 0600)"
  else
    echo "$BAD" | sed -n '1,20p' >&2
    die "the entries above are not private (dirs 0700 / files 0600); re-run with --tighten-permissions to fix the NEW copy"
  fi
fi

# ---- 6. integrity with the real binary, fail-closed --------------------------------------
run_tlx() {
  env -i HOME="$HOME" PATH=/usr/bin:/bin TLX_DATA_DIR="$PARTIAL" TLX_REQUIRE_EXISTING_KEYS=1 "$TLX_BIN" "$@"
}
INTEGRITY="NOT VERIFIED (--skip-integrity-check)"
if [ "$SKIP_INTEGRITY" != 1 ]; then
  ( cd "$WORK" && run_tlx status ) > "$WORK/status.txt" 2>&1 || { cat "$WORK/status.txt" >&2; die "tlx status failed on the restored copy"; }
  if ! ( cd "$WORK" && run_tlx verify full --no-record ) > "$WORK/verify.txt" 2>&1; then
    cat "$WORK/verify.txt" >&2
    die "integrity verification FAILED on the restored copy"
  fi
  INTEGRITY="$(head -n 1 "$WORK/verify.txt")"
  sed 's/^/  /' "$WORK/status.txt"
fi

# ---- 7. publish -------------------------------------------------------------------------------
mv "$PARTIAL" "$TGT"
PARTIAL=""
note "OK: restored to $TGT"
note "integrity: $INTEGRITY"
note "the live data directory and the backup were not modified; no server was started or re-pointed."
note "to inspect it locally later: TLX_DATA_DIR=\"$TGT\" TLX_REQUIRE_EXISTING_KEYS=1 <tlx> status"
