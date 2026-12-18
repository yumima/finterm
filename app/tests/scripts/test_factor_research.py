"""ALGO factor research (scripts/algo_trading/factor_research.py).

- A factor that sees the next return ranks perfectly (IC 1, groups step up); a random one does not.
- Its IC series equals factor_rating.validate.ic_series (an independent implementation) on one panel.
- run() end to end over an offline price store: a price level is refused, a real factor measured.
"""
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / "scripts"
BT = SCRIPTS / "Analytics" / "backtesting"
for p in (SCRIPTS, BT, BT / "tests", SCRIPTS / "algo_trading"):
    sys.path.insert(0, str(p))

try:
    import numpy as np
    import pandas as pd
    import scipy  # noqa: F401
except ImportError as e:
    print(f"SKIP: {e}")
    sys.exit(77)

import factor_research as F  # noqa: E402

FAILS = []


def check(cond, msg):
    if not cond:
        FAILS.append(msg)


rng = np.random.default_rng(7)
idx = pd.bdate_range("2014-01-01", periods=2500)
close = pd.DataFrame(np.exp(np.cumsum(rng.normal(0.0003, 0.015, (2500, 40)), axis=0)), index=idx,
                     columns=[f"S{i}" for i in range(40)])
H = 21

# 1. sees the future -> perfect
look = close.shift(-H) / close - 1.0
a = F.analyse(close, look, H, 5)
check(abs(a["icMean"] - 1.0) < 1e-12, f"look-ahead IC {a['icMean']}")
q = [g["perPeriod"] for g in a["quantiles"]]
check(all(q[i] < q[i + 1] for i in range(4)), f"look-ahead groups not rising: {q}")
check(a["spread"][-1]["cumulative"] > 0, "look-ahead spread")

# 2. random -> nothing (and its turnover is high: a new random top group each time)
r = F.analyse(close, pd.DataFrame(rng.normal(size=close.shape), index=idx, columns=close.columns), H, 5)
check(abs(r["icT"]) < 3, f"random factor t {r['icT']}")
check(r["turnover"] > 0.6, f"random turnover {r['turnover']}")

# 3. the same IC as factor_rating's own implementation, date for date
from factor_rating import validate as V  # noqa: E402
score = close.pct_change(63)
mine = F.analyse(close, score, H, 5)
first = pd.Timestamp(mine["ic"][0]["date"])
start = close.index.get_loc(first)
theirs = V.ic_series(score.iloc[start:], (close.shift(-H) / close - 1.0).iloc[start:], step=H, min_names=10)
mine_s = pd.Series({pd.Timestamp(x["date"]): x["ic"] for x in mine["ic"]})
common = mine_s.index.intersection(theirs.index)
check(len(common) >= len(mine_s) - 1 and len(common) > 50, f"dates differ: {len(common)} of {len(mine_s)}")
check(np.allclose(mine_s[common].values, theirs[common].values, atol=1e-12), "IC differs from factor_rating")

# 4. run() over an offline store
from base.price_store import PriceStore  # noqa: E402
from helpers import FakeYahoo, yahoo_layout  # noqa: E402
from datetime import date  # noqa: E402

with tempfile.TemporaryDirectory() as d:
    today = date(2026, 6, 30)
    days = pd.bdate_range(end=pd.Timestamp(today), periods=1600)
    frames = {}
    for i in range(14):
        c = np.exp(np.cumsum(rng.normal(0.0003, 0.015, len(days)))) * 50
        frames[f"T{i}"] = yahoo_layout(pd.DataFrame({"Open": c, "High": c * 1.01, "Low": c * 0.99, "Close": c,
                                                     "Volume": 1e6}, index=days))
    fake = FakeYahoo(frames, today=str(today))
    store = PriceStore(root=Path(d), fetcher=fake, offline=False, clock=fake.clock)
    base = {"symbols": list(frames), "years": 4, "horizon": 21, "quantiles": 5, "direction": "high"}
    try:
        F.run(dict(base, factor={"indicator": "SMA", "params": {"period": 20}, "field": "value"}), store, today)
        check(False, "a price level was accepted as a factor")
    except F.FactorError as e:
        check("price level" in str(e), f"price-level message: {e}")
    out = F.run(dict(base, factor={"indicator": "ROC", "params": {"period": 63}, "field": "value"}), store, today)
    check(out["success"] and out["names"] == 14 and out["periods"] > 30, f"run: {out.get('names')} {out.get('periods')}")
    check(any("survivorship" in n or "today's list" in n for n in out["notes"]), "no survivorship note")
    check(str(out["from"]) >= str(date(today.year - 4, today.month, today.day)), f"starts {out['from']}")

if FAILS:
    print("FAIL:\n  " + "\n  ".join(FAILS))
    sys.exit(1)
print("ok: look-ahead, random, factor_rating IC, run()")
