#!/usr/bin/env bash
# Builds a submission archive of the COMMITTED project without git history (and
# without a local-only docs/research folder, if one exists in your checkout).
# Zipping the project folder directly would include .git, i.e. every committed
# version of every file.
#
#   bash scripts/make-submission.sh [output.zip]
#
# Only committed files are included: commit anything you want in it first.
# An existing output file is never overwritten.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/../trustledger-x-submission.zip}"
cd "$ROOT"
if [ -e "$OUT" ]; then
  echo "error: $OUT already exists; move or back it up first (nothing was written)" >&2
  exit 1
fi
if [ -n "$(git status --porcelain)" ]; then
  echo "note: uncommitted changes are NOT included in the archive:" >&2
  git status --short >&2
fi
PRIVATE_RE='docs/research/|(^|/)\.git/|(^|/)backend/data/|\.(key|pem|p12|sqlite|db)$|demo-credentials'
git archive --format=zip -o "$OUT" HEAD -- . ':(exclude)docs/research'
if unzip -Z1 "$OUT" | grep -qiE "$PRIVATE_RE"; then
  echo "error: archive unexpectedly contains private material; removing the file just written" >&2
  unzip -Z1 "$OUT" | grep -iE "$PRIVATE_RE" >&2
  rm -f "$OUT"
  exit 1
fi
echo "Wrote $OUT ($(unzip -Z1 "$OUT" | wc -l | tr -d ' ') entries, no git history, no private material)."
