"""Do the compiled libraries of this environment load? (`finterm --selftest`)

    python import_check.py numpy1|numpy2

Imports each library finterm relies on that holds compiled code — the kind a
wrong wheel breaks at import (built for another NumPy, another processor,
another macOS) while installing it said nothing. A library whose package is
not in this environment is skipped: the lock for this platform decides what
is (an Intel Mac has no PyTorch in numpy2). Prints one JSON line:
{"ok": bool, "checked": [...], "skipped": [...], "failed": {module: error}}.
"""

import importlib
import importlib.metadata
import json
import sys
import warnings

# (import name, the distribution that provides it)
LIBRARIES = {
    "numpy1": [
        ("numpy", "numpy"), ("pandas", "pandas"), ("numba", "numba"), ("vectorbt", "vectorbt"),
        ("backtesting", "backtesting"), ("zipline", "zipline-reloaded"), ("bt", "bt"), ("ffn", "ffn"),
        ("gluonts", "gluonts"), ("torch", "torch"), ("financepy", "financepy"), ("matplotlib", "matplotlib"),
    ],
    "numpy2": [
        ("numpy", "numpy"), ("pandas", "pandas"), ("scipy", "scipy"), ("sklearn", "scikit-learn"),
        ("torch", "torch"), ("xgboost", "xgboost"), ("xgboost", "xgboost-cpu"), ("lightgbm", "lightgbm"),
        ("catboost", "catboost"), ("statsmodels", "statsmodels"), ("pyarrow", "pyarrow"), ("cvxpy", "cvxpy"),
        ("faiss", "faiss-cpu"), ("ctranslate2", "ctranslate2"), ("faster_whisper", "faster-whisper"),
        ("stable_baselines3", "stable-baselines3"), ("cryptography", "cryptography"), ("curl_cffi", "curl_cffi"),
        ("yfinance", "yfinance"), ("yt_dlp", "yt-dlp"), ("matplotlib", "matplotlib"),
    ],
}


def installed(dist: str) -> bool:
    try:
        importlib.metadata.version(dist)
        return True
    except importlib.metadata.PackageNotFoundError:
        return False


def main() -> int:
    which = sys.argv[1] if len(sys.argv) > 1 else ""
    if which not in LIBRARIES:
        print(json.dumps({"ok": False, "failed": {"usage": "import_check.py numpy1|numpy2"}}))
        return 2
    checked, skipped, failed = [], [], {}
    warnings.simplefilter("ignore")
    for module, dist in LIBRARIES[which]:
        if not installed(dist):
            skipped.append(dist)
            continue
        try:
            importlib.import_module(module)
            checked.append(module)
        except BaseException as e:  # an extension that fails to load can raise anything
            failed[module] = f"{type(e).__name__}: {e}"[:300]
    print(json.dumps({"ok": not failed, "checked": checked, "skipped": skipped, "failed": failed}))
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())
