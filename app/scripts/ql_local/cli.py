#!/usr/bin/env python3
"""Local QuantLib workbench.

    python ql_local/cli.py catalog                      every endpoint, its group and inputs
    python ql_local/cli.py run <endpoint> '<json>'      one calculation

Prints one JSON object: {"success": true, ...} or {"success": false, "error", "error_kind"}
(error_kind: "input" for a value to fix, "runtime" for a failed calculation). Tracebacks go to stderr.
"""
from __future__ import annotations

import json
import os
import sys
import traceback

_HERE = os.path.dirname(os.path.abspath(__file__))
_SCRIPTS = os.path.dirname(_HERE)
if _SCRIPTS not in sys.path:
    sys.path.insert(0, _SCRIPTS)

import finterm_json  # noqa: E402


def _load():
    # Importing the modules registers their endpoints.
    from ql_local import calendars, curves, options, rates, vol  # noqa: F401
    from ql_local.registry import ENDPOINTS, GROUPS
    return ENDPOINTS, GROUPS


def catalog() -> dict:
    endpoints, groups = _load()
    import QuantLib as ql
    return {"success": True, "quantlib_version": ql.__version__, "groups": groups,
            "endpoints": [{k: v for k, v in e.items() if k != "fn"}
                          for g in groups for e in endpoints.values() if e["group"] == g]}


def run(endpoint: str, params: dict) -> dict:
    endpoints, _ = _load()
    from ql_local.common import InputError
    entry = endpoints.get(endpoint)
    if entry is None:
        return {"success": False, "error": f"Unknown calculation '{endpoint}'", "error_kind": "input"}
    if not isinstance(params, dict):
        return {"success": False, "error": "Parameters must be a JSON object", "error_kind": "input"}
    # A name the calculation does not take would be ignored and its default used in its place:
    # a silent wrong answer, so it is refused.
    known = {p["name"] for p in entry["params"]}
    unknown = sorted(set(params) - known)
    if unknown:
        return {"success": False, "error_kind": "input",
                "error": f"'{endpoint}' takes no input named {', '.join(repr(u) for u in unknown)}"}
    try:
        with finterm_json.stdout_to_stderr():
            out = entry["fn"](params)
    except InputError as e:
        return {"success": False, "error": str(e), "error_kind": "input"}
    except (RuntimeError, ValueError, ArithmeticError) as e:
        traceback.print_exc()
        text = str(e).strip().splitlines()[-1] if str(e).strip() else type(e).__name__
        return {"success": False, "error": f"The calculation failed: {text}", "error_kind": "runtime"}
    out = dict(out)
    out["success"] = True
    out["endpoint"] = endpoint
    return out


def main(argv: list[str]) -> int:
    if len(argv) < 2 or argv[1] not in ("catalog", "run"):
        finterm_json.emit({"success": False, "error": "usage: cli.py catalog | run <endpoint> '<json>'",
                           "error_kind": "input"})
        return 2
    try:
        import QuantLib  # noqa: F401
    except ImportError:
        finterm_json.emit({"success": False, "error_kind": "runtime",
                           "error": "The QuantLib package is not installed. Settings › Python Env › Install "
                                    "brings it in."})
        return 1
    if argv[1] == "catalog":
        finterm_json.emit(catalog())
        return 0
    if len(argv) < 3:
        finterm_json.emit({"success": False, "error": "run needs an endpoint", "error_kind": "input"})
        return 2
    try:
        params = json.loads(argv[3]) if len(argv) > 3 and argv[3].strip() else {}
    except json.JSONDecodeError as e:
        finterm_json.emit({"success": False, "error": f"Parameters are not valid JSON: {e}", "error_kind": "input"})
        return 2
    finterm_json.emit(run(argv[2], params))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
