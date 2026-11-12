#!/usr/bin/env bash
# Tests for scripts/backup-trustledger.sh and scripts/restore-trustledger.sh.
#
#   bash scripts/tests/test-backup-restore.sh <path/to/tlx>
#
# Uses ONLY synthetic data: a fresh `tlx seed-demo --public-demo --quiet`
# directory inside a new mktemp directory, which is removed at the end.
# Backups run in --test-mode (TLX_BACKUP_TEST_MODE=1) because the temp
# directory is on the internal disk; one case checks that the real (non-test)
# mode refuses exactly that.
set -euo pipefail
# SHA-256 tool: shasum (macOS, perl) or sha256sum (GNU coreutils); same output format.
if command -v shasum >/dev/null 2>&1; then sha256() { shasum -a 256 "$@"; }
elif command -v sha256sum >/dev/null 2>&1; then sha256() { sha256sum "$@"; }
else echo "need shasum or sha256sum" >&2; exit 1; fi
TLX="${1:?usage: test-backup-restore.sh <path/to/tlx>}"
case "$TLX" in /*) ;; *) TLX="$(cd "$(dirname "$TLX")" && pwd -P)/$(basename "$TLX")" ;; esac
[ -x "$TLX" ] || { echo "tlx binary not found: $TLX" >&2; exit 2; }
HERE="$(cd "$(dirname "$0")/.." && pwd -P)"
BACKUP_SH="$HERE/backup-trustledger.sh"
RESTORE_SH="$HERE/restore-trustledger.sh"

T="$(mktemp -d "${TMPDIR:-/tmp}/tlx-br-test.XXXXXX")"
T="$(cd "$T" && pwd -P)"
HOLDER=""
cleanup() {
  if [ -n "$HOLDER" ]; then kill "$HOLDER" 2>/dev/null || true; fi
  rm -rf -- "$T"
}
trap cleanup EXIT
export TMPDIR="$T"   # scripts' scratch dirs and test-mode roots stay inside $T

PASS=0
FAIL=0
ok() { PASS=$((PASS + 1)); echo "  ok    $1"; }
bad() { FAIL=$((FAIL + 1)); echo "  FAIL  $1"; sed 's/^/        | /' "$T/out" 2>/dev/null | head -15 || true; }
# expect_fail <name> <text-expected-in-output> <command...>
expect_fail() {
  local name="$1" text="$2"; shift 2
  if "$@" > "$T/out" 2>&1; then bad "$name (unexpectedly succeeded)"; return; fi
  if grep -qE -- "$text" "$T/out"; then ok "$name"; else bad "$name (missing '$text')"; fi
}
expect_ok() {
  local name="$1"; shift
  if "$@" > "$T/out" 2>&1; then ok "$name"; else bad "$name"; fi
}
manifest_of() { (cd "$1" && find . -type f ! -name '*-shm' -print | LC_ALL=C sort | while IFS= read -r f; do sha256 "$f"; done); }
mode_of() { if [ "$(uname -s)" = Darwin ]; then stat -f '%Lp' "$1"; else stat -c '%a' "$1"; fi; }
copy_tree() { cp -Rp "$1" "$2"; }
only_backup() { find "$1" -maxdepth 1 -name 'trustledger-backup-*' ! -name '*.partial' -print | head -1; }

echo "== preparing synthetic data in $T"
mkdir -p "$T/live" "$T/dest"
env -u TLX_REQUIRE_EXISTING_KEYS TLX_DATA_DIR="$T/live/production-demo" "$TLX" seed-demo --public-demo --quiet > /dev/null
SRC="$T/live/production-demo"
manifest_of "$SRC" > "$T/live.before"
export TLX_BACKUP_TEST_MODE=1

echo "== backup"
expect_fail "backup requires --dest" "--dest" bash "$BACKUP_SH" --source "$SRC"
expect_fail "backup requires absolute paths" "absolute" bash "$BACKUP_SH" --source "live/production-demo" --dest "$T/dest"
expect_fail "backup refuses a missing destination root" "does not exist" bash "$BACKUP_SH" --source "$SRC" --dest "$T/nowhere"
expect_fail "backup refuses a non-TrustLedger directory" "trustledger.sqlite" bash "$BACKUP_SH" --source "$T/dest" --dest "$T/live"
if [ "$(uname -s)" = Darwin ]; then
  expect_fail "real mode refuses same physical disk / unverified encryption" "same physical disk|encryption could not be verified" \
    env -u TLX_BACKUP_TEST_MODE bash "$BACKUP_SH" --source "$SRC" --dest "$T/dest"
else
  expect_fail "real mode refuses non-macOS hosts" "macOS only" env -u TLX_BACKUP_TEST_MODE bash "$BACKUP_SH" --source "$SRC" --dest "$T/dest"
fi
expect_fail "--test-mode needs the environment opt-in too" "TLX_BACKUP_TEST_MODE" \
  env -u TLX_BACKUP_TEST_MODE bash "$BACKUP_SH" --source "$SRC" --dest "$T/dest" --test-mode
[ -z "$(ls -A "$T/dest")" ] && ok "refused backups left nothing behind" || bad "refused backups left files"

sleep 60 3< "$SRC/trustledger.sqlite" &   # one process holding the database open
HOLDER=$!
sleep 1
expect_fail "backup refuses while a process has the database open" "open by the process" \
  bash "$BACKUP_SH" --source "$SRC" --dest "$T/dest" --test-mode
kill "$HOLDER" 2>/dev/null || true
wait "$HOLDER" 2>/dev/null || true
HOLDER=""
[ -z "$(ls -A "$T/dest")" ] && ok "no partial backup left after the refusal" || bad "partial backup left behind"

copy_tree "$SRC" "$T/live/with-symlink"
ln -s /etc/hosts "$T/live/with-symlink/evil-link"
expect_fail "backup refuses symlinks in the data directory" "symlinks" \
  bash "$BACKUP_SH" --source "$T/live/with-symlink" --dest "$T/dest" --test-mode

expect_ok "backup of the synthetic data directory" bash "$BACKUP_SH" --source "$SRC" --dest "$T/dest" --test-mode
B="$(only_backup "$T/dest")"
[ -n "$B" ] && [ -f "$B/MANIFEST.sha256" ] && [ -f "$B/BACKUP-METADATA.txt" ] && [ -d "$B/data/keys" ] \
  && ok "backup has data/, MANIFEST.sha256 and BACKUP-METADATA.txt" || bad "backup layout"
grep -q '^test_mode: yes' "$B/BACKUP-METADATA.txt" && ok "metadata marks test mode" || bad "metadata test mode"
grep -q '^app_source_revision: ' "$B/BACKUP-METADATA.txt" && ok "metadata records the source revision" || bad "metadata revision"
for f in keys/pii.key keys/org.key keys/backup.key witnesses/witness-1/witness.key witnesses/witness-1/witness-log.jsonl; do
  [ -f "$B/data/$f" ] || { bad "backup is missing $f"; continue; }
done
ok "backup contains keys, witness key and witness log"
ls "$B/data/devices/"*.key > /dev/null 2>&1 && ls "$B/data/devices/"*.sqlite > /dev/null 2>&1 \
  && ok "backup contains device keys and device logs" || bad "device state missing from backup"
[ "$(mode_of "$B/data/keys/org.key")" = 600 ] && ok "permissions preserved in the backup" || bad "permissions not preserved"
if grep -rq "$(head -c 16 "$SRC/keys/org.key")" "$T/out"; then bad "backup output printed key material"; else ok "backup output contains no key material"; fi
manifest_of "$SRC" > "$T/live.after"
cmp -s "$T/live.before" "$T/live.after" && ok "live directory unchanged by backup" || bad "live directory changed"

echo "== restore"
R="$T/restored/production-demo"
mkdir -p "$T/restored"
manifest_of "$B" > "$T/backup.before"
expect_fail "restore requires --tlx (or explicit skip)" "--tlx" bash "$RESTORE_SH" --backup "$B" --target "$R"
expect_ok "restore into a new directory with integrity check" bash "$RESTORE_SH" --backup "$B" --target "$R" --tlx "$TLX"
grep -q "valid" "$T/out" && ok "integrity verification reports valid" || bad "integrity result"
# -shm is SQLite's rebuildable shared-memory index; everything else (the database included) must be identical.
diff -r -x '*-shm' "$B/data" "$R" > /dev/null && ok "restored files identical to the backup (database included)" || bad "restored files differ"
[ "$(mode_of "$R")" = 700 ] && [ "$(mode_of "$R/keys/pii.key")" = 600 ] && ok "restored permissions are 0700/0600" || bad "restored permissions"
expect_fail "restore refuses an existing target" "already exists" bash "$RESTORE_SH" --backup "$B" --target "$R" --tlx "$TLX"
manifest_of "$B" > "$T/backup.after"
cmp -s "$T/backup.before" "$T/backup.after" && ok "backup unchanged by restore" || bad "backup changed"

copy_tree "$B" "$T/corrupt"
printf 'x' >> "$T/corrupt/data/keys/org.key"
expect_fail "restore refuses a corrupted backup" "does not match its manifest" \
  bash "$RESTORE_SH" --backup "$T/corrupt" --target "$T/restored/from-corrupt" --tlx "$TLX"
[ ! -e "$T/restored/from-corrupt" ] && [ ! -e "$T/restored/from-corrupt.partial" ] && ok "nothing restored from the corrupted backup" || bad "corrupt restore left files"

copy_tree "$B" "$T/no-manifest"
rm "$T/no-manifest/MANIFEST.sha256"
expect_fail "restore refuses a backup without manifest" "MANIFEST.sha256 missing" \
  bash "$RESTORE_SH" --backup "$T/no-manifest" --target "$T/restored/x1" --tlx "$TLX"
copy_tree "$B" "$T/inprogress.partial"
expect_fail "restore refuses an unfinished .partial backup" "incomplete backup" \
  bash "$RESTORE_SH" --backup "$T/inprogress.partial" --target "$T/restored/x2" --tlx "$TLX"
copy_tree "$B" "$T/extra-file"
echo "unexpected" > "$T/extra-file/data/unexpected.txt"
expect_fail "restore refuses files not in the manifest" "differ from the manifest" \
  bash "$RESTORE_SH" --backup "$T/extra-file" --target "$T/restored/x3" --tlx "$TLX"

# Backups whose manifest is consistent but whose content is incomplete.
backup_variant() {   # $1 name, $2 damage command (run inside the copied data dir)
  local src="$T/live/$1"
  copy_tree "$SRC" "$src"
  (cd "$src" && eval "$2")
  mkdir -p "$T/dest-$1"
  bash "$BACKUP_SH" --source "$src" --dest "$T/dest-$1" --test-mode > /dev/null 2>&1 || true
  only_backup "$T/dest-$1"
}
BV="$(backup_variant no-org-key 'rm keys/org.key')"
expect_fail "restore refuses a backup without keys/org.key (before running tlx)" "keys/org.key missing" \
  bash "$RESTORE_SH" --backup "$BV" --target "$T/restored/no-org" --tlx "$TLX"
[ ! -e "$T/restored/no-org" ] && [ ! -e "$T/restored/no-org.partial" ] && ok "no key was generated for the incomplete backup" || bad "incomplete restore left files"
BV="$(backup_variant malformed-pii 'printf "short\n" > keys/pii.key')"
expect_fail "restore refuses a malformed keys/pii.key" "keys/pii.key malformed" \
  bash "$RESTORE_SH" --backup "$BV" --target "$T/restored/bad-pii" --tlx "$TLX"
BV="$(backup_variant no-device-log 'rm devices/*.sqlite')"
expect_fail "restore refuses missing device logs" "sqlite missing" \
  bash "$RESTORE_SH" --backup "$BV" --target "$T/restored/no-dev" --tlx "$TLX"
BV="$(backup_variant no-witness-key 'rm witnesses/witness-1/witness.key')"
expect_fail "restore refuses a missing witness key" "witness.key missing" \
  bash "$RESTORE_SH" --backup "$BV" --target "$T/restored/no-wk" --tlx "$TLX"
BV="$(backup_variant no-witness-log 'rm witnesses/witness-1/witness-log.jsonl')"
expect_fail "fail-closed tlx refuses a missing witness log" "witness-log.jsonl" \
  bash "$RESTORE_SH" --backup "$BV" --target "$T/restored/no-wl" --tlx "$TLX"
[ ! -e "$T/restored/no-wl" ] && ok "restore with missing witness log was not published" || bad "witness-log restore published"
BV="$(backup_variant loose-perms 'chmod 644 keys/pii.key')"
expect_fail "restore reports non-private permissions" "not private" \
  bash "$RESTORE_SH" --backup "$BV" --target "$T/restored/perm" --tlx "$TLX"
expect_ok "restore --tighten-permissions fixes the NEW copy only" \
  bash "$RESTORE_SH" --backup "$BV" --target "$T/restored/perm2" --tlx "$TLX" --tighten-permissions
[ "$(mode_of "$T/restored/perm2/keys/pii.key")" = 600 ] && [ "$(mode_of "$BV/data/keys/pii.key")" = 644 ] \
  && ok "only the restored copy was tightened" || bad "tighten-permissions scope"

manifest_of "$SRC" > "$T/live.final"
cmp -s "$T/live.before" "$T/live.final" && ok "live synthetic directory never modified" || bad "live directory modified"

echo
echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
