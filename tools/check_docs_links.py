#!/usr/bin/env python3
"""Check that relative Markdown links in the documentation resolve.

Every ``[text](target)`` whose target ends in ``.md`` and is not an absolute URL
is resolved against the file that contains it; ``#anchors`` are ignored. Reports
each broken link and exits 1, so a reorganisation cannot silently break links.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
LINK = re.compile(r"\]\(([^)\s]+?\.md)(?:#[^)]*)?\)")


def doc_files() -> list[Path]:
    """README, STATUS and every Markdown file under docs/."""
    files = [REPO / "README.md", REPO / "STATUS.md"]
    files += sorted((REPO / "docs").rglob("*.md"))
    return [path for path in files if path.exists()]


def main() -> int:
    broken: list[tuple[Path, str]] = []
    checked = 0
    for path in doc_files():
        text = path.read_text(encoding="utf-8")
        for match in LINK.finditer(text):
            target = match.group(1)
            if target.startswith(("http://", "https://", "mailto:")):
                continue
            checked += 1
            if not (path.parent / target).resolve().exists():
                broken.append((path, target))

    if broken:
        for path, target in broken:
            print(f"broken link: {path.relative_to(REPO)} -> {target}")
        print(f"docs link check: {len(broken)} broken of {checked} link(s)")
        return 1

    print(f"docs link check: {checked} link(s) OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
