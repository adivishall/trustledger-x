#!/usr/bin/env bash
# Builds a submission archive of the COMMITTED project without git history (and
# without a local-only docs/research folder, if one exists in your checkout).
# Zipping the project folder directly would include .git, i.e. every committed
# version of every file.
#
#   bash scripts/make-submission.sh [output.zip]
#
# Only committed files are included: commit (or stash) anything you want in it.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${1:-$ROOT/../trustledger-x-submission.zip}"
cd "$ROOT"
if [ -n "$(git status --porcelain)" ]; then
  echo "note: uncommitted changes are NOT included in the archive:" >&2
  git status --short >&2
fi
git archive --format=zip -o "$OUT" HEAD -- . ':(exclude)docs/research'
if unzip -l "$OUT" | grep -qiE 'docs/research|(^|/)\.git/'; then
  echo "error: archive unexpectedly contains research or git data; deleting it" >&2
  rm -f "$OUT"
  exit 1
fi
echo "Wrote $OUT ($(unzip -l "$OUT" | tail -1 | awk '{print $2}') files, no git history, no docs/research)."
