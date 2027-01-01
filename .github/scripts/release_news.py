#!/usr/bin/env python3
"""What is new in a version, from docs/releases/<version>.md.

    release_news.py VERSION           the line for the website, "New: ..."
    release_news.py VERSION --notes   the whole text of the GitHub release

The file's first line is the line for the website: "New: " and one short
sentence. Without it there is no release (the release workflow's preflight).
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LONGEST = 160


def main() -> int:
    version = sys.argv[1].removeprefix("v").split("-")[0]  # v4.3.0-rc1 has 4.3.0's
    path = ROOT / "docs" / "releases" / f"{version}.md"
    name = path.relative_to(ROOT).as_posix()
    if not path.is_file():
        sys.exit(f"::error::no {name}: write what is new in {version} (docs/DEVELOPMENT.md, Release notes)")
    text = path.read_text(encoding="utf-8").strip()
    line = text.split("\n", 1)[0].strip()
    if not re.fullmatch(r"New: \S.*", line) or len(line) > LONGEST:
        sys.exit(f'::error::{name} must start with "New: " and one sentence, {LONGEST} characters at most')
    sys.stdout.reconfigure(encoding="utf-8")
    if "--notes" in sys.argv[2:]:
        print(text + "\n\n" + (ROOT / ".github" / "release-install.md").read_text(encoding="utf-8").strip())
    else:
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
