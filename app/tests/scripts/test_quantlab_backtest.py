#!/usr/bin/env python3
"""Quant Lab › Backtesting (ai_quant_lab/qlib_advanced_backtest.py run_backtest).

No network: finterm_yahoo.download is replaced by seeded random prices. The guard
that matters: the weights held on day t come from momentum known at the close
of day t-1. Ranking on day t's own close and booking day t's return (as the
module once did) turned $1M into $577M on ten large caps. The test recomputes
the strategy independently, with the signal lagged, and the module must match
it (TopK-Dropout with n_drop = topk and a daily rebalance is plain top-K); costs charged
on turnover must lower the result.
"""

import json
import os
import sys
import types

try:
    import numpy as np
    import pandas as pd
except ImportError:
    print("SKIP: pandas/numpy not importable")
    sys.exit(77)

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "..", "scripts"))

TICKERS = ["AAA", "BBB", "CCC", "DDD", "EEE"]
rng = np.random.default_rng(7)
idx = pd.bdate_range("2021-01-01", periods=260)
close = pd.DataFrame(100 * np.exp(np.cumsum(rng.normal(0, 0.02, (len(idx), 6)), axis=0)),
                     index=idx, columns=TICKERS + ["SPY"])
volume = pd.DataFrame(1e6, index=idx, columns=close.columns)


def fake_download(tickers, start=None, end=None, auto_adjust=True, **_):
    # Like finterm_yahoo.download: (Price, Ticker) columns; a ticker it can't find is all-NaN.
    c = close.reindex(columns=list(tickers))
    v = volume.reindex(columns=list(tickers))
    return pd.concat({"Close": c, "Volume": v}, axis=1)


fake_fy = types.ModuleType("finterm_yahoo")
fake_fy.yf = lambda: None
fake_fy.download = fake_download
sys.modules["finterm_yahoo"] = fake_fy

from ai_quant_lab import qlib_advanced_backtest as m  # noqa: E402

FAILURES = []


def check(cond, msg):
    if not cond:
        FAILURES.append(msg)


def params(cost_bps, topk=2):
    return {"strategy_config": {"type": "topk_dropout", "topk": topk, "n_drop": topk, "rebalance_days": 1},
            "dataset_config": {"instruments": ",".join(TICKERS), "start_date": "2021-01-01",
                               "end_date": "2022-01-01"},
            "portfolio_config": {"initial_capital": 1_000_000, "benchmark": "SPY", "commission_bps": cost_bps,
                                 "slippage_bps": 0}}


def reference(topk, lag):
    """Top-K by 20-day momentum, equal weight; `lag` days between signal and return."""
    r = close[TICKERS].pct_change()
    mom = close[TICKERS].pct_change(20).shift(lag)
    out = []
    for dt in r.index[21:]:
        s = mom.loc[dt].dropna()
        out.append(r.loc[dt, s.nlargest(topk).index].mean() if len(s) else 0.0)
    return float(np.prod([1 + x for x in out]))


res = m.run_backtest(params(0))
check(res.get("success"), f"run failed: {res.get('error')}")
growth = res["metrics"]["final_value"] / 1_000_000
lagged, same_day = reference(2, 1), reference(2, 0)
check(abs(growth - lagged) < 1e-4 * lagged, f"growth {growth:.6f} != lagged reference {lagged:.6f}")
check(abs(same_day - lagged) > 0.05, "fixture too weak: same-day and lagged references agree")
check(res["costs"]["total_cost_drag_pct"] == 0, "costs charged at 0 bps")
check(res.get("benchmark") == "SPY", "benchmark not reported")

res_cost = m.run_backtest(params(25))
check(res_cost["costs"]["total_cost_drag_pct"] > 0, "no costs charged at 25 bps")
check(res_cost["metrics"]["final_value"] < res["metrics"]["final_value"], "costs did not lower the result")
check(res_cost["costs"]["commission_bps"] == 25, "reported cost is not the cost applied")

missing_bm = params(0)
missing_bm["portfolio_config"]["benchmark"] = "ZZZZ"
res_bm = m.run_backtest(missing_bm)
check(res_bm.get("benchmark") is None, "an unknown benchmark should be reported as absent")
check(all(p["benchmark"] is None for p in res_bm["equity_curve"]), "absent benchmark plotted as a number")
json.dumps(res_bm, allow_nan=False)  # no NaN reaches the UI

if FAILURES:
    print("FAIL:\n  " + "\n  ".join(FAILURES))
    sys.exit(1)
print("OK: signal lagged one day, costs on turnover, absent benchmark is null")
