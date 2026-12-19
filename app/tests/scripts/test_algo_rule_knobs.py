"""The numbers of an ALGO rule set that OPTIMISE / WALK-FWD can vary: the screen's list
(algo_rule_knobs, AlgoTradingTypes.h) must be the engine's (rules.py knobs) - same ids, labels,
types, values, bounds and order - on every library strategy; an id the screen sends that the
engine does not know fails the search. argv[1] = the C++ dump program, argv[2] = the library."""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts" / "Analytics" / "backtesting"))
try:
    import numpy  # noqa: F401
except ImportError as e:
    print(f"SKIP: {e}")
    sys.exit(77)
from base import rules as R  # noqa: E402

cpp = json.loads(subprocess.run([sys.argv[1], sys.argv[2]], capture_output=True, check=True, text=True).stdout)
lib = {s["id"]: s for s in json.loads(Path(sys.argv[2]).read_text())["strategies"]}
fails, total = [], 0
for sid, s in lib.items():
    eng = R.knobs({"entry": s["entry"], "exit": s["exit"]})
    total += len(eng)
    mine = cpp.get(sid)
    if mine is None or len(mine) != len(eng):
        fails.append(f"{sid}: C++ {len(mine or [])} knobs, engine {len(eng)}")
        continue
    for a, b in zip(mine, eng):
        for k in ("id", "label", "type", "default", "min", "max", "step"):
            if (abs(float(a[k]) - float(b[k])) > 1e-9) if k in ("default", "min", "max", "step") else a[k] != b[k]:
                fails.append(f"{sid} {b['id']}: {k} C++ {a[k]!r} != engine {b[k]!r}")
if total < 60:
    fails.append(f"only {total} knobs over the library: the comparison tests little")
if fails:
    print("FAIL:\n  " + "\n  ".join(fails[:20]))
    sys.exit(1)
print(f"ok: {total} knobs over {len(lib)} strategies agree")
