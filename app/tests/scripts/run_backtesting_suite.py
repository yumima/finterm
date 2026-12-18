#!/usr/bin/env python3
"""Runs the backtesting package's pytest suite (scripts/Analytics/backtesting/tests).

Usage: run_backtesting_suite.py <pytest-lib-dir>

The suite runs offline on the frozen bar fixtures (FINTERM_PRICE_CACHE_OFFLINE=1). It
needs the app's venv-numpy1 (vectorbt, bt, backtesting.py) and pytest. pytest is not
an app dependency, so it is installed once into <pytest-lib-dir> in the build tree with
uv, which the app's setup put next to the venvs. Exit 77 (skipped) when the engines'
packages or uv aren't there.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

SUITE = Path(__file__).resolve().parents[2] / "scripts" / "Analytics" / "backtesting" / "tests"
SCRIPTS = SUITE.parents[2]


def skip(msg):
    print(f"SKIP: {msg}")
    sys.exit(77)


def find_uv():
    found = shutil.which("uv")
    if found:
        return found
    for root in (Path.home() / ".local" / "share" / "finterm",
                 Path(os.environ.get("LOCALAPPDATA", "")) / "finterm",
                 Path.home() / "Library" / "Application Support" / "finterm"):
        for name in ("uv/uv", "uv/uv.exe"):
            if (root / name).exists():
                return str(root / name)
    return None


def main():
    if len(sys.argv) < 2:
        print("usage: run_backtesting_suite.py <pytest-lib-dir>")
        return 2
    lib = Path(sys.argv[1])
    try:
        import pandas  # noqa: F401
        import vectorbt  # noqa: F401  (the engine packages: venv-numpy1)
    except ImportError:
        skip("not the app's venv-numpy1 (pandas/vectorbt missing)")
    env = dict(os.environ)
    env["PYTHONPATH"] = os.pathsep.join([str(lib), str(SCRIPTS)])
    probe = subprocess.run([sys.executable, "-c", "import pytest"], env=env, capture_output=True)
    if probe.returncode != 0:
        uv = find_uv()
        if not uv:
            skip("pytest not installed and uv not found")
        r = subprocess.run([uv, "pip", "install", "--quiet", "--target", str(lib), "--python", sys.executable,
                            "pytest"], capture_output=True, text=True)
        if r.returncode != 0:
            skip(f"could not install pytest: {r.stderr.strip()[-300:]}")
    tmp = lib.parent / "backtesting-pytest-tmp"
    cmd = [sys.executable, "-m", "pytest", "-q", "-p", "no:cacheprovider", "--basetemp", str(tmp), str(SUITE)]
    return subprocess.run(cmd, env=env, cwd=str(SUITE)).returncode


if __name__ == "__main__":
    sys.exit(main())
