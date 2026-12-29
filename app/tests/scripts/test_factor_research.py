"""ALGO factor research (scripts/algo_trading/factor_research.py).

- A factor that sees the next return ranks perfectly (IC 1, groups step up); a random one does not.
- Its IC series equals factor_rating.validate.ic_series (an independent implementation) on one panel.
- The portfolio (top-k with dropout): size, replacements, no look-ahead, costs, its benchmark,
  and an account that keeps to its size when held stocks stop trading or miss bars.
- run() end to end over an offline price store: a price level is refused, a real factor measured.
"""
import json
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

# 4. the portfolio: top-k with dropout
TOPK, DROP = 10, 2


def books(w):
    """{bar: held columns} of the order rows."""
    return {i: set(np.flatnonzero(w[i] > 0)) for i in np.flatnonzero(np.isfinite(w).any(axis=1))}


w, w_first = F.topk_targets(score, close, TOPK, DROP, H)
held = books(w)
check(w_first == 63 and list(held) == list(range(63, 2499, H)), f"order bars start at {w_first}")
check(all(len(b) == TOPK and np.allclose(w[i][list(b)], 0.1) for i, b in held.items()), "not 10 names of 0.1")
seq = list(held.values())
new = [len(b - a) for a, b in zip(seq, seq[1:])]
check(0 < max(new) <= DROP, f"up to {max(new)} new names at a rebalance")
check(all(set(np.flatnonzero(w[j] == 0)) == held[i] - held[j] for i, j in zip(held, list(held)[1:])),
      "a name that left is not sold")
full, _ = F.topk_targets(score, close, TOPK, TOPK, H)
check(all(b == set(np.argsort(-score.iloc[i].to_numpy())[:TOPK]) for i, b in books(full).items()),
      "n_drop = topk is not the 10 best")
early, _ = F.topk_targets(score.iloc[:1500], close.iloc[:1500], TOPK, DROP, H)
check(np.array_equal(early[:1499], w[:1499], equal_nan=True), "later prices changed an earlier decision")
gone = score.copy()
lost = min(held[63])
gone.iloc[63 + H:, lost] = np.nan
check(lost not in books(F.topk_targets(gone, close, TOPK, DROP, H)[0])[63 + H], "a name without a score is kept")
try:
    F.topk_targets(score.iloc[:, :19], close.iloc[:, :19], TOPK, DROP, H)
    check(False, "19 names accepted for a top 10")
except F.FactorError:
    pass


def bars(closes, jump=1.0):
    """Frames whose open is the previous close (times `jump` on the bar after the first)."""
    out = {}
    for s in closes:
        o = closes[s].shift(1).fillna(closes[s])
        out[s] = pd.DataFrame({"Open": o, "High": np.maximum(o, closes[s]), "Low": np.minimum(o, closes[s]),
                               "Close": closes[s], "Volume": 1e6})
        out[s].iloc[1:, :4] *= jump
    return out


p = F.invest(bars(close), look, H)
check(p["endValue"] > p["benchmarkEndValue"], f"look-ahead {p['endValue']} under {p['benchmarkEndValue']}")
check(p["curve"][0]["value"] == 10000 and p["curve"][0]["benchmark"] == 10000, f"curve starts {p['curve'][0]}")
check(all(x["value"] is not None and x["benchmark"] is not None for x in p["curve"]), "a hole in the curve")
check(len(p["holdings"]) == TOPK and p["curve"][-1]["value"] == p["endValue"], f"end: {p['holdings']}")
noise = pd.DataFrame(rng.normal(size=close.shape), index=idx, columns=close.columns)
paid, free = F.invest(bars(close), noise, H), F.invest(bars(close), noise, H, cost_preset="none")
check(paid["costPreset"] == "us_equity_retail" and paid["costs"] > 0 and free["costs"] == 0, "costs not charged")
check(free["endValue"] >= paid["endValue"], f"free {free['endValue']} under paid {paid['endValue']}")
# Decided on a close, filled at the next open: a jump between the two is not earned.
jumped = F.invest(bars(close, jump=2.0), noise, H, cost_preset="none")
check(abs(jumped["curve"][1]["value"] / free["curve"][1]["value"] - 1) < 1e-9, "the first order missed the next open")

# Held stocks that stop trading, and missing bars: the account itself, not only its targets, keeps to the rule.
from base.simulator import Simulator  # noqa: E402

sim_run, sims = Simulator.run, []


def recording(self, **kw):
    sims.append(sim_run(self, **kw))
    return sims[-1]


def account(frames, what):
    """invest() on noise scores; checks every bar's account. Returns (reply, portfolio run, benchmark run)."""
    sims.clear()
    traded = pd.DataFrame({s: f["Close"] for s, f in frames.items()}).reindex(idx).notna()
    reply = F.invest(frames, noise.where(traded), H)
    pos = sims[0].positions > 0
    check(pos.sum(axis=1).max() == TOPK, f"{what}: {pos.sum(axis=1).max()} stocks held at one point")
    fresh = [int((pos[i + 1] & ~pos[i]).sum()) for i in range(H, len(idx) - 1, H)]
    check(max(fresh) <= DROP, f"{what}: {max(fresh)} new stocks at a rebalance")
    check(len(reply["holdings"]) == pos[-1].sum(), f"{what}: the holdings are not the account's")
    return reply, sims[0], sims[1]


Simulator.run = recording
STOP = 500
_, whole, _ = account(bars(close), "all trade")
dead = np.flatnonzero(whole.positions[STOP - 1] > 0)[:3]
names = {close.columns[j] for j in dead}
ended, res, bench = account({s: f.iloc[:STOP] if s in names else f for s, f in bars(close).items()}, "three stop")
check((res.positions[STOP - 1, dead] > 0).all(), "the stopped stocks were not held")
check(not (res.positions[STOP + 5 * H:, dead] > 0).any(), "a stopped stock is never sold")
check(not (bench.positions[STOP + 5 * H:, dead] > 0).any(), "the benchmark keeps a stopped stock")
check(not names & {h["symbol"] for h in ended["holdings"]}, "a stopped stock is held at the end")
fa = res.fill_arrays
late = (fa["bar"] >= STOP) & np.isin(fa["asset"], dead)
check(late.sum() == 3 and (fa["qty"][late] < 0).all(), "a stopped stock had a fill other than its one sale")
check(np.allclose(fa["ref_price"][late], close.to_numpy()[STOP - 1, fa["asset"][late]]), "not sold at its last price")
holes = {s: f.drop(f.index[rng.choice(np.arange(1, len(f)), 20, replace=False)]) for s, f in bars(close).items()}
account(holes, "missing bars")
Simulator.run = sim_run

traded = np.column_stack([idx.isin(holes[s].index) for s in close])
traded[STOP:, dead] = False
seen, sc = close.where(traded), noise.where(traded)
late_w, _ = F.topk_targets(sc, seen, TOPK, DROP, H, F._sellable(traded))
for m in (STOP + 5, STOP + 27, 1500):
    early, _ = F.topk_targets(sc[:m], seen[:m], TOPK, DROP, H, F._sellable(traded[:m]))
    check(np.array_equal(early[:m - 1], late_w[:m - 1], equal_nan=True), f"holes: a cut at {m} changed a decision")

# 5. run() over an offline store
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
    pf = out["portfolio"]
    check(pf and (pf["capital"], pf["topk"], pf["nDrop"], pf["every"]) == (10000, 3, 1, 21), f"portfolio: {pf}")
    check(pf and len(pf["curve"]) > 900 and pf["curve"][0]["date"] >= "2022-06-30", "portfolio curve")
    check(any("next open" in n for n in out["portfolioNotes"]), "no portfolio note")
    # The LAB view shows notes under numbers that are not the portfolio's.
    check(not any("portfolio" in n.lower() for n in out["notes"]), "notes speak of the portfolio")
    json.dumps(out, allow_nan=False)  # plain numbers only, or this raises

if FAILS:
    print("FAIL:\n  " + "\n  ".join(FAILS))
    sys.exit(1)
print("ok: look-ahead, random, factor_rating IC, portfolio, run()")
