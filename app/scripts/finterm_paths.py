"""Where finterm's Python side keeps data — one root, the app's own.

Everything a script persists goes under the same folder the app uses
(AppPaths in C++), never into ~/.fincept, the home directory, the scripts
tree, or /tmp. PERSONAL data and the app's own data are kept apart:

    user/            the user's — back up or erase this one folder
      agents/        agent task/eval stores and agent memory
      features/      per-feature databases (M&A deals, Alpha Arena, …)
      data/          the user's databases (written by the app)
    market_data/     public-data indexes built locally (SEC Form 4/13F, FINRA)
    cache/           regenerable downloads, safe to delete
    models/          trained/cached ML models (qlib, vision)

PythonRunner sets FINTERM_DATA_DIR (the root) and FINTERM_USER_DIR (the
active profile's user/); the fallbacks mirror AppPaths so a script run by
hand writes to the same places.
"""

import os
import sys
from pathlib import Path

_BUNDLE_ID = "finterm"
# An older build's folder, until the app's first launch moves it (AppPaths::root).
_LEGACY_BUNDLE_ID = "com.fincept.terminal"


def _data_base() -> Path:
    if sys.platform.startswith("win"):
        return Path(os.environ.get("LOCALAPPDATA") or str(Path.home() / "AppData" / "Local"))
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support"
    return Path.home() / ".local" / "share"


def data_root() -> Path:
    env = os.environ.get("FINTERM_DATA_DIR")
    if env:
        return Path(env)
    base = _data_base()
    cur, old = base / _BUNDLE_ID, base / _LEGACY_BUNDLE_ID
    # The folder may exist only for shared voice models; finterm's own data
    # marks it (AppPaths::root does the same).
    ours = any((cur / m).exists() for m in ("user", "profiles.json", ".legacy-moved"))
    if not ours and old.is_dir():
        return old
    return cur


def user_root() -> Path:
    env = os.environ.get("FINTERM_USER_DIR")
    return Path(env) if env else data_root() / "user"


def user_data_dir() -> Path:
    """The user's database folder, as the app resolves it."""
    env = os.environ.get("FINTERM_USER_DATA_DIR")
    return Path(env) if env else user_root() / "data"


def _sub(*parts: str) -> Path:
    p = data_root().joinpath(*parts)
    p.mkdir(parents=True, exist_ok=True)
    return p


def _user_sub(*parts: str) -> Path:
    p = user_root().joinpath(*parts)
    p.mkdir(parents=True, exist_ok=True)
    return p


def agents_dir(*parts: str) -> Path:
    return _user_sub("agents", *parts)


def cache_dir(*parts: str) -> Path:
    # The active profile's cache (AppPaths::cache()), so Settings › Storage
    # clears it with the rest; root/cache when run by hand.
    env = os.environ.get("FINTERM_CACHE_DIR")
    p = (Path(env) if env else data_root() / "cache").joinpath(*parts)
    p.mkdir(parents=True, exist_ok=True)
    return p


def models_dir(*parts: str) -> Path:
    return _sub("models", *parts)


def feature_dir(*parts: str) -> Path:
    return _user_sub("features", *parts)


def market_data_path(filename: str) -> str:
    return str(_sub("market_data") / filename)


def quant_dir(*parts: str) -> Path:
    """The user's AI Quant Lab work (trained models, pipelines, rolling configs) for this profile:
    user/quant_lab/<parts>."""
    return _user_sub("quant_lab", *parts)


def quant_file(*parts: str) -> Path:
    """A file in quant_dir(*parts[:-1]) (its folder made)."""
    return quant_dir(*parts[:-1]) / parts[-1]


def atomic_write_text(path, text: str, encoding: str = "utf-8") -> None:
    """Replace `path` with `text` in one step: a reader sees the old or the new content, never
    half a file, and a crash mid-write leaves the old file."""
    import tempfile
    target = Path(path)
    target.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix="." + target.name + ".", suffix=".tmp", dir=str(target.parent))
    try:
        with os.fdopen(fd, "w", encoding=encoding, newline="") as fh:
            fh.write(text)
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp, target)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise
