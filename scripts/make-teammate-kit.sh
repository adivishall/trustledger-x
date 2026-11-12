#!/usr/bin/env bash
# TrustLedger X — build the portable teammate kit from THIS working tree.
#
#   bash scripts/make-teammate-kit.sh /absolute/path/TrustLedgerX_Teammate_Kit.zip
#
# Contents: every tracked file plus untracked files that .gitignore does not
# exclude (so uncommitted work is included), under TrustLedgerX_Teammate_Kit/.
# Never included: .git, build outputs, node_modules, databases, WAL/SHM files,
# keys, credentials, .env files, backups, docs/research (all enforced below,
# independently of .gitignore). Documentation commands that name this
# machine's folder layout are rewritten to a neutral placeholder.
# Adds README_FOR_TEAMMATE.md and PACKAGE_MANIFEST.sha256, then re-checks the
# archive. Refuses to overwrite an existing file.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd -P)"
OUT="${1:-}"
die() { echo "make-teammate-kit: ERROR: $*" >&2; exit 1; }
[ -n "$OUT" ] || die "usage: $0 /absolute/path/TrustLedgerX_Teammate_Kit.zip"
case "$OUT" in /*.zip) ;; *) die "output must be an absolute path ending in .zip" ;; esac
[ ! -e "$OUT" ] || die "$OUT already exists; move it away first (never overwritten)"
command -v zip >/dev/null && command -v unzip >/dev/null || die "zip and unzip are required"
if command -v shasum >/dev/null 2>&1; then sha256() { shasum -a 256 "$@"; }; else sha256() { sha256sum "$@"; }; fi

STAGE="$(mktemp -d "${TMPDIR:-/tmp}/tlx-kit.XXXXXX")"
trap 'rm -rf -- "$STAGE"' EXIT
KIT="$STAGE/TrustLedgerX_Teammate_Kit"
mkdir -p "$KIT"

cd "$REPO"
LIST="$STAGE/files.txt"
{ git ls-files; git ls-files --others --exclude-standard; } | LC_ALL=C sort -u > "$LIST"
# Hard exclusions (defence in depth, independent of .gitignore).
EXCL='(^|/)\.git(/|$)|(^|/)node_modules/|(^|/)build(-[^/]*)?/|^frontend/dist/|^backend/data/|\.sqlite$|\.sqlite-(wal|shm)$|\.db$|\.key$|\.pem$|\.p12$|(^|/)\.env|demo-credentials|credentials\.txt$|^docs/research/|confidential|\.tar\.gz$|\.zip$|(^|/)\.DS_Store$|(^|/)\.claude/'
grep -E -v "$EXCL" "$LIST" > "$STAGE/keep.txt"
while IFS= read -r f; do
  [ -f "$f" ] || continue
  mkdir -p "$KIT/$(dirname "$f")"
  cp -p "$f" "$KIT/$f"
done < "$STAGE/keep.txt"

# Neutral placeholder for this machine's folder layout in documentation.
find "$KIT" -name '*.md' -type f | while IFS= read -r md; do
  sed -i.bak -e 's#"\$HOME/Projects/OOP cp/trustledger-x-github"#"/path/to/TrustLedgerX_Teammate_Kit"#g' \
             -e 's#\$HOME/Projects/OOP cp/trustledger-x-github#/path/to/TrustLedgerX_Teammate_Kit#g' "$md"
  rm -f "$md.bak"
done
cp "$REPO/docs/TEAMMATE_HANDOFF.md" "$KIT/README_FOR_TEAMMATE.md"
sed -i.bak -e 's#](TEAMMATE_SETUP.md)#](docs/TEAMMATE_SETUP.md)#g' -e 's#](MAAM_DEMO_RUNBOOK.md)#](docs/MAAM_DEMO_RUNBOOK.md)#g' \
           -e 's#](TROUBLESHOOTING.md)#](docs/TROUBLESHOOTING.md)#g' "$KIT/README_FOR_TEAMMATE.md"
rm -f "$KIT/README_FOR_TEAMMATE.md.bak"
chmod +x "$KIT"/scripts/*.sh "$KIT"/scripts/tests/*.sh "$KIT"/scripts/qa/*.sh 2>/dev/null || true

# Safety re-check of the staged tree.
BAD="$(cd "$KIT" && find . -type f | grep -E "$EXCL" || true)"
[ -z "$BAD" ] || die "excluded files slipped into the kit: $BAD"
# This machine's home folder must not appear anywhere; neither may any other
# user's absolute home path (test fixtures use /Users/someone/) or key material.
LEAK="$( { grep -rlF "$HOME/" "$KIT" 2>/dev/null || true
           grep -rlE '/Users/[a-z][a-z0-9_-]+/|/home/[a-z][a-z0-9_-]+/|BEGIN [A-Z ]*PRIVATE KEY' "$KIT" 2>/dev/null \
             | xargs grep -L -E '/Users/someone/' 2>/dev/null || true; } | sort -u)"
[ -z "$LEAK" ] || die "personal paths or key material found in: $LEAK"

( cd "$KIT" && find . -type f ! -name PACKAGE_MANIFEST.sha256 | LC_ALL=C sort | sed 's#^\./##' | while IFS= read -r f; do sha256 "$f"; done ) > "$KIT/PACKAGE_MANIFEST.sha256"
( cd "$STAGE" && COPYFILE_DISABLE=1 zip -q -r -X "$OUT" TrustLedgerX_Teammate_Kit )

# Verify the archive: extract into a fresh directory and check every hash.
CHECK="$STAGE/check"
mkdir "$CHECK"
( cd "$CHECK" && unzip -q "$OUT" && cd TrustLedgerX_Teammate_Kit && sha256 -c PACKAGE_MANIFEST.sha256 > /dev/null ) || die "archive verification failed"
FILES="$(wc -l < "$KIT/PACKAGE_MANIFEST.sha256" | tr -d ' ')"
echo "make-teammate-kit: wrote $OUT"
echo "  files: $FILES (+ manifest), size: $(du -h "$OUT" | cut -f1), sha256: $(sha256 "$OUT" | cut -d' ' -f1)"
