"""QtTest runs a slot named foo_data() as the data table of foo(), never as a test: a test whose
name happens to end in "_data" is silently skipped (four were, 2026-12-18). Every *_data slot in
the C++ tests must have its test function."""
import re
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
bad = []
for f in sorted(root.rglob("*.cpp")):
    text = f.read_text(errors="replace")
    if "QTEST_" not in text and "QtTest" not in text:
        continue
    names = set(re.findall(r"\bvoid\s+(\w+)\s*\(\s*\)", text))
    for n in sorted(names):
        if n.endswith("_data") and n[: -len("_data")] not in names:
            bad.append(f"{f.relative_to(root)}: {n}() has no {n[:-5]}() - QtTest never runs it")
if bad:
    print("FAIL:\n  " + "\n  ".join(bad))
    sys.exit(1)
print("ok: every *_data slot has its test")
