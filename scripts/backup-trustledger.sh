#!/usr/bin/env bash
# =============================================================================
# backup-trustledger.sh — full, cold, verified copy of a TrustLedger X data
# directory onto an INDEPENDENT, ENCRYPTED volume (macOS).
#
#   scripts/backup-trustledger.sh --source <data-dir> --dest <backup-root>
#   scripts/backup-trustledger.sh --source <data-dir> --dest <local-dir> --same-device
#
# --same-device allows a destination on the SAME physical disk (e.g. a local
# backups folder on this Mac's SSD) for convenience. Such a backup protects
# against accidental deletion, a bad restore or a corrupted data directory —
# NOT against loss, theft or failure of this Mac or its SSD. It is labelled
# "SAME DEVICE" in BACKUP-METADATA.txt and in the output. Encryption is still
# required (the internal disk qualifies when FileVault is on).
#
# What it copies: the WHOLE data directory — trustledger.sqlite (+ -wal/-shm
# if present), keys/ (pii, org, backup), witnesses/ (keys, public keys,
# checkpoint logs), devices/ (device keys and logs), sandbox/, backups/,
# reports/, exports/ and anything else in it. This is different from the
# in-app "encrypted backup" (tlx backup create), which contains the database
# ONLY and cannot be decrypted without keys/backup.key.
#
# Safety rules (each is enforced; the script stops on the first failure):
#   * --source and --dest are both required, absolute, and must not overlap.
#   * The source must look like a TrustLedger X data directory.
#   * Refuses while ANY process has a file under the source open (lsof), i.e.
#     stop the server first; a hot copy of SQLite + keys is not consistent.
#   * Refuses symlinks, FIFOs, sockets or device files inside the source.
#   * Refuses a destination on the same PHYSICAL disk as the source
#     (APFS volumes in one container, and disk images stored on that disk,
#     count as the same disk) unless --same-device is given.
#   * Refuses a destination whose encryption cannot be verified: the volume
#     must be APFS-encrypted / FileVault, or a mounted encrypted disk image.
#   * Never formats, erases, mounts, unlocks or reconfigures any disk.
#   * Writes into a NEW directory <dest>/trustledger-backup-<UTC>-<pid>; an
#     existing directory is never reused or overwritten. Work happens in
#     "<name>.partial"; only that directory (created by this run) is removed
#     if the run fails.
#   * SHA-256 manifest of the source; every copied file is verified against
#     it; file permissions are compared; metadata records time and revision.
#   * Never prints key contents (only file names and hashes).
#
# Test mode (synthetic data only): set TLX_BACKUP_TEST_MODE=1 AND pass
# --test-mode. Device/encryption checks are skipped, both paths must be under
# the temporary directory, and the metadata is marked "NOT AN INDEPENDENT
# BACKUP". Used by scripts/tests/test-backup-restore.sh.
# =============================================================================
set -euo pipefail
umask 077
# SHA-256 tool: shasum (macOS, perl) or sha256sum (GNU coreutils); same output format.
if command -v shasum >/dev/null 2>&1; then sha256() { shasum -a 256 "$@"; }
elif command -v sha256sum >/dev/null 2>&1; then sha256() { sha256sum "$@"; }
else echo "need shasum or sha256sum" >&2; exit 1; fi

die() { echo "backup-trustledger: ERROR: $*" >&2; exit 1; }
note() { echo "backup-trustledger: $*"; }

SOURCE=""
DEST=""
TEST_MODE=0
SAME_DEVICE=0
while [ $# -gt 0 ]; do
  case "$1" in
    --source) SOURCE="${2:-}"; shift 2 ;;
    --dest) DEST="${2:-}"; shift 2 ;;
    --test-mode) TEST_MODE=1; shift ;;
    --same-device) SAME_DEVICE=1; shift ;;
    -h|--help) sed -n '2,40p' "$0"; exit 0 ;;
    *) die "unknown argument: $1 (see --help)" ;;
  esac
done
[ -n "$SOURCE" ] || die "--source <data-dir> is required"
[ -n "$DEST" ] || die "--dest <backup-root on an encrypted external volume> is required"
case "$SOURCE" in /*) ;; *) die "--source must be an absolute path" ;; esac
case "$DEST" in /*) ;; *) die "--dest must be an absolute path" ;; esac
[ -d "$SOURCE" ] || die "source $SOURCE is not a directory"
[ -d "$DEST" ] || die "destination root $DEST does not exist (this script never creates or mounts volumes)"
[ -w "$DEST" ] || die "destination root $DEST is not writable"

SRC="$(cd "$SOURCE" && pwd -P)"
DST="$(cd "$DEST" && pwd -P)"
case "$DST/" in "$SRC"/*) die "destination is inside the source directory" ;; esac
case "$SRC/" in "$DST"/*) die "source is inside the destination directory" ;; esac
[ -f "$SRC/trustledger.sqlite" ] || die "$SRC does not contain trustledger.sqlite (not a TrustLedger X data directory?)"
[ -d "$SRC/keys" ] || die "$SRC has no keys/ directory (not a TrustLedger X data directory?)"

OS="$(uname -s)"
if [ "$TEST_MODE" = 1 ]; then
  [ "${TLX_BACKUP_TEST_MODE:-}" = 1 ] || die "--test-mode also needs TLX_BACKUP_TEST_MODE=1"
  TMPROOT="$(cd "${TMPDIR:-/tmp}" && pwd -P)"
  case "$SRC/" in "$TMPROOT"/*|/tmp/*|/private/tmp/*) ;; *) die "test mode: source must be under $TMPROOT" ;; esac
  case "$DST/" in "$TMPROOT"/*|/tmp/*|/private/tmp/*) ;; *) die "test mode: destination must be under $TMPROOT" ;; esac
  note "TEST MODE: device and encryption checks skipped (synthetic data only)"
elif [ "$OS" != "Darwin" ]; then
  die "this script verifies disks with diskutil/hdiutil and supports macOS only"
fi

# ---- 1. nothing may have the data open ----------------------------------------
command -v lsof >/dev/null 2>&1 || die "lsof is required to prove the server is stopped"
OPEN="$(lsof -n +D "$SRC" 2>/dev/null | awk 'NR>1 {print $1" (pid "$2")"}' | sort -u || true)"
if [ -n "$OPEN" ]; then
  echo "$OPEN" >&2
  die "files under $SRC are open by the process(es) above; stop TrustLedger X (and any tlx command) first"
fi
for f in "$SRC/trustledger.sqlite-wal"; do
  if [ -s "$f" ]; then
    note "warning: $(basename "$f") is not empty although no process has it open (the server did not shut down cleanly); it is copied too and SQLite will recover it on open"
  fi
done

# ---- 2. only regular files and directories --------------------------------------
ODD="$(find "$SRC" ! -type f ! -type d -print | head -5 || true)"
[ -z "$ODD" ] || die "source contains symlinks or special files (refusing): $ODD"
NL="$(find "$SRC" -name '*
*' -print | head -1 || true)"
[ -z "$NL" ] || die "source contains a file name with a newline (refusing)"

# ---- 3. independent, encrypted destination -------------------------------------
WORK=""            # scratch directory created by this run
PARTIAL=""         # output directory created by this run (removed on failure)
FINAL=""
cleanup() {
  status=$?
  if [ -n "$WORK" ] && [ -d "$WORK" ]; then rm -rf -- "$WORK"; fi
  if [ $status -ne 0 ] && [ -n "$PARTIAL" ] && [ -d "$PARTIAL" ]; then
    case "$PARTIAL" in "$DST"/trustledger-backup-*.partial) rm -rf -- "$PARTIAL"; note "removed incomplete $PARTIAL" ;; esac
  fi
  exit $status
}
trap cleanup EXIT
WORK="$(mktemp -d "${TMPDIR:-/tmp}/tlx-backup-work.XXXXXX")"

plist_get() { plutil -extract "$2" raw -o - "$1" 2>/dev/null || true; }
volume_device() { df -P "$1" | awk 'NR==2 {print $1}'; }
volume_mount() { df -P "$1" | awk 'NR==2 {for (i=6;i<=NF;i++) printf "%s%s", $i, (i<NF?" ":""); print ""}'; }

# Prints the backing image path of whole disk $1 (e.g. disk5) if it is a disk image.
image_for_disk() {
  local info="$WORK/hdiutil.plist" i j dev path
  hdiutil info -plist > "$info" 2>/dev/null || return 0
  i=0
  while :; do
    path="$(plist_get "$info" "images.$i.image-path")"
    [ -n "$path" ] || break
    j=0
    while :; do
      dev="$(plist_get "$info" "images.$i.system-entities.$j.dev-entry")"
      [ -n "$dev" ] || break
      if [ "$dev" = "/dev/$1" ]; then echo "$path"; return 0; fi
      j=$((j + 1))
    done
    i=$((i + 1))
  done
}

# Prints "<physical-whole-disk>|<encrypted yes/no>|<how>" for the volume holding $1.
describe_volume() {
  local path="$1" depth="${2:-0}" dev info store whole proto enc fv image sinfo
  [ "$depth" -lt 4 ] || { echo "unknown|no|too many nested disk images"; return; }
  dev="$(volume_device "$path")"
  info="$WORK/vol-$depth.plist"
  diskutil info -plist "$dev" > "$info" 2>/dev/null || { echo "unknown|no|diskutil cannot describe $dev"; return; }
  enc="$(plist_get "$info" Encryption)"
  fv="$(plist_get "$info" FileVault)"
  store="$(plist_get "$info" APFSPhysicalStores.0.APFSPhysicalStore)"
  if [ -n "$store" ]; then
    sinfo="$WORK/store-$depth.plist"
    diskutil info -plist "$store" > "$sinfo" 2>/dev/null || true
    whole="$(plist_get "$sinfo" ParentWholeDisk)"
    proto="$(plist_get "$sinfo" BusProtocol)"
  else
    whole="$(plist_get "$info" ParentWholeDisk)"
    proto="$(plist_get "$info" BusProtocol)"
  fi
  [ -n "$whole" ] || { echo "unknown|no|cannot determine the physical disk"; return; }
  if [ "$proto" = "Disk Image" ]; then
    image="$(image_for_disk "$whole")"
    [ -n "$image" ] || { echo "unknown|no|disk image without a known backing file"; return; }
    local backing encImg
    backing="$(describe_volume "$(dirname "$image")" $((depth + 1)))"
    encImg="no"
    if [ "$enc" = "true" ] || [ "$fv" = "true" ]; then encImg="yes"; fi
    if hdiutil isencrypted "$image" 2>/dev/null | grep -qi 'encrypted: YES'; then encImg="yes"; fi
    echo "${backing%%|*}|$encImg|disk image $image"
    return
  fi
  if [ "$enc" = "true" ] || [ "$fv" = "true" ]; then
    echo "$whole|yes|APFS encryption/FileVault on $dev"
  else
    echo "$whole|no|$dev is not encrypted"
  fi
}

DEST_ENC="test-mode"
INDEPENDENCE="test mode — NOT AN INDEPENDENT BACKUP"
if [ "$TEST_MODE" != 1 ]; then
  SRC_DESC="$(describe_volume "$SRC")"
  DST_DESC="$(describe_volume "$DST")"
  SRC_DISK="${SRC_DESC%%|*}"
  DST_DISK="${DST_DESC%%|*}"
  DST_REST="${DST_DESC#*|}"
  DST_IS_ENC="${DST_REST%%|*}"
  DEST_ENC="${DST_REST#*|}"
  [ "$SRC_DISK" != "unknown" ] || die "cannot identify the physical disk of the source (${SRC_DESC##*|})"
  [ "$DST_DISK" != "unknown" ] || die "cannot identify the physical disk of the destination (${DST_DESC##*|})"
  if [ "$SRC_DISK" = "$DST_DISK" ]; then
    [ "$SAME_DEVICE" = 1 ] || die "destination is on the same physical disk ($SRC_DISK) as the live data; use an external drive or another computer (or pass --same-device for a clearly labelled same-device backup)"
    INDEPENDENCE="SAME DEVICE ($SRC_DISK) — protects against accidental deletion or corruption of the data directory only, NOT against loss, theft or failure of this Mac or its SSD"
    note "WARNING: SAME-DEVICE backup on $SRC_DISK. This is not disaster recovery; keep an independent copy on an external encrypted drive as well."
  else
    INDEPENDENCE="separate physical disk ($DST_DISK; live data on $SRC_DISK)"
  fi
  [ "$DST_IS_ENC" = "yes" ] || die "destination encryption could not be verified ($DEST_ENC). Use an APFS (Encrypted) volume or an encrypted disk image; this script never encrypts or reformats disks"
  note "destination: $(volume_mount "$DST") on $DST_DISK ($DEST_ENC); source on $SRC_DISK"
fi

# ---- 4. space --------------------------------------------------------------------
NEED_KB=$(( $(du -sk "$SRC" | awk '{print $1}') * 11 / 10 + 10240 ))
FREE_KB="$(df -Pk "$DST" | awk 'NR==2 {print $4}')"
[ "$FREE_KB" -gt "$NEED_KB" ] || die "not enough space on the destination (need ~${NEED_KB} KiB, free ${FREE_KB} KiB)"

# ---- 5. copy into a NEW directory ----------------------------------------------
STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
NAME="trustledger-backup-$STAMP-$$"
FINAL="$DST/$NAME"
[ ! -e "$FINAL" ] || die "$FINAL already exists (refusing to overwrite)"
[ ! -e "$FINAL.partial" ] || die "$FINAL.partial already exists (refusing to overwrite)"
mkdir "$FINAL.partial"
PARTIAL="$FINAL.partial"

note "copying $SRC"
if [ "$OS" = "Darwin" ]; then
  ditto "$SRC" "$PARTIAL/data"          # preserves modes, ACLs, extended attributes
else
  cp -Rp "$SRC" "$PARTIAL/data"
fi

# ---- 6. manifest of the SOURCE, verified against the COPY -----------------------
(cd "$SRC" && find . -type f -print | LC_ALL=C sort) > "$WORK/files.txt"
(cd "$SRC" && while IFS= read -r f; do sha256 "$f"; done < "$WORK/files.txt") > "$PARTIAL/MANIFEST.sha256"
(cd "$PARTIAL/data" && find . -type f -print | LC_ALL=C sort) > "$WORK/copied.txt"
cmp -s "$WORK/files.txt" "$WORK/copied.txt" || die "the copy does not contain exactly the source's files"
if ! (cd "$PARTIAL/data" && sha256 -c "$PARTIAL/MANIFEST.sha256" > "$WORK/verify.txt" 2>&1); then
  grep -v ': OK$' "$WORK/verify.txt" >&2 || true
  die "verification of the copy failed (did something modify the source during the copy?)"
fi

perm_list() {
  if [ "$OS" = "Darwin" ]; then (cd "$1" && find . -exec stat -f '%Lp %N' {} + | LC_ALL=C sort -k2)
  else (cd "$1" && find . -exec stat -c '%a %n' {} + | LC_ALL=C sort -k2); fi
}
perm_list "$SRC" > "$PARTIAL/PERMISSIONS.txt"
perm_list "$PARTIAL/data" > "$WORK/perms-copy.txt"
cmp -s "$PARTIAL/PERMISSIONS.txt" "$WORK/perms-copy.txt" || die "file permissions were not preserved in the copy"

# ---- 7. metadata -----------------------------------------------------------------
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd -P)"
REV="$(git -C "$SCRIPT_DIR/.." rev-parse HEAD 2>/dev/null || echo unknown)"
DIRTY=""
if [ "$REV" != unknown ] && [ -n "$(git -C "$SCRIPT_DIR/.." status --porcelain 2>/dev/null)" ]; then DIRTY=" (working tree has uncommitted changes)"; fi
FILES="$(wc -l < "$WORK/files.txt" | tr -d ' ')"
{
  echo "format: trustledger-x-full-backup/1"
  echo "created_utc: $STAMP"
  echo "source_data_dir: $SRC"
  echo "app_source_revision: $REV$DIRTY"
  echo "files: $FILES"
  echo "source_size_kib: $(du -sk "$SRC" | awk '{print $1}')"
  echo "destination_encryption: $DEST_ENC"
  echo "independence: $INDEPENDENCE"
  if [ "$TEST_MODE" = 1 ]; then echo "test_mode: yes — NOT AN INDEPENDENT BACKUP"; else echo "test_mode: no"; fi
  echo "key_files:"
  (cd "$SRC" && { find ./keys ./witnesses ./devices -type f \( -name '*.key' -o -name 'witness.pub' -o -name 'witness-log.jsonl' \) -print 2>/dev/null || true; } | LC_ALL=C sort | sed 's/^/  /')
  echo "consistency: cold copy (no process had the data directory open)"
} > "$PARTIAL/BACKUP-METADATA.txt"

mv "$PARTIAL" "$FINAL"
PARTIAL=""
note "OK: $FINAL"
note "     independence: $INDEPENDENCE"
note "     $FILES files verified against MANIFEST.sha256; permissions preserved"
note "next: test it with scripts/restore-trustledger.sh --backup \"$FINAL\" --target <new empty path> --tlx <path to tlx>"
