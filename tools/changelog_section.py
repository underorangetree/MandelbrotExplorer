#!/usr/bin/env python3
"""Extract a version's section from CHANGELOG.md for GitHub Release notes.

Usage:
    python3 tools/changelog_section.py v0.8.0 > release_notes.md

The version may be passed with or without the leading ``v``. The matching
``## [<version>]`` section is emitted with a friendly title heading; the script
exits non-zero if no non-empty section is found.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version", help="release tag or version, e.g. v0.8.0 or 0.8.0")
    args = parser.parse_args()

    version = args.version[1:] if args.version[:1] in ("v", "V") else args.version
    changelog_path = REPO_ROOT / "CHANGELOG.md"
    if not changelog_path.is_file():
        print(f"error: CHANGELOG.md not found at {changelog_path}", file=sys.stderr)
        return 1
    lines = changelog_path.read_text(encoding="utf-8").splitlines()

    heading_pattern = re.compile(
        r"^## \[v?" + re.escape(version) + r"\](?:\s*-\s*(.*?))?\s*$"
    )
    start: int | None = None
    date_text = ""
    for index, line in enumerate(lines):
        match = heading_pattern.match(line)
        if match is not None:
            start = index
            date_text = (match.group(1) or "").strip()
            break
    if start is None:
        print(
            f"error: no CHANGELOG.md section found for version {version}",
            file=sys.stderr,
        )
        return 1

    end = len(lines)
    for index in range(start + 1, len(lines)):
        if lines[index].startswith("## "):
            end = index
            break
    section = lines[start + 1 : end]
    while section and not section[0].strip():
        section.pop(0)
    while section and not section[-1].strip():
        section.pop()
    if not section:
        print(
            f"error: CHANGELOG.md section for version {version} is empty",
            file=sys.stderr,
        )
        return 1

    title = f"## MandelbrotExplorer {version}"
    if date_text:
        title += f" ({date_text})"
    sys.stdout.write(title + "\n\n" + "\n".join(section) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
