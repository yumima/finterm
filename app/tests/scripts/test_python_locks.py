"""The Python locks are current: each was made from the requirements file as
it is now, for every platform, and none would build compiled code on a
user's computer. tools/lock_python.py remakes them."""

import hashlib
import pathlib
import re
import sys

RESOURCES = pathlib.Path(__file__).resolve().parents[2] / "resources"
PLATFORMS = ("linux-x64", "windows-x64", "macos-arm64", "macos-x64")
HEADER = re.compile(r"^# finterm lock: (\S+) sha256=([0-9a-f]{64}) platform=(\S+)$")


def main() -> int:
    problems = []
    for req in sorted(RESOURCES.glob("requirements-numpy*.txt")):
        # Line endings as LF (as tools/lock_python.py): a Windows checkout is CRLF.
        digest = hashlib.sha256(req.read_bytes().replace(b"\r\n", b"\n")).hexdigest()
        for platform in PLATFORMS:
            lock = RESOURCES / "locks" / f"{req.stem}-{platform}.lock"
            if not lock.is_file():
                problems.append(f"{lock.name}: missing")
                continue
            lines = lock.read_text().splitlines()
            m = HEADER.match(lines[0]) if lines else None
            if not m or m.group(1) != req.name or m.group(3) != platform:
                problems.append(f"{lock.name}: not a finterm lock for {req.name} on {platform}")
            elif m.group(2) != digest:
                problems.append(f"{lock.name}: made from an older {req.name}")
            pins = [l for l in lines if re.match(r"^[A-Za-z0-9][A-Za-z0-9._-]*(\[[^\]]*\])?==", l)]
            if len(pins) < 20:
                problems.append(f"{lock.name}: only {len(pins)} packages")
            loose = [l for l in lines if re.match(r"^[A-Za-z0-9]", l) and "==" not in l]
            if loose:
                problems.append(f"{lock.name}: not pinned: {loose[:3]}")
    if problems:
        print("Python locks out of date — run: python3 tools/lock_python.py", file=sys.stderr)
        for p in problems:
            print("  " + p, file=sys.stderr)
        return 1
    print("locks current")
    return 0


if __name__ == "__main__":
    sys.exit(main())
