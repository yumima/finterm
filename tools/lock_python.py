#!/usr/bin/env python3
"""Lock finterm's Python packages for every platform it ships on.

    python3 tools/lock_python.py [--uv PATH]

For each environment (app/resources/requirements-numpy{1,2}.txt) and each
platform (linux-x64, windows-x64, macos-arm64, macos-x64) this writes
app/resources/locks/requirements-numpy<N>-<platform>.lock: every package,
direct and indirect, at one exact version. The app installs from the lock
for the computer it runs on (PythonSetupManager), so every user of a release
gets the packages that release was tested with — not whatever PyPI has on
the day they install.

Nothing is built from source on a user's computer: where the newest version
of a package has no ready-made wheel for a platform (an Intel Mac, often),
the lock takes the newest one that has. A source-only package is allowed
only when it has no wheel anywhere (pure Python; it builds without a
compiler). Linux takes PyTorch's CPU build: nothing in finterm uses a GPU,
and the CUDA build is about 3 GB more per environment.

Run it after changing a requirements file, and commit the locks with it.
A package keeps the version its lock already has unless the requirements no
longer allow it, so a change moves only what it must; --upgrade re-resolves
every package to the newest allowed.
tests/scripts/test_python_locks.py fails while a lock is older than its
requirements file.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
RESOURCES = ROOT / "app" / "resources"
LOCKS = RESOURCES / "locks"
ENVIRONMENTS = ("requirements-numpy1.txt", "requirements-numpy2.txt")
PYTHON = "3.12"

MACOS_MIN = (13, 0)   # LSMinimumSystemVersion
GLIBC_MIN = (2, 28)   # the oldest supported Linux (Ubuntu 22.04 has 2.35; manylinux_2_28)
LEGACY_MANYLINUX = {"manylinux1": (2, 5), "manylinux2010": (2, 12), "manylinux2014": (2, 17)}


def platform_tags(wheel: str) -> list[str]:
    """A wheel file name's platform tags (the last field; '.'-joined sets)."""
    return wheel[:-len(".whl")].split("-")[-1].split(".")


def mac_fits(arches):
    def fits(wheel: str) -> bool:
        for tag in platform_tags(wheel):
            m = re.fullmatch(r"macosx_(\d+)_(\d+)_(\w+)", tag)
            if m and (int(m.group(1)), int(m.group(2))) <= MACOS_MIN and m.group(3) in arches:
                return True
        return False
    return fits


def linux_fits(wheel: str) -> bool:
    for tag in platform_tags(wheel):
        m = re.fullmatch(r"manylinux_(\d+)_(\d+)_x86_64", tag)
        if m and (int(m.group(1)), int(m.group(2))) <= GLIBC_MIN:
            return True
        m = re.fullmatch(r"(manylinux1|manylinux2010|manylinux2014)_x86_64", tag)
        if m and LEGACY_MANYLINUX[m.group(1)] <= GLIBC_MIN:
            return True
    return False


# key -> (uv --python-platform, does a wheel file name fit, extra uv args).
# A wheel fits when this platform's oldest supported system can install it
# (its macOS or glibc in the name); else uv would build the package there.
PLATFORMS = {
    "linux-x64": ("x86_64-manylinux_2_28", linux_fits, ["--torch-backend", "cpu"]),
    "windows-x64": ("x86_64-pc-windows-msvc", lambda f: "win_amd64" in platform_tags(f), []),
    "macos-arm64": ("aarch64-apple-darwin", mac_fits({"arm64", "universal2"}), []),
    "macos-x64": ("x86_64-apple-darwin", mac_fits({"x86_64", "universal2", "intel"}), []),
}

PIN = re.compile(r"^([A-Za-z0-9][A-Za-z0-9._-]*)(?:\[[^\]]*\])?==([^\s;\\]+)")


def sha256(path: pathlib.Path) -> str:
    """Of the text, line endings as LF: a Windows checkout (CRLF) is the same file."""
    return hashlib.sha256(path.read_bytes().replace(b"\r\n", b"\n")).hexdigest()


def header(requirements: pathlib.Path, platform: str) -> str:
    """The first line of a lock: what it was made from (the staleness test reads it)."""
    return f"# finterm lock: {requirements.name} sha256={sha256(requirements)} platform={platform}\n"


def pins(lock_text: str) -> list[tuple[str, str]]:
    return [(m.group(1).lower(), m.group(2)) for m in map(PIN.match, lock_text.splitlines()) if m]


def wheel_files(name: str, version: str) -> list[str] | None:
    """The wheel file names PyPI has for name==version; None if PyPI doesn't answer."""
    url = f"https://pypi.org/pypi/{name}/{version}/json"
    for _ in range(3):
        try:
            with urllib.request.urlopen(url, timeout=30) as r:
                data = json.load(r)
            return [u["filename"] for u in data["urls"] if u["filename"].endswith(".whl")]
        except urllib.error.HTTPError as e:
            if e.code == 404:
                return None
        except (urllib.error.URLError, TimeoutError):
            pass
    raise SystemExit(f"error: PyPI did not answer for {name}=={version}")


def needs_building(lock_text: str, fits) -> list[str]:
    """Packages the lock would build from source on this platform although
    they have wheels for others (so they hold compiled code)."""
    def check(pin):
        name, version = pin
        if "+" in version:  # a local version (PyTorch's +cpu): not on PyPI
            return None
        files = wheel_files(name, version)
        if not files:  # source only, everywhere: pure Python
            return None
        if any(platform_tags(f) == ["any"] or fits(f) for f in files):
            return None
        return name

    with concurrent.futures.ThreadPoolExecutor(16) as pool:
        return sorted(n for n in pool.map(check, pins(lock_text)) if n)


def lock_one(uv: str, requirements: pathlib.Path, platform: str, upgrade: bool) -> str:
    target, fits, extra = PLATFORMS[platform]
    current = LOCKS / f"{requirements.stem}-{platform}.lock"
    keep = current.exists() and not upgrade
    # Kept versions keep their wheels-only rules: the first round would not
    # find them again, the versions already having wheels.
    only_binary: list[str] = re.findall(r"^--only-binary (\S+)$", current.read_text(), re.M) if keep else []
    for _ in range(10):
        with tempfile.TemporaryDirectory() as tmp:
            out = pathlib.Path(tmp) / "lock.txt"
            # uv keeps the versions already in its output file (preferences).
            if keep:
                out.write_text(current.read_text())
            cmd = [uv, "pip", "compile", str(requirements), "--python-version", PYTHON,
                   "--python-platform", target, "--no-header", "--emit-build-options",
                   "--quiet", "-o", str(out), *extra]
            for name in only_binary:
                cmd += ["--only-binary", name]
            # macOS: the oldest one finterm runs on, so no wheel for a newer one is chosen.
            env = {**os.environ, "UV_PREVIEW": "1", "MACOSX_DEPLOYMENT_TARGET": "%d.%d" % MACOS_MIN}
            run = subprocess.run(cmd, capture_output=True, text=True, env=env)
            if run.returncode != 0:
                raise SystemExit(f"error: locking {requirements.name} for {platform} failed:\n{run.stderr}")
            text = out.read_text()
        # A carried rule for a package no longer in the lock goes.
        pinned = {name for name, _ in pins(text)}
        stale = [n for n in only_binary if n.lower() not in pinned]
        if stale:
            only_binary = [n for n in only_binary if n not in stale]
            continue
        built = [n for n in needs_building(text, fits) if n not in only_binary]
        if not built:
            # The paths in uv's "via -r <file>" notes: the file's own name only.
            text = re.sub(r"-r \S*" + re.escape(requirements.name), "-r " + requirements.name, text)
            return header(requirements, platform) + text
        print(f"  {platform} {requirements.name}: wheels only for {', '.join(built)}", flush=True)
        only_binary += built
    raise SystemExit(f"error: {requirements.name} for {platform}: still builds from source after 10 rounds")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--uv", default=shutil.which("uv"), help="the uv to lock with (default: uv on PATH)")
    parser.add_argument("--upgrade", action="store_true", help="re-resolve every package to the newest allowed")
    args = parser.parse_args()
    if not args.uv:
        print("error: no uv found: pass --uv PATH", file=sys.stderr)
        return 1
    LOCKS.mkdir(exist_ok=True)
    for env in ENVIRONMENTS:
        requirements = RESOURCES / env
        for platform in PLATFORMS:
            print(f"locking {env} for {platform}", flush=True)
            text = lock_one(args.uv, requirements, platform, args.upgrade)
            (LOCKS / f"{requirements.stem}-{platform}.lock").write_text(text)
    print(f"wrote {LOCKS}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
