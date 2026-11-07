#!/usr/bin/env python3
"""Fail if a Markdown file links to a repository path that does not exist.

Checks relative links of the form [text](path) and [text](path#anchor) in every
*.md file of the repository. External links (http, https, mailto) are skipped.
Usage: python3 scripts/check_doc_links.py [repo_root]
"""
import pathlib
import re
import sys

LINK = re.compile(r"\[[^\]]*\]\(([^)\s]+)\)")


def main() -> int:
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".").resolve()
    skip_dirs = {".git", "node_modules", "dist", "build", "build-release"}
    broken = []
    for md in root.rglob("*.md"):
        if any(part in skip_dirs for part in md.relative_to(root).parts):
            continue
        text = md.read_text(encoding="utf-8", errors="replace")
        for target in LINK.findall(text):
            if re.match(r"^(https?:|mailto:|#)", target):
                continue
            path = target.split("#", 1)[0]
            if not path:
                continue
            resolved = (md.parent / path).resolve()
            if not resolved.exists():
                broken.append(f"{md.relative_to(root)} -> {target}")
    for b in broken:
        print(f"broken link: {b}")
    print(f"checked Markdown links under {root}: {len(broken)} broken")
    return 1 if broken else 0


if __name__ == "__main__":
    sys.exit(main())
